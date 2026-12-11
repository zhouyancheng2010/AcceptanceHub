#requires -Version 5.1
<#
.SYNOPSIS
  一键修复 Windows 侧 Docker 不可用（把 CLI 接到 WSL 里的 dockerd）。
.DESCRIPTION
  症状：`docker ps` 报 "failed to connect to the docker API at npipe:////./pipe/dockerDesktopLinuxEngine"。
  根因（本机实测）：Docker Desktop 未安装 / 其 WSL 发行版 `docker-desktop` 未启动，
  所以 Windows 侧没有 Linux 引擎；而 Ubuntu-22.04 里已有可用的 dockerd。

  本脚本做三件事：
    1 在 WSL 里以「unix socket + tcp 127.0.0.1:2375」启动 dockerd
    2 在 Windows 上创建/复用 docker context `wsl` 并切过去
    3 验证 docker version / images

  注意：WSL 重启后 dockerd 不会自动拉起，再跑一次本脚本即可（幂等）。
.EXAMPLE
  .\scripts\docker-fix.ps1
#>
param(
  [string]$Distro = 'Ubuntu2204',
  [int]$TcpPort = 2375
)

$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

Write-Host "== 0/3 先试 Docker Desktop 的引擎（desktop-linux）==" -ForegroundColor Cyan
$desktopOk = $false
try {
  & docker context use desktop-linux 2>$null | Out-Null
  $v = (& docker version --format '{{.Server.Version}}' 2>$null)
  if ($LASTEXITCODE -eq 0 -and $v) { $desktopOk = $true; Write-Host "  [可用] desktop-linux server=$v（无需 WSL 兜底）" -ForegroundColor Green }
} catch { }
if ($desktopOk) {
  & docker images --format '  image: {{.Repository}}:{{.Tag}} {{.Size}}' 2>&1 | Select-Object -First 5
  Write-Host "`nDOCKER READY ✓（使用 Docker Desktop 引擎）" -ForegroundColor Green
  return
}
Write-Host "  [不可用] 回退到 WSL 里的 dockerd" -ForegroundColor Yellow

Write-Host "`n== 1/3 在 WSL($Distro) 里启动 dockerd（unix + tcp:$TcpPort）==" -ForegroundColor Cyan

$wslPath = "/mnt/" + ((Get-Location).Drive.Name.ToLower()) + "/" + ((Get-Location).Path.Substring(3) -replace '\\', '/') + "/scripts/wsl-docker-start.sh"
& wsl -d $Distro -e sh $wslPath 2>&1 | Select-Object -Last 6

Write-Host "`n== 2/3 配置 Windows docker context ==" -ForegroundColor Cyan
$endpoint = "host=tcp://127.0.0.1:$TcpPort"
$contexts = (& docker context ls --format '{{.Name}}' 2>$null)
if ($contexts -contains 'wsl') {
  Write-Host "  [复用] 已存在 context: wsl" -ForegroundColor DarkGray
} else {
  & docker context create wsl --docker $endpoint 2>&1 | Select-Object -First 2 | ForEach-Object { "  $_" }
}
& docker context use wsl 2>&1 | Select-Object -First 1 | ForEach-Object { "  $_" }

Write-Host "`n== 3/3 验证 ==" -ForegroundColor Cyan
Start-Sleep -Seconds 1
$ver = & docker version --format 'client={{.Client.Version}} server={{.Server.Version}} os={{.Server.Os}}' 2>&1
Write-Host "  $ver"
if ($ver -match 'server=' -and $ver -notmatch 'server=\s*$') {
  & docker images --format '  image: {{.Repository}}:{{.Tag}} {{.Size}}' 2>&1 | Select-Object -First 5
  Write-Host "`nDOCKER READY ✓（WSL 重启后重跑本脚本）" -ForegroundColor Green
} else {
  Write-Host "`n仍不可用：请在 WSL 里查看 /var/log/dockerd-tcp.log" -ForegroundColor Red
  Write-Host "  排查：wsl -d $Distro -e sh -c 'sudo tail -30 /var/log/dockerd-tcp.log'" -ForegroundColor Gray
  exit 1
}
