#requires -Version 5.1
<#
.SYNOPSIS
  AcceptanceHub 一键开通一个外部客户（租户 + 项目 + 四个账号 + 邀请码 + 交付卡）。

.DESCRIPTION
  默认连接本机 18124 实例，全部业务步骤走 HTTP API：
    1. admin 登录
    2. 建租户（若 /api/v1/tenants 返回 501/404，自动降级为单租户模式，只建项目）
    3. 建项目
    4. 建四个账号（<租户>-dev / -wb / -bb / -client）并加入租户与项目
    5. 输出交付卡（URL / 账号 / 初始密码 / 项目 ID / 邀请码 / 下一步）

  账号角色依赖 SQLite 直接改 app_user.role（系统没有“改角色”的 HTTP 接口）。
  脚本优先调用 python（标准库 sqlite3），没有 python 时尝试 sqlite3 命令行。
  密码 16 位，只在最后一次汇总里打印。

.PARAMETER TenantName
  客户名称（中文即可，用于租户显示名与交付卡）。

.PARAMETER ProjectId
  项目 ID：大写字母开头，2-16 位，只含大写字母/数字/下划线/连字符，如 CUST01。

.PARAMETER ProjectName
  项目显示名。

.PARAMETER BaseUrl
  平台地址，默认 http://127.0.0.1:18124。

.PARAMETER PublicUrl
  给客户使用的网页地址（反向代理/HTTPS 后的地址）；默认同 BaseUrl。

.PARAMETER AdminUser / AdminPass
  平台管理员账号，默认 admin / 293930。

.PARAMETER TenantId
  租户 ID，默认 T-<ProjectId>；必须匹配 ^T-[A-Z0-9_-]{2,20}$。

.PARAMETER DbPath
  SQLite 数据库路径，用于改角色/建邀请码。默认依次尝试：
  $env:AH_DB -> data/accepthub.db -> artifacts/dev/accepthub.db。

.PARAMETER Invite
  可选：已有邀请码。数据库不可用时，用它注册（要求是可重复使用的 AH_INVITE，
  否则第二、三个账号会报“邀请码已被使用”）。

.PARAMETER Plan
  租户套餐档位：free / pro / enterprise，默认 enterprise。

.PARAMETER OutDir
  交付卡输出目录（相对仓库根），默认 artifacts/onboarding。

.EXAMPLE
  .\scripts\onboard-tenant.ps1 -TenantName "某客户" -ProjectId "CUST01" -ProjectName "客户系统"

.NOTES
  依赖：PowerShell 5.1+；Python 3（推荐）或 sqlite3 CLI（仅改角色/建邀请码时需要）。
  不会修改 server/web/db 源码；只写数据库中的账号/租户/项目数据与 artifacts 下的交付卡。
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory = $true)][string]$TenantName,
  [Parameter(Mandatory = $true)][string]$ProjectId,
  [Parameter(Mandatory = $true)][string]$ProjectName,
  [string]$BaseUrl = 'http://127.0.0.1:18124',
  [string]$PublicUrl = '',
  [string]$AdminUser = 'admin',
  [string]$AdminPass = '293930',
  [string]$TenantId = '',
  [string]$ProjectKind = '',
  [string]$ProjectForm = '',
  [string]$DbPath = '',
  [string]$Invite = '',
  [ValidateSet('free', 'pro', 'enterprise')][string]$Plan = 'enterprise',
  [string]$OutDir = 'artifacts/onboarding'
)

$ErrorActionPreference = 'Stop'
$script:Root = Split-Path -Parent $PSScriptRoot
$script:BaseUrl = $BaseUrl.TrimEnd('/')
$script:PublicUrl = if ($PublicUrl) { $PublicUrl.TrimEnd('/') } else { $script:BaseUrl }
$script:AdminToken = ''
$script:AdminUid = ''
$script:Python = ''
$script:Sqlite3 = ''

function Write-Step {
  param([string]$Text)
  Write-Host ''
  Write-Host ("== " + $Text) -ForegroundColor Cyan
}

function Write-Ok {
  param([string]$Text)
  Write-Host ("   [OK] " + $Text) -ForegroundColor Green
}

function Write-Warn {
  param([string]$Text)
  Write-Host ("   [注意] " + $Text) -ForegroundColor Yellow
}

function Fail {
  param([string]$Message, [string[]]$Fixes = @())
  Write-Host ''
  Write-Host ("[失败] " + $Message) -ForegroundColor Red
  foreach ($fix in $Fixes) {
    if ($fix) { Write-Host ("       修正：" + $fix) -ForegroundColor Yellow }
  }
  exit 1
}

function Resolve-RepoPath {
  param([string]$Path)
  if (-not $Path) { return '' }
  if ([System.IO.Path]::IsPathRooted($Path)) { return $Path }
  return (Join-Path $script:Root $Path)
}

function ConvertFrom-JsonSafe {
  param([string]$Text)
  if ([string]::IsNullOrWhiteSpace($Text)) { return $null }
  try { return ($Text | ConvertFrom-Json) } catch { return $null }
}

# ------------------------------------------------------------------ HTTP
function Invoke-Api {
  param(
    [string]$Method,
    [string]$Path,
    [string]$Token = '',
    [object]$Body = $null,
    [int]$TimeoutSec = 30
  )

  $uri = $script:BaseUrl + $Path
  $headers = @{}
  if ($Token) { $headers['Authorization'] = 'Bearer ' + $Token }

  try {
    $reqArgs = @{
      Uri             = $uri
      Method          = $Method
      Headers         = $headers
      UseBasicParsing = $true
      TimeoutSec      = $TimeoutSec
    }
    if ($null -ne $Body) {
      $json = ConvertTo-Json -InputObject $Body -Depth 20 -Compress
      $reqArgs['Body'] = [System.Text.Encoding]::UTF8.GetBytes($json)
      $reqArgs['ContentType'] = 'application/json; charset=utf-8'
    }
    $resp = Invoke-WebRequest @reqArgs
    $text = [string]$resp.Content
    return [pscustomobject]@{
      Status = [int]$resp.StatusCode
      Body   = (ConvertFrom-JsonSafe $text)
      Raw    = $text
      Error  = ''
    }
  }
  catch {
    $status = 0
    $text = ''
    if ($_.Exception.Response -ne $null) {
      try { $status = [int]$_.Exception.Response.StatusCode } catch { }
      try {
        $stream = $_.Exception.Response.GetResponseStream()
        if ($stream) {
          $reader = New-Object System.IO.StreamReader($stream, [System.Text.Encoding]::UTF8)
          $text = $reader.ReadToEnd()
          $reader.Close()
        }
      } catch { }
    }
    if (-not $text -and $_.ErrorDetails -and $_.ErrorDetails.Message) {
      $text = [string]$_.ErrorDetails.Message
    }
    if (-not $text) { $text = [string]$_.Exception.Message }
    return [pscustomobject]@{
      Status = $status
      Body   = (ConvertFrom-JsonSafe $text)
      Raw    = $text
      Error  = [string]$_.Exception.Message
    }
  }
}

function Get-ErrorText {
  param($Resp)
  $parts = @()
  if ($Resp.Body) {
    if ($Resp.Body.error) { $parts += [string]$Resp.Body.error }
    if ($Resp.Body.code) { $parts += ('code=' + [string]$Resp.Body.code) }
    if ($Resp.Body.fixes) {
      foreach ($fix in @($Resp.Body.fixes)) { if ($fix) { $parts += ('修正：' + [string]$fix) } }
    }
  }
  if (-not $parts -and $Resp.Raw) { $parts += ([string]$Resp.Raw).Trim() }
  if (-not $parts -and $Resp.Error) { $parts += [string]$Resp.Error }
  return ($parts -join '；')
}

function Assert-ApiOk {
  param($Resp, [string]$What)
  if ($Resp.Status -ge 200 -and $Resp.Status -lt 300 -and $Resp.Body -and $Resp.Body.ok -eq $true) {
    return $Resp.Body.data
  }
  Fail ("$What 失败（HTTP $($Resp.Status)）：" + (Get-ErrorText $Resp))
}

# ------------------------------------------------------------------ DB
function Find-SqliteTool {
  $py = Get-Command python -ErrorAction SilentlyContinue
  if ($py) { $script:Python = $py.Source; return }
  $py3 = Get-Command python3 -ErrorAction SilentlyContinue
  if ($py3) { $script:Python = $py3.Source; return }
  $sq = Get-Command sqlite3 -ErrorAction SilentlyContinue
  if ($sq) { $script:Sqlite3 = $sq.Source }
}

function Resolve-DbPath {
  if ($DbPath) { return (Resolve-RepoPath $DbPath) }
  if ($env:AH_DB) { return (Resolve-RepoPath $env:AH_DB) }
  $candidates = @(
    (Join-Path $script:Root 'data\accepthub.db'),
    (Join-Path $script:Root 'artifacts\dev\accepthub.db')
  )
  foreach ($candidate in $candidates) {
    if (Test-Path -LiteralPath $candidate) { return $candidate }
  }
  return ''
}

function ConvertTo-SqlLiteral {
  param([string]$Value)
  return ("'" + $Value.Replace("'", "''") + "'")
}

# 返回 JSON 解析后的行数组；失败抛异常。
function Invoke-DbRows {
  param([string]$Sql, [string[]]$Values = @())

  if ($script:Python) {
    $pyCode = @'
import sqlite3, sys, json
con = sqlite3.connect(sys.argv[1], timeout=15)
con.execute("PRAGMA busy_timeout=15000")
cur = con.execute(sys.argv[2], tuple(sys.argv[3:]))
rows = cur.fetchall()
con.commit()
print(json.dumps(rows, ensure_ascii=False))
'@
    $out = $pyCode | & $script:Python - $script:DbPath $Sql @Values 2>&1
    if ($LASTEXITCODE -ne 0) {
      throw (($out | Out-String).Trim())
    }
    $text = ($out | Out-String).Trim()
    if (-not $text) { return @() }
    return @(ConvertFrom-JsonSafe $text)
  }

  if ($script:Sqlite3) {
    $sqlText = $Sql
    foreach ($value in $Values) {
      $at = $sqlText.IndexOf('?')
      if ($at -lt 0) { break }
      $literal = ConvertTo-SqlLiteral ([string]$value)
      $sqlText = $sqlText.Substring(0, $at) + $literal + $sqlText.Substring($at + 1)
    }
    $out = & $script:Sqlite3 $script:DbPath $sqlText 2>&1
    if ($LASTEXITCODE -ne 0) {
      throw (($out | Out-String).Trim())
    }
    return @(($out | Out-String).Trim() -split "`r?`n" | Where-Object { $_ -ne '' })
  }

  throw '找不到 python 或 sqlite3，无法直接改角色/建邀请码'
}

function Initialize-Db {
  $script:DbPath = Resolve-DbPath
  Find-SqliteTool
  if (-not $script:DbPath -or -not (Test-Path -LiteralPath $script:DbPath)) {
    Write-Warn ("找不到数据库文件（-DbPath / AH_DB / data/accepthub.db）。" +
                "将只能依赖 -Invite 注册，且无法保证 wb/bb/client 角色。")
    return $false
  }
  if (-not $script:Python -and -not $script:Sqlite3) {
    Write-Warn '找不到 python 或 sqlite3：无法直接改角色/建邀请码。'
    return $false
  }
  try {
    $rows = Invoke-DbRows 'SELECT COUNT(*) FROM app_user' @()
    if ($rows.Count -eq 0) { throw 'app_user 表不可读' }
    Write-Ok ("数据库：" + $script:DbPath + "（" + (
      $(if ($script:Python) { 'python sqlite3' } else { 'sqlite3 CLI' })) + "）"
    )
    return $true
  }
  catch {
    Write-Warn ("数据库不可用（" + $_.Exception.Message + "）：继续尝试 -Invite 模式。")
    return $false
  }
}

function Set-UserRole {
  param([string]$UserId, [string]$Role)
  $rows = Invoke-DbRows 'UPDATE app_user SET role=? WHERE id=?' @($Role, $UserId)
  $check = Invoke-DbRows 'SELECT role FROM app_user WHERE id=?' @($UserId)
  $actual = ''
  if ($check.Count -gt 0) {
    $first = @($check)[0]
    if ($first -is [array]) { $actual = [string]$first[0] } else { $actual = [string]$first }
  }
  if ($actual -ne $Role) {
    throw ("角色写入后校验失败：期望 $Role，实际 '$actual'（user_id=$UserId）")
  }
}

function New-InviteCode {
  param([string]$Role)
  $alphabet = 'ABCDEFGHJKLMNPQRSTUVWXYZ23456789'
  for ($attempt = 0; $attempt -lt 8; $attempt++) {
    $suffix = ''
    for ($i = 0; $i -lt 8; $i++) {
      $suffix += $alphabet[(Get-Random -Minimum 0 -Maximum $alphabet.Length)]
    }
    $code = 'AH-' + $ProjectId + '-' + $suffix
    $expires = (Get-Date).ToUniversalTime().AddDays(7).ToString('yyyy-MM-ddTHH:mm:ss.fffZ')
    try {
      Invoke-DbRows 'INSERT INTO invite_code(code,role_scope,issued_by,expires_at) VALUES(?,?,?,?)' @(
        $code, $Role, $script:AdminUid, $expires
      ) | Out-Null
      return $code
    }
    catch {
      if ($_.Exception.Message -notmatch 'UNIQUE') { throw }
    }
  }
  throw '无法生成唯一邀请码（重试 8 次仍冲突）'
}

function New-Password {
  $upper = 'ABCDEFGHJKLMNPQRSTUVWXYZ'
  $lower = 'abcdefghijkmnopqrstuvwxyz'
  $digits = '23456789'
  $symbols = '!@#$%^&*_-+=?'
  $all = $upper + $lower + $digits + $symbols
  $chars = New-Object System.Collections.Generic.List[char]
  $chars.Add($upper[(Get-Random -Minimum 0 -Maximum $upper.Length)])
  $chars.Add($lower[(Get-Random -Minimum 0 -Maximum $lower.Length)])
  $chars.Add($digits[(Get-Random -Minimum 0 -Maximum $digits.Length)])
  $chars.Add($symbols[(Get-Random -Minimum 0 -Maximum $symbols.Length)])
  while ($chars.Count -lt 16) {
    $chars.Add($all[(Get-Random -Minimum 0 -Maximum $all.Length)])
  }
  $shuffled = @($chars | Get-Random -Count $chars.Count)
  return (-join $shuffled)
}

# ------------------------------------------------------------------ 主流程
if ($ProjectId -cnotmatch '^[A-Z][A-Z0-9_-]{1,15}$') {
  $fixed = $ProjectId.ToUpperInvariant()
  if ($fixed -cmatch '^[A-Z][A-Z0-9_-]{1,15}$') {
    Write-Warn ("项目 ID 已自动转大写：" + $ProjectId + ' -> ' + $fixed)
    $ProjectId = $fixed
  } else {
    Fail ("项目 ID 不合法：" + $ProjectId) @(
      '必须匹配 ^[A-Z][A-Z0-9_-]{1,15}$（首字母大写，2-16 位，只含大写字母/数字/_/-）',
      '示例：CUST01 / ACME_2'
    )
  }
}

if (-not $TenantId) { $TenantId = 'T-' + $ProjectId }
if ($TenantId -cnotmatch '^T-[A-Z0-9_-]{2,20}$') {
  Fail ("租户 ID 不合法：" + $TenantId) @(
    '必须匹配 ^T-[A-Z0-9_-]{2,20}$，如 T-CUST01',
    '不传 -TenantId 时默认 T-<ProjectId>'
  )
}

$slug = $TenantId.Substring(2).ToLowerInvariant()
$slug = ($slug -replace '[^a-z0-9_-]', '')
if (-not $slug) { $slug = $ProjectId.ToLowerInvariant() }
if ($slug.Length -gt 20) { $slug = $slug.Substring(0, 20) }

Write-Host ''
Write-Host '============================================================' -ForegroundColor DarkCyan
Write-Host ' AcceptanceHub 客户开通' -ForegroundColor White
Write-Host '============================================================' -ForegroundColor DarkCyan
Write-Host (" 客户      : " + $TenantName)
Write-Host (" 项目      : " + $ProjectId + ' / ' + $ProjectName)
Write-Host (" 平台      : " + $script:BaseUrl)
Write-Host (" 租户      : " + $TenantId + "（租户能力未上线时自动降级）")

# 1) 健康
Write-Step '1/6 检查平台健康'
$health = Invoke-Api -Method 'GET' -Path '/api/v1/health'
if ($health.Status -ne 200 -or -not $health.Body -or $health.Body.ok -ne $true) {
  Fail '平台健康检查未通过，无法开通' @(
    '确认后端已启动：.\scripts\start-all.ps1',
    '确认 -BaseUrl 与端口正确（默认 http://127.0.0.1:18124）',
    ('接口返回：' + (Get-ErrorText $health))
  )
}
$buildId = [string]$health.Body.data.build_id
$version = [string]$health.Body.data.version
Write-Ok ("health 200 · version=$version · build_id=$buildId")

# 2) admin 登录
Write-Step '2/6 admin 登录'
$login = Invoke-Api -Method 'POST' -Path '/api/v1/auth/login' -Body @{
  name = $AdminUser
  pass = $AdminPass
}
if ($login.Status -ne 200 -or -not $login.Body -or $login.Body.ok -ne $true) {
  Fail ("admin 登录失败（HTTP $($login.Status)）：" + (Get-ErrorText $login)) @(
    '确认 -AdminUser / -AdminPass（默认 admin / 293930）',
    '账号连续失败 5 次会锁定 15 分钟；可等待或由运维重置',
    '确认数据库与平台实例一致（-BaseUrl 指向的就是这个库）'
  )
}
$script:AdminToken = [string]$login.Body.data.token
$script:AdminUid = [string]$login.Body.data.uid
Write-Ok ("admin 登录成功 · uid=" + $script:AdminUid + ' · role=' + [string]$login.Body.data.role)

# 3) 数据库（角色/邀请码）
Write-Step '3/6 准备数据库工具（改角色 / 建邀请码）'
$dbReady = Initialize-Db
if (-not $dbReady -and -not $Invite -and -not $env:AH_INVITE) {
  Fail '无法创建邀请码，也没有可用的 -Invite' @(
    '用 -DbPath 指向平台正在使用的 SQLite 文件（如 artifacts/dev/accepthub.db）',
    '或传 -Invite（服务端 AH_INVITE 的可重复邀请码）',
    '或由管理员在服务端直接签发邀请码'
  )
}

# 4) 租户
Write-Step '4/6 创建租户（若能力已上线）'
$tenantMode = 'degraded'
$tenantProbe = Invoke-Api -Method 'GET' -Path '/api/v1/tenants' -Token $script:AdminToken
if ($tenantProbe.Status -eq 200 -and $tenantProbe.Body -and $tenantProbe.Body.ok -eq $true) {
  $tenantMode = 'online'
  Write-Ok '租户接口已上线（GET /api/v1/tenants -> 200）'
} elseif ($tenantProbe.Status -eq 404 -or $tenantProbe.Status -eq 501 -or
          ($tenantProbe.Body -and [string]$tenantProbe.Body.code -like 'ACC-501*')) {
  Write-Warn ('租户能力未上线（HTTP ' + $tenantProbe.Status + '）：' +
              '明确降级为单租户模式，只建项目，不创建租户/不挂载项目。')
} else {
  Fail ('租户接口探测失败（HTTP ' + $tenantProbe.Status + '）：' + (Get-ErrorText $tenantProbe)) @(
    '确认 admin 令牌有效',
    '确认服务端版本支持多租户；不支持时可用旧版本，脚本会自动降级'
  )
}

$tenantCreated = $false
if ($tenantMode -eq 'online') {
  $tenantBody = @{ id = $TenantId; name = $TenantName; plan = $Plan }
  $tenantResp = Invoke-Api -Method 'POST' -Path '/api/v1/tenants' -Token $script:AdminToken -Body $tenantBody
  if ($tenantResp.Status -eq 200 -and $tenantResp.Body -and $tenantResp.Body.ok -eq $true) {
    $tenantCreated = $true
    Write-Ok ('租户已创建：' + $TenantId + '（plan=' + $Plan + '，创建者自动为 owner）')
  } elseif ($tenantResp.Status -eq 409) {
    $existingTenant = Invoke-Api -Method 'GET' -Path ('/api/v1/tenants/' + [uri]::EscapeDataString($TenantId)) -Token $script:AdminToken
    if ($existingTenant.Status -eq 200 -and $existingTenant.Body -and $existingTenant.Body.ok -eq $true) {
      Write-Warn ('租户已存在，复用：' + $TenantId + '（' + [string]$existingTenant.Body.data.name + '）')
    } else {
      Fail ('租户 ID 已被占用，且无法读取：' + $TenantId) @(
        '换一个 -TenantId，或由平台 admin 先确认该租户归属'
      )
    }
  } elseif ($tenantResp.Status -eq 404 -or $tenantResp.Status -eq 501) {
    $tenantMode = 'degraded'
    Write-Warn ('租户创建接口不可用（HTTP ' + $tenantResp.Status + '）：降级为单租户模式。')
  } else {
    Fail ('创建租户失败（HTTP ' + $tenantResp.Status + '）：' + (Get-ErrorText $tenantResp)) @(
      '租户 ID 需匹配 ^T-[A-Z0-9_-]{2,20}$',
      'plan 只能是 free / pro / enterprise'
    )
  }
}

# 5) 项目 + 挂载
Write-Step ('5/6 创建项目' + $(if ($tenantMode -eq 'online') { '并挂到租户' } else { '' }))
$projectBody = @{
  id = $ProjectId
  name = $ProjectName
  kind = $ProjectKind
  form = $ProjectForm
}
$projectResp = Invoke-Api -Method 'POST' -Path '/api/v1/projects' -Token $script:AdminToken -Body $projectBody
if ($projectResp.Status -eq 200 -and $projectResp.Body -and $projectResp.Body.ok -eq $true) {
  Write-Ok ('项目已创建：' + $ProjectId + ' / ' + $ProjectName)
} elseif ($projectResp.Status -eq 409) {
  $existingProject = Invoke-Api -Method 'GET' -Path ('/api/v1/projects/' + [uri]::EscapeDataString($ProjectId)) -Token $script:AdminToken
  if ($existingProject.Status -eq 200 -and $existingProject.Body -and $existingProject.Body.ok -eq $true) {
    Write-Warn ('项目已存在，复用：' + $ProjectId + ' / ' + [string]$existingProject.Body.data.name)
  } else {
    Fail ('项目 ID 已存在，但当前 admin 读不到：' + $ProjectId) @(
      '换一个 -ProjectId',
      '或确认该项目是否属于别的租户（平台 admin 也需租户范围）'
    )
  }
} else {
  Fail ('创建项目失败（HTTP ' + $projectResp.Status + '）：' + (Get-ErrorText $projectResp)) @(
    '项目 ID 必须匹配 ^[A-Z][A-Z0-9_-]{1,15}$',
    '项目名最多 128 字符'
  )
}

if ($tenantMode -eq 'online') {
  $attachResp = Invoke-Api -Method 'POST' -Path ('/api/v1/tenants/' + [uri]::EscapeDataString($TenantId) + '/projects') -Token $script:AdminToken -Body @{
    project_id = $ProjectId
  }
  if ($attachResp.Status -eq 200 -and $attachResp.Body -and $attachResp.Body.ok -eq $true) {
    Write-Ok ('项目已挂到租户：' + $TenantId)
  } elseif ($attachResp.Status -eq 409) {
    Write-Warn ('项目已在租户下：' + $TenantId)
  } else {
    Fail ('项目挂载租户失败（HTTP ' + $attachResp.Status + '）：' + (Get-ErrorText $attachResp)) @(
      '租户 owner/admin 或平台 admin 才能挂载',
      '确认项目与租户都存在'
    )
  }
}

# 6) 四个账号
Write-Step '6/6 创建四个账号、加入租户与项目'
$roleSpecs = @(
  @{ Role = 'dev';    Account = ($slug + '-dev');    Display = ('开发AI（' + $ProjectName + '）') },
  @{ Role = 'wb';     Account = ($slug + '-wb');     Display = ('白盒AI（' + $ProjectName + '）') },
  @{ Role = 'bb';     Account = ($slug + '-bb');     Display = ('黑盒AI（' + $ProjectName + '）') },
  @{ Role = 'client'; Account = ($slug + '-client'); Display = ('客户只读（' + $ProjectName + '）') }
)

$accounts = @()
foreach ($spec in $roleSpecs) {
  $account = [string]$spec.Account
  $role = [string]$spec.Role
  $password = New-Password

  $inviteCode = ''
  if ($dbReady) {
    try {
      $inviteCode = New-InviteCode -Role $role
    } catch {
      Write-Warn ('为 ' + $account + ' 生成邀请码失败：' + $_.Exception.Message)
    }
  }
  if (-not $inviteCode) {
    $inviteCode = $Invite
    if (-not $inviteCode) { $inviteCode = $env:AH_INVITE }
  }
  if (-not $inviteCode) {
    Fail ('账号 ' + $account + ' 没有可用邀请码') @(
      '提供 -DbPath（推荐，脚本会按角色生成一次性邀请码）',
      '或提供可重复使用的 -Invite（AH_INVITE）'
    )
  }

  $regResp = Invoke-Api -Method 'POST' -Path '/api/v1/auth/register' -Body @{
    username = $account
    name     = [string]$spec.Display
    pass     = $password
    invite   = $inviteCode
  }
  if ($regResp.Status -ne 200 -or -not $regResp.Body -or $regResp.Body.ok -ne $true) {
    Fail ('注册账号失败：' + $account + '（HTTP ' + $regResp.Status + '）' + (Get-ErrorText $regResp)) @(
      '若提示账号已存在：换 -ProjectId，或先由运维处理旧账号',
      '若提示邀请码已使用：不要用一次性邀请码批量开户；给脚本传 -DbPath 自动生成',
      '账号名 2-64 字符；密码 6-128 字符'
    )
  }
  $uid = [string]$regResp.Body.data.uid
  $registeredRole = [string]$regResp.Body.data.role
  Write-Host ('   + ' + $account + ' -> ' + $uid + '（邀请码角色=' + $registeredRole + '）')

  if ($dbReady) {
    try {
      Set-UserRole -UserId $uid -Role $role
      Write-Ok ('  ' + $account + ' 角色已写为 ' + $role)
    } catch {
      Fail ('账号 ' + $account + ' 角色写入失败：' + $_.Exception.Message) @(
        '确认 -DbPath 指向平台正在使用的数据库',
        '确认数据库文件可写、未被其他进程独占',
        '可临时用 -Invite 按角色签发邀请码（role_scope 决定注册角色）'
      )
    }
  }

  if ($tenantMode -eq 'online') {
    $tm = Invoke-Api -Method 'POST' -Path ('/api/v1/tenants/' + [uri]::EscapeDataString($TenantId) + '/members') -Token $script:AdminToken -Body @{
      user_id = $uid
      role    = 'member'
    }
    if (-not ($tm.Status -eq 200 -or $tm.Status -eq 409)) {
      Fail ('账号 ' + $account + ' 加入租户失败（HTTP ' + $tm.Status + '）：' + (Get-ErrorText $tm))
    }
  }

  $pm = Invoke-Api -Method 'POST' -Path ('/api/v1/projects/' + [uri]::EscapeDataString($ProjectId) + '/members') -Token $script:AdminToken -Body @{
    user_id = $uid
    role    = 'member'
  }
  if (-not ($pm.Status -eq 200 -or $pm.Status -eq 409)) {
    Fail ('账号 ' + $account + ' 加入项目失败（HTTP ' + $pm.Status + '）：' + (Get-ErrorText $pm))
  }

  # 重新登录，验证角色与项目可见性（确保不是“写进库但令牌没生效”）
  $verifyLogin = Invoke-Api -Method 'POST' -Path '/api/v1/auth/login' -Body @{
    name = $account
    pass = $password
  }
  if ($verifyLogin.Status -ne 200 -or -not $verifyLogin.Body -or $verifyLogin.Body.ok -ne $true) {
    Fail ('新账号首次登录失败：' + $account + '：' + (Get-ErrorText $verifyLogin))
  }
  $userToken = [string]$verifyLogin.Body.data.token
  $me = Invoke-Api -Method 'GET' -Path '/api/v1/auth/me' -Token $userToken
  if ($me.Status -ne 200 -or -not $me.Body -or $me.Body.ok -ne $true) {
    Fail ('新账号 /auth/me 失败：' + $account + '：' + (Get-ErrorText $me))
  }
  $actualRole = [string]$me.Body.data.role
  if ($actualRole -ne $role) {
    Fail ('新账号角色不符：' + $account + ' 期望 ' + $role + '，实际 ' + $actualRole) @(
      '确认 -DbPath 指向平台数据库',
      '确认服务端登录读取的是同一数据库'
    )
  }
  $projectList = @($me.Body.data.projects)
  if ($projectList -notcontains $ProjectId) {
    Fail ('新账号看不到项目：' + $account + '（projects=' + ($projectList -join ',') + '）') @(
      '确认项目成员已加入：POST /api/v1/projects/{id}/members',
      '若租户已上线，确认项目已挂到租户且账号是租户成员'
    )
  }
  Write-Ok ('  ' + $account + ' 登录校验通过（role=' + $actualRole + '，可见项目=' + $ProjectId + '）')

  $accounts += [pscustomobject]@{
    Role     = $role
    Account  = $account
    Password = $password
    Uid      = $uid
    Invite   = $inviteCode
  }
}

# 客户后续可用的一次性邀请码（client 角色）
$nextInvite = ''
if ($dbReady) {
  try { $nextInvite = New-InviteCode -Role 'client' } catch { $nextInvite = '' }
}

# 交付卡
$generatedAt = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
$stamp = (Get-Date).ToString('yyyyMMdd-HHmmss')
$outRoot = Resolve-RepoPath $OutDir
$projectOut = Join-Path $outRoot $ProjectId
if (-not (Test-Path -LiteralPath $projectOut)) {
  New-Item -ItemType Directory -Force -Path $projectOut | Out-Null
}
$cardPath = Join-Path $projectOut ('交付卡_' + $stamp + '.txt')

$lines = New-Object System.Collections.Generic.List[string]
$lines.Add('AcceptanceHub 交付卡')
$lines.Add('================================================================')
$lines.Add('生成时间    : ' + $generatedAt)
$lines.Add('客户        : ' + $TenantName)
$lines.Add('平台网页    : ' + $script:PublicUrl + '/#/login')
$lines.Add('API 根地址  : ' + $script:BaseUrl + '/api/v1')
$lines.Add('后端版本    : ' + $version + '（build_id=' + $buildId + '）')
$lines.Add('项目        : ' + $ProjectId + ' / ' + $ProjectName)
if ($tenantMode -eq 'online') {
  $lines.Add('租户        : ' + $TenantId + '（plan=' + $Plan + '，状态=active）')
  $lines.Add('租户模式    : 多租户（项目已挂到该租户）')
} else {
  $lines.Add('租户        : 未创建')
  $lines.Add('租户模式    : 单租户降级（租户接口未上线；项目按 T-DEFAULT 管理）')
}
$lines.Add('')
$lines.Add('一、四个账号（初始密码只打印这一次，请通过安全渠道交付并督促首登改密）')
$lines.Add('----------------------------------------------------------------')
$lines.Add('角色      账号                     初始密码')
foreach ($a in $accounts) {
  $lines.Add(('{0,-8}  {1,-24} {2}' -f $a.Role, $a.Account, $a.Password))
}
$lines.Add('')
$lines.Add('账号说明：')
$lines.Add('  dev    = 开发AI：认领工单、上传修复证据、提交；不能 verify/签字')
$lines.Add('  wb     = 白盒AI：白盒测试、交接单接收、执行记录与证据；不能 verify/签字')
$lines.Add('  bb     = 黑盒AI：黑盒测试、交接单接收、执行记录与证据；不能 verify/签字')
$lines.Add('  client = 客户只读：看项目/工单/证据/报告；任何写操作与审计日志均不可见')
$lines.Add('')
$lines.Add('二、邀请码（一次性，7 天有效，client 角色，用于客户方新增同事）')
$lines.Add('----------------------------------------------------------------')
$lines.Add('  ' + $(if ($nextInvite) { $nextInvite } else { '（未能生成；请由平台管理员在服务端签发）' }))
$lines.Add('  注册地址：' + $script:PublicUrl + '/#/register')
$lines.Add('  注意：四个开通账号已各用掉一个邀请码；邀请码一经注册即失效。')
$lines.Add('')
$lines.Add('三、下一步（按顺序）')
$lines.Add('----------------------------------------------------------------')
$lines.Add('  1. 四个账号首次登录后立即改密：POST /api/v1/auth/password（old/new），或在“设置与权限”页修改。')
$lines.Add('  2. 客户IT阅读 docs/第三方接入指南_V1.0.md（三种接入方式、网络、数据合规、FAQ）。')
$lines.Add('  3. 外部AI阅读 docs/角色开箱说明_给外部AI_V1.0.md（含可直接复制的 curl 序列）。')
$lines.Add('  4. 开发AI登记候选版本 + SHA256（POST /api/v1/candidates），并冻结（POST .../freeze）。')
$lines.Add('  5. 验收方建工单（POST /api/v1/orders）；外部AI ack → 上传证据 → submit。')
$lines.Add('  6. 验收方复核 verify；复核记录 reviewer 必须≠author（POST /api/v1/reviews）。')
$lines.Add('  7. 签字前先跑 GET /api/v1/signatures/precheck?project=' + $ProjectId + '&candidate=<候选ID>。')
$lines.Add('  8. 导出交付资料：.\scripts\export-handoff.ps1 -Project ' + $ProjectId + ' -Out artifacts/handoff')
$lines.Add('')
$lines.Add('四、关键地址')
$lines.Add('----------------------------------------------------------------')
$lines.Add('  健康检查    : GET  ' + $script:BaseUrl + '/api/v1/health')
$lines.Add('  登录        : POST ' + $script:BaseUrl + '/api/v1/auth/login  {"name":"' + $accounts[0].Account + '","pass":"***"}')
$lines.Add('  工单列表    : GET  ' + $script:BaseUrl + '/api/v1/orders?project=' + $ProjectId)
$lines.Add('  证据上传    : POST ' + $script:BaseUrl + '/api/v1/evidence/upload  (multipart: project/candidate/file)')
$lines.Add('  审计链复核  : GET  ' + $script:BaseUrl + '/api/v1/audit/verify')
$lines.Add('')
$lines.Add('五、安全与边界')
$lines.Add('----------------------------------------------------------------')
$lines.Add('  * 本文件含初始密码，属于敏感资料；交付后请删除本地副本或加密保存。')
$lines.Add('  * 签字只应由 qs/admin 执行；dev/wb/bb 不得给自己签字（详见对外承诺清单）。')
$lines.Add('  * 结论以证据为准：无证据不算通过；未验证项必须单列。')
$lines.Add('  * 证据由服务端复算 SHA256；0 字节、超 100MB、类型不在白名单会被 422/413 拒收。')
$lines.Add('')
$lines.Add('================================================================')
$lines.Add(' 本卡由 scripts/onboard-tenant.ps1 生成；密码只打印一次。重跑会因账号已存在而停止，')
$lines.Add(' 请换项目 ID，或先由运维处理旧账号后再开通。')

[System.IO.File]::WriteAllLines($cardPath, $lines, (New-Object System.Text.UTF8Encoding($true)))

Write-Host ''
Write-Host '============================================================' -ForegroundColor DarkCyan
foreach ($line in $lines) { Write-Host $line }
Write-Host '============================================================' -ForegroundColor DarkCyan
Write-Host ''
Write-Ok ('交付卡已写入：' + $cardPath)
Write-Host ('   （密码只在上面的交付卡中出现一次；请通过安全渠道发送）') -ForegroundColor Yellow
exit 0
