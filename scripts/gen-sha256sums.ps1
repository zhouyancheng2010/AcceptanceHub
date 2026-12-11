
#requires -Version 5.1
<#
.SYNOPSIS
  生成 artifacts/dist/SHA256SUMS.txt（UTF-8 无 BOM + LF，Linux `sha256sum -c` 可直接用）。
.DESCRIPTION
  只登记交付产物（AcceptanceHub-*.zip / *.exe / *.msi / *.gz），不登记打包报告等过程文件。
  相对路径与编码都交给 .NET 显式处理，避免 PowerShell 默认 BOM/CRLF（WB4-F02）。
#>
param([string]$Dist = 'artifacts/dist')

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

# 只登记当前构建的产物：dist 里若残留旧 BUILD_ID 的文件，会让人误以为清单漏项/多项
$bid = $null
if (Test-Path 'artifacts/build/build.json') {
  $bid = (Get-Content 'artifacts/build/build.json' -Raw -Encoding UTF8 | ConvertFrom-Json).build_id
}
$files = @(Get-ChildItem $Dist -File |
  Where-Object {
    $_.Name -like 'AcceptanceHub-*' -and
    $_.Extension -in @('.zip', '.exe', '.msi', '.gz') -and
    ($null -eq $bid -or $_.Name -like "*$bid*")
  } |
  Sort-Object Name)

if ($files.Count -eq 0) { throw "在 $Dist 下没有找到任何 AcceptanceHub-* 产物" }

$lines = @()
foreach ($f in $files) {
  $h = (Get-FileHash -LiteralPath $f.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
  $lines += "$h  $($f.Name)"
}

$outPath = Join-Path (Resolve-Path $Dist).Path 'SHA256SUMS.txt'
[System.IO.File]::WriteAllText($outPath, (($lines -join "`n") + "`n"), (New-Object System.Text.UTF8Encoding($false)))

Write-Host "已写入 $outPath（$($files.Count) 条，UTF-8 无 BOM + LF）" -ForegroundColor Green
foreach ($f in $files) { Write-Host ("  {0,-62} {1,6} MB" -f $f.Name, [math]::Round($f.Length/1MB,1)) }
