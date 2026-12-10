# ops-restore.ps1 — AcceptanceHub 运维面：安全恢复（含恢复演练）
#
# 安全顺序（任何一步失败都会停下，绝不"先覆盖再说"）：
#   1) 校验备份文件的 SHA256（-ExpectedSha256 或 -- 从当前库的 backup_record 反查）
#   2) 校验文件确实是可信的 SQLite 库（PRAGMA quick_check=ok 且 audit_event 有数据）
#   3) 拒绝覆盖正在使用的库：以独占方式打开目标库，被占用/只读直接退出
#   4) 端口仍在监听 → 提示先停服务（未 -Force 时拒绝继续）
#   5) 先备份当前库到 artifacts/backups/pre-restore-<时间>.db（VACUUM INTO，在线安全）
#   6) 清掉旧 -wal/-shm，再把备份原子替换到目标位置
#   7) 跑 python scripts/verify-audit.py：必须 AUDIT CHAIN OK，否则给出回滚命令
#
# 用法（在仓库根执行）：
#   powershell -File scripts/ops-restore.ps1 -BackupFile artifacts/backups/accepthub-xxx.db
#   powershell -File scripts/ops-restore.ps1 -BackupFile <文件> -ExpectedSha256 <64位> -Force
#   powershell -File scripts/ops-restore.ps1 -BackupFile <文件> -DbPath artifacts/ops/ops.db -DryRun
#
# 退出码：0=恢复成功且审计链完好；1=失败（含审计链断裂，此时按提示回滚）；2=被安全检查拒绝
[CmdletBinding()]
param(
  [Parameter(Mandatory = $true)][string]$BackupFile,
  [string]$DbPath = 'data/accepthub.db',
  [string]$ExpectedSha256 = '',
  [string]$BaseUrl = 'http://127.0.0.1:18124',
  [string]$Python = 'python',
  [switch]$Force,
  [switch]$DryRun
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root
$env:PYTHONIOENCODING = 'utf-8'
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

function Get-Rel([string]$Path) {
  $full = [System.IO.Path]::GetFullPath($Path)
  $rootFull = [System.IO.Path]::GetFullPath($root)
  if ($full.StartsWith($rootFull, [System.StringComparison]::OrdinalIgnoreCase)) {
    return $full.Substring($rootFull.Length).TrimStart('\', '/').Replace('\', '/')
  }
  return [System.IO.Path]::GetFileName($full)   # 仓库外只显示文件名，不打印绝对路径
}

function Get-Sha256([string]$Path) {
  return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLower()
}

function Format-Size([int64]$Bytes) {
  if ($Bytes -ge 1GB) { return ('{0:N2} GB' -f ($Bytes / 1GB)) }
  if ($Bytes -ge 1MB) { return ('{0:N2} MB' -f ($Bytes / 1MB)) }
  if ($Bytes -ge 1KB) { return ('{0:N2} KB' -f ($Bytes / 1KB)) }
  return ('{0} B' -f $Bytes)
}

# 只读体检：quick_check + 审计事件数 + 是否有 backup_record（用于反查 SHA256）
function Get-DbFacts([string]$Path) {
  $py = @'
import sqlite3, sys, json
p = sys.argv[1]
info = {"ok": False, "quick_check": "", "audit_events": -1, "has_backup_record": False}
try:
    con = sqlite3.connect(p)
    con.execute("PRAGMA query_only=ON")
    info["quick_check"] = con.execute("PRAGMA quick_check").fetchone()[0]
    info["audit_events"] = con.execute("SELECT COUNT(*) FROM audit_event").fetchone()[0]
    info["has_backup_record"] = con.execute(
        "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name='backup_record'"
    ).fetchone()[0] > 0
    info["ok"] = (info["quick_check"] == "ok")
    con.close()
except Exception as exc:
    info["error"] = str(exc)
print(json.dumps(info))
'@
  $raw = $py | & $Python - $Path
  if ($LASTEXITCODE -ne 0 -or -not $raw) { throw '无法读取数据库（python 退出码非 0）' }
  return ($raw | Out-String) | ConvertFrom-Json
}

# 从当前库的 backup_record 反查该文件应有多少字节/什么 SHA（-ExpectedSha256 未给时用）
function Find-RecordedSha([string]$CurrentDb, [string]$FileName) {
  $py = @'
import sqlite3, sys, json
db, name = sys.argv[1], sys.argv[2]
out = {"found": False, "sha256": "", "id": ""}
try:
    con = sqlite3.connect(db)
    con.execute("PRAGMA query_only=ON")
    rows = con.execute(
        "SELECT id, sha256, path FROM backup_record ORDER BY created_at DESC"
    ).fetchall()
    for rid, sha, path in rows:
        if path and path.replace("\\", "/").split("/")[-1] == name and sha:
            out = {"found": True, "sha256": sha, "id": rid}
            break
    con.close()
except Exception:
    pass
print(json.dumps(out))
'@
  $raw = $py | & $Python - $CurrentDb $FileName
  if ($LASTEXITCODE -ne 0 -or -not $raw) { return [pscustomobject]@{ found = $false } }
  return ($raw | Out-String) | ConvertFrom-Json
}

# 独占打开：成功=没人占用且可写；UnauthorizedAccess=只读；其它异常=被占用
function Test-DbLocked([string]$Path) {
  if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $false }
  try {
    $fs = [System.IO.File]::Open($Path, [System.IO.FileMode]::Open,
      [System.IO.FileAccess]::ReadWrite, [System.IO.FileShare]::None)
    $fs.Close()
    return $false
  } catch [System.UnauthorizedAccessException] {
    throw "目标库不可写（只读属性或权限不足）：$(Get-Rel $Path)"
  } catch {
    return $true
  }
}

function Test-Port([string]$Url) {
  try {
    $uri = [System.Uri]$Url
    $client = New-Object System.Net.Sockets.TcpClient
    try {
      $iar = $client.BeginConnect($uri.Host, $uri.Port, $null, $null)
      if (-not $iar.AsyncWaitHandle.WaitOne(800)) { return $false }
      $client.EndConnect($iar)
      return $true
    } finally { $client.Close() }
  } catch { return $false }
}

Write-Host ''
Write-Host 'AcceptanceHub 安全恢复（ops-restore.ps1）'
Write-Host ("时间     : {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Write-Host ("备份文件 : {0}" -f (Get-Rel $BackupFile))
Write-Host ("目标库   : {0}" -f (Get-Rel $DbPath))
if ($DryRun) { Write-Host '模式     : 演练（-DryRun，不改任何文件）' -ForegroundColor Yellow }
Write-Host ''

# ---------------------------------------------------------------- 1) 文件存在 + SHA256
if (-not (Test-Path -LiteralPath $BackupFile -PathType Leaf)) {
  Write-Host "[FAIL] 备份文件不存在：$(Get-Rel $BackupFile)" -ForegroundColor Red
  exit 2
}
$backupAbs = [System.IO.Path]::GetFullPath($BackupFile)
$backupSha = Get-Sha256 $backupAbs
$backupSize = (Get-Item -LiteralPath $backupAbs).Length
Write-Host ('[1/7] 文件        : {0:N0} 字节（{1}）' -f $backupSize, (Format-Size $backupSize))
Write-Host "[1/7] SHA256      : $backupSha"

if ($ExpectedSha256) {
  if ($ExpectedSha256.ToLower() -ne $backupSha) {
    Write-Host '[FAIL] SHA256 与 -ExpectedSha256 不一致，拒绝恢复。' -ForegroundColor Red
    exit 2
  }
  Write-Host '[1/7] 期望 SHA256 : 一致（-ExpectedSha256）'
} elseif (Test-Path -LiteralPath $DbPath -PathType Leaf) {
  $rec = Find-RecordedSha -CurrentDb $DbPath -FileName ([System.IO.Path]::GetFileName($backupAbs))
  if ($rec.found) {
    if (([string]$rec.sha256).ToLower() -ne $backupSha) {
      Write-Host "[FAIL] 备份记录 $($rec.id) 的 SHA256 与文件不一致，拒绝恢复（文件可能被替换）。" -ForegroundColor Red
      exit 2
    }
    Write-Host "[1/7] 期望 SHA256 : 一致（backup_record $($rec.id)）"
  } elseif (-not $Force) {
    Write-Host '[FAIL] 备份文件没有对应的 backup_record，也未提供 -ExpectedSha256。' -ForegroundColor Red
    Write-Host '       处理：用 -ExpectedSha256 <64位> 明确指定，或加 -Force 承担风险（仅演练环境）。' -ForegroundColor Red
    exit 2
  } else {
    Write-Host '[1/7] 期望 SHA256 : 未登记（-Force 继续，仅建议演练环境）' -ForegroundColor Yellow
  }
} else {
  Write-Host '[1/7] 期望 SHA256 : 目标库不存在，跳过记录反查' -ForegroundColor Yellow
}

# ---------------------------------------------------------------- 2) 文件可信度
$facts = Get-DbFacts $backupAbs
if (-not $facts.ok) {
  Write-Host "[FAIL] 备份文件不是完好的 SQLite 库：quick_check=$($facts.quick_check) $($facts.error)" -ForegroundColor Red
  exit 2
}
if ([int64]$facts.audit_events -le 0) {
  Write-Host '[FAIL] 备份里没有任何审计事件（audit_event 为空），不能作为恢复源。' -ForegroundColor Red
  exit 2
}
Write-Host "[2/7] quick_check : ok；audit_event $($facts.audit_events) 条"

# ---------------------------------------------------------------- 3) 拒绝覆盖在用的库
if (Test-Path -LiteralPath $DbPath -PathType Leaf) {
  if (Test-DbLocked $DbPath) {
    Write-Host '[FAIL] 目标库正被进程占用（文件锁），拒绝覆盖。' -ForegroundColor Red
    Write-Host '       处理：先停服务，等 2 秒再重试：powershell -File scripts/dev-stop.ps1' -ForegroundColor Red
    exit 2
  }
  Write-Host '[3/7] 文件锁      : 未占用（可安全替换）'
} else {
  Write-Host '[3/7] 文件锁      : 目标库不存在（首次恢复）'
}

# ---------------------------------------------------------------- 4) 服务是否还在跑
if (Test-Port $BaseUrl) {
  if (-not $Force) {
    Write-Host "[FAIL] $BaseUrl 仍在监听：服务没停，恢复会被旧连接写回脏数据。" -ForegroundColor Red
    Write-Host '       处理：powershell -File scripts/dev-stop.ps1（或关闭 accepthub-server 窗口）' -ForegroundColor Red
    Write-Host '       确认已停后重跑本脚本；演练环境可加 -Force。' -ForegroundColor Red
    exit 2
  }
  Write-Host '[4/7] 服务端口    : 仍在监听（-Force 已确认）' -ForegroundColor Yellow
} else {
  Write-Host '[4/7] 服务端口    : 未监听（可恢复）'
}

if ($DryRun) {
  Write-Host ''
  Write-Host '[演练] 将执行：先 VACUUM INTO 备份当前库 → 清 -wal/-shm → 替换为目标文件 → verify-audit.py'
  Write-Host '[演练] 未改动任何文件。'
  exit 0
}

# ---------------------------------------------------------------- 5) 先备份当前库
$preRel = $null
$preSha = $null
if (Test-Path -LiteralPath $DbPath -PathType Leaf) {
  $stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
  $preRel = "artifacts/backups/pre-restore-$stamp.db"
  $preAbs = Join-Path $root $preRel
  New-Item -ItemType Directory -Force -Path (Join-Path $root 'artifacts/backups') | Out-Null
  if (Test-Path -LiteralPath $preAbs) { Remove-Item -LiteralPath $preAbs -Force }
  $py = @'
import sqlite3, sys
db, out = sys.argv[1], sys.argv[2]
con = sqlite3.connect(db)
con.execute("PRAGMA busy_timeout=5000")
con.execute("VACUUM INTO ?", (out,))
con.close()
'@
  $py | & $Python - $DbPath $preAbs
  if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $preAbs)) {
    Write-Host '[FAIL] 恢复前的当前库备份失败，已中止（不做没有退路的恢复）。' -ForegroundColor Red
    exit 1
  }
  $preSha = Get-Sha256 $preAbs
  Write-Host "[5/7] 回滚点      : $preRel（SHA256 $($preSha.Substring(0,16))…）"
} else {
  Write-Host '[5/7] 回滚点      : 目标库不存在，无需回滚点'
}

# ---------------------------------------------------------------- 6) 确认 + 替换
if (-not $Force) {
  Write-Host ''
  Write-Host '即将用上面的备份覆盖当前库。确认输入 YES：' -NoNewline -ForegroundColor Yellow
  $answer = Read-Host
  if ($answer -ne 'YES') {
    Write-Host '[取消] 未做任何改动。'
    exit 2
  }
}

$tmp = "$DbPath.restore.tmp"
if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Force }
Copy-Item -LiteralPath $backupAbs -Destination $tmp -Force
$tmpSha = Get-Sha256 $tmp
if ($tmpSha -ne $backupSha) {
  Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue
  Write-Host '[FAIL] 复制后的文件 SHA256 与源不一致（磁盘/介质问题），已中止。' -ForegroundColor Red
  exit 1
}

foreach ($suffix in @('-wal', '-shm')) {
  $side = "$DbPath$suffix"
  if (Test-Path -LiteralPath $side) {
    Remove-Item -LiteralPath $side -Force
    Write-Host "[6/7] 清理        : 已删除 $(Get-Rel $side)（旧 WAL 不能带到新库）"
  }
}
Move-Item -LiteralPath $tmp -Destination $DbPath -Force
Set-ItemProperty -LiteralPath $DbPath -Name IsReadOnly -Value $false -ErrorAction SilentlyContinue
Write-Host '[6/7] 替换        : 完成（原子替换，SHA256 已复算）'

# ---------------------------------------------------------------- 7) 审计链复核
$verify = Join-Path $root 'scripts/verify-audit.py'
$output = & $Python $verify --db $DbPath 2>&1
$verifyExit = $LASTEXITCODE
$text = ($output | Out-String)
$auditOk = ($verifyExit -eq 0) -and ($text -match 'AUDIT CHAIN OK')

Write-Host '[7/7] 审计链复核  : python scripts/verify-audit.py --db (目标库)'
$output | ForEach-Object { Write-Host "        $_" }

if ($auditOk) {
  Write-Host ''
  Write-Host '[结论] 恢复成功，审计链完好（AUDIT CHAIN OK）' -ForegroundColor Green
  if ($preRel) {
    Write-Host "[回滚] 如需退回：powershell -File scripts/ops-restore.ps1 -BackupFile $preRel -ExpectedSha256 $preSha -Force"
  }
  exit 0
}

Write-Host ''
Write-Host '[结论] 恢复后审计链复核失败：不要启动服务，先按下面回滚。' -ForegroundColor Red
if ($preRel) {
  Write-Host "[回滚] powershell -File scripts/ops-restore.ps1 -BackupFile $preRel -ExpectedSha256 $preSha -Force" -ForegroundColor Yellow
}
exit 1
