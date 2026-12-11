
#requires -Version 5.1
<#
.SYNOPSIS
  生成离线交付包 offline.zip（便携运行包 + db 脚本 + packaging 配置 + 文档 + 校验清单）。
.DESCRIPTION
  设计：不含任何源码与构建中间物；包内 README 记录 BUILD_ID；包含 SHA256SUMS.txt。
#>
param([string]$Dist = 'artifacts/dist')

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

$buildJson = 'artifacts/build/build.json'
if (-not (Test-Path $buildJson)) { throw '缺少 artifacts/build/build.json：请先运行 scripts/build-all.ps1' }
$bid = (Get-Content $buildJson -Raw -Encoding UTF8 | ConvertFrom-Json).build_id

$portable = Join-Path $Dist "AcceptanceHub-1.0.0-$bid-portable.zip"
if (-not (Test-Path $portable)) { throw "缺少便携包：$portable（先跑 pack-portable.ps1）" }

$stage = Join-Path $env:TEMP ("ah-offline-" + [guid]::NewGuid().ToString('N').Substring(0,8))
New-Item -ItemType Directory -Force -Path $stage, (Join-Path $stage 'docs'), (Join-Path $stage 'packaging') | Out-Null
try {
  Copy-Item $portable (Join-Path $stage 'portable.zip') -Force
  Copy-Item 'db' (Join-Path $stage 'db') -Recurse -Force
  foreach ($f in @('docker-compose.yml', 'nginx-nas.conf', 'NAS部署步骤.md', 'docker-entrypoint.sh')) {
    $src = Join-Path 'packaging' $f
    if (Test-Path $src) { Copy-Item $src (Join-Path $stage 'packaging') -Force }
  }
  foreach ($f in (Get-ChildItem 'docs' -File -Filter '*.md' | Where-Object { $_.Length -gt 0 })) {
    Copy-Item $f.FullName (Join-Path $stage 'docs') -Force
  }
  # 不复制 dist 的清单：它列的是 dist 里的 exe/msi，而包内只有 portable.zip（WB5-CHK-08）

  $readme = @"
AcceptanceHub 离线交付包
BUILD_ID: $bid
版本: 1.0.0

内容
  portable.zip   免安装运行包（解压后双击 启动.cmd）
  db/            数据库迁移脚本 001..011
  packaging/     容器编排与 NAS 反代配置
  docs/          交付、运维、接入、评审维度文档
  SHA256SUMS.txt 校验清单（UTF-8 无 BOM + LF）

升级注意（DEP-B42）
  前后端必须来自同一 BUILD_ID。本包所有产物均为 $bid。
"@
  $readme | Set-Content -Path (Join-Path $stage 'README.txt') -Encoding UTF8

  # 包内校验清单：交给 Python 生成（PowerShell 的 $env:TEMP 可能是 8.3 短路径，字符串裁剪会错位）
  & python (Join-Path $PSScriptRoot 'make-sums.py') --dir $stage
  if ($LASTEXITCODE -ne 0) { throw "生成包内校验清单失败（exit $LASTEXITCODE）" }

  $zip = Join-Path $Dist "AcceptanceHub-1.0.0-$bid-offline.zip"
  if (Test-Path $zip) { Remove-Item $zip -Force }
  # 确定性 zip（可复现）：理由同 pack-portable
  & python (Join-Path $PSScriptRoot 'zip-deterministic.py') --src $stage --out $zip
  if ($LASTEXITCODE -ne 0) { throw "确定性 zip 失败（exit $LASTEXITCODE）" }
  Write-Host ("离线包已生成: {0} ({1} MB)" -f $zip, [math]::Round((Get-Item $zip).Length/1MB,1)) -ForegroundColor Green
} finally {
  Remove-Item $stage -Recurse -Force -ErrorAction SilentlyContinue
}
