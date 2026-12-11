#requires -Version 5.1
<#
.SYNOPSIS
  便携版（免安装 zip）：exe + db/*.sql + web/dist + nginx + 启动.cmd。
.DESCRIPTION
  产出 artifacts/dist/AcceptanceHub-<Version>-<BuildId>-portable.zip。
  解压即用：不写注册表、不需要管理员、只监听 127.0.0.1。
.EXAMPLE
  .\scripts\pack-portable.ps1
  .\scripts\pack-portable.ps1 -SkipNginx          # 只打后端+前端，不含 nginx（排障用）
  .\scripts\pack-portable.ps1 -NginxZip .\artifacts\packaging\nginx-1.29.0.zip
#>
param(
  [string]$Version = '',
  [string]$NginxZip = '',
  [string]$NginxVersion = '1.29.0',
  [switch]$SkipNginx,
  [switch]$SkipHashCheck
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\packaging\pack-common.ps1')

$ctx = Get-PackContext -Version $Version -SkipHashCheck:$SkipHashCheck
Initialize-ArtifactDirs -Context $ctx

Write-PackStep "便携版打包：$($ctx.Version) / $($ctx.BuildId)"
Write-PackInfo "后端 exe：$($ctx.ExePath)（$((Get-Item $ctx.ExePath).Length) B，sha256=$($ctx.ExeSha256.Substring(0,12))…）"
Write-PackInfo "前端 dist：$($ctx.WebDist)"

$folderName = '{0}-{1}-{2}' -f 'AcceptanceHub', $ctx.Version, $ctx.BuildId
$stage = Get-StagePath -Context $ctx -Name "portable/$folderName"
New-AppPayload -Context $ctx -StagePath $stage -NginxZip $NginxZip -NginxVersion $NginxVersion -SkipNginx:$SkipNginx | Out-Null

# 便携包根目录再放一份版本说明，方便用户不用翻文档就能确认版本
# 可复现：VERSION.txt 只写"由 BUILD_ID 决定"的信息。
# 曾写过 (Get-Date) 与 $env:COMPUTERNAME，导致同一 BUILD_ID 每次打包字节都不同
# （实测三次构建三个 SHA256：efbeac04→d0ed6b87→386fb569，WB5/BB5 均报"不可复现"）。
# 构建时间以 build.json 的 at 为准（同一次构建固定），主机名不写（既可变又泄露信息）。
$buildAt = ''
if (Test-Path 'artifacts/build/build.json') {
  try { $buildAt = (Get-Content 'artifacts/build/build.json' -Raw -Encoding UTF8 | ConvertFrom-Json).at } catch { }
}
$readme = @"
AcceptanceHub 便携版
版本     : $($ctx.Version)
BUILD_ID : $($ctx.BuildId)
构建时间 : $buildAt

用法：双击「启动.cmd」。停止：窗口内按回车，或运行「停止.cmd」。
详细说明见「说明.txt」。
可复现构建：本包与 SHA256SUMS.txt 中的哈希一一对应；同一 BUILD_ID 重复打包字节一致。
"@
[System.IO.File]::WriteAllText((Join-Path $stage 'VERSION.txt'), $readme, (New-Object System.Text.UTF8Encoding($false)))

$zipName = Get-ArtifactName -Context $ctx -Suffix 'portable.zip'
$zipPath = Join-Path $ctx.DistDir $zipName
if (Test-Path -LiteralPath $zipPath) { Remove-Item -LiteralPath $zipPath -Force }

Write-PackStep '压缩 zip'
Add-Type -AssemblyName System.IO.Compression.FileSystem
# 用 .NET ZipFile：比 Compress-Archive 快一个数量级（这个仓库所在磁盘对小文件很慢），
# 且非 ASCII 文件名会写 UTF-8 标志位，Windows 10/11 资源管理器解压不乱码。
# 确定性 zip（可复现）：ZipFile.CreateFromDirectory 会写入文件时间戳与不确定顺序，
# 同一 BUILD_ID 三次构建得到三个不同 SHA256（实测 efbeac04→d0ed6b87→386fb569），
# 客户拿清单一对就"不一致"。这里改用 scripts/zip-deterministic.py（固定时间戳+排序+固定级别）。
$pyExe = (Get-Command python -ErrorAction SilentlyContinue)
if (-not $pyExe) { throw '需要 python 生成确定性 zip（scripts/zip-deterministic.py）' }
& python (Join-Path $PSScriptRoot 'zip-deterministic.py') --src $stage --out $zipPath
if ($LASTEXITCODE -ne 0) { throw "确定性 zip 失败（exit $LASTEXITCODE）" }
Write-PackOk "已产出 $zipName（$(Format-Bytes (Get-Item $zipPath).Length)）"

$size = (Get-Item $zipPath).Length
$hash = Get-Sha256 $zipPath
Write-Host ""
Write-Host "  文件 : artifacts/dist/$zipName"
Write-Host "  大小 : $size B ($(Format-Bytes $size))"
Write-Host "  SHA256: $hash"

$rows = Update-DistSums -Context $ctx
Write-PackOk "SHA256SUMS.txt 已更新（$(@($rows).Count) 个文件）"

# 自检：重新解压一遍，确认中文文件名与目录结构没被 zip 编码破坏
$verifyDir = Join-Path $ctx.StageDir 'portable-verify'
if (Test-Path -LiteralPath $verifyDir) { Remove-Item -LiteralPath $verifyDir -Recurse -Force }
[System.IO.Compression.ZipFile]::ExtractToDirectory($zipPath, $verifyDir)
# 中文文件名自检：目录里必须真的有这些名字（不是乱码）
$entries = @(Get-ChildItem -LiteralPath $verifyDir -Recurse -File | ForEach-Object { $_.FullName })
if ($entries.Count -eq 0) { throw '便携包自检失败：解压后没有任何文件' }
$expect = @('启动.cmd', '启动.ps1', '停止.cmd', '说明.txt', 'VERSION.txt', 'accepthub-server.exe', 'db\001_core.sql', 'web\index.html')
$missing = @($expect | Where-Object { -not (Test-Path -LiteralPath (Join-Path $verifyDir $_)) })
if ($missing.Count -gt 0) { throw "便携包自检失败，解压后缺少：$($missing -join ', ')" }
if (-not $SkipNginx -and -not (Test-Path -LiteralPath (Join-Path $verifyDir 'nginx\nginx.exe'))) {
  throw '便携包自检失败：解压后没有 nginx\nginx.exe'
}
Remove-Item -LiteralPath $verifyDir -Recurse -Force
Write-PackOk '自检通过：解压后目录结构完整（含中文文件名）'
