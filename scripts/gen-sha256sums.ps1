
#requires -Version 5.1
<#
.SYNOPSIS
  生成 artifacts/dist/SHA256SUMS.txt（UTF-8 无 BOM + LF），可被 Linux `sha256sum -c` 直接校验。
.DESCRIPTION
  Windows 的 Set-Content/Out-File 默认写 BOM 与 CRLF，Linux 侧 `sha256sum -c` 会报
  "improperly formatted" 并失败（WB4-F02）。这里用 .NET 显式写 UTF8(no BOM) 且只用 "`n"。
#>
param([string]$Dist = 'artifacts/dist')

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

$files = Get-ChildItem $Dist -File |
  Where-Object { $_.Extension -in @('.zip', '.exe', '.msi', '.gz') } |
  Sort-Object Name

$sb = New-Object System.Text.StringBuilder
foreach ($f in $files) {
  $hash = (Get-FileHash $f.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
  [void]$sb.Append("$hash  $($f.Name)`n")
}

$out = Join-Path $Dist 'SHA256SUMS.txt'
$enc = New-Object System.Text.UTF8Encoding($false)   # false = 不写 BOM
[System.IO.File]::WriteAllText((Resolve-Path $Dist).Path + '\SHA256SUMS.txt', $sb.ToString(), $enc)

Write-Host "已写入 $out（$($files.Count) 条，UTF-8 无 BOM + LF）" -ForegroundColor Green
foreach ($f in $files) { Write-Host ("  {0,-60} {1,6} MB" -f $f.Name, [math]::Round($f.Length/1MB,1)) }
