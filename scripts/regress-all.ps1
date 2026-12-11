#requires -Version 5.1
<#
.SYNOPSIS
  全量回归：串行构建 → 起服务 → D1/D2 端到端 → 审计链 → 30 页冒烟。
.DESCRIPTION
  把此前散落在各处的验证串成一条命令，避免"某一步忘了跑"。
  任何一步失败即记录并继续后续步骤（最后统一汇总，退出码非 0 表示有失败）。
.EXAMPLE
  .\scripts\regress-all.ps1
  .\scripts\regress-all.ps1 -SkipBuild -SkipSmoke
#>
param(
  [switch]$SkipBuild,
  [switch]$SkipSmoke,
  [int]$ApiPort = 18124,
  [int]$WebPort = 5173
)

$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

$py = 'python'
$results = [System.Collections.ArrayList]::new()
$db = 'artifacts/regress/regress.db'

function Step([string]$name, [scriptblock]$action) {
  Write-Host "`n===== $name =====" -ForegroundColor Cyan
  $sw = [Diagnostics.Stopwatch]::StartNew()
  $ok = $false
  $note = ''
  try {
    $out = & $action 2>&1
    $code = $LASTEXITCODE
    $out | Select-Object -Last 12 | ForEach-Object { Write-Host "  $_" }
    $ok = ($code -eq 0 -or $null -eq $code)
    if (-not $ok) { $note = "exit=$code" }
  } catch {
    $note = $_.Exception.Message
    Write-Host "  [异常] $note" -ForegroundColor Red
  }
  $sw.Stop()
  [void]$results.Add([pscustomobject]@{ 步骤 = $name; 结果 = $(if ($ok) { 'PASS' } else { 'FAIL' }); 耗时s = [math]::Round($sw.Elapsed.TotalSeconds, 1); 备注 = $note })
}

function Stop-Port([int]$p) {
  Get-NetTCPConnection -LocalPort $p -State Listen -ErrorAction SilentlyContinue | ForEach-Object {
    $proc = Get-Process -Id $_.OwningProcess -ErrorAction SilentlyContinue
    if ($proc -and ($proc.ProcessName -match 'accepthub-server|node')) {
      Write-Host "  停止占用 $p 的 $($proc.ProcessName) (PID $($proc.Id))" -ForegroundColor DarkGray
      Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
    }
  }
}

New-Item -ItemType Directory -Force -Path 'artifacts/regress' | Out-Null

# ---------- 0 清理端口 ----------
Write-Host "`n== 清理 $ApiPort / $WebPort ==" -ForegroundColor Cyan
Stop-Port $ApiPort
Stop-Port $WebPort
Start-Sleep -Seconds 2

# ---------- 1 构建 ----------
if (-not $SkipBuild) {
  Step 'build-all（前后端同一 BUILD_ID）' {
    & powershell -NoProfile -ExecutionPolicy Bypass -File 'scripts/build-all.ps1' | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "exit=$LASTEXITCODE" }
  }
}

# ---------- 2 起后端（全新库）----------
Get-ChildItem 'artifacts/regress/regress.db*' -ErrorAction SilentlyContinue | Remove-Item -Force
$env:AH_INVITE = 'AH-REGRESS-INVITE'
$env:AH_ALLOW_ENV_INVITE = '1'  # 仅回归/开发：允许环境邀请码
$env:AH_BUILD_ID = $env:AH_BUILD_ID
Start-Process -FilePath 'server/build/accepthub-server.exe' `
  -ArgumentList @('--db', $db, '--host', '127.0.0.1', '--port', "$ApiPort") `
  -WorkingDirectory $root -WindowStyle Hidden `
  -RedirectStandardOutput 'artifacts/regress/server.out' -RedirectStandardError 'artifacts/regress/server.err' | Out-Null

Step '后端就绪（/api/v1/health）' {
  $deadline = (Get-Date).AddSeconds(40)
  while ((Get-Date) -lt $deadline) {
    try {
      $r = Invoke-WebRequest "http://127.0.0.1:$ApiPort/api/v1/health" -UseBasicParsing -TimeoutSec 3
      if ($r.StatusCode -eq 200) { Write-Host "  $($r.Content)"; return }
    } catch { }
    Start-Sleep -Milliseconds 400
  }
  throw '未就绪'
}

# ---------- 3 D1 端到端 ----------
Step 'e2e-d1（25 条：鉴权/工单/证据/复核/改密）' {
  # e2e-d1.py 读环境变量（不接受命令行参数）
  $env:AH_BASE = "http://127.0.0.1:$ApiPort"
  $env:AH_DB = $db
  $env:AH_INVITE = 'AH-REGRESS-INVITE'
  & $py 'scripts/e2e-d1.py'
  if ($LASTEXITCODE -ne 0) { throw "exit=$LASTEXITCODE" }
}

# ---------- 4 D2 端到端 ----------
Step 'e2e-d2（21 条：项目/候选/成员授权）' {
  & $py 'scripts/e2e-d2.py' --base "http://127.0.0.1:$ApiPort" --db $db --invite 'AH-REGRESS-INVITE'
  if ($LASTEXITCODE -ne 0) { throw "exit=$LASTEXITCODE" }
}

# ---------- 5 审计链 ----------
Step '版本控制基线（标准 §14）' {
  # 交付要求：仓库已建、工作区干净、build_id 可追到提交
  & $py 'scripts/check-vcs-baseline.py' --allow-dirty
  # 开发期允许脏工作区（只警告），但门禁本身必须能跑通
  if ($LASTEXITCODE -ne 0) { throw 'VCS 基线异常（见输出）' }
}

Step 'verify-audit（全链复算）' {
  & $py 'scripts/verify-audit.py' --db $db
  if ($LASTEXITCODE -ne 0) { throw "exit=$LASTEXITCODE" }
}

# ---------- 6 前端冒烟 ----------
if (-not $SkipSmoke) {
  $buildId = $env:VITE_BUILD_ID
  if (-not $buildId -and (Test-Path 'artifacts/build/build.json')) {
    $buildId = (Get-Content 'artifacts/build/build.json' -Raw -Encoding UTF8 | ConvertFrom-Json).build_id
  }
  $env:VITE_API_TARGET = "http://127.0.0.1:$ApiPort"
  $env:VITE_DEMO_PASS = '293930'   # 冒烟走 ?demo=admin，需要与下面 admin 口令一致
  if ($buildId) { $env:VITE_BUILD_ID = $buildId }
  Start-Process -FilePath 'node' `
    -ArgumentList @('node_modules/vite/bin/vite.js', '--host', '127.0.0.1', '--port', "$WebPort") `
    -WorkingDirectory (Join-Path $root 'web') -WindowStyle Hidden `
    -RedirectStandardOutput 'artifacts/regress/web.out' -RedirectStandardError 'artifacts/regress/web.err' | Out-Null

  # 冒烟需要 admin 账号（demo 自动登录），先确保存在且口令一致
  & $py 'scripts/reset-password.py' --db $db --user admin --pass '293930' --role admin --create 2>&1 | Out-Null

  Step '前端就绪' {
    $deadline = (Get-Date).AddSeconds(60)
    while ((Get-Date) -lt $deadline) {
      try { if ((Invoke-WebRequest "http://127.0.0.1:$WebPort/" -UseBasicParsing -TimeoutSec 3).StatusCode -eq 200) { return } } catch { }
      Start-Sleep -Milliseconds 500
    }
    throw '前端未就绪'
  }

  Step 'smoke-pages（30 页）' {
    & $py 'scripts/smoke-pages.py' --base "http://127.0.0.1:$WebPort" --api "http://127.0.0.1:$ApiPort" --db $db --invite 'AH-REGRESS-INVITE'
    if ($LASTEXITCODE -ne 0) { throw "exit=$LASTEXITCODE" }
  }
}

# ---------- 汇总 ----------
Write-Host "`n================ 回归汇总 ================" -ForegroundColor Cyan
$results | Format-Table -AutoSize
$failed = @($results | Where-Object { $_.结果 -eq 'FAIL' })
$results | ConvertTo-Json -Depth 4 | Set-Content -Path 'artifacts/regress/summary.json' -Encoding UTF8
Write-Host "明细: artifacts/regress/summary.json"
if ($failed.Count -gt 0) {
  Write-Host "`n FAIL $($failed.Count) 项：$($failed.步骤 -join ' / ')" -ForegroundColor Red
  throw '未就绪'
}
Write-Host "`n ALL REGRESSION PASSED" -ForegroundColor Green
