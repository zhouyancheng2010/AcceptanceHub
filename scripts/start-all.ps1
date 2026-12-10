#requires -Version 5.1
<#
.SYNOPSIS
  一键启动：后端 + 前端 + 可调试浏览器（供 VS Code F5 附加）。
.DESCRIPTION
  - 后端未在 18124 → 启动（相对路径数据库 artifacts/dev/accepthub.db）
  - 前端未在 5173 → 启动 Vite（代理指向后端）
  - 浏览器未开 9222 → 用独立 profile 启动 Chrome/Edge 并打开页面
  全部就绪后立即退出，VS Code 随后附加到 9222。
#>
param([switch]$NoRebuild)
$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

$apiPort = 18124
$webPort = 5173
$dbgPort = 9222
$profile = Join-Path $env:LOCALAPPDATA 'accepthub-chrome-debug'

function Test-Port([int]$p) {
  return [bool](Get-NetTCPConnection -LocalPort $p -State Listen -ErrorAction SilentlyContinue)
}
function Wait-Http([string]$url, [int]$seconds) {
  $deadline = (Get-Date).AddSeconds($seconds)
  while ((Get-Date) -lt $deadline) {
    try { if ((Invoke-WebRequest $url -UseBasicParsing -TimeoutSec 2).StatusCode -eq 200) { return $true } } catch { }
    Start-Sleep -Milliseconds 400
  }
  return $false
}


# 判断前后端产物是否落后于源码（开发模式要"都是最新的"）
function Test-Stale {
  $exe = 'server\build\accepthub-server.exe'
  $index = Get-ChildItem 'web/dist/assets/index-*.js' -ErrorAction SilentlyContinue | Select-Object -First 1
  if (-not (Test-Path $exe)) { return $true }
  if (-not $index) { return $true }
  $exeTime = (Get-Item $exe).LastWriteTime
  $webTime = $index.LastWriteTime

  $newerBackend = Get-ChildItem 'server' -Recurse -Include *.cpp, *.h, *.txt -ErrorAction SilentlyContinue |
    Where-Object { $_.FullName -notmatch '\\build' -and $_.LastWriteTime -gt $exeTime } | Select-Object -First 1
  $newerFrontend = Get-ChildItem 'web/src', 'web/vite.config.js', 'web/package.json' -Recurse -Include *.js, *.vue, *.css, *.json -ErrorAction SilentlyContinue |
    Where-Object { $_.LastWriteTime -gt $webTime } | Select-Object -First 1

  return [bool]($newerBackend -or $newerFrontend)
}

New-Item -ItemType Directory -Force -Path 'artifacts/dev' | Out-Null

# ---------- 0 保持前后端都是最新 ----------
if (-not $NoRebuild -and (Test-Stale)) {
  Write-Host "[0/3] 源码有更新，同时重建前后端（同一 BUILD_ID）..." -ForegroundColor Yellow
  & powershell -NoProfile -ExecutionPolicy Bypass -File 'scripts/build-all.ps1'
  if ($LASTEXITCODE -ne 0) { Write-Host "[0/3] 构建失败" -ForegroundColor Red; exit 1 }
} else {
  Write-Host "[0/3] 产物已是最新，跳过构建" -ForegroundColor DarkGray
}

# ---------- 1 后端 ----------
if (Test-Port $apiPort) {
  Write-Host "[1/3] 后端已在 :$apiPort（如需最新请先 .\scripts\build-all.ps1）" -ForegroundColor DarkGray
} else {
  $exe = 'server\build\accepthub-server.exe'
  if (-not (Test-Path $exe)) {
    Write-Host "[1/3] 首次构建后端（约 1-2 分钟）..." -ForegroundColor Yellow
    & powershell -NoProfile -ExecutionPolicy Bypass -File 'scripts/build-server.ps1'
  }
  $env:AH_INVITE = 'AH-DEV-INVITE'
  Start-Process -FilePath $exe `
    -ArgumentList @('--db', 'artifacts/dev/accepthub.db', '--host', '127.0.0.1', '--port', "$apiPort") `
    -WorkingDirectory $root -WindowStyle Hidden `
    -RedirectStandardOutput 'artifacts/dev/server.out' -RedirectStandardError 'artifacts/dev/server.err' | Out-Null
  if (-not (Wait-Http "http://127.0.0.1:$apiPort/api/v1/health" 40)) {
    Write-Host "[1/3] 后端启动失败，看 artifacts/dev/server.err" -ForegroundColor Red
    exit 1
  }
  Write-Host "[1/3] 后端就绪 http://127.0.0.1:$apiPort" -ForegroundColor Green
}

# ---------- 2 前端 ----------
# 让前端与后端用同一个 BUILD_ID（DEP-B42）：直接读后端 /health 的值
$backendBuild = ''
try {
  $h = Invoke-WebRequest "http://127.0.0.1:$apiPort/api/v1/health" -UseBasicParsing -TimeoutSec 4
  $backendBuild = ($h.Content | ConvertFrom-Json).data.build_id
} catch { }
if ($backendBuild) { Write-Host "[2/3] 后端 BUILD_ID = $backendBuild" -ForegroundColor DarkGray }

if (Test-Port $webPort) {
  Write-Host "[2/3] 前端已在 :$webPort（如构建号不一致，开发模式仅提示不阻断）" -ForegroundColor DarkGray
} else {
  $env:VITE_API_TARGET = "http://127.0.0.1:$apiPort"
  if ($backendBuild) { $env:VITE_BUILD_ID = $backendBuild }
  Start-Process -FilePath 'node' `
    -ArgumentList @('node_modules/vite/bin/vite.js', '--host', '127.0.0.1', '--port', "$webPort") `
    -WorkingDirectory (Join-Path $root 'web') -WindowStyle Hidden `
    -RedirectStandardOutput 'artifacts/dev/web.out' -RedirectStandardError 'artifacts/dev/web.err' | Out-Null
  if (-not (Wait-Http "http://127.0.0.1:$webPort/" 60)) {
    Write-Host "[2/3] 前端启动失败，看 artifacts/dev/web.err" -ForegroundColor Red
    exit 1
  }
  Write-Host "[2/3] 前端就绪 http://127.0.0.1:$webPort" -ForegroundColor Green
}

# ---------- 3 可调试浏览器 ----------
if (Test-Port $dbgPort) {
  Write-Host "[3/3] 调试端口 :$dbgPort 已就绪" -ForegroundColor DarkGray
  exit 0
}
$browser = Join-Path $env:ProgramFiles 'Google\Chrome\Application\chrome.exe'
if (-not (Test-Path $browser)) {
  $alt = Join-Path ${env:ProgramFiles(x86)} 'Microsoft\Edge\Application\msedge.exe'
  if (Test-Path $alt) { $browser = $alt } else { Write-Host "[3/3] 找不到 Chrome/Edge" -ForegroundColor Red; exit 1 }
}
New-Item -ItemType Directory -Force -Path $profile | Out-Null
Start-Process -FilePath $browser -ArgumentList @(
  "--remote-debugging-port=$dbgPort",
  "--user-data-dir=$profile",
  '--no-first-run',
  '--no-default-browser-check',
  "http://127.0.0.1:$webPort/"
) | Out-Null

$deadline = (Get-Date).AddSeconds(25)
while ((Get-Date) -lt $deadline) {
  try {
    if ((Invoke-WebRequest "http://127.0.0.1:$dbgPort/json/version" -UseBasicParsing -TimeoutSec 2).StatusCode -eq 200) {
      Write-Host "[3/3] 浏览器就绪 http://127.0.0.1:$webPort（调试端口 $dbgPort）" -ForegroundColor Green
      exit 0
    }
  } catch { }
  Start-Sleep -Milliseconds 400
}
Write-Host "[3/3] 调试端口未就绪（可能被安全软件拦截）" -ForegroundColor Red
exit 1
