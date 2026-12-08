# scripts/gen-sha256.ps1 —— 校验和清单入口（薄包装）
#
# 交付约定里两个入口都能用，实现只有一份（packaging/windows/gen-sha256.ps1），
# 避免两处逻辑漂移：
#   pwsh -File scripts/gen-sha256.ps1 -Version 0.0.14
#   pwsh -File packaging/windows/gen-sha256.ps1 -Version 0.0.14
#
# 生成 dist/all\SHA256SUMS.txt：覆盖 dist/win 的 NSIS/MSI/portable、
# latest.yml（或 <channel>.yml）、.blockmap、Docker tar 等交付物。
param(
    [string]$Version = '',
    [string[]]$Roots = @('dist/win', 'dist/all', 'release-src/backend-cpp', 'release-base'),
    [string]$OutFile = 'dist/all\SHA256SUMS.txt',
    [switch]$DryRun
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$impl = Join-Path $root 'packaging\windows\gen-sha256.ps1'
if (-not (Test-Path -LiteralPath $impl)) {
    throw "缺少校验和实现脚本：$impl"
}

# 只转发调用方显式给的参数：没给 Version 就由实现脚本从根目录 VERSION 解析
$invoke = @{}
foreach ($key in @('Version', 'Roots', 'OutFile', 'DryRun')) {
    if ($PSBoundParameters.ContainsKey($key)) { $invoke[$key] = $PSBoundParameters[$key] }
}

& $impl @invoke
if ($LASTEXITCODE -ne 0 -and $null -ne $LASTEXITCODE) { exit $LASTEXITCODE }
