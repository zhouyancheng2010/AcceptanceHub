#requires -Version 5.1
<#
.SYNOPSIS
  导出一个客户/项目的全部交付资料：项目信息、工单、证据清单、审计摘要，打成 zip。

.DESCRIPTION
  默认连接本机 18124 实例，用 admin 令牌读取数据，产出：
    项目信息.json     项目、成员、候选版本、导出元数据
    工单列表.csv      工单状态、承接/提交/复验摘要
    证据清单.csv      证据 ID、SHA256、大小、候选、verify 复算结果
    审计摘要.txt      事件数、尾哈希、/audit/verify 结果 + verify-audit.py 结果
    只读账号说明.md    client 只读账号的使用边界与登录方式
  最后用 Compress-Archive 打包，并列出 zip 内文件清单。

.PARAMETER Project
  项目 ID，如 CUST01。

.PARAMETER Out
  输出目录（相对仓库根），默认 artifacts/handoff。

.PARAMETER BaseUrl
  平台地址，默认 http://127.0.0.1:18124。

.PARAMETER AdminUser / AdminPass
  平台管理员账号，默认 admin / 293930。

.PARAMETER DbPath
  SQLite 数据库路径，用于运行 scripts/verify-audit.py。
  默认依次尝试：$env:AH_DB -> data/accepthub.db -> artifacts/dev/accepthub.db。
  找不到时仍会导出 HTTP 侧审计摘要，并注明“未运行本地脚本”。

.PARAMETER ReadonlyUser
  可选：只读账号名（client 角色），写进只读说明；不传则写“由开通方在交付卡中提供”。

.PARAMETER KeepWork
  保留打包前的临时目录，便于排查。

.EXAMPLE
  .\scripts\export-handoff.ps1 -Project CUST01 -Out artifacts/handoff

.NOTES
  只读操作：本脚本不写业务数据，只写 Out 目录下的文件。
  证据清单通过审计事件 action=evidence.uploaded 枚举，再用 /evidence/{id} 与
  /evidence/{id}/verify 复算；没有证据列表接口时这是唯一不依赖数据库的枚举方式。
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory = $true)][string]$Project,
  [string]$Out = 'artifacts/handoff',
  [string]$BaseUrl = 'http://127.0.0.1:18124',
  [string]$AdminUser = 'admin',
  [string]$AdminPass = '293930',
  [string]$DbPath = '',
  [string]$ReadonlyUser = '',
  [switch]$KeepWork
)

$ErrorActionPreference = 'Stop'
$script:Root = Split-Path -Parent $PSScriptRoot
$script:BaseUrl = $BaseUrl.TrimEnd('/')
$script:Token = ''
$script:BuildId = ''
$script:Version = ''
$script:Project = $Project.ToUpperInvariant()

function Write-Step {
  param([string]$Text)
  Write-Host ''
  Write-Host ('== ' + $Text) -ForegroundColor Cyan
}

function Write-Ok {
  param([string]$Text)
  Write-Host ('   [OK] ' + $Text) -ForegroundColor Green
}

function Write-Warn {
  param([string]$Text)
  Write-Host ('   [注意] ' + $Text) -ForegroundColor Yellow
}

function Fail {
  param([string]$Message, [string[]]$Fixes = @())
  Write-Host ''
  Write-Host ('[失败] ' + $Message) -ForegroundColor Red
  foreach ($fix in $Fixes) {
    if ($fix) { Write-Host ('       修正：' + $fix) -ForegroundColor Yellow }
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
    [int]$TimeoutSec = 60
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

# ------------------------------------------------------------------ DB / Python
function Find-Python {
  $py = Get-Command python -ErrorAction SilentlyContinue
  if ($py) { return $py.Source }
  $py3 = Get-Command python3 -ErrorAction SilentlyContinue
  if ($py3) { return $py3.Source }
  return ''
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

# ------------------------------------------------------------------ 通用
function Get-AllPages {
  param([string]$PathBase, [string]$ItemsKey = 'items')
  $items = @()
  $cursor = ''
  for ($page = 0; $page -lt 200; $page++) {
    $sep = if ($PathBase.Contains('?')) { '&' } else { '?' }
    $path = $PathBase + $sep + 'limit=200'
    if ($cursor) { $path += '&cursor=' + [uri]::EscapeDataString($cursor) }
    $resp = Invoke-Api -Method 'GET' -Path $path -Token $script:Token
    if ($resp.Status -ne 200 -or -not $resp.Body -or $resp.Body.ok -ne $true) {
      Fail ('读取列表失败：' + $PathBase + '（HTTP ' + $resp.Status + '）：' + (Get-ErrorText $resp))
    }
    $pageItems = @($resp.Body.$ItemsKey)
    if ($null -eq $resp.Body.$ItemsKey -and $resp.Body.data) {
      $pageItems = @($resp.Body.data.$ItemsKey)
    }
    foreach ($item in $pageItems) { if ($null -ne $item) { $items += $item } }
    $next = ''
    if ($resp.Body.next_cursor) { $next = [string]$resp.Body.next_cursor }
    elseif ($resp.Body.data -and $resp.Body.data.next_cursor) {
      $next = [string]$resp.Body.data.next_cursor
    }
    if (-not $next) { break }
    if ($next -eq $cursor) { break }
    $cursor = $next
  }
  return $items
}

function Write-Utf8Text {
  param([string]$Path, [string]$Text, [switch]$NoBom)
  if ($NoBom) {
    $encoding = New-Object System.Text.UTF8Encoding($false)
  } else {
    $encoding = New-Object System.Text.UTF8Encoding($true)
  }
  [System.IO.File]::WriteAllText($Path, $Text, $encoding)
}

function Write-CsvFile {
  param([string]$Path, [string[]]$Headers, [object[]]$Rows)
  if (-not $Rows -or $Rows.Count -eq 0) {
    Write-Utf8Text -Path $Path -Text (($Headers -join ',') + "`r`n")
    return
  }
  $Rows | Select-Object -Property $Headers | Export-Csv -Path $Path -NoTypeInformation -Encoding UTF8
}

# ------------------------------------------------------------------ 主流程
$script:Project = $Project.ToUpperInvariant()
if ($script:Project -notmatch '^[A-Z][A-Z0-9_-]{1,15}$') {
  Fail ('项目 ID 不合法：' + $Project) @('示例：CUST01；必须匹配 ^[A-Z][A-Z0-9_-]{1,15}$')
}

$outRoot = Resolve-RepoPath $Out
$stamp = (Get-Date).ToString('yyyyMMdd-HHmmss')
$work = Join-Path $outRoot ('.work-' + $script:Project + '-' + $stamp)
$zipPath = Join-Path $outRoot ($script:Project + '-handoff-' + $stamp + '.zip')
if (-not (Test-Path -LiteralPath $outRoot)) {
  New-Item -ItemType Directory -Force -Path $outRoot | Out-Null
}
if (-not (Test-Path -LiteralPath $work)) {
  New-Item -ItemType Directory -Force -Path $work | Out-Null
}

Write-Host ''
Write-Host '============================================================' -ForegroundColor DarkCyan
Write-Host ' AcceptanceHub 交付资料导出' -ForegroundColor White
Write-Host '============================================================' -ForegroundColor DarkCyan
Write-Host (' 项目    : ' + $script:Project)
Write-Host (' 平台    : ' + $script:BaseUrl)
Write-Host (' 输出    : ' + $zipPath)

# 1) 登录
Write-Step '1/6 登录并确认平台版本'
$health = Invoke-Api -Method 'GET' -Path '/api/v1/health'
if ($health.Status -ne 200 -or -not $health.Body -or $health.Body.ok -ne $true) {
  Fail '平台健康检查未通过' @(
    '确认后端已启动：.\scripts\start-all.ps1',
    '确认 -BaseUrl 与端口正确（默认 http://127.0.0.1:18124）'
  )
}
$script:BuildId = [string]$health.Body.data.build_id
$script:Version = [string]$health.Body.data.version

$login = Invoke-Api -Method 'POST' -Path '/api/v1/auth/login' -Body @{
  name = $AdminUser
  pass = $AdminPass
}
if ($login.Status -ne 200 -or -not $login.Body -or $login.Body.ok -ne $true) {
  Fail ('admin 登录失败（HTTP ' + $login.Status + '）：' + (Get-ErrorText $login)) @(
    '确认 -AdminUser / -AdminPass（默认 admin / 293930）',
    '账号连续失败 5 次会锁定 15 分钟'
  )
}
$script:Token = [string]$login.Body.data.token
Write-Ok ('admin 登录成功 · build_id=' + $script:BuildId + ' · version=' + $script:Version)

# 2) 项目
Write-Step '2/6 读取项目、成员、候选版本'
$projectResp = Invoke-Api -Method 'GET' -Path ('/api/v1/projects/' + [uri]::EscapeDataString($script:Project)) -Token $script:Token
$projectData = Assert-ApiOk $projectResp ('读取项目 ' + $script:Project)
$members = @()
$membersResp = Invoke-Api -Method 'GET' -Path ('/api/v1/projects/' + [uri]::EscapeDataString($script:Project) + '/members') -Token $script:Token
if ($membersResp.Status -eq 200 -and $membersResp.Body -and $membersResp.Body.ok -eq $true) {
  $members = @($membersResp.Body.data.items)
}
$candidates = @()
$candResp = Invoke-Api -Method 'GET' -Path ('/api/v1/candidates?project=' + [uri]::EscapeDataString($script:Project)) -Token $script:Token
if ($candResp.Status -eq 200 -and $candResp.Body -and $candResp.Body.ok -eq $true) {
  $candidates = @($candResp.Body.data.items)
}
Write-Ok ('项目：' + [string]$projectData.name + '（成员 ' + $members.Count + '，候选 ' + $candidates.Count + '）')

# 3) 工单
Write-Step '3/6 读取工单并补全提交/复验摘要'
$orderSummaries = @(Get-AllPages -PathBase ('/api/v1/orders?project=' + [uri]::EscapeDataString($script:Project)) -ItemsKey 'items')
$orderRows = @()
$orderDetails = @{}
foreach ($o in $orderSummaries) {
  $oid = [string]$o.id
  $detailResp = Invoke-Api -Method 'GET' -Path ('/api/v1/orders/' + [uri]::EscapeDataString($oid)) -Token $script:Token
  $detail = $null
  if ($detailResp.Status -eq 200 -and $detailResp.Body -and $detailResp.Body.ok -eq $true) {
    $detail = $detailResp.Body.data
    $orderDetails[$oid] = $detail
  }

  $submits = @()
  $verifies = @()
  if ($detail) {
    $submits = @($detail.submits)
    $verifies = @($detail.verifies)
  }
  $lastSubmit = $null
  if ($submits.Count -gt 0) { $lastSubmit = $submits[$submits.Count - 1] }
  $lastVerify = $null
  if ($verifies.Count -gt 0) { $lastVerify = $verifies[$verifies.Count - 1] }

  $orderRows += [pscustomobject][ordered]@{
    id             = $oid
    project        = $script:Project
    title          = [string]$o.title
    severity       = [string]$o.severity
    module         = [string]$o.module
    assignee_role  = [string]$o.assignee_role
    status         = [string]$o.status
    blocking       = [string]$o.blocking
    created_at     = [string]$o.created_at
    ack_by         = [string]$o.ack_by
    ack_at         = [string]$o.ack_at
    submit_count   = $submits.Count
    last_submit_at = $(if ($lastSubmit) { [string]$lastSubmit.at } else { '' })
    last_submit_by = $(if ($lastSubmit) { [string]$lastSubmit.by } else { '' })
    evidence_sha   = $(if ($lastSubmit) { [string]$lastSubmit.evidence_sha } else { '' })
    verify_result  = $(if ($lastVerify) { [string]$lastVerify.result } else { '' })
    verify_at      = $(if ($lastVerify) { [string]$lastVerify.at } else { '' })
    verify_by      = $(if ($lastVerify) { [string]$lastVerify.by } else { '' })
  }
}
$orderHeaders = @(
  'id', 'project', 'title', 'severity', 'module', 'assignee_role', 'status', 'blocking',
  'created_at', 'ack_by', 'ack_at', 'submit_count', 'last_submit_at', 'last_submit_by',
  'evidence_sha', 'verify_result', 'verify_at', 'verify_by'
)
Write-Ok ('工单 ' + $orderRows.Count + ' 条（含提交/复验摘要）')

# 4) 证据（审计事件枚举 + /verify 复算）
Write-Step '4/6 枚举证据并逐条复算 SHA256'
$evidenceRecords = @{}
$auditWarning = ''
try {
  $auditEvidence = @(Get-AllPages -PathBase ('/api/v1/audit?action=' + [uri]::EscapeDataString('evidence.uploaded')) -ItemsKey 'items')
  foreach ($ev in $auditEvidence) {
    $detailObj = $ev.detail
    if ($detailObj -is [string]) { $detailObj = ConvertFrom-JsonSafe $detailObj }
    if (-not $detailObj) { continue }
    $payload = $detailObj.payload
    if (-not $payload) { continue }
    $proj = [string]$payload.project
    if ($proj -ne $script:Project) { continue }
    $eid = [string]$payload.evidence_id
    if (-not $eid) { continue }
    if (-not $evidenceRecords.ContainsKey($eid)) {
      $evidenceRecords[$eid] = [pscustomobject]@{
        EvidenceId = $eid
        Sha256     = [string]$payload.sha256
        Size       = [string]$payload.bytes
        OrigName   = [string]$payload.orig_name
        Candidate  = [string]$payload.candidate
        Target     = [string]$payload.target
        Role       = [string]$ev.role
        At         = [string]$ev.at
        Note       = 'audit:evidence.uploaded'
      }
    }
  }
} catch {
  $auditWarning = '审计事件枚举失败：' + $_.Exception.Message
  Write-Warn $auditWarning
}

# 兜底：工单 submits 里引用的证据
foreach ($oid in $orderDetails.Keys) {
  $detail = $orderDetails[$oid]
  foreach ($s in @($detail.submits)) {
    $eid = [string]$s.evidence_id
    if (-not $eid -and $s.evidence_sha) { $eid = '' }
    if ($eid -and -not $evidenceRecords.ContainsKey($eid)) {
      $evidenceRecords[$eid] = [pscustomobject]@{
        EvidenceId = $eid
        Sha256     = [string]$s.evidence_sha
        Size       = ''
        OrigName   = ''
        Candidate  = [string]$detail.candidate
        Target     = $oid
        Role       = [string]$s.by
        At         = [string]$s.at
        Note       = 'order submit 引用'
      }
    }
  }
}

$evidenceRows = @()
foreach ($key in ($evidenceRecords.Keys | Sort-Object)) {
  $rec = $evidenceRecords[$key]
  $metaResp = Invoke-Api -Method 'GET' -Path ('/api/v1/evidence/' + [uri]::EscapeDataString($key)) -Token $script:Token
  $verifyState = '未复算'
  $computed = ''
  $blobExists = ''
  $size = $rec.Size
  $sha = $rec.Sha256
  $mime = ''
  $orig = $rec.OrigName
  $candidate = $rec.Candidate
  $target = $rec.Target
  $role = $rec.Role
  $at = $rec.At

  if ($metaResp.Status -eq 200 -and $metaResp.Body -and $metaResp.Body.ok -eq $true) {
    $m = $metaResp.Body.data
    $sha = [string]$m.sha256
    if ($m.size) { $size = [string]$m.size }
    $mime = [string]$m.mime
    if ($m.orig_name) { $orig = [string]$m.orig_name }
    if ($m.candidate) { $candidate = [string]$m.candidate }
    if ($m.target) { $target = [string]$m.target }
    if ($m.role) { $role = [string]$m.role }
    if ($m.at) { $at = [string]$m.at }
    if ($m.blob_exists -ne $null) { $blobExists = [string]$m.blob_exists }
  } else {
    $verifyState = '元数据读取失败 HTTP ' + $metaResp.Status
  }

  $verifyResp = Invoke-Api -Method 'GET' -Path ('/api/v1/evidence/' + [uri]::EscapeDataString($key) + '/verify') -Token $script:Token
  if ($verifyResp.Status -eq 200 -and $verifyResp.Body -and $verifyResp.Body.ok -eq $true) {
    $v = $verifyResp.Body.data
    $computed = [string]$v.computed_sha256
    if ($v.match -eq $true) {
      $verifyState = 'MATCH'
    } elseif ($v.match -eq $false) {
      $verifyState = 'MISMATCH'
    } else {
      $verifyState = 'UNKNOWN'
    }
  } else {
    $verifyState = '复算失败 HTTP ' + $verifyResp.Status + '：' + (Get-ErrorText $verifyResp)
  }

  $evidenceRows += [pscustomobject][ordered]@{
    evidence_id     = $key
    sha256          = $sha
    size_bytes      = $size
    mime            = $mime
    orig_name       = $orig
    candidate       = $candidate
    target          = $target
    source_role     = $role
    uploaded_at     = $at
    blob_exists     = $blobExists
    verify_match    = $(if ($verifyState -eq 'MATCH') { 'true' } elseif ($verifyState -eq 'MISMATCH') { 'false' } else { '' })
    computed_sha256 = $computed
    verify_status   = $verifyState
    note            = $rec.Note
  }
}
$evidenceHeaders = @(
  'evidence_id', 'sha256', 'size_bytes', 'mime', 'orig_name', 'candidate', 'target',
  'source_role', 'uploaded_at', 'blob_exists', 'verify_match', 'computed_sha256',
  'verify_status', 'note'
)
Write-Ok ('证据 ' + $evidenceRows.Count + ' 条（MATCH ' + @($evidenceRows | Where-Object { $_.verify_status -eq 'MATCH' }).Count + ' 条）')
if ($auditWarning) { Write-Warn $auditWarning }

# 5) 审计摘要
Write-Step '5/6 审计链复核（HTTP + 本地 verify-audit.py）'
$auditVerifyResp = Invoke-Api -Method 'GET' -Path '/api/v1/audit/verify' -Token $script:Token
$auditVerify = $null
if ($auditVerifyResp.Status -eq 200 -and $auditVerifyResp.Body -and $auditVerifyResp.Body.ok -eq $true) {
  $auditVerify = $auditVerifyResp.Body.data
} else {
  Write-Warn ('HTTP /audit/verify 失败（HTTP ' + $auditVerifyResp.Status + '）：' + (Get-ErrorText $auditVerifyResp))
}
$auditTotal = ''
$auditResp = Invoke-Api -Method 'GET' -Path '/api/v1/audit?limit=1' -Token $script:Token
if ($auditResp.Status -eq 200 -and $auditResp.Body -and $auditResp.Body.ok -eq $true) {
  $auditTotal = [string]$auditResp.Body.total
}

$db = Resolve-DbPath
$python = Find-Python
$scriptResult = $null
$scriptExit = ''
$scriptOutput = ''
if ($db -and (Test-Path -LiteralPath $db) -and $python) {
  try {
    $verifyScript = Join-Path $script:Root 'scripts\verify-audit.py'
    $rawOut = & $python $verifyScript '--db' $db '--json' 2>&1
    $scriptExit = [string]$LASTEXITCODE
    $scriptOutput = (($rawOut | Out-String).Trim())
    $scriptResult = ConvertFrom-JsonSafe $scriptOutput
  } catch {
    $scriptExit = 'error'
    $scriptOutput = $_.Exception.Message
  }
} else {
  if (-not $db) { Write-Warn '未找到数据库文件（可用 -DbPath 指定），跳过本地 verify-audit.py。' }
  elseif (-not $python) { Write-Warn '未找到 python，跳过本地 verify-audit.py。' }
  else { Write-Warn ('数据库不存在：' + $db + '，跳过本地 verify-audit.py。') }
}

# 6) 写四个文件 + 打包
Write-Step '6/6 写文件并打包'

# 6.1 项目信息.json
$projectInfo = [ordered]@{
  schema      = 'accepthub.handoff.v1'
  exported_at = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
  platform    = [ordered]@{
    base_url = $script:BaseUrl
    version  = $script:Version
    build_id = $script:BuildId
  }
  project     = $projectData
  members     = $members
  candidates  = $candidates
  statistics  = [ordered]@{
    orders        = $orderRows.Count
    evidence      = $evidenceRows.Count
    audit_events  = $auditTotal
    audit_chain_ok = $(if ($auditVerify) { [string]$auditVerify.ok } else { '' })
    audit_tail_hash = $(if ($auditVerify) { [string]$auditVerify.tail_hash } else { '' })
  }
}
$projectInfoPath = Join-Path $work '项目信息.json'
$jsonText = ConvertTo-Json -InputObject $projectInfo -Depth 20
Write-Utf8Text -Path $projectInfoPath -Text $jsonText -NoBom

# 6.2 工单列表.csv
$ordersPath = Join-Path $work '工单列表.csv'
Write-CsvFile -Path $ordersPath -Headers $orderHeaders -Rows $orderRows

# 6.3 证据清单.csv
$evidencePath = Join-Path $work '证据清单.csv'
Write-CsvFile -Path $evidencePath -Headers $evidenceHeaders -Rows $evidenceRows

# 6.4 审计摘要.txt
$auditLines = New-Object System.Collections.Generic.List[string]
$auditLines.Add('AcceptanceHub 审计摘要')
$auditLines.Add('================================================================')
$auditLines.Add('项目        : ' + $script:Project)
$auditLines.Add('导出时间    : ' + (Get-Date).ToString('yyyy-MM-dd HH:mm:ss'))
$auditLines.Add('平台        : ' + $script:BaseUrl + '（version=' + $script:Version + '，build_id=' + $script:BuildId + '）')
$auditLines.Add('')
$auditLines.Add('一、HTTP /api/v1/audit/verify 结果（全链，非项目局部）')
$auditLines.Add('----------------------------------------------------------------')
if ($auditVerify) {
  $auditLines.Add('事件数      : ' + [string]$auditVerify.events)
  $auditLines.Add('尾哈希      : ' + [string]$auditVerify.tail_hash)
  $auditLines.Add('链路结论    : ' + $(if ($auditVerify.ok -eq $true) { 'OK（无断裂）' } else { 'BROKEN（有断裂/异常）' }))
  $auditLines.Add('首个断裂点  : ' + $(if ($auditVerify.broken_at) { [string]$auditVerify.broken_at } else { '无' }))
  $auditLines.Add('问题总数    : ' + [string]$auditVerify.problems_total)
  foreach ($p in @($auditVerify.problems)) {
    if ($p) { $auditLines.Add('  - ' + [string]$p) }
  }
} else {
  $auditLines.Add('未取得 HTTP 复核结果（见上方告警）。')
}
$auditLines.Add('')
$auditLines.Add('二、审计事件总数（GET /api/v1/audit?limit=1 的 total）')
$auditLines.Add('----------------------------------------------------------------')
$auditLines.Add('total       : ' + $(if ($auditTotal) { $auditTotal } else { '未取得' }))
$auditLines.Add('')
$auditLines.Add('三、本地 scripts/verify-audit.py 结果（独立交叉验证）')
$auditLines.Add('----------------------------------------------------------------')
$auditLines.Add('数据库      : ' + $(if ($db) { $db } else { '未指定/未找到' }))
if ($scriptResult) {
  $auditLines.Add('退出码      : ' + $scriptExit + $(if ($scriptExit -eq '0') { '（PASSED）' } else { '（FAILED）' }))
  $auditLines.Add('事件数      : ' + [string]$scriptResult.events)
  $auditLines.Add('尾哈希      : ' + [string]$scriptResult.tail_hash)
  $auditLines.Add('链路结论    : ' + $(if ($scriptResult.ok -eq $true) { 'AUDIT CHAIN OK' } else { 'AUDIT CHAIN BROKEN' }))
  foreach ($p in @($scriptResult.problems)) {
    if ($p) { $auditLines.Add('  - ' + [string]$p) }
  }
} elseif ($scriptOutput) {
  $auditLines.Add('退出码      : ' + $scriptExit)
  $auditLines.Add('输出        : ' + $scriptOutput)
} else {
  $auditLines.Add('未运行（未找到数据库或 python；不影响 HTTP 侧结论）。')
}
$auditLines.Add('')
$auditLines.Add('四、判读说明')
$auditLines.Add('----------------------------------------------------------------')
$auditLines.Add('* 审计链是 append-only 哈希链：任一条被改、prev_hash 断开、seq 不连续都会报 BROKEN。')
$auditLines.Add('* 链 OK 只证明“审计记录未被篡改/未丢失”，不证明业务结论正确；结论仍以证据与复核为准。')
$auditLines.Add('* 证据清单的 verify_match 由服务端重新读取 blob 并复算 SHA256 得出。')
$auditLines.Add('* 导出过程本身会调用多次 API，每次请求都会追加一条 api.request 审计；因此 HTTP 复核事件数、')
$auditLines.Add('  total 与本地脚本事件数可能相差若干条，这是正常现象，不代表审计链断裂。')
$auditLines.Add('* 未验证项必须单列，不得计入“通过”。')
$auditLines.Add('================================================================')
$auditPath = Join-Path $work '审计摘要.txt'
Write-Utf8Text -Path $auditPath -Text ($auditLines -join "`r`n")

# 6.5 只读账号说明.md
$readonlyName = $ReadonlyUser
if (-not $readonlyName) { $readonlyName = '（由开通方在交付卡中提供）' }
$md = @()
$md += '# 只读账号说明（client 角色）'
$md += ''
$md += '> 本文件随交付资料一起提供；**不包含任何口令或令牌**。'
$md += ''
$md += '## 一、账号与入口'
$md += ''
$md += '| 项 | 值 |'
$md += '|---|---|'
$md += '| 项目 | `' + $script:Project + '` |'
$md += '| 平台网页 | ' + $script:BaseUrl + '/#/login |'
$md += '| 只读账号 | `' + $readonlyName + '`（client 角色） |'
$md += '| 初始密码 | 见开通交付卡（仅打印一次，请首登改密） |'
$md += ''
$md += '## 二、能看什么'
$md += ''
$md += '- 项目列表、项目详情、候选版本、工单状态与历史。'
$md += '- 证据元数据与证据原文（需登录，按项目边界）。'
$md += '- 复核记录、签字记录、验收报告/一页纸报告页面（页面含演示数据，正式结论以本导出资料与人工签署文件为准）。'
$md += '- 导出的交付资料（由验收方用 `scripts/export-handoff.ps1` 生成）。'
$md += ''
$md += '## 三、不能做什么'
$md += ''
$md += '- 不能新建/修改项目、候选、工单、证据、复核、签字（写操作一律 403）。'
$md += '- **不能查看审计日志**（`/api/v1/audit*` 对 client 返回 403），审计摘要由验收方导出提供。'
$md += '- 不能签字、不能改结论、不能关单。'
$md += ''
$md += '## 四、登录与查看'
$md += ''
$md += '1. 打开 `' + $script:BaseUrl + '/#/login`。'
$md += '2. 输入只读账号与初始密码；首次登录后到“设置与权限”改密。'
$md += '3. 进入“项目与候选版本”，选择 `' + $script:Project + '` 查看进度。'
$md += '4. 需要下载证据时，在证据详情中下载；链接需要登录态，不能转发给未登录的人。'
$md += ''
$md += '## 五、安全'
$md += ''
$md += '- 只读账号也不得多人共用；一人一号，审计才能归因。'
$md += '- 不要把密码、令牌写进工单、证据、聊天记录或截图。'
$md += '- 项目结束或人员变动时，由平台管理员禁用账号并撤销令牌。'
$md += ''
$md += '---'
$md += ''
$md += '*导出时间：' + (Get-Date).ToString('yyyy-MM-dd HH:mm:ss') + '；项目：' + $script:Project + '*'
$readonlyPath = Join-Path $work '只读账号说明.md'
Write-Utf8Text -Path $readonlyPath -Text ($md -join "`r`n")

# 6.6 打包
if (Test-Path -LiteralPath $zipPath) { Remove-Item -LiteralPath $zipPath -Force }
try {
  Compress-Archive -Path (Join-Path $work '*') -DestinationPath $zipPath -CompressionLevel Optimal -Force
} catch {
  Fail ('打包失败：' + $_.Exception.Message) @('确认 Out 目录可写、磁盘空间充足')
}
if (-not (Test-Path -LiteralPath $zipPath)) {
  Fail '打包后未找到 zip 文件'
}

# 6.7 列出 zip 内容
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [System.IO.Compression.ZipFile]::OpenRead($zipPath)
$entries = @()
try {
  foreach ($entry in $zip.Entries) {
    $entries += [pscustomobject]@{
      Name         = $entry.FullName
      SizeBytes    = $entry.Length
      Compressed   = $entry.CompressedLength
    }
  }
} finally {
  $zip.Dispose()
}

Write-Host ''
Write-Host '------------------------------------------------------------' -ForegroundColor DarkCyan
Write-Host (' zip：' + $zipPath) -ForegroundColor White
Write-Host (' 大小：' + [math]::Round((Get-Item -LiteralPath $zipPath).Length / 1KB, 1) + ' KB') -ForegroundColor White
Write-Host ' 内部文件：' -ForegroundColor White
foreach ($e in $entries) {
  Write-Host ('   - ' + $e.Name + '（' + $e.SizeBytes + ' 字节）')
}
Write-Host '------------------------------------------------------------' -ForegroundColor DarkCyan

if (-not $KeepWork) {
  Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
} else {
  Write-Warn ('保留临时目录：' + $work)
}

Write-Host ''
Write-Ok ('交付资料已导出：' + $zipPath)
Write-Host ('   复现：.\scripts\export-handoff.ps1 -Project ' + $script:Project + ' -Out ' + $Out) -ForegroundColor DarkGray
exit 0
