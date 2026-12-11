#requires -Version 5.1
<#
.SYNOPSIS
  调试准备：确保 Vite 在跑 + 用 9222 端口打开 Chrome，供 VS Code 附加。
.DESCRIPTION
  VS Code 的 js-debug 自己启动 Chrome 时常报
  "Could not attach to main target" / "似乎已从旧调试会话运行了浏览器"。
  本脚本改用 PowerShell 启动 Chrome（带 --remote-debugging-port=9222），
  调试器只做 attach，成功率明显更高。
  脚本会等待 9222 就绪后退出（VS Code 随后附加）。
#>
$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

$webPort = 5173
$dbgPort = 9222
$profile = Join-Path $env:LOCALAPPDATA 'accepthub-chrome-debug'

function Test-Port([int]$p) {
  return [bool](Get-NetTCPConnection -LocalPort $p -State Listen -ErrorAction SilentlyContinue)
}

function Wait-Http([string]$url, [int]$seconds = 40) {
  $deadline = (Get-Date).AddSeconds($seconds)
  while ((Get-Date) -lt $deadline) {
    try { $r = Invoke-WebRequest $url -UseBasicParsing -TimeoutSec 3; if ($r.StatusCode -eq 200) { return $true } } catch { }
    Start-Sleep -Milliseconds 500
  }
  return $false
}

# ---- 1) Vite ----
if (Test-Port $webPort) {
  Write-Host "[debug] Vite 已在 $webPort 运行，复用" -ForegroundColor Cyan
} else {
  Write-Host "[debug] 启动 Vite :$webPort" -ForegroundColor Cyan
  $env:VITE_API_TARGET = 'http://127.0.0.1:18124'
  Start-Process -FilePath 'node' `
    -ArgumentList @('node_modules/vite/bin/vite.js', '--host', '127.0.0.1', '--port', "$webPort") `
    -WorkingDirectory (Join-Path $root 'web') -WindowStyle Hidden `
    -RedirectStandardOutput 'artifacts/dev/web.out' -RedirectStandardError 'artifacts/dev/web.err' | Out-Null
}

if (-not (Wait-Http "http://127.0.0.1:$webPort/" 60)) {
  Write-Host "[debug] Vite 未就绪，看 artifacts/dev/web.err" -ForegroundColor Red
  exit 1
}
Write-Host "[debug] Vite 就绪 http://127.0.0.1:$webPort" -ForegroundColor Green

# ---- 2) Chrome with 9222 ----
function Test-Cdp {
  try {
    $v = Invoke-WebRequest "http://127.0.0.1:$dbgPort/json/version" -UseBasicParsing -TimeoutSec 2
    return ($v.StatusCode -eq 200)
  } catch { return $false }
}

if (Test-Port $dbgPort) {
  if (Test-Cdp) {
    Write-Host "[debug] 9222 已在监听且 CDP 可用，直接附加" -ForegroundColor Cyan
    exit 0
  }
  # 端口被占但 CDP 不通：多半是残留 Chrome（复用了旧 profile，没开调试端口）
  Write-Host "[debug] 9222 被占用但 CDP 不通，清理残留实例" -ForegroundColor Yellow
  Get-NetTCPConnection -LocalPort $dbgPort -State Listen -ErrorAction SilentlyContinue | ForEach-Object {
    $proc = Get-Process -Id $_.OwningProcess -ErrorAction SilentlyContinue
    if ($proc) { Write-Host "        结束 PID $($proc.Id) ($($proc.ProcessName))" -ForegroundColor DarkGray; Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue }
  }
  Start-Sleep -Seconds 2
}

$chrome = Join-Path $env:ProgramFiles 'Google\Chrome\Application\chrome.exe'
if (-not (Test-Path $chrome)) {
  $edge = Join-Path ${env:ProgramFiles(x86)} 'Microsoft\Edge\Application\msedge.exe'
  if (Test-Path $edge) { $chrome = $edge } else { Write-Host "[debug] 找不到 Chrome/Edge" -ForegroundColor Red; exit 1 }
}

New-Item -ItemType Directory -Force -Path $profile | Out-Null
Write-Host "[debug] 启动 Chrome :$dbgPort（独立 profile）" -ForegroundColor Cyan
Start-Process -FilePath $chrome -ArgumentList @(
  "--remote-debugging-port=$dbgPort",
  "--user-data-dir=$profile",
  '--no-first-run',
  '--no-default-browser-check',
  "http://127.0.0.1:$webPort/"
) | Out-Null

# ---- 3) 等 9222 就绪 ----
function Wait-Cdp([int]$seconds) {
  $deadline = (Get-Date).AddSeconds($seconds)
  while ((Get-Date) -lt $deadline) {
    if (Test-Cdp) { return $true }
    Start-Sleep -Milliseconds 500
  }
  return $false
}

if (Wait-Cdp 20) {
  Write-Host "[debug] 9222 就绪，可以附加" -ForegroundColor Green
  exit 0
}

# 重试一次：清掉刚起的实例，重新用全新 profile 启动
Write-Host "[debug] 首次启动未就绪，清理后重试一次" -ForegroundColor Yellow
Get-NetTCPConnection -LocalPort $dbgPort -State Listen -ErrorAction SilentlyContinue | ForEach-Object {
  Stop-Process -Id $_.OwningProcess -Force -ErrorAction SilentlyContinue
}
Start-Sleep -Seconds 2
$profile = Join-Path $env:LOCALAPPDATA ("accepthub-chrome-debug-" + [guid]::NewGuid().ToString("N").Substring(0, 6))
New-Item -ItemType Directory -Force -Path $profile | Out-Null
Start-Process -FilePath $browser -ArgumentList @(
  "--remote-debugging-port=$dbgPort", "--user-data-dir=$profile",
  '--no-first-run', '--no-default-browser-check', "http://127.0.0.1:$webPort/"
) | Out-Null
if (Wait-Cdp 25) {
  Write-Host "[debug] 9222 就绪（重试成功）" -ForegroundColor Green
  exit 0
}
Write-Host "[debug] 9222 仍未就绪（可能被安全软件拦截）" -ForegroundColor Red
exit 1
