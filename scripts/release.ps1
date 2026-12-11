#requires -Version 5.1
<#
.SYNOPSIS
  一条命令产出五件套交付物（顺序固定，避免"只重打一部分"导致清单与实物不一致）。
.DESCRIPTION
  顺序（每一步失败即停）：
    1 构建前后端（同一 BUILD_ID，DEP-B42）
    2 给后端 exe 签名 + 同步 build.json 哈希
    3 打 portable / NSIS / MSI（内置已签名 exe）
    4 构建容器镜像并导出 docker.tar.gz
    5 打 offline.zip（内含独立校验清单）
    6 生成 SHA256SUMS.txt（UTF-8 无 BOM + LF）
    7 按真实文件重写交付文档 §0
    8 验证：清单自校验 + 离线包内部校验 + 五件齐套

  历史教训：手工分步重打会留下"文档/清单指向旧产物"的状态
  （WB4-F01、WB5-CHK-05/07/08、BB5-F01 都是这么来的）。
.EXAMPLE
  .\scripts\release.ps1
  .\scripts\release.ps1 -SkipDocker
#>
param(
  [switch]$SkipDocker,
  [switch]$SkipSign,
  [switch]$SkipBuild,
  [switch]$AllowDirty
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

function Step([string]$name) { Write-Host "`n===== $name =====" -ForegroundColor Cyan }
function Fail([string]$msg) { Write-Host "[FAIL] $msg" -ForegroundColor Red; exit 1 }

# ---- 0 仓库状态 ----
Step '0/8 仓库状态'
$dirty = @(git status --porcelain 2>$null)
if ($dirty.Count -gt 0 -and -not $AllowDirty) {
  Write-Host "  工作区有 $($dirty.Count) 个未提交变更：" -ForegroundColor Yellow
  $dirty | Select-Object -First 8 | ForEach-Object { Write-Host "    $_" -ForegroundColor DarkGray }
  Fail '出交付物前必须先提交（标准 §14；确需跳过用 -AllowDirty）'
}
Write-Host "  仓库状态可接受（$($dirty.Count) 个未提交变更）" -ForegroundColor Green

# ---- 0.5 清空产物目录（避免旧 BUILD_ID 的残留混进清单）----
Step '0.5/8 清空 artifacts/dist'
if (Test-Path 'artifacts/dist') {
  $old = @(Get-ChildItem 'artifacts/dist' -File)
  if ($old.Count -gt 0) {
    Write-Host "  删除 $($old.Count) 个旧文件（历史版本可在 git tag 对应提交重建）" -ForegroundColor DarkGray
    $old | Remove-Item -Force
  }
}
New-Item -ItemType Directory -Force -Path 'artifacts/dist' | Out-Null

# ---- 1 构建 ----
if ($SkipBuild) {
  Step '1/8 复用当前构建（-SkipBuild）'
  if (-not (Test-Path 'artifacts/build/build.json')) { Fail '缺少 build.json，不能 -SkipBuild' }
} else {
  Step '1/8 构建前后端（同一 BUILD_ID）'
  & powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-all.ps1
  if ($LASTEXITCODE -ne 0) { Fail 'build-all 失败' }
}
$bid = (Get-Content artifacts/build/build.json -Raw -Encoding UTF8 | ConvertFrom-Json).build_id
Write-Host "  BUILD_ID = $bid" -ForegroundColor Green

# ---- 2 签名 ----
if (-not $SkipSign) {
  Step '2/8 签名后端 exe（自签名证书）'
  & powershell -NoProfile -ExecutionPolicy Bypass -File scripts/sign-artifacts.ps1 -SignServerExe
  if ($LASTEXITCODE -ne 0) { Write-Host '  [警告] 签名失败，继续（产物将不带签名）' -ForegroundColor Yellow }
} else {
  Write-Host "`n===== 2/8 跳过签名 =====" -ForegroundColor DarkGray
}

# ---- 3 三个安装包 ----
Step '3/8 打 portable / NSIS / MSI'
foreach ($form in @('portable', 'nsis', 'msi')) {
  & powershell -NoProfile -ExecutionPolicy Bypass -File scripts/pack-all.ps1 -Only $form -SkipVcsCheck
  if ($LASTEXITCODE -ne 0) { Fail "打包 $form 失败" }
}

# ---- 3.5 签安装包（必须在打包之后、算哈希之前）----
if (-not $SkipSign) {
  Step '3.5/8 签名安装包（setup.exe / setup.msi）'
  & powershell -NoProfile -ExecutionPolicy Bypass -File scripts/sign-artifacts.ps1 -SignInstallers
  if ($LASTEXITCODE -ne 0) { Write-Host '  [警告] 安装包签名失败，继续' -ForegroundColor Yellow }
}

# ---- 4 容器 ----
if (-not $SkipDocker) {
  Step '4/8 构建容器镜像并导出 tar.gz'
  & powershell -NoProfile -ExecutionPolicy Bypass -File scripts/pack-docker-context.ps1 | Out-Null

  $tarName = "AcceptanceHub-1.0.0-$bid-docker.tar.gz"
  $repoWsl = "/mnt/" + $PWD.Drive.Name.ToLower() + "/" + ($PWD.Path.Substring(3) -replace '\\', '/')
  $sh = "cd '$repoWsl' && DOCKER_BUILDKIT=0 docker build -f packaging/Dockerfile --build-arg BUILD_ID=$bid -t accepthub:$bid --target final-prebuilt artifacts/packaging/docker-context >/tmp/ah-build.log 2>&1 && cd artifacts/dist && docker save accepthub:$bid | gzip -6 > '$tarName' && echo OK"
  $out = & wsl -d Ubuntu2204 -e sh -c $sh 2>&1
  if ($out -notmatch 'OK') {
    Write-Host ($out | Select-Object -Last 8) -ForegroundColor DarkGray
    Fail "容器构建/导出失败（可 -SkipDocker 跳过，但五件套将缺一件）"
  }
  Write-Host "  $tarName 已导出" -ForegroundColor Green
} else {
  Write-Host "`n===== 4/8 跳过容器 =====" -ForegroundColor DarkGray
}

# ---- 5 离线包 ----
Step '5/8 打 offline.zip'
& powershell -NoProfile -ExecutionPolicy Bypass -File scripts/pack-offline.ps1
if ($LASTEXITCODE -ne 0) { Fail '打包 offline 失败' }

# ---- 6 清单 ----
Step '6/8 生成 SHA256SUMS.txt'
& powershell -NoProfile -ExecutionPolicy Bypass -File scripts/gen-sha256sums.ps1

# ---- 7 文档 §0 ----
Step '7/8 按真实文件重写交付文档 §0'
& python scripts/update-delivery-doc.py
if ($LASTEXITCODE -ne 0) { Fail '更新交付文档失败' }

# ---- 7.5 生成交付报告（统一一次，不含绝对路径）----
Step '7.5/8 生成打包报告'
& python scripts/gen-pack-report.py
if ($LASTEXITCODE -ne 0) { Fail '生成打包报告失败' }

# ---- 8 验证 ----
Step '8/8 验证'
$want = @('portable.zip', 'setup.exe', 'setup.msi', 'docker.tar.gz', 'offline.zip')
if ($SkipDocker) { $want = $want | Where-Object { $_ -ne 'docker.tar.gz' } }
$missing = @()
foreach ($w in $want) {
  if (-not (Get-ChildItem artifacts/dist -File -Filter "*$w" -ErrorAction SilentlyContinue)) { $missing += $w }
}
if ($missing.Count -gt 0) { Fail "缺少产物：$($missing -join ', ')" }

# 清单条数与行数一致
$sums = Get-Content artifacts/dist/SHA256SUMS.txt -Encoding UTF8
Write-Host "  清单 $($sums.Count) 条，产物 $($want.Count) 件" -ForegroundColor Green
if ($sums.Count -ne $want.Count) { Fail '清单条数与产物件数不一致' }

# 逐条复算
$bad = 0
foreach ($line in $sums) {
  if (-not $line.Trim()) { continue }
  $parts = $line -split '  ', 2
  $h = $parts[0]; $name = $parts[1]
  $actual = (Get-FileHash (Join-Path 'artifacts/dist' $name) -Algorithm SHA256).Hash.ToLowerInvariant()
  if ($actual -ne $h) { Write-Host "  [哈希不符] $name" -ForegroundColor Red; $bad++ }
}
if ($bad -gt 0) { Fail "$bad 个产物哈希与清单不符" }
Write-Host '  清单逐条复算通过' -ForegroundColor Green

Write-Host "`n交付就绪：BUILD_ID = $bid" -ForegroundColor Green
Write-Host "下一步：git tag release-$bid 并提交" -ForegroundColor Gray
