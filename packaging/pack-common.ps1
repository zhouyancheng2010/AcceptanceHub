#requires -Version 5.1
<#
.SYNOPSIS
  打包脚本共用的上下文/校验/命名/摘要工具。

.DESCRIPTION
  所有 pack-*.ps1 都以本文件为唯一入口读取构建信息，保证：
    1 BUILD_ID 只从 artifacts/build/build.json 读（由 scripts/build-all.ps1 产出）；
    2 打包前校验「exe 自报的 build_id / dist 里的 build_id / build.json」三者一致
      —— 混配的构建不允许进入安装包（对应 DEP-B42：前后端必须同 BUILD_ID）；
    3 产物命名统一为 <Product>-<Version>-<BuildId>-<suffix>；
    4 SHA256SUMS.txt 统一为 `sha256  filename`（小写十六进制 + 两个空格）。

  约定：本文件不写任何盘符绝对路径，仓库根一律由 $PSScriptRoot 推导。
#>

Set-StrictMode -Version 2.0

$script:ProductName = 'AcceptanceHub'

function Get-RepoRoot {
  # packaging/pack-common.ps1 -> packaging -> 仓库根
  $here = $PSScriptRoot
  if (-not $here) { $here = Split-Path -Parent $MyInvocation.MyCommand.Path }
  return (Split-Path -Parent $here)
}

function Write-PackStep([string]$Message) {
  Write-Host ""
  Write-Host "== $Message" -ForegroundColor Cyan
}

function Write-PackOk([string]$Message) {
  Write-Host "   [ok] $Message" -ForegroundColor Green
}

function Write-PackInfo([string]$Message) {
  Write-Host "   $Message" -ForegroundColor Gray
}

function Write-PackWarn([string]$Message) {
  Write-Host "   [warn] $Message" -ForegroundColor Yellow
}

function Write-PackFail([string]$Message) {
  Write-Host "   [fail] $Message" -ForegroundColor Red
}

function Get-Sha256([string]$Path) {
  if (-not (Test-Path -LiteralPath $Path)) { throw "文件不存在：$Path" }
  return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Format-Bytes([int64]$Bytes) {
  if ($Bytes -ge 1GB) { return ('{0:N2} GB' -f ($Bytes / 1GB)) }
  if ($Bytes -ge 1MB) { return ('{0:N2} MB' -f ($Bytes / 1MB)) }
  if ($Bytes -ge 1KB) { return ('{0:N1} KB' -f ($Bytes / 1KB)) }
  return "$Bytes B"
}

function Read-BuildJson([string]$Root) {
  # 默认读 artifacts/build/build.json；发布冻结时可把 $env:AH_BUILD_JSON 指向
  # 该次发布的快照记录（例如 artifacts/build/release-<build_id>.json），
  # 避免打包过程中别人重跑 build-all 改写 build.json 导致产物混配。
  $path = Join-Path $Root 'artifacts/build/build.json'
  if ($env:AH_BUILD_JSON) {
    $path = if ([System.IO.Path]::IsPathRooted($env:AH_BUILD_JSON)) { $env:AH_BUILD_JSON }
            else { Join-Path $Root $env:AH_BUILD_JSON }
  }
  if (-not (Test-Path -LiteralPath $path)) {
    throw "缺少 artifacts/build/build.json。请先运行：.\scripts\build-all.ps1（前后端必须同一次构建）。当前查找路径：$path"
  }
  try {
    return (Get-Content -LiteralPath $path -Raw -Encoding UTF8 | ConvertFrom-Json)
  } catch {
    throw "artifacts/build/build.json 解析失败：$($_.Exception.Message)。请重跑 .\scripts\build-all.ps1"
  }
}

function Get-ExeBuildInfo([string]$ExePath) {
  if (-not (Test-Path -LiteralPath $ExePath)) { throw "找不到后端可执行文件：$ExePath" }
  $lines = & $ExePath --build-info 2>&1
  $exit = $LASTEXITCODE
  if ($exit -ne 0) { throw "$ExePath --build-info 退出码 $exit：$($lines | Out-String)" }
  $text = ($lines | Out-String).Trim()
  try { return ($text | ConvertFrom-Json) } catch { throw "无法解析 --build-info 输出：$text" }
}

<#
  读取并校验打包上下文。任何不一致都直接 throw（不允许把混配构建打成安装包）。
#>
function Get-PackContext {
  param(
    [string]$Version = '',
    [switch]$SkipHashCheck
  )

  $root = Get-RepoRoot
  $build = Read-BuildJson $root

  $buildId = ([string]$build.build_id).Trim()
  if (-not $buildId) { throw "build.json 里没有 build_id，请重跑 .\scripts\build-all.ps1" }
  if ($buildId -notmatch '^[A-Za-z0-9._-]+$') {
    throw "build_id '$buildId' 含不能用于文件名的字符（只允许字母/数字/._-）。请用 -BuildId 重建。"
  }

  $exe = Join-Path $root 'server\build\accepthub-server.exe'
  # build.json 若记录了产物路径（例如发布构建放在隔离目录），以记录为准
  if ($build.backend -and $build.backend.artifact) {
    $candidate = Join-Path $root ([string]$build.backend.artifact).Replace('/', '\')
    if (Test-Path -LiteralPath $candidate) { $exe = $candidate }
  }
  $info = Get-ExeBuildInfo $exe
  $exeBuildId = ([string]$info.build_id).Trim()
  if ($exeBuildId -ne $buildId) {
    throw @"
构建不一致（DEP-B42）：build.json 的 build_id=$buildId，而 exe 自报 build_id=$exeBuildId。
  exe 被单独重建过，或 build.json 是旧的。修法：
    .\scripts\build-all.ps1
  该脚本会用同一个 BUILD_ID 重建前后端并重写 build.json。
"@
  }

  $exeVersion = ([string]$info.version).Trim()
  if (-not $Version) {
    $Version = $exeVersion
  } elseif ($Version -ne $exeVersion) {
    throw "版本不一致：-Version $Version 与后端自报 $exeVersion 不同。安装包版本必须等于二进制版本。"
  }

  $exeSha = Get-Sha256 $exe
  $recordedSha = ''
  if ($build.backend -and $build.backend.sha256) { $recordedSha = ([string]$build.backend.sha256).ToLowerInvariant() }
  if (-not $SkipHashCheck -and $recordedSha -and $recordedSha -ne $exeSha) {
    throw @"
exe 与 build.json 记录的哈希不一致（记录 $recordedSha / 实际 $exeSha）。
  说明 exe 在 build.json 之后被重建过，两端可能已混配。修法：
    .\scripts\build-all.ps1
  （仅本地排障可加 -SkipHashCheck，但产出的包不得对外交付。）
"@
  }

  $dist = Join-Path $root 'web\dist'
  if ($build.frontend -and $build.frontend.dist) {
    $candidate = Join-Path $root ([string]$build.frontend.dist).Replace('/', '\')
    if (Test-Path -LiteralPath $candidate) { $dist = $candidate }
  }
  $indexHtml = Join-Path $dist 'index.html'
  if (-not (Test-Path -LiteralPath $indexHtml)) {
    throw "缺少 $dist\index.html。请先运行 .\scripts\build-all.ps1 构建前端。"
  }

  # 入口 chunk：优先按 index.html 里的 script src 取（vite 会把多个 chunk 命名成 index-*.js，
  # 不能按名字猜），取不到再退回最大的 index-*.js。
  $entryJs = $null
  $html = Get-Content -LiteralPath $indexHtml -Raw
  $m = [regex]::Match($html, 'src="(/assets/[^"]+\.js)"')
  if ($m.Success) {
    $candidate = Join-Path $dist ($m.Groups[1].Value.TrimStart('/').Replace('/', '\'))
    if (Test-Path -LiteralPath $candidate) { $entryJs = Get-Item -LiteralPath $candidate }
  }
  if (-not $entryJs -and $build.frontend -and $build.frontend.artifact) {
    $candidate = Join-Path $root ([string]$build.frontend.artifact).Replace('/', '\')
    if (Test-Path -LiteralPath $candidate) { $entryJs = Get-Item -LiteralPath $candidate }
  }
  if (-not $entryJs) {
    $entryJs = Get-ChildItem -LiteralPath (Join-Path $dist 'assets') -Filter 'index-*.js' -File -ErrorAction SilentlyContinue |
      Sort-Object Length -Descending | Select-Object -First 1
  }
  if (-not $entryJs) { throw "$dist\assets 下找不到入口 JS：前端产物不完整，请重跑 .\scripts\build-all.ps1" }

  # 前端产物里必须真的写进了同一个 BUILD_ID（vite define __BUILD_ID__ / VITE_BUILD_ID）
  $hit = Select-String -LiteralPath $entryJs.FullName -Pattern ([regex]::Escape($buildId)) -SimpleMatch -Quiet
  if (-not $hit) {
    throw "前端产物 $($entryJs.Name) 里找不到 build_id=$buildId：前后端混配，拒绝打包。请重跑 .\scripts\build-all.ps1"
  }

  $dbDir = Join-Path $root 'db'
  $migrations = @(Get-ChildItem -LiteralPath $dbDir -Filter '*.sql' -File | Sort-Object Name)
  if ($migrations.Count -eq 0) { throw "db/ 下没有 *.sql 迁移脚本，拒绝打包" }

  $tag = "$Version-$buildId"
  return [pscustomobject]@{
    Root        = $root
    Version     = $Version
    BuildId     = $buildId
    Tag         = $tag
    BuildJson   = $build
    ExePath     = $exe
    ExeSha256   = $exeSha
    WebDist     = $dist
    WebIndexJs  = $entryJs.FullName
    DbDir       = $dbDir
    Migrations  = $migrations
    DistDir     = (Join-Path $root 'artifacts/dist')
    StageDir    = (Join-Path $root 'artifacts/packaging')
  }
}

function Get-ArtifactName {
  param(
    [Parameter(Mandatory = $true)]$Context,
    [Parameter(Mandatory = $true)][string]$Suffix
  )
  return ('{0}-{1}-{2}-{3}' -f $script:ProductName, $Context.Version, $Context.BuildId, $Suffix)
}

function Initialize-ArtifactDirs {
  param($Context)
  foreach ($dir in @($Context.DistDir, $Context.StageDir)) {
    if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Force -Path $dir | Out-Null }
  }
}

<#
  生成 SHA256SUMS.txt：每行 `sha256  filename`，按文件名排序。
#>
function New-Sha256Sums {
  param(
    [Parameter(Mandatory = $true)][string[]]$Files,
    [Parameter(Mandatory = $true)][string]$OutFile
  )
  $rows = New-Object System.Collections.Generic.List[object]
  foreach ($file in $Files) {
    if (-not (Test-Path -LiteralPath $file)) { throw "生成 SHA256SUMS 时文件不存在：$file" }
    $rows.Add([pscustomobject]@{
        Name = (Split-Path -Leaf $file)
        Hash = (Get-Sha256 $file)
        Size = (Get-Item -LiteralPath $file).Length
      })
  }
  $lines = $rows | Sort-Object Name | ForEach-Object { '{0}  {1}' -f $_.Hash, $_.Name }
  $dir = Split-Path -Parent $OutFile
  if ($dir -and -not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Force -Path $dir | Out-Null }
  # 无 BOM + LF：和 sha256sum -c 完全兼容（Windows 的 CRLF 也可，但统一 LF 更省心）
  [System.IO.File]::WriteAllText($OutFile, (($lines -join "`n") + "`n"), (New-Object System.Text.UTF8Encoding($false)))
  return $rows
}

function Get-FreeTcpPort {
  param(
    [int]$Start = 18080,
    [int]$End = 18199
  )
  for ($p = $Start; $p -le $End; $p++) {
    $listener = $null
    try {
      $listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, $p)
      $listener.Start()
      return $p
    } catch {
      continue
    } finally {
      if ($listener -ne $null) { $listener.Stop() }
    }
  }
  throw "在 $Start-$End 范围内找不到空闲端口"
}

function Wait-HttpOk {
  param(
    [Parameter(Mandatory = $true)][string]$Url,
    [int]$TimeoutSeconds = 60,
    [int]$StatusCode = 200
  )
  $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
  while ((Get-Date) -lt $deadline) {
    try {
      $resp = Invoke-WebRequest -Uri $Url -UseBasicParsing -TimeoutSec 3
      if ([int]$resp.StatusCode -eq $StatusCode) { return $resp }
    } catch { }
    Start-Sleep -Milliseconds 500
  }
  throw "等待 $Url 就绪超时（${TimeoutSeconds}s）"
}

function Get-StagePath {
  param($Context, [Parameter(Mandatory = $true)][string]$Name)
  $path = Join-Path $Context.StageDir $Name
  if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path -Recurse -Force }
  New-Item -ItemType Directory -Force -Path $path | Out-Null
  return $path
}

function Copy-Tree {
  param([string]$Source, [string]$Destination)
  if (-not (Test-Path -LiteralPath $Source)) { throw "复制源不存在：$Source" }
  New-Item -ItemType Directory -Force -Path $Destination | Out-Null
  Copy-Item -Path (Join-Path $Source '*') -Destination $Destination -Recurse -Force
}

<#
  PowerShell 5.1 读取无 BOM 的 UTF-8 .ps1 时会按 ANSI 解码（中文变乱码），
  所以脚本类文件一律补 BOM 后再进安装包。
#>
function Set-Utf8Bom {
  param([Parameter(Mandatory = $true)][string]$Path)
  $text = [System.IO.File]::ReadAllText($Path, [System.Text.Encoding]::UTF8)
  [System.IO.File]::WriteAllText($Path, $text, (New-Object System.Text.UTF8Encoding($true)))
}

# 已知 nginx for Windows 官方包的 SHA256（下载后校验，防中间人/残缺包）
$script:KnownNginxSha256 = @{
  '1.29.0' = 'fed5551ac776a9001eb26d43134695403d6703e9c3c85759c592aea4d223ef09'
}

function Resolve-NginxZip {
  param(
    [string]$NginxZip = '',
    [string]$NginxVersion = '1.29.0'
  )
  if ($NginxZip) {
    if (-not (Test-Path -LiteralPath $NginxZip)) { throw "-NginxZip 不存在：$NginxZip" }
    return (Resolve-Path -LiteralPath $NginxZip).Path
  }
  $cacheDir = Join-Path (Get-RepoRoot) 'artifacts/packaging'
  New-Item -ItemType Directory -Force -Path $cacheDir | Out-Null
  $target = Join-Path $cacheDir "nginx-$NginxVersion.zip"
  if (-not (Test-Path -LiteralPath $target)) {
    $url = "https://nginx.org/download/nginx-$NginxVersion.zip"
    Write-PackInfo "下载 nginx for Windows：$url"
    & curl.exe -fsSL --max-time 300 -o $target $url
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $target)) {
      throw "下载 nginx 失败。可手动下载 $url 放到 artifacts/packaging/nginx-$NginxVersion.zip，或加 -SkipNginx（便携版将没有前端托管）。"
    }
  }
  $expected = $script:KnownNginxSha256[$NginxVersion]
  $actual = Get-Sha256 $target
  if ($expected -and $expected -ne $actual) {
    throw "nginx-$NginxVersion.zip 校验失败（期望 $expected，实际 $actual）。请删除后重新下载。"
  }
  if (-not $expected) { Write-PackWarn "nginx $NginxVersion 没有内置校验值，记录实际 SHA256：$actual" }
  return $target
}

<#
  组装 Windows 运行负载（便携版 / NSIS / MSI 三处共用，保证三种形态内容一致）：
    accepthub-server.exe / db\*.sql / web\ / nginx\ / 启动.cmd / 启动.ps1 / 停止.cmd / 说明.txt
#>
function New-AppPayload {
  param(
    [Parameter(Mandatory = $true)]$Context,
    [Parameter(Mandatory = $true)][string]$StagePath,
    [string]$NginxZip = '',
    [string]$NginxVersion = '1.29.0',
    [switch]$SkipNginx
  )

  Copy-Item -LiteralPath $Context.ExePath -Destination (Join-Path $StagePath 'accepthub-server.exe')
  Copy-Tree -Source $Context.DbDir -Destination (Join-Path $StagePath 'db')
  Copy-Tree -Source $Context.WebDist -Destination (Join-Path $StagePath 'web')

  $launcherDir = Join-Path (Get-RepoRoot) 'packaging/portable'
  foreach ($name in @('启动.cmd', '启动.ps1', '停止.cmd', '说明.txt')) {
    Copy-Item -LiteralPath (Join-Path $launcherDir $name) -Destination (Join-Path $StagePath $name)
  }
  Set-Utf8Bom -Path (Join-Path $StagePath '启动.ps1')

  if (-not $SkipNginx) {
    $zip = Resolve-NginxZip -NginxZip $NginxZip -NginxVersion $NginxVersion
    $extract = Join-Path $Context.StageDir "nginx-extract-$NginxVersion"
    if (Test-Path -LiteralPath $extract) { Remove-Item -LiteralPath $extract -Recurse -Force }
    New-Item -ItemType Directory -Force -Path $extract | Out-Null
    Expand-Archive -LiteralPath $zip -DestinationPath $extract -Force
    $inner = Get-ChildItem -LiteralPath $extract -Directory | Select-Object -First 1
    if (-not $inner) { throw "nginx 压缩包结构异常（没有顶层目录）：$zip" }
    Copy-Tree -Source $inner.FullName -Destination (Join-Path $StagePath 'nginx')
    $mime = Join-Path $StagePath 'nginx/conf/mime.types'
    if (-not (Test-Path -LiteralPath $mime)) { throw "nginx 包缺少 conf/mime.types，拒绝打包" }
    Copy-Item -LiteralPath (Join-Path $launcherDir 'nginx.conf.template') `
      -Destination (Join-Path $StagePath 'nginx/conf/ah-nginx.conf.template')
    Write-PackOk "已内置 nginx $NginxVersion（$(Get-Sha256 $zip)）"
  } else {
    Write-PackWarn "已跳过 nginx：便携版只能直接访问后端 API，没有前端页面（仅用于排障）"
  }

  return $StagePath
}

function Update-DistSums {
  param([Parameter(Mandatory = $true)]$Context)
  # 只对「可交付产物」算校验和：排除 SHA256SUMS 自身、打包报告（.md）与 WiX 调试符号
  $files = @(Get-ChildItem -LiteralPath $Context.DistDir -File -ErrorAction SilentlyContinue |
    Where-Object { $_.Name -ne 'SHA256SUMS.txt' -and $_.Extension -ne '.md' -and $_.Extension -ne '.wixpdb' } |
    ForEach-Object { $_.FullName })
  if ($files.Count -eq 0) { return @() }
  return (New-Sha256Sums -Files $files -OutFile (Join-Path $Context.DistDir 'SHA256SUMS.txt'))
}

<#
  统一跑外部命令：回显命令行、捕获输出、失败即 throw（含最后 40 行输出）。
#>
function Invoke-Native {
  param(
    [Parameter(Mandatory = $true)][string]$FilePath,
    [string[]]$ArgumentList = @(),
    [string]$ErrorMessage = ''
  )
  $pretty = "$FilePath $($ArgumentList -join ' ')"
  Write-PackInfo "`$ $pretty"
  & $FilePath @ArgumentList 2>&1 | ForEach-Object { Write-Host "     $_" }
  $code = $LASTEXITCODE
  if ($code -ne 0) {
    if (-not $ErrorMessage) { $ErrorMessage = "命令失败（exit $code）：$pretty" }
    throw $ErrorMessage
  }
}
