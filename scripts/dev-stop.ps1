#requires -Version 5.1
<#
.SYNOPSIS
  停止 AcceptanceHub 前后端（由 scripts/dev.ps1 启动的进程）。

.DESCRIPTION
  优先读 artifacts/dev/pids.json 精确停；若文件缺失，则按端口兜底。
#>
param([switch]$ForceAll)

$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

$dataDir = Join-Path $root 'artifacts\dev'
$pidFile = Join-Path $dataDir 'pids.json'
$stopped = 0

if (Test-Path $pidFile) {
  try {
    $pids = Get-Content $pidFile -Raw -Encoding UTF8 | ConvertFrom-Json
    foreach ($id in @($pids.api, $pids.web)) {
      if ($id -and $id -ne 0) {
        $p = Get-Process -Id $id -ErrorAction SilentlyContinue
        if ($p) {
          Write-Host "停止 PID $id ($($p.ProcessName))" -ForegroundColor Yellow
          Stop-Process -Id $id -Force -ErrorAction SilentlyContinue
          $stopped++
        }
      }
    }
  } catch { }
  Remove-Item $pidFile -Force -ErrorAction SilentlyContinue
}

if ($ForceAll -or $stopped -eq 0) {
  foreach ($port in 5173, 18124) {
    Get-NetTCPConnection -LocalPort $port -State Listen -ErrorAction SilentlyContinue | ForEach-Object {
      $p = Get-Process -Id $_.OwningProcess -ErrorAction SilentlyContinue
      if ($p -and ($p.ProcessName -match 'accepthub-server|node' -or $ForceAll)) {
        Write-Host "按端口停止 PID $($p.Id) ($($p.ProcessName), :$port)" -ForegroundColor Yellow
        Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
        $stopped++
      }
    }
  }
}

Write-Host "已停止 $stopped 个进程" -ForegroundColor Cyan
