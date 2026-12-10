# ops-check.ps1 — AcceptanceHub 运维面：日常自检（PASS/FAIL 表）
#
# 检查项：
#   1) 端口是否监听（服务是否在跑）
#   2) GET /api/v1/ops/health：HTTP 状态 + 每个 check（db_open / db_quick_check /
#      db_writable / db_wal / db_migrations / disk_free / build_id）
#   3) GET /api/v1/audit/verify：审计链（需要 admin/qs 令牌，未给令牌则 SKIP）
#   4) python scripts/verify-audit.py：本地文件级审计链复核（目标库存在时）
#   5) 磁盘剩余（门槛 1 GB）
#   6) 备份新鲜度（最近一份备份距今 <= -MaxBackupAgeDays 天）
#
# 用法（在仓库根执行）：
#   powershell -File scripts/ops-check.ps1 -Token $env:AH_TOKEN
#   powershell -File scripts/ops-check.ps1 -BaseUrl http://127.0.0.1:18162 -Token $env:AH_TOKEN
#   powershell -File scripts/ops-check.ps1 -DbPath artifacts/ops/ops.db -Json
#
# 退出码：0=全部 PASS/SKIP；1=存在 FAIL
[CmdletBinding()]
param(
  [string]$BaseUrl = 'http://127.0.0.1:18124',
  [string]$Token = $env:AH_TOKEN,
  [string]$DbPath = 'data/accepthub.db',
  [int[]]$Ports = @(),
  [double]$MinDiskGb = 1,
  [int]$MaxBackupAgeDays = 7,
  [string]$Python = 'python',
  [switch]$Json
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root
$env:PYTHONIOENCODING = 'utf-8'
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

$rows = New-Object System.Collections.Generic.List[object]

function Add-Row([string]$Area, [string]$Name, [string]$Status, [string]$Detail) {
  $rows.Add([pscustomobject]@{ Area = $Area; Name = $Name; Status = $Status; Detail = $Detail })
}

function Get-HttpJson([string]$Url, [hashtable]$Headers, [int]$TimeoutSec = 10) {
  $result = [pscustomobject]@{ Status = 0; Body = $null; Error = '' }
  try {
    $resp = Invoke-WebRequest -Uri $Url -Headers $Headers -UseBasicParsing -TimeoutSec $TimeoutSec
    $result.Status = [int]$resp.StatusCode
    $result.Body = $resp.Content | ConvertFrom-Json
  } catch {
    $response = $_.Exception.Response
    if ($response) {
      $result.Status = [int]$response.StatusCode
      $raw = $null
      if ($_.ErrorDetails) { $raw = [string]$_.ErrorDetails.Message }
      if (-not $raw -and $response.GetResponseStream) {
        try {
          $reader = New-Object System.IO.StreamReader($response.GetResponseStream())
          $raw = $reader.ReadToEnd()
          $reader.Dispose()
        } catch { }
      }
      if ($raw) { try { $result.Body = $raw | ConvertFrom-Json } catch { } }
    }
    $result.Error = $_.Exception.Message
  }
  return $result
}

function Test-Port([string]$HostName, [int]$Port, [int]$TimeoutMs = 800) {
  try {
    $client = New-Object System.Net.Sockets.TcpClient
    try {
      $iar = $client.BeginConnect($HostName, $Port, $null, $null)
      if (-not $iar.AsyncWaitHandle.WaitOne($TimeoutMs)) { return $false }
      $client.EndConnect($iar)
      return $true
    } finally { $client.Close() }
  } catch { return $false }
}

function Get-FreeGb([string]$Path) {
  $full = [System.IO.Path]::GetFullPath($Path)
  $rootPath = [System.IO.Path]::GetPathRoot($full)
  $drive = New-Object System.IO.DriveInfo($rootPath)
  return [math]::Round($drive.AvailableFreeSpace / 1GB, 2)
}

$uri = [System.Uri]$BaseUrl
$headers = @{}
if ($Token) { $headers['Authorization'] = "Bearer $Token" }

# ---------------------------------------------------------------- 1) 端口
$portList = if ($Ports.Count -gt 0) { $Ports } else { @($uri.Port) }
foreach ($port in $portList) {
  $listening = Test-Port -HostName $uri.Host -Port $port
  if ($listening) {
    Add-Row '服务' "port.$port" 'PASS' '监听中'
  } else {
    Add-Row '服务' "port.$port" 'FAIL' '未监听（服务未启动或端口不对）'
  }
}

# ---------------------------------------------------------------- 2) /ops/health
$health = Get-HttpJson -Url "$BaseUrl/api/v1/ops/health" -Headers $headers
if ($health.Status -eq 0) {
  Add-Row '自检' 'health.http' 'FAIL' "请求失败：$($health.Error)"
} else {
  $httpOk = ($health.Status -eq 200)
  Add-Row '自检' 'health.http' $(if ($httpOk) { 'PASS' } else { 'FAIL' }) `
    "HTTP $($health.Status)$(if ($httpOk) { '（全绿）' } else { '（有项失败）' })"
  if ($health.Body -and $health.Body.checks) {
    foreach ($check in $health.Body.checks) {
      Add-Row '自检' ("health." + $check.name) $(if ($check.ok) { 'PASS' } else { 'FAIL' }) ([string]$check.detail)
    }
    Add-Row '自检' 'db.size' 'PASS' ("主库 {0:N2} MB，WAL {1:N2} MB" -f [double]$health.Body.db.size_mb, [double]$health.Body.db.wal_mb)
    Add-Row '自检' 'build_id' 'PASS' ([string]$health.Body.build_id)
    Add-Row '自检' 'uptime' 'PASS' ("{0} 秒" -f $health.Body.uptime_s)
  }
}

# ---------------------------------------------------------------- 3) /audit/verify
if (-not $Token) {
  Add-Row '审计' 'audit.verify(api)' 'SKIP' '未提供 -Token（该接口需要 admin/qs）'
} else {
  $verify = Get-HttpJson -Url "$BaseUrl/api/v1/audit/verify" -Headers $headers -TimeoutSec 60
  if ($verify.Status -eq 200 -and $verify.Body -and $verify.Body.data) {
    $ok = [bool]$verify.Body.data.ok
    $detail = "事件 $($verify.Body.data.events) 条"
    if (-not $ok) { $detail += "；首个断裂 seq=$($verify.Body.data.broken_at)" }
    Add-Row '审计' 'audit.verify(api)' $(if ($ok) { 'PASS' } else { 'FAIL' }) $detail
  } elseif ($verify.Status -in @(401, 403)) {
    Add-Row '审计' 'audit.verify(api)' 'SKIP' "令牌无权（HTTP $($verify.Status)），需要 admin/qs"
  } else {
    Add-Row '审计' 'audit.verify(api)' 'FAIL' "HTTP $($verify.Status) $($verify.Error)"
  }
}

# ---------------------------------------------------------------- 4) 本地 verify-audit.py
if (Test-Path -LiteralPath $DbPath -PathType Leaf) {
  if (Get-Command $Python -ErrorAction SilentlyContinue) {
    $out = & $Python (Join-Path $root 'scripts/verify-audit.py') --db $DbPath 2>&1
    $code = $LASTEXITCODE
    $text = ($out | Out-String)
    if ($code -eq 0 -and $text -match 'AUDIT CHAIN OK') {
      Add-Row '审计' 'audit.verify(local)' 'PASS' 'AUDIT CHAIN OK（scripts/verify-audit.py）'
    } else {
      Add-Row '审计' 'audit.verify(local)' 'FAIL' '审计链断裂，详见 python scripts/verify-audit.py 输出'
    }
  } else {
    Add-Row '审计' 'audit.verify(local)' 'SKIP' '找不到 python'
  }
} else {
  Add-Row '审计' 'audit.verify(local)' 'SKIP' "目标库不存在：$DbPath"
}

# ---------------------------------------------------------------- 5) 磁盘
try {
  $checkPath = if (Test-Path -LiteralPath $DbPath) { $DbPath } else { $root }
  $freeGb = Get-FreeGb $checkPath
  $diskOk = ($freeGb -ge $MinDiskGb)
  Add-Row '容量' 'disk.free' $(if ($diskOk) { 'PASS' } else { 'FAIL' }) `
    ("剩余 {0} GB（门槛 {1} GB）" -f $freeGb, $MinDiskGb)
  if (Test-Path -LiteralPath $DbPath -PathType Leaf) {
    $sizeMb = [math]::Round((Get-Item -LiteralPath $DbPath).Length / 1MB, 2)
    Add-Row '容量' 'db.file' 'PASS' ("主库 {0} MB" -f $sizeMb)
  }
} catch {
  Add-Row '容量' 'disk.free' 'FAIL' $_.Exception.Message
}

# ---------------------------------------------------------------- 6) 备份新鲜度
if (-not $Token) {
  Add-Row '备份' 'backup.freshness' 'SKIP' '未提供 -Token（/ops/backups 需要 admin/qs）'
} else {
  $list = Get-HttpJson -Url "$BaseUrl/api/v1/ops/backups?limit=1" -Headers $headers
  if ($list.Status -eq 200 -and $list.Body -and $list.Body.ok) {
    if ($list.Body.total -le 0) {
      Add-Row '备份' 'backup.freshness' 'FAIL' '没有任何备份记录（先跑 scripts/ops-backup.ps1）'
    } else {
      $latest = $list.Body.items[0]
      $created = [datetime]::Parse($latest.created_at, [System.Globalization.CultureInfo]::InvariantCulture,
        [System.Globalization.DateTimeStyles]::AdjustToUniversal -bor [System.Globalization.DateTimeStyles]::AssumeUniversal)
      $ageDays = [math]::Round(((Get-Date).ToUniversalTime() - $created).TotalDays, 2)
      $freshOk = ($ageDays -le $MaxBackupAgeDays)
      Add-Row '备份' 'backup.freshness' $(if ($freshOk) { 'PASS' } else { 'FAIL' }) `
        ("最近 $($latest.id)（$ageDays 天前，门槛 $MaxBackupAgeDays 天）")
    }
  } elseif ($list.Status -in @(401, 403)) {
    Add-Row '备份' 'backup.freshness' 'SKIP' "令牌无权（HTTP $($list.Status)）"
  } else {
    Add-Row '备份' 'backup.freshness' 'FAIL' "HTTP $($list.Status) $($list.Error)"
  }
}

# ---------------------------------------------------------------- 输出
$pass = ($rows | Where-Object { $_.Status -eq 'PASS' }).Count
$fail = ($rows | Where-Object { $_.Status -eq 'FAIL' }).Count
$skip = ($rows | Where-Object { $_.Status -eq 'SKIP' }).Count
$overall = if ($fail -eq 0) { 'PASS' } else { 'FAIL' }

if ($Json) {
  $payload = [pscustomobject]@{
    ok = ($fail -eq 0); overall = $overall; pass = $pass; fail = $fail; skip = $skip
    base_url = $BaseUrl; at = (Get-Date).ToString('o'); rows = $rows
  }
  $payload | ConvertTo-Json -Depth 5
} else {
  Write-Host ''
  Write-Host 'AcceptanceHub 日常自检（ops-check.ps1）'
  Write-Host ("时间   : {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
  Write-Host ("目标   : {0}" -f $BaseUrl)
  Write-Host ('-' * 96)
  foreach ($row in $rows) {
    $color = switch ($row.Status) {
      'PASS' { 'Green' }
      'FAIL' { 'Red' }
      default { 'DarkYellow' }
    }
    Write-Host ("[{0,-4}] {1,-24} {2}" -f $row.Status, $row.Name, $row.Detail) -ForegroundColor $color
  }
  Write-Host ('-' * 96)
  $summaryColor = if ($fail -eq 0) { 'Green' } else { 'Red' }
  Write-Host ("总结   : {0}（PASS {1} / FAIL {2} / SKIP {3}）" -f $overall, $pass, $fail, $skip) -ForegroundColor $summaryColor
}

if ($fail -gt 0) { exit 1 }
exit 0
