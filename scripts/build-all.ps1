#requires -Version 5.1
<#
.SYNOPSIS
  同时构建前后端（同一次 BUILD_ID），并互相校验。
.DESCRIPTION
  开发与发布都该走这里：
    1 算出一个 BUILD_ID（git 短哈希 + 时间；可用 -BuildId 覆盖）
    2 后端：构建时 -DAH_BUILD_ID=<id>，随后用 --build-info 读回校验
    3 前端：构建时注入 VITE_BUILD_ID=<id>，随后在 dist 产物里校验该 id 存在
    4 写 artifacts/build/build.json（含两端产物哈希）
  任何一步校验失败即报错退出——不允许产出"混配"的构建。
.EXAMPLE
  .\scripts\build-all.ps1
  .\scripts\build-all.ps1 -BuildId 1.0.1-abc1234
#>
param(
  [string]$BuildId = '',
  [switch]$SkipBackend,
  [switch]$SkipFrontend
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
New-Item -ItemType Directory -Force -Path 'artifacts/build' | Out-Null

function Write-Step($m) { Write-Host "`n== $m" -ForegroundColor Cyan }
function Write-Ok($m) { Write-Host "   [ok] $m" -ForegroundColor Green }

# ---------- 1 BUILD_ID ----------
if (-not $BuildId) {
  if ($env:AH_BUILD_ID) {
    $BuildId = $env:AH_BUILD_ID
  } else {
    $sha = 'nogit'
    try { $sha = (git rev-parse --short HEAD 2>$null); if (-not $sha) { $sha = 'nogit' } } catch { }
    $BuildId = "$sha-" + (Get-Date -Format 'yyyyMMdd-HHmm')
  }
}
$env:AH_BUILD_ID = $BuildId
$env:VITE_BUILD_ID = $BuildId
Write-Step "BUILD_ID = $BuildId"
Write-Host "   （前后端必须同一个值，否则运行时会被闸门拦下）" -ForegroundColor DarkGray

$result = [ordered]@{
  build_id    = $BuildId
  at          = (Get-Date).ToString('s')
  git_sha     = ''
  backend     = @{}
  frontend    = @{}
}
try { $result.git_sha = (git rev-parse --short HEAD 2>$null) } catch { }

# ---------- 2 后端 ----------
if (-not $SkipBackend) {
  Write-Step '构建后端'
  & powershell -NoProfile -ExecutionPolicy Bypass -File 'scripts/build-server.ps1'
  if ($LASTEXITCODE -ne 0) { throw "后端构建失败（exit $LASTEXITCODE）" }

  $exe = 'server\build\accepthub-server.exe'
  if (-not (Test-Path $exe)) { throw "未产出 $exe" }

  $info = & $exe --build-info
  if ($LASTEXITCODE -ne 0) { throw "读取 --build-info 失败" }
  Write-Host "   后端自报: $info" -ForegroundColor DarkGray
  if ($info -notmatch [regex]::Escape($BuildId)) {
    throw "后端 BUILD_ID 校验失败：期望 $BuildId，实际 $info"
  }
  $result.backend = @{
    artifact = $exe
    size     = (Get-Item $exe).Length
    sha256   = (Get-FileHash $exe -Algorithm SHA256).Hash.ToLower()
    build_id = $BuildId
  }
  Write-Ok "后端 OK（$([math]::Round((Get-Item $exe).Length/1KB)) KB）"
}

# ---------- 3 前端 ----------
if (-not $SkipFrontend) {
  Write-Step '构建前端'
  Push-Location 'web'
  try {
    & node 'node_modules/vite/bin/vite.js' build
    if ($LASTEXITCODE -ne 0) { throw "前端构建失败（exit $LASTEXITCODE）" }
  } finally { Pop-Location }

  $index = Get-ChildItem 'web/dist/assets/index-*.js' -ErrorAction SilentlyContinue | Select-Object -First 1
  if (-not $index) { throw "未找到 web/dist/assets/index-*.js" }

  # 构建号必须真的进了产物（否则运行时比对不到）
  $hit = Select-String -Path $index.FullName -Pattern ([regex]::Escape($BuildId)) -SimpleMatch
  if (-not $hit) { throw "前端产物里找不到 BUILD_ID=$BuildId，注入失败" }

  $result.frontend = @{
    artifact = $index.FullName.Replace($root + '\', '').Replace('\', '/')
    size     = $index.Length
    sha256   = (Get-FileHash $index.FullName -Algorithm SHA256).Hash.ToLower()
    build_id = $BuildId
  }
  Write-Ok "前端 OK（index $( [math]::Round($index.Length/1KB) ) KB，含 BUILD_ID）"
}

# ---------- 4 记录 ----------
$json = $result | ConvertTo-Json -Depth 5
$json | Set-Content -Path 'artifacts/build/build.json' -Encoding UTF8
Write-Step '完成'
Write-Host "   构建记录: artifacts/build/build.json"
Write-Host "   BUILD_ID: $BuildId" -ForegroundColor Green
Write-Host ""
Write-Host "   起服务: .\scripts\start-all.ps1   （或在 VS Code 按 F5）" -ForegroundColor Gray
