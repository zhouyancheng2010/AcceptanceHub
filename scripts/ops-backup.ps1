# ops-backup.ps1 — AcceptanceHub 运维面：备份
#
# 两种模式（都只在相对路径上工作，禁止盘符路径）：
#   1) 接口模式（推荐）：POST /api/v1/ops/backups
#      由服务端做 VACUUM INTO + 复算 SHA256 + 写 backup_record + 写审计 ops.backup。
#      这是**唯一**会登记备份记录的方式（备份记录必须与审计链配套）。
#   2) 直连模式（-Direct / 无令牌）：用 python 的 sqlite3 直接 VACUUM INTO。
#      只产出文件 + SHA256，不登记 backup_record（不绕过审计链）。
#      VACUUM INTO 在线安全，服务在跑也可以备份；要生成记录请用接口模式。
#
# 用法（在仓库根执行；也可以从任意目录执行，脚本会切到仓库根）：
#   powershell -File scripts/ops-backup.ps1 -Token $env:AH_TOKEN
#   powershell -File scripts/ops-backup.ps1 -Token $env:AH_TOKEN -BaseUrl http://127.0.0.1:18162
#   powershell -File scripts/ops-backup.ps1 -Direct -DbPath artifacts/ops/ops.db
#   powershell -File scripts/ops-backup.ps1 -Token $env:AH_TOKEN -Note "发布前手工备份"
#
# 退出码：0=成功；1=失败；2=参数/环境错误
[CmdletBinding()]
param(
  [string]$BaseUrl = 'http://127.0.0.1:18124',
  [string]$Token = $env:AH_TOKEN,
  [string]$DbPath = 'data/accepthub.db',
  [string]$Note = '',
  [string]$Python = 'python',
  [switch]$Direct
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root

$script:failed = $false

function Write-Fail([string]$Text) {
  Write-Host "[FAIL] $Text" -ForegroundColor Red
  $script:failed = $true
}

function Format-Size([int64]$Bytes) {
  if ($Bytes -ge 1GB) { return ('{0:N2} GB' -f ($Bytes / 1GB)) }
  if ($Bytes -ge 1MB) { return ('{0:N2} MB' -f ($Bytes / 1MB)) }
  if ($Bytes -ge 1KB) { return ('{0:N2} KB' -f ($Bytes / 1KB)) }
  return ('{0} B' -f $Bytes)
}

function Resolve-Python {
  if (-not (Get-Command $Python -ErrorAction SilentlyContinue)) {
    throw "找不到 python（-Python 指定解释器，或用 -Direct 之外的接口模式）"
  }
  return $Python
}

# ---------------------------------------------------------------- 直连模式
function Invoke-DirectBackup([string]$DbFile, [string]$NoteText) {
  $py = Resolve-Python
  if (-not (Test-Path -LiteralPath $DbFile -PathType Leaf)) {
    throw "数据库文件不存在：$DbFile（用 -DbPath 指定）"
  }
  $outDir = Join-Path $root 'artifacts/backups'
  New-Item -ItemType Directory -Force -Path $outDir | Out-Null
  $stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
  $name = "accepthub-direct-$stamp.db"
  $outRel = "artifacts/backups/$name"
  $outAbs = Join-Path $root $outRel
  if (Test-Path -LiteralPath $outAbs) { Remove-Item -LiteralPath $outAbs -Force }

  # python 里的 VACUUM INTO 与接口用的是同一条语句；这里只做文件，不碰审计链
  $code = @'
import sqlite3, sys
db, out = sys.argv[1], sys.argv[2]
con = sqlite3.connect(db)
con.execute("PRAGMA busy_timeout=5000")
con.execute("VACUUM INTO ?", (out,))
con.close()
'@
  $code | & $py - $DbFile $outAbs
  if ($LASTEXITCODE -ne 0) {
    throw "VACUUM INTO 失败（python 退出码 $LASTEXITCODE）：检查磁盘剩余与数据库权限"
  }
  if (-not (Test-Path -LiteralPath $outAbs)) { throw "VACUUM INTO 未产出文件" }

  $item = Get-Item -LiteralPath $outAbs
  $sha = (Get-FileHash -LiteralPath $outAbs -Algorithm SHA256).Hash.ToLower()

  Write-Host '[备份] 方式      : 直连 VACUUM INTO（python sqlite3）'
  Write-Host '[备份] 记录 ID   : （未登记：直连模式不写 backup_record）'
  Write-Host "[备份] 文件名    : $name"
  Write-Host "[备份] 相对路径  : $outRel"
  Write-Host ('[备份] 大小      : {0:N0} 字节（{1}）' -f $item.Length, (Format-Size $item.Length))
  Write-Host "[备份] SHA256    : $sha"
  if ($NoteText) { Write-Host "[备份] 备注      : $NoteText" }
  Write-Host '[备份] 结论      : PASS（文件已产出）'
  Write-Host '[备份] 提醒      : 直连模式没有 backup_record 与 ops.backup 审计；' -ForegroundColor Yellow
  Write-Host '                  正式备份请用接口模式（-Token），否则恢复时的 SHA256 只能手工核对。' -ForegroundColor Yellow
  return [pscustomobject]@{ Id = ''; Path = $outRel; Sha256 = $sha; Size = $item.Length; Mode = 'direct' }
}

# ---------------------------------------------------------------- 接口模式
function Invoke-ApiBackup([string]$Url, [string]$TokenText, [string]$NoteText) {
  $headers = @{ Authorization = "Bearer $TokenText" }
  $payload = @{ kind = 'full'; note = $NoteText } | ConvertTo-Json -Compress
  $bytes = [System.Text.Encoding]::UTF8.GetBytes($payload)
  try {
    $resp = Invoke-WebRequest -Uri "$Url/api/v1/ops/backups" -Method Post -Headers $headers `
      -Body $bytes -ContentType 'application/json; charset=utf-8' -UseBasicParsing -TimeoutSec 300
  } catch {
    $detail = ''
    if ($_.ErrorDetails) { $detail = [string]$_.ErrorDetails.Message }
    if (-not $detail) { $detail = $_.Exception.Message }
    throw "接口备份失败：$detail"
  }
  $body = $resp.Content | ConvertFrom-Json
  if (-not $body.ok) {
    throw ("接口返回失败：code={0} error={1}" -f $body.code, $body.error)
  }
  return $body.data
}

# ---------------------------------------------------------------- 主流程
Write-Host ''
Write-Host 'AcceptanceHub 备份（ops-backup.ps1）'
Write-Host ("时间   : {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Write-Host ("仓库根 : {0}" -f $root)
Write-Host ''

try {
  if ($Direct -or [string]::IsNullOrWhiteSpace($Token)) {
    if (-not $Direct) {
      Write-Host '[备份] 未提供 -Token / 环境变量 AH_TOKEN，自动进入直连模式。' -ForegroundColor Yellow
    }
    $result = Invoke-DirectBackup -DbFile $DbPath -NoteText $Note
  } else {
    Write-Host "[备份] 方式      : 接口 POST $BaseUrl/api/v1/ops/backups"
    $data = Invoke-ApiBackup -Url $BaseUrl -TokenText $Token -NoteText $Note
    $rel = [string]$data.path
    $abs = Join-Path $root $rel

    if (-not (Test-Path -LiteralPath $abs -PathType Leaf)) {
      throw "接口返回成功但文件不存在：$rel（服务的运行目录可能不是仓库根）"
    }
    $item = Get-Item -LiteralPath $abs
    $localSha = (Get-FileHash -LiteralPath $abs -Algorithm SHA256).Hash.ToLower()
    $declaredSha = ([string]$data.sha256).ToLower()
    $localSize = [int64]$item.Length
    $declaredSize = [int64]$data.size_bytes

    Write-Host "[备份] 记录 ID   : $($data.id)"
    Write-Host "[备份] 文件名    : $($data.filename)"
    Write-Host "[备份] 相对路径  : $rel"
    Write-Host ('[备份] 大小      : {0:N0} 字节（{1}）' -f $localSize, (Format-Size $localSize))
    Write-Host "[备份] SHA256    : $localSha"
    Write-Host "[备份] 结构版本  : $($data.schema_version)"
    Write-Host "[备份] 审计动作  : ops.backup（target=$($data.id)）"

    if ($declaredSha -ne $localSha) {
      throw "SHA256 不一致：记录=$declaredSha 本地=$localSha（文件被改动或落盘不完整）"
    }
    if ($declaredSize -ne $localSize) {
      throw "大小不一致：记录=$declaredSize 本地=$localSize"
    }
    Write-Host '[备份] 本地复算  : 一致（记录 = 文件）'
    Write-Host '[备份] 结论      : PASS'
    $result = [pscustomobject]@{
      Id = [string]$data.id; Path = $rel; Sha256 = $localSha; Size = $localSize; Mode = 'api'
    }
  }
} catch {
  Write-Fail $_.Exception.Message
  exit 1
}

Write-Host ''
Write-Host ("[备份] 产出      : {0}" -f $result.Path)
if ($result.Id) { Write-Host ("[备份] 校验用 SHA: {0}" -f $result.Sha256) }
exit 0
