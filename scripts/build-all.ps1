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

# ---- 构建锁：同一时间只允许一个 build-all（并发会写坏 dist / exe）----
$lock = 'artifacts/build/.build.lock'
if (Test-Path $lock) {
  $pidText = (Get-Content $lock -Raw -ErrorAction SilentlyContinue)
  $ageMin = ((Get-Date) - (Get-Item $lock).LastWriteTime).TotalMinutes
  $holder = $null
  try { $holder = Get-Process -Id ([int]$pidText.Trim()) -ErrorAction SilentlyContinue } catch { }
  if ($holder -and $ageMin -lt 30) {
    throw "已有构建在进行（PID $($pidText.Trim())，$([math]::Round($ageMin,1)) 分钟前）。等它结束，或删除 $lock 后重试。"
  }
  Write-Host "   [i] 发现陈旧构建锁（$([math]::Round($ageMin,1)) 分钟），已接管" -ForegroundColor Yellow
}
$PID | Set-Content -Path $lock -Encoding ASCII
try {
  # 前端构建前清空 dist，避免旧 chunk 残留导致重复 hash（打包 agent 实测踩到）
  if (Test-Path 'web/dist') { Remove-Item 'web/dist' -Recurse -Force -ErrorAction SilentlyContinue }
} finally { }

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

  # 入口 chunk 必须按 dist/index.html 解析：vite 会产出多个 index-*.js（懒加载分包），
  # 用 First-1 会取到非入口文件，导致 BUILD_ID 校验误判（打包 agent 实测踩到）。
  $htmlPath = 'web/dist/index.html'
  if (-not (Test-Path $htmlPath)) { throw "未找到 $htmlPath（前端构建未产出）" }
  $html = Get-Content $htmlPath -Raw -Encoding UTF8
  $m = [regex]::Match($html, '<script[^>]+src="([^"]*\.js)"')
  if (-not $m.Success) { throw "index.html 里找不到入口 script src" }
  $src = $m.Groups[1].Value.TrimStart('/')
  $index = Get-Item (Join-Path 'web/dist' $src) -ErrorAction SilentlyContinue
  if (-not $index) { throw "index.html 指向的入口不存在：$src" }

  # 构建号必须真的进了入口产物（否则运行时比对不到）
  $hit = Select-String -Path $index.FullName -Pattern ([regex]::Escape($BuildId)) -SimpleMatch
  if (-not $hit) {
    throw "入口 $($index.Name) 里找不到 BUILD_ID=$BuildId；检查 vite define 是否生效、是否残留旧 dist"
  }
  Write-Host "   入口: $($index.Name)（来自 index.html）" -ForegroundColor DarkGray

  $result.frontend = @{
    artifact = $index.FullName.Replace($root + '\', '').Replace('\', '/')
    dist     = 'web/dist'
    entry    = "$src"
    size     = $index.Length
    sha256   = (Get-FileHash $index.FullName -Algorithm SHA256).Hash.ToLower()
    build_id = $BuildId
  }
  Write-Ok "前端 OK（index $( [math]::Round($index.Length/1KB) ) KB，含 BUILD_ID）"
}

# ---------- 4 记录 ----------
$json = $result | ConvertTo-Json -Depth 5
$json | Set-Content -Path 'artifacts/build/build.json' -Encoding UTF8
Remove-Item $lock -Force -ErrorAction SilentlyContinue
Write-Step '完成'
Write-Host "   构建记录: artifacts/build/build.json"
Write-Host "   BUILD_ID: $BuildId" -ForegroundColor Green
Write-Host ""
Write-Host "   起服务: .\scripts\start-all.ps1   （或在 VS Code 按 F5）" -ForegroundColor Gray
