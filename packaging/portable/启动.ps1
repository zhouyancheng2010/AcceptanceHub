#requires -Version 5.1
<#
  便携版启动器（由 启动.cmd 调用；也可直接右键“使用 PowerShell 运行”）。

  流程：选空闲端口 → 起后端（--host 127.0.0.1）→ 起 nginx 托管前端 → 打开浏览器
        → 按回车/关闭窗口时停止后端与 nginx；-StopOnly 供 停止.cmd 调用。

  为什么有「ASCII 运行目录」：
    官方 nginx for Windows 用 ANSI 文件 API，路径里有中文/非 ASCII 字符时会报
      [emerg] CreateFile() ... failed (1113: No mapping for the Unicode character...)
    所以解压路径含中文时，把 nginx + web 同步到 %LOCALAPPDATA%\AcceptanceHub\portable-runtime
    （纯英文），后端与数据库仍留在解压目录，真正做到“解压即用”。

  约束：只监听 127.0.0.1（不触发 Windows 防火墙入站提示）；不写注册表、不需要管理员。
#>
[CmdletBinding()]
param(
  [int]$WebPort = 0,
  [int]$ApiPort = 0,
  [string]$Invite = '',
  [switch]$NoBrowser,
  [switch]$StopOnly
)

$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location -LiteralPath $Root

$dataDir = Join-Path $Root 'data'
$runDir = Join-Path $dataDir 'run'
$runtimeInfo = Join-Path $runDir 'runtime.json'

function Test-PortFree([int]$Port) {
  $listener = $null
  try {
    $listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, $Port)
    $listener.Start()
    return $true
  } catch {
    return $false
  } finally {
    if ($listener -ne $null) { $listener.Stop() }
  }
}

function Find-FreePort([int]$Start, [int]$End, [int[]]$Exclude = @()) {
  for ($p = $Start; $p -le $End; $p++) {
    if ($Exclude -contains $p) { continue }
    if (Test-PortFree $p) { return $p }
  }
  throw "在 $Start-$End 范围内找不到空闲端口（请关闭占用端口的程序，或用 -WebPort/-ApiPort 指定）"
}

function Wait-Http([string]$Url, [int]$Seconds) {
  $deadline = (Get-Date).AddSeconds($Seconds)
  while ((Get-Date) -lt $deadline) {
    try {
      $r = Invoke-WebRequest -Uri $Url -UseBasicParsing -TimeoutSec 3
      if ([int]$r.StatusCode -eq 200) { return $r }
    } catch { }
    Start-Sleep -Milliseconds 400
  }
  return $null
}

function Test-AsciiPath([string]$Path) {
  if (-not $Path) { return $false }
  return ($Path -match '^[\x20-\x7E]+$')
}

function Get-RuntimeLayout {
  if (Test-AsciiPath $Root) {
    return [pscustomobject]@{
      Root     = $Root
      NginxDir = (Join-Path $Root 'nginx')
      WebDir   = (Join-Path $Root 'web')
      ConfPath = (Join-Path $Root 'data\nginx.conf')
      Cached   = $false
    }
  }
  $candidates = @()
  if ($env:LOCALAPPDATA) { $candidates += (Join-Path $env:LOCALAPPDATA 'AcceptanceHub\portable-runtime') }
  if ($env:TEMP) { $candidates += (Join-Path $env:TEMP 'accepthub-portable-runtime') }
  if ($env:ProgramData) { $candidates += (Join-Path $env:ProgramData 'AcceptanceHub\portable-runtime') }
  foreach ($cand in $candidates) {
    if (Test-AsciiPath $cand) {
      return [pscustomobject]@{
        Root     = $cand
        NginxDir = (Join-Path $cand 'nginx')
        WebDir   = (Join-Path $cand 'web')
        ConfPath = (Join-Path $cand 'data\nginx.conf')
        Cached   = $true
      }
    }
  }
  throw '解压路径含中文，且本机找不到可用的纯英文目录（LOCALAPPDATA/TEMP/ProgramData 都不是 ASCII）。请把便携包解压到纯英文路径再运行。'
}

function Sync-RuntimeCache($Layout) {
  if (-not $Layout.Cached) { return }
  $exe = Join-Path $Root 'accepthub-server.exe'
  $indexHtml = Join-Path $Root 'web\index.html'
  $template = Join-Path $Root 'nginx\conf\ah-nginx.conf.template'
  $stamp = '{0}|{1}|{2}|{3}' -f $Root,
    (Get-Item -LiteralPath $exe).LastWriteTimeUtc.Ticks,
    (Get-Item -LiteralPath $indexHtml).LastWriteTimeUtc.Ticks,
    (Get-Item -LiteralPath $template).LastWriteTimeUtc.Ticks
  $marker = Join-Path $Layout.Root 'runtime.stamp'
  if ((Test-Path -LiteralPath $marker) -and
      ((Get-Content -LiteralPath $marker -Raw).Trim() -eq $stamp) -and
      (Test-Path -LiteralPath (Join-Path $Layout.NginxDir 'nginx.exe'))) {
    return
  }
  Write-Host '[0/4] 解压路径含中文：同步 nginx + 前端到 ASCII 运行目录 ...' -ForegroundColor DarkGray
  New-Item -ItemType Directory -Force -Path $Layout.Root | Out-Null
  foreach ($name in @('nginx', 'web')) {
    $target = Join-Path $Layout.Root $name
    if (Test-Path -LiteralPath $target) { Remove-Item -LiteralPath $target -Recurse -Force }
    Copy-Item -LiteralPath (Join-Path $Root $name) -Destination $target -Recurse -Force
  }
  foreach ($sub in @('data\logs', 'data\run', 'data\temp')) {
    New-Item -ItemType Directory -Force -Path (Join-Path $Layout.Root $sub) | Out-Null
  }
  Set-Content -LiteralPath $marker -Value $stamp -Encoding ASCII
}

function Stop-Portable {
  $backendPid = 0
  $pidFile = Join-Path $runDir 'backend.pid'
  if (Test-Path -LiteralPath $pidFile) {
    $raw = (Get-Content -LiteralPath $pidFile -Raw).Trim()
    if ($raw -match '^\d+$') { $backendPid = [int]$raw }
  }

  $layout = $null
  if (Test-Path -LiteralPath $runtimeInfo) {
    try {
      $info = Get-Content -LiteralPath $runtimeInfo -Raw | ConvertFrom-Json
      if ($info.runtimeRoot) {
        $layout = [pscustomobject]@{
          Root     = [string]$info.runtimeRoot
          NginxDir = (Join-Path ([string]$info.runtimeRoot) 'nginx')
          ConfPath = (Join-Path ([string]$info.runtimeRoot) 'data\nginx.conf')
        }
      }
    } catch { }
  }

  if ($layout -and (Test-Path -LiteralPath (Join-Path $layout.NginxDir 'nginx.exe')) -and (Test-Path -LiteralPath $layout.ConfPath)) {
    Write-Host '[stop] 停止 nginx ...' -ForegroundColor DarkGray
    # 便携版用 single-process（master_process off）跑 nginx，没有 master 的 quit 事件，
    # 所以先尽力 quit（兼容 master 模式），再按 pid 文件强制结束。
    & (Join-Path $layout.NginxDir 'nginx.exe') -p $layout.NginxDir -c $layout.ConfPath -s quit 2>&1 | Out-Null
    Start-Sleep -Milliseconds 500
    $nginxPidFile = Join-Path $layout.Root 'data\run\nginx.pid'
    if (Test-Path -LiteralPath $nginxPidFile) {
      $nginxPid = (Get-Content -LiteralPath $nginxPidFile -Raw).Trim()
      if ($nginxPid -match '^\d+$') {
        & taskkill /PID $nginxPid /T /F 2>&1 | Out-Null
      }
    }
    Start-Sleep -Milliseconds 300
  }

  if ($backendPid -gt 0) {
    Write-Host "[stop] 停止后端 PID $backendPid ..." -ForegroundColor DarkGray
    & taskkill /PID $backendPid /T /F 2>&1 | Out-Null
  }

  Remove-Item -LiteralPath $pidFile -ErrorAction SilentlyContinue
  if ($layout) { Remove-Item -LiteralPath (Join-Path $layout.Root 'data\run\nginx.pid') -ErrorAction SilentlyContinue }
  Remove-Item -LiteralPath $runtimeInfo -ErrorAction SilentlyContinue
  Write-Host '[stop] 已停止（数据保留在 data\）' -ForegroundColor DarkGray
}

if ($StopOnly) {
  Stop-Portable
  exit 0
}

# ---------------- 0 前置检查 ----------------
$exe = Join-Path $Root 'accepthub-server.exe'
$webIndex = Join-Path $Root 'web\index.html'
$templateRel = 'nginx\conf\ah-nginx.conf.template'

foreach ($required in @(
    @{ Path = $exe; What = '后端 accepthub-server.exe' },
    @{ Path = $webIndex; What = '前端 web\index.html' },
    @{ Path = (Join-Path $Root $templateRel); What = "$templateRel（便携版内置）" },
    @{ Path = (Join-Path $Root 'nginx\nginx.exe'); What = 'nginx\nginx.exe（便携版内置）' })) {
  if (-not (Test-Path -LiteralPath $required.Path)) {
    Write-Host "[错误] 便携包不完整：缺少 $($required.What)" -ForegroundColor Red
    Write-Host '        请重新解压完整的 zip，或联系交付方。' -ForegroundColor Red
    exit 2
  }
}

foreach ($d in @($dataDir, (Join-Path $dataDir 'logs'), $runDir, (Join-Path $dataDir 'temp'))) {
  if (-not (Test-Path -LiteralPath $d)) { New-Item -ItemType Directory -Force -Path $d | Out-Null }
}

$oldPidFile = Join-Path $runDir 'backend.pid'
if (Test-Path -LiteralPath $oldPidFile) {
  $oldPid = (Get-Content -LiteralPath $oldPidFile -Raw).Trim()
  if ($oldPid -match '^\d+$' -and (Get-Process -Id ([int]$oldPid) -ErrorAction SilentlyContinue)) {
    Write-Host "[错误] 已有 AcceptanceHub 在运行（PID $oldPid）。" -ForegroundColor Red
    Write-Host '        请先运行 停止.cmd，或结束该进程后重试。' -ForegroundColor Red
    exit 3
  }
  Remove-Item -LiteralPath $oldPidFile -ErrorAction SilentlyContinue
}

$layout = Get-RuntimeLayout
Sync-RuntimeCache -Layout $layout

if (-not $Invite) {
  $Invite = if ($env:AH_INVITE) { $env:AH_INVITE } else { 'AH-LOCAL-INVITE' }
}

# ---------------- 1 选空闲端口 ----------------
if ($WebPort -eq 0) { $WebPort = Find-FreePort 18080 18199 }
if ($ApiPort -eq 0) { $ApiPort = Find-FreePort 18124 18224 -Exclude @($WebPort) }
if (-not (Test-PortFree $WebPort)) { Write-Host "[错误] 端口 $WebPort 已被占用" -ForegroundColor Red; exit 1 }
if (-not (Test-PortFree $ApiPort)) { Write-Host "[错误] 端口 $ApiPort 已被占用" -ForegroundColor Red; exit 1 }

Write-Host ''
Write-Host '=============================================' -ForegroundColor Cyan
Write-Host ' AcceptanceHub 便携版（免安装）' -ForegroundColor Cyan
Write-Host '=============================================' -ForegroundColor Cyan
Write-Host " 前端端口 : 127.0.0.1:$WebPort（nginx）"
Write-Host " 后端端口 : 127.0.0.1:$ApiPort（仅回环）"
Write-Host ' 数据目录 : data\accepthub.db'
Write-Host " 邀请码   : $Invite（首次注册用）"
if ($layout.Cached) { Write-Host " nginx 目录: $($layout.Root)（解压路径含中文，已自动同步）" -ForegroundColor DarkGray }
Write-Host ''

$backendPid = 0
try {
  # ---------------- 2 起后端 ----------------
  $env:AH_INVITE = $Invite
  $dbRel = Join-Path 'data' 'accepthub.db'
  $logOut = Join-Path $dataDir 'logs\server.out.log'
  $logErr = Join-Path $dataDir 'logs\server.err.log'
  $backend = Start-Process -FilePath $exe `
    -ArgumentList @('--db', $dbRel, '--host', '127.0.0.1', '--port', "$ApiPort") `
    -WorkingDirectory $Root -WindowStyle Hidden -PassThru `
    -RedirectStandardOutput $logOut -RedirectStandardError $logErr
  $backendPid = $backend.Id
  Set-Content -LiteralPath (Join-Path $runDir 'backend.pid') -Value "$backendPid" -Encoding ASCII
  Write-Host "[1/4] 后端已启动（PID $backendPid）" -ForegroundColor Green

  $apiHealth = Wait-Http "http://127.0.0.1:$ApiPort/api/v1/health" 40
  if (-not $apiHealth) {
    Write-Host '[错误] 后端 40s 内未就绪，见 data\logs\server.err.log' -ForegroundColor Red
    Get-Content -LiteralPath $logErr -Tail 20 -ErrorAction SilentlyContinue | ForEach-Object { Write-Host "   $_" -ForegroundColor DarkGray }
    exit 1
  }

  # ---------------- 3 生成 nginx 配置并启动 ----------------
  foreach ($sub in @('data\logs', 'data\run', 'data\temp')) {
    New-Item -ItemType Directory -Force -Path (Join-Path $layout.Root $sub) | Out-Null
  }
  $runtimeUnix = $layout.Root.Replace('\', '/')
  $templatePath = Join-Path $layout.NginxDir 'conf\ah-nginx.conf.template'
  $conf = Get-Content -LiteralPath $templatePath -Raw -Encoding UTF8
  $conf = $conf.Replace('__ROOT__', $runtimeUnix).Replace('__WEB_PORT__', "$WebPort").Replace('__API_PORT__', "$ApiPort")
  [System.IO.File]::WriteAllText($layout.ConfPath, $conf, (New-Object System.Text.UTF8Encoding($false)))

  $nginxExe = Join-Path $layout.NginxDir 'nginx.exe'
  # 清掉上次异常退出留下的 pid（nginx 在 pid 文件指向死进程时会直接起不来）
  $stalePid = Join-Path $layout.Root 'data\run\nginx.pid'
  if (Test-Path -LiteralPath $stalePid) { Remove-Item -LiteralPath $stalePid -Force -ErrorAction SilentlyContinue }
  # 便携版用 single-process 模式：官方 nginx for Windows 在部分机器/会话下
  # 拉不起 worker（日志 "the event ngx_master_<pid> was not signaled for 5s"），
  # master_process off 可绕开 worker/事件模型，单用户本机场景足够。
  $nginx = Start-Process -FilePath $nginxExe `
    -ArgumentList @('-p', $layout.NginxDir, '-c', $layout.ConfPath) `
    -WorkingDirectory $layout.NginxDir -WindowStyle Hidden -PassThru `
    -RedirectStandardOutput (Join-Path $layout.Root 'data\logs\nginx.out.log') `
    -RedirectStandardError (Join-Path $layout.Root 'data\logs\nginx.err.log')
  Set-Content -LiteralPath (Join-Path $layout.Root 'data\run\nginx.pid') -Value "$($nginx.Id)" -Encoding ASCII

  $runtimeState = [ordered]@{ runtimeRoot = $layout.Root; webPort = $WebPort; apiPort = $ApiPort; at = (Get-Date).ToString('s') }
  [System.IO.File]::WriteAllText($runtimeInfo, ($runtimeState | ConvertTo-Json), (New-Object System.Text.UTF8Encoding($false)))
  Write-Host "[2/4] nginx 已启动（PID $($nginx.Id)）" -ForegroundColor Green

  $ui = Wait-Http "http://127.0.0.1:$WebPort/" 20
  if (-not $ui -or $ui.Content -notmatch 'id="app"') {
    Write-Host '[错误] 前端未就绪（nginx 日志见 data\logs，运行目录见 runtime.json）' -ForegroundColor Red
    foreach ($logName in @('nginx.err.log', 'nginx-error.log')) {
      Get-Content -LiteralPath (Join-Path $layout.Root "data\logs\$logName") -Tail 20 -ErrorAction SilentlyContinue |
        ForEach-Object { Write-Host "   $_" -ForegroundColor DarkGray }
    }
    exit 1
  }

  $throughProxy = Wait-Http "http://127.0.0.1:$WebPort/api/v1/health" 20
  if (-not $throughProxy) {
    Write-Host '[错误] 经 nginx 访问后端失败（反代配置问题）' -ForegroundColor Red
    exit 1
  }

  $health = $throughProxy.Content | ConvertFrom-Json
  Write-Host "[3/4] 反代 + 静态托管自检通过（build_id = $($health.data.build_id)）" -ForegroundColor Green

  # ---------------- 4 打开浏览器 ----------------
  $url = "http://127.0.0.1:$WebPort/"
  if ($NoBrowser) {
    Write-Host '[4/4] 已跳过自动打开浏览器' -ForegroundColor DarkGray
  } else {
    Start-Process $url | Out-Null
    Write-Host "[4/4] 已在默认浏览器打开 $url" -ForegroundColor Green
  }

  Write-Host ''
  Write-Host "  访问地址 : $url" -ForegroundColor Cyan
  Write-Host "  BUILD_ID : $($health.data.build_id)（与后端 /api/v1/health 一致）"
  Write-Host "  邀请码   : $Invite"
  Write-Host '  停止服务 : 在本窗口按回车（或直接关闭窗口）；也可运行 停止.cmd'
  Write-Host ''
  Read-Host '按回车停止 AcceptanceHub' | Out-Null
} finally {
  Stop-Portable
}
