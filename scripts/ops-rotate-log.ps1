# ops-rotate-log.ps1 — AcceptanceHub 运维面：日志轮转
#
# 规则：
#   * 目标：artifacts/dev/ 下的 *.out 与 *.err（dev.ps1 / 手工起服务的输出）
#   * 超过 -MaxMb（默认 20 MB）才切分
#   * 保留 -Keep（默认 5）份：<file>.1 = 最新，<file>.<Keep> = 最旧
#   * 优先「重命名」，文件被进程占用时退化为「复制 + 截断」，服务无需重启
#
# 用法（在仓库根执行）：
#   powershell -File scripts/ops-rotate-log.ps1
#   powershell -File scripts/ops-rotate-log.ps1 -LogDir artifacts/ops/logs -MaxMb 20 -Keep 5
#   powershell -File scripts/ops-rotate-log.ps1 -DryRun
#
# 退出码：0=成功或无需轮转；1=有文件无法轮转（通常是句柄占用且不可截断）
[CmdletBinding()]
param(
  [string]$LogDir = 'artifacts/dev',
  [ValidateRange(1, 1048576)][int]$MaxMb = 20,
  [ValidateRange(1, 100)][int]$Keep = 5,
  [switch]$DryRun
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root

function Format-Size([int64]$Bytes) {
  if ($Bytes -ge 1GB) { return ('{0:N2} GB' -f ($Bytes / 1GB)) }
  if ($Bytes -ge 1MB) { return ('{0:N2} MB' -f ($Bytes / 1MB)) }
  if ($Bytes -ge 1KB) { return ('{0:N2} KB' -f ($Bytes / 1KB)) }
  return ('{0} B' -f $Bytes)
}

function Get-Rel([string]$Path) {
  $full = [System.IO.Path]::GetFullPath($Path)
  $rootFull = [System.IO.Path]::GetFullPath($root)
  if ($full.StartsWith($rootFull, [System.StringComparison]::OrdinalIgnoreCase)) {
    return $full.Substring($rootFull.Length).TrimStart('\', '/').Replace('\', '/')
  }
  return [System.IO.Path]::GetFileName($full)
}

function Invoke-Rotate([string]$Path, [int]$KeepCount) {
  $oldest = "$Path.$KeepCount"
  if (Test-Path -LiteralPath $oldest) { Remove-Item -LiteralPath $oldest -Force }

  for ($i = $KeepCount - 1; $i -ge 1; $i--) {
    $src = "$Path.$i"
    if (Test-Path -LiteralPath $src) {
      Move-Item -LiteralPath $src -Destination "$Path.$($i + 1)" -Force
    }
  }

  try {
    Move-Item -LiteralPath $Path -Destination "$Path.1" -Force
    return 'rename'
  } catch {
    # 句柄占用（Windows 不允许重命名被打开的文件）：复制 + 截断
    Copy-Item -LiteralPath $Path -Destination "$Path.1" -Force
    try {
      [System.IO.File]::WriteAllText($Path, '', (New-Object System.Text.UTF8Encoding($false)))
      return 'copy-truncate'
    } catch {
      Remove-Item -LiteralPath "$Path.1" -Force -ErrorAction SilentlyContinue
      throw '被占用且不可截断'
    }
  }
}

$absDir = if ([System.IO.Path]::IsPathRooted($LogDir)) { $LogDir } else { Join-Path $root $LogDir }
$threshold = [int64]$MaxMb * 1MB

Write-Host ''
Write-Host 'AcceptanceHub 日志轮转（ops-rotate-log.ps1）'
Write-Host ("时间     : {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Write-Host ("目录     : {0}" -f (Get-Rel $absDir))
Write-Host ("门槛     : {0} MB / 保留 {1} 份{2}" -f $MaxMb, $Keep, $(if ($DryRun) { '（演练，不改文件）' } else { '' }))
Write-Host ''

if (-not (Test-Path -LiteralPath $absDir -PathType Container)) {
  Write-Host '[轮转] 目录不存在，无需轮转。' -ForegroundColor Yellow
  exit 0
}

$all = Get-ChildItem -LiteralPath $absDir -File | Where-Object {
  ($_.Extension -eq '.out' -or $_.Extension -eq '.err') -and $_.Name -notmatch '\.\d+\.(out|err)$'
}
if (-not $all) {
  Write-Host '[轮转] 没有 *.out / *.err 文件，无需轮转。' -ForegroundColor Yellow
  exit 0
}

$rotated = 0
$skipped = 0
$reclaimed = [int64]0
$failed = $false

Write-Host ('{0,-34} {1,12} {2,-16} {3}' -f '文件', '原大小', '动作', '保留副本')
Write-Host ('-' * 92)
foreach ($file in ($all | Sort-Object Name)) {
  if ($file.Length -le $threshold) {
    $skipped++
    Write-Host ('{0,-34} {1,12} {2,-16} {3}' -f $file.Name, (Format-Size $file.Length), '未达门槛', '-')
    continue
  }
  if ($DryRun) {
    Write-Host ('{0,-34} {1,12} {2,-16} {3}' -f $file.Name, (Format-Size $file.Length), '将轮转', "-")
    $rotated++
    $reclaimed += $file.Length
    continue
  }
  try {
    $how = Invoke-Rotate -Path $file.FullName -KeepCount $Keep
    $label = if ($how -eq 'rename') { '重命名 → .1' } else { '复制+截断 → .1' }
    $rotated++
    $reclaimed += $file.Length
    Write-Host ('{0,-34} {1,12} {2,-16} {3}' -f $file.Name, (Format-Size $file.Length), $label, ".1 ~ .$Keep") -ForegroundColor Green
  } catch {
    $failed = $true
    Write-Host ('{0,-34} {1,12} {2,-16} {3}' -f $file.Name, (Format-Size $file.Length), '失败', $_.Exception.Message) -ForegroundColor Red
  }
}
Write-Host ('-' * 92)

# 复核：每个被轮转的文件最多保留 Keep 份
if (-not $DryRun -and $rotated -gt 0) {
  $over = @()
  foreach ($file in $all) {
    $copies = @(Get-ChildItem -LiteralPath $absDir -File -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match ('^' + [regex]::Escape($file.Name) + '\.(\d+)$') })
    if ($copies.Count -gt $Keep) { $over += $file.Name }
  }
  if ($over.Count -gt 0) {
    Write-Host ("[轮转] 保留份数异常：{0}" -f ($over -join ', ')) -ForegroundColor Red
    $failed = $true
  }
}

Write-Host ''
Write-Host ("总结     : 轮转 {0} 个 / 跳过 {1} 个 / 释放 {2}{3}" -f $rotated, $skipped, (Format-Size $reclaimed), $(if ($failed) { '（有失败）' } else { '' })) `
  -ForegroundColor $(if ($failed) { 'Red' } else { 'Green' })
Write-Host '[提示] 若服务正在写这些文件：重命名后它仍写旧句柄，低峰期轮转或轮转后重启服务更稳。' -ForegroundColor DarkGray

if ($failed) { exit 1 }
exit 0
