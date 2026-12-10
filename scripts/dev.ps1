#requires -Version 5.1
<#
.SYNOPSIS
  一键启动 AcceptanceHub 前后端（本机开发）。

.DESCRIPTION
  做四件事，一条命令：
    1 清理占用 5173 / 18124 的旧进程（同项目进程才清，加 -Force 清全部）
    2 确保后端二进制存在（缺则构建）
    3 起后端（127.0.0.1:18124）+ 确保 admin 账号可用（密码写在输出里）
    4 起前端 Vite（127.0.0.1:5173，代理指向后端）

.PARAMETER ResetDb
  用全新数据库（删除 data/dev/accepthub.db）。

.PARAMETER AdminPass
  admin 账号密码，默认 Dev@123456。脚本会保证它与后端一致。

.PARAMETER NoFrontend
  只起后端。

.EXAMPLE
  .\scripts\dev.ps1
  .\scripts\dev.ps1 -ResetDb
#>
param(
  [switch]$ResetDb,
  [switch]$Force,
  [switch]$NoFrontend,
  [int]$ApiPort = 18124,
  [int]$WebPort = 5173,
  [string]$AdminUser = 'admin',
  [string]$AdminPass = '293930',
  [string]$Invite = 'AH-DEV-INVITE'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

function Write-Step($msg) { Write-Host "`n== $msg" -ForegroundColor Cyan }
function Write-Ok($msg) { Write-Host "   [ok] $msg" -ForegroundColor Green }
function Write-Warn2($msg) { Write-Host "   [!]  $msg" -ForegroundColor Yellow }

function Stop-ListenerOnPort([int]$port) {
  $conns = Get-NetTCPConnection -LocalPort $port -State Listen -ErrorAction SilentlyContinue
  if (-not $conns) { return }
  foreach ($c in $conns) {
    $p = Get-Process -Id $c.OwningProcess -ErrorAction SilentlyContinue
    if (-not $p) { continue }
    $isOurs = $p.ProcessName -match 'accepthub-server|node'
    if ($isOurs -or $Force) {
      Write-Warn2 "结束占用 $port 的进程 PID $($p.Id) ($($p.ProcessName))"
      Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
    } else {
      throw "端口 $port 被 $($p.ProcessName)(PID $($p.Id)) 占用；确认可结束后用 -Force 重跑"
    }
  }
  Start-Sleep -Milliseconds 800
}

function Wait-Http([string]$url, [int]$seconds = 40) {
  $deadline = (Get-Date).AddSeconds($seconds)
  while ((Get-Date) -lt $deadline) {
    try {
      $r = Invoke-WebRequest $url -UseBasicParsing -TimeoutSec 3
      if ($r.StatusCode -eq 200) { return $true }
    } catch { }
    Start-Sleep -Milliseconds 500
  }
  return $false
}

# ---------- 1 端口 ----------
Write-Step "清理端口 $ApiPort / $WebPort"
Stop-ListenerOnPort $ApiPort
if (-not $NoFrontend) { Stop-ListenerOnPort $WebPort }

# ---------- 2 后端二进制 ----------
Write-Step "检查后端二进制"
$exe = 'server\build\accepthub-server.exe'   # 相对仓库根，避免绝对路径（含中文）带来的编码问题
if (-not (Test-Path $exe)) {
  Write-Warn2 "未找到 exe，开始构建（首次约 1-2 分钟）"
  & (Join-Path $root 'scripts\build-server.ps1')
  if (-not (Test-Path $exe)) { throw "构建失败，未产出 $exe" }
}
Write-Ok "使用 $exe"

# ---------- 3 数据库 ----------
$dataDir = 'artifacts\dev'                    # 相对路径：迁移到别的机器不用改
New-Item -ItemType Directory -Force -Path $dataDir | Out-Null
$db = 'artifacts\dev\accepthub.db'
if ($ResetDb -and (Test-Path $db)) {
  Get-ChildItem 'artifacts\dev\accepthub.db*' -ErrorAction SilentlyContinue | Remove-Item -Force
  Write-Warn2 "已删除旧数据库（ResetDb）"
}

# ---------- 4 起后端 ----------
Write-Step "启动后端 http://127.0.0.1:$ApiPort（数据库：artifacts/dev/accepthub.db，相对路径）"
$env:AH_INVITE = $Invite
$env:AH_DATA_DIR = $dataDir
$apiOut = 'artifacts\dev\server.out'
$apiErr = 'artifacts\dev\server.err'
$api = Start-Process -FilePath $exe `
  -ArgumentList @('--db', $db, '--host', '127.0.0.1', '--port', "$ApiPort") `
  -WorkingDirectory $root -PassThru -WindowStyle Hidden -RedirectStandardOutput $apiOut -RedirectStandardError $apiErr
Start-Sleep -Seconds 2

if (-not (Wait-Http "http://127.0.0.1:$ApiPort/api/v1/health" 30)) {
  Write-Host (Get-Content $apiErr -ErrorAction SilentlyContinue | Select-Object -Last 10)
  throw "后端未在 30s 内就绪（看 $apiErr）"
}
Write-Ok "后端就绪（PID $($api.Id)）"

# ---------- 5 保证 admin 可用 ----------
Write-Step "准备管理员账号 $AdminUser"
$py = 'python'
$seeder = 'artifacts\dev\seed-admin.py'
@'
import json, os, sqlite3, sys, urllib.error, urllib.request
api, db, user, pwd, invite = sys.argv[1:6]
def post(path, body):
    req = urllib.request.Request(api + path, data=json.dumps(body).encode(), method='POST',
                                 headers={'Content-Type': 'application/json'})
    try:
        with urllib.request.urlopen(req, timeout=15) as r:
            return json.loads(r.read().decode() or '{}')
    except urllib.error.HTTPError as e:
        try: return json.loads(e.read().decode() or '{}')
        except Exception: return {}
    except Exception:
        return {}
# 1) 先试登录，能用就结束
r = post('/api/v1/auth/login', {'name': user, 'pass': pwd})
if (r.get('data') or {}).get('token'):
    print('admin-ready')
    sys.exit(0)
# 2) 已有账号但密码不符 → 删掉重建（仅开发库）
con = sqlite3.connect(db)
con.execute("DELETE FROM api_token WHERE user_id IN (SELECT id FROM app_user WHERE username=?)", (user,))
con.execute("DELETE FROM project_member WHERE user_id IN (SELECT id FROM app_user WHERE username=?)", (user,))
con.execute("DELETE FROM app_user WHERE username=?", (user,))
con.commit(); con.close()
# 3) 注册
r = post('/api/v1/auth/register', {'name': user, 'pass': pwd, 'invite': invite})
if not r.get('ok'):
    print('register-failed:' + str(r.get('error')))
    sys.exit(1)
# 4) 提权 + 绑定第一个项目（若存在）
con = sqlite3.connect(db)
con.execute("UPDATE app_user SET role='admin' WHERE username=?", (user,))
row = con.execute("SELECT id FROM project ORDER BY id LIMIT 1").fetchone()
if row:
    con.execute("INSERT OR IGNORE INTO project_member(id, project_id, user_id, role) VALUES(?,?,?,'owner')",
                ('PM-' + user, row[0], user))
con.commit(); con.close()
r = post('/api/v1/auth/login', {'name': user, 'pass': pwd})
print('admin-ready' if (r.get('data') or {}).get('token') else 'login-failed:' + str(r.get('error')))
sys.exit(0 if (r.get('data') or {}).get('token') else 1)
'@ | Set-Content -Path $seeder -Encoding UTF8

$seed = & $py $seeder "http://127.0.0.1:$ApiPort" $db $AdminUser $AdminPass $Invite 2>&1
if ("$seed" -match 'admin-ready') {
  Write-Ok "管理员可用：$AdminUser / $AdminPass"
} else {
  Write-Warn2 "管理员准备失败：$seed"
  Write-Warn2 "手动：打开 /register，邀请码 $Invite 注册后，用 sqlite 把 role 改成 admin"
}

# ---------- 6 前端 ----------
if (-not $NoFrontend) {
  Write-Step "启动前端 http://127.0.0.1:$WebPort"
  $env:VITE_API_TARGET = "http://127.0.0.1:$ApiPort"
  try {
    $hb = Invoke-WebRequest "http://127.0.0.1:$ApiPort/api/v1/health" -UseBasicParsing -TimeoutSec 4
    $bb = ($hb.Content | ConvertFrom-Json).data.build_id
    if ($bb) { $env:VITE_BUILD_ID = $bb; Write-Host "   [i]  前后端 BUILD_ID = $bb" -ForegroundColor DarkGray }
  } catch { }
  $env:VITE_DEMO_PASS = $AdminPass
  $webOut = 'artifacts\dev\web.out'
  $webErr = 'artifacts\dev\web.err'
  $web = Start-Process -FilePath 'node' `
    -ArgumentList @('node_modules/vite/bin/vite.js', '--host', '127.0.0.1', '--port', "$WebPort") `
    -WorkingDirectory (Join-Path $root 'web') -PassThru -WindowStyle Hidden `
    -RedirectStandardOutput $webOut -RedirectStandardError $webErr
  if (-not (Wait-Http "http://127.0.0.1:$WebPort/" 40)) {
    Write-Host (Get-Content $webOut -ErrorAction SilentlyContinue | Select-Object -Last 10)
    throw "前端未在 40s 内就绪（看 $webOut）"
  }
  Write-Ok "前端就绪（PID $($web.Id)）"
}

# ---------- 7 摘要 ----------
$pids = @{ api = $api.Id; web = if ($web) { $web.Id } else { 0 }; apiPort = $ApiPort; webPort = $WebPort }
$pids | ConvertTo-Json | Set-Content -Path 'artifacts\dev\pids.json' -Encoding UTF8

Write-Host ""
Write-Host "==================================================" -ForegroundColor Cyan
if (-not $NoFrontend) { Write-Host ("  前端  http://127.0.0.1:{0}/#/login?demo={1}" -f $WebPort, $AdminUser) -ForegroundColor White }
Write-Host ("  后端  http://127.0.0.1:{0}/api/v1/health" -f $ApiPort) -ForegroundColor White
Write-Host ("  账号  {0} / {1}" -f $AdminUser, $AdminPass) -ForegroundColor White
Write-Host ("  停止  .\scripts\dev-stop.ps1") -ForegroundColor Gray
Write-Host "==================================================" -ForegroundColor Cyan
Write-Host ""

if (-not $NoFrontend) {
  Start-Process ("http://127.0.0.1:{0}/#/login?demo={1}" -f $WebPort, $AdminUser)
}
