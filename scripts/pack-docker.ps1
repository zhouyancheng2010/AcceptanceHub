#requires -Version 5.1
<#
.SYNOPSIS
  Docker 镜像 + 离线 tar.gz：单容器（nginx 8080 + 内置 sqlite 后端 18124）。
.DESCRIPTION
  1 用 artifacts/packaging/docker-context 作为干净构建上下文（不进 node_modules/artifacts）
  2 docker build：默认 --target final-built（stage1 node 构建前端）；
    若拉不到 node 镜像（离线/内网），自动降级 --target final-prebuilt，
    改用宿主用同一 BUILD_ID 构建的 dist（镜像内前端仍与后端同 BUILD_ID）
  3 docker run 冒烟：校验 /、/api/v1/health、build_id 与参数一致
  4 docker save → gzip 成 artifacts/dist/AcceptanceHub-<Version>-<BuildId>-docker-image.tar.gz
  任何一步失败都直接报错退出，并给出可复制的等价命令（不伪造 tar.gz）。
.EXAMPLE
  .\scripts\pack-docker.ps1
  .\scripts\pack-docker.ps1 -SkipSmokeTest
  .\scripts\pack-docker.ps1 -PrebuiltFrontend        # 强制离线路径（不拉 node 镜像）
#>
param(
  [string]$Version = '',
  [string]$ImageRepository = 'accepthub',
  [switch]$PrebuiltFrontend,
  [switch]$SkipSmokeTest,
  [switch]$SkipHashCheck
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\packaging\pack-common.ps1')

$ctx = Get-PackContext -Version $Version -SkipHashCheck:$SkipHashCheck
Initialize-ArtifactDirs -Context $ctx

# 与 docker CLI 交互时不要把 stderr 当终止性错误：docker 守护进程不可用会写 stderr，
# 在 'Stop' 下会直接终止脚本、丢失"未产出原因"。后续一律靠退出码/显式 throw 判断。
$ErrorActionPreference = 'Continue'

Write-PackStep "Docker 打包：$($ctx.Version) / $($ctx.BuildId)"

# ---------------- 0 Docker 可用性 ----------------
$docker = Get-Command docker -ErrorAction SilentlyContinue
if (-not $docker) {
  Write-PackFail '本机没有 docker CLI，Docker 形态未产出。'
  Write-Host @"
  补救（任选）：
    1) 安装 Docker Desktop 后重跑：  .\scripts\pack-docker.ps1
    2) 在任意有 Docker 的 Linux 机器上执行等价命令：
         mkdir -p artifacts/packaging/docker-context
         cp -r server db web artifacts/packaging/docker-context/
         mkdir -p artifacts/packaging/docker-context/packaging
         cp packaging/Dockerfile packaging/nginx-docker.conf packaging/docker-entrypoint.sh artifacts/packaging/docker-context/packaging/
         docker build -f packaging/Dockerfile --target final-built \
           --build-arg BUILD_ID=$($ctx.BuildId) --build-arg VERSION=$($ctx.Version) \
           -t ${ImageRepository}:$($ctx.Tag) artifacts/packaging/docker-context
         docker save ${ImageRepository}:$($ctx.Tag) | gzip > AcceptanceHub-$($ctx.Version)-$($ctx.BuildId)-docker-image.tar.gz
"@ -ForegroundColor Yellow
  exit 2
}

$serverVersion = (& docker version --format '{{.Server.Version}}' 2>&1 | Out-String).Trim()
if ($LASTEXITCODE -ne 0 -or -not $serverVersion) {
  Write-PackFail 'Docker 形态未产出，原因：docker CLI 在，但守护进程不可用（Docker Desktop 引擎没起来）。'
  Write-Host @"
  实测报错：$serverVersion

  补救：
    1) 打开 Docker Desktop，等状态变绿（或重启 Docker Desktop / 重启机器）后重跑：
         .\scripts\pack-docker.ps1
    2) 若本机 Docker 确实不可用，把仓库同步到有 Docker 的机器，执行：
         docker build -f packaging/Dockerfile --target final-built \
           --build-arg BUILD_ID=$($ctx.BuildId) --build-arg VERSION=$($ctx.Version) \
           -t ${ImageRepository}:$($ctx.Tag) artifacts/packaging/docker-context
         docker save ${ImageRepository}:$($ctx.Tag) | gzip > AcceptanceHub-$($ctx.Version)-$($ctx.BuildId)-docker-image.tar.gz
       （构建上下文准备步骤见 packaging/NAS部署步骤.md 与交付文档附录）
    3) 完全离线（拉不到 node:20-alpine 或 debian 包）时：在能联网的机器上先
         docker pull node:20-alpine debian:bookworm-slim
       并 `docker save` 这两个基础镜像带进离线环境 `docker load`，再构建。
"@ -ForegroundColor Yellow
  exit 2
}
Write-PackOk "Docker 守护进程可用（server $serverVersion）"

# ---------------- 1 干净构建上下文 ----------------
Write-PackStep '准备构建上下文（artifacts/packaging/docker-context）'
$contextDir = Get-StagePath -Context $ctx -Name 'docker-context'

Copy-Tree -Source (Join-Path $ctx.Root 'server') -Destination (Join-Path $contextDir 'server')
Copy-Tree -Source $ctx.DbDir -Destination (Join-Path $contextDir 'db')

$webTarget = Join-Path $contextDir 'web'
New-Item -ItemType Directory -Force -Path $webTarget | Out-Null
Copy-Item -Path (Join-Path $ctx.Root 'web/package.json') -Destination $webTarget
Copy-Item -Path (Join-Path $ctx.Root 'web/package-lock.json') -Destination $webTarget
Copy-Item -Path (Join-Path $ctx.Root 'web/vite.config.js') -Destination $webTarget
Copy-Item -Path (Join-Path $ctx.Root 'web/index.html') -Destination $webTarget
Copy-Tree -Source (Join-Path $ctx.Root 'web/src') -Destination (Join-Path $webTarget 'src')

$pkgTarget = Join-Path $contextDir 'packaging'
New-Item -ItemType Directory -Force -Path $pkgTarget | Out-Null
foreach ($f in @('Dockerfile', 'nginx-docker.conf', 'docker-entrypoint.sh')) {
  Copy-Item -LiteralPath (Join-Path $ctx.Root "packaging/$f") -Destination $pkgTarget
}
Write-PackOk "上下文就绪（$((Get-ChildItem -LiteralPath $contextDir -Recurse -File | Measure-Object).Count) 个文件）"

# ---------------- 2 docker build ----------------
$tag = "$ImageRepository`:$($ctx.Tag)"
$tagShort = "$ImageRepository`:$($ctx.Version)"
$dockerfile = Join-Path $ctx.Root 'packaging/Dockerfile'

function Invoke-DockerBuild {
  param([string]$Target)
  $arguments = @(
    'build',
    '--target', $Target,
    '--build-arg', "BUILD_ID=$($ctx.BuildId)",
    '--build-arg', "VERSION=$($ctx.Version)",
    '--label', "org.accepthub.build_id=$($ctx.BuildId)",
    '-f', $dockerfile,
    '-t', $tag,
    '-t', $tagShort,
    $contextDir
  )
  Write-PackInfo "`$ docker $($arguments -join ' ')"
  $output = & docker @arguments 2>&1
  $code = $LASTEXITCODE
  $output | ForEach-Object { Write-Host "     $_" }
  return [pscustomobject]@{ ExitCode = $code; Output = ($output | Out-String) }
}

$buildResult = $null
if (-not $PrebuiltFrontend) {
  Write-PackStep 'docker build（--target final-built：镜像内 npm ci && npm run build）'
  $buildResult = Invoke-DockerBuild -Target 'final-built'
} else {
  Write-PackWarn '按参数强制离线路径（-PrebuiltFrontend）：镜像内前端改用宿主 dist'
}

if ($PrebuiltFrontend -or ($buildResult -and $buildResult.ExitCode -ne 0)) {
  if ($buildResult -and $buildResult.ExitCode -ne 0) {
    $registryLike = $buildResult.Output -match '(?i)(pull|registry|resolve|TLS|timeout|i/o timeout|no such host|node:20-alpine|docker\.io)'
    if ($registryLike) {
      Write-PackWarn 'final-built 构建失败且报错与「拉取基础镜像/网络」有关，降级到离线路径 final-prebuilt。'
    } else {
      Write-PackWarn 'final-built 构建失败，尝试离线路径 final-prebuilt（若同样失败会给出最终错误）。'
    }
  }

  Write-PackStep '准备预构建前端 dist（与后端同 BUILD_ID）'
  $distTarget = Join-Path $contextDir 'dist'
  if (Test-Path -LiteralPath $distTarget) { Remove-Item -LiteralPath $distTarget -Recurse -Force }
  Copy-Tree -Source $ctx.WebDist -Destination $distTarget
  $entry = Get-ChildItem -LiteralPath (Join-Path $distTarget 'assets') -Filter '*.js' |
    Sort-Object Length -Descending | Select-Object -First 1
  if (-not (Select-String -LiteralPath $entry.FullName -Pattern $ctx.BuildId -SimpleMatch -Quiet)) {
    throw "预构建 dist 入口里没有 build_id=$($ctx.BuildId)，拒绝用离线路径构建镜像"
  }
  Write-PackOk "dist 已放入上下文（最大 chunk $($entry.Name)，含 BUILD_ID）"

  $buildResult = Invoke-DockerBuild -Target 'final-prebuilt'
}

if (-not $buildResult -or $buildResult.ExitCode -ne 0) {
  Write-PackFail "docker build 失败（exit $($buildResult.ExitCode)），未产出镜像。"
  Write-Host "  排查：前端 npm ci 是否要访问 registry；后端在镜像内用 g++ 编译；apt 是否能访问 deb.debian.org。" -ForegroundColor Yellow
  Write-Host "  等价命令：docker build -f packaging/Dockerfile --target final-prebuilt --build-arg BUILD_ID=$($ctx.BuildId) --build-arg VERSION=$($ctx.Version) -t $tag artifacts/packaging/docker-context" -ForegroundColor Gray
  exit 3
}
Write-PackOk "镜像构建完成：$tag（另打 $tagShort）"

# ---------------- 3 冒烟 ----------------
if (-not $SkipSmokeTest) {
  Write-PackStep '容器冒烟测试（真起容器，走 nginx → 后端）'
  $port = Get-FreeTcpPort -Start 18080 -End 18200
  $container = "accepthub-pack-smoke-$([guid]::NewGuid().ToString('N').Substring(0,8))"
  $smokeOk = $false
  try {
    & docker run -d --name $container -p "127.0.0.1:${port}:8080" `
      -e "AH_INVITE=AH-PACK-INVITE" -e "AH_TOKEN_TTL_HOURS=24" `
      -v "${container}-data:/data" $tag 2>&1 | ForEach-Object { Write-Host "     $_" }
    if ($LASTEXITCODE -ne 0) { throw "docker run 失败（exit $LASTEXITCODE）" }

    $health = $null
    $deadline = (Get-Date).AddSeconds(120)
    while ((Get-Date) -lt $deadline) {
      try {
        $r = Invoke-WebRequest -Uri "http://127.0.0.1:$port/api/v1/health" -UseBasicParsing -TimeoutSec 3
        if ([int]$r.StatusCode -eq 200) { $health = ($r.Content | ConvertFrom-Json); break }
      } catch { }
      Start-Sleep -Milliseconds 700
    }
    if (-not $health) {
      & docker logs $container 2>&1 | Select-Object -Last 40 | ForEach-Object { Write-Host "     $_" }
      throw '容器的 /api/v1/health 在 120s 内没有返回 200'
    }
    if ($health.data.build_id -ne $ctx.BuildId) {
      throw "build_id 不一致：容器返回 $($health.data.build_id)，打包参数 $($ctx.BuildId)"
    }
    Write-PackOk "health 通过：version=$($health.data.version) build_id=$($health.data.build_id) db=$($health.data.db)"

    $index = Invoke-WebRequest -Uri "http://127.0.0.1:$port/" -UseBasicParsing -TimeoutSec 10
    if ([int]$index.StatusCode -ne 200 -or $index.Content -notmatch 'id="app"') {
      throw '首页静态托管异常（GET / 不是前端 index.html）'
    }
    Write-PackOk '首页静态托管通过（nginx 正常服务 web/dist）'

    $meStatus = 0
    try { Invoke-WebRequest -Uri "http://127.0.0.1:$port/api/v1/auth/me" -UseBasicParsing -TimeoutSec 5 | Out-Null }
    catch {
      if ($_.Exception.Response) { $meStatus = [int]$_.Exception.Response.StatusCode }
    }
    if ($meStatus -eq 401) {
      Write-PackOk '反代鉴权链路通过（/api/v1/auth/me 返回 401，来自后端）'
    } else {
      Write-PackWarn "未能确认 /api/v1/auth/me 的 401（实际 $meStatus；不影响出包，建议人工复核反代）"
    }
    $smokeOk = $true
  } catch {
    Write-PackFail "冒烟失败：$($_.Exception.Message)"
    & docker logs $container 2>&1 | Select-Object -Last 40 | ForEach-Object { Write-Host "     $_" }
  } finally {
    & docker rm -f $container 2>&1 | Out-Null
    & docker volume rm "${container}-data" 2>&1 | Out-Null
  }
  if (-not $smokeOk) { exit 4 }
} else {
  Write-PackWarn '已跳过冒烟测试（-SkipSmokeTest）：未验证容器可运行'
}

# ---------------- 4 docker save → tar.gz ----------------
Write-PackStep 'docker save → tar.gz'
$tarName = Get-ArtifactName -Context $ctx -Suffix 'docker-image.tar'
$gzName = Get-ArtifactName -Context $ctx -Suffix 'docker-image.tar.gz'
$tarPath = Join-Path $ctx.DistDir $tarName
$gzPath = Join-Path $ctx.DistDir $gzName
foreach ($p in @($tarPath, $gzPath)) { if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Force } }

& docker save -o $tarPath $tag 2>&1 | ForEach-Object { Write-Host "     $_" }
if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $tarPath)) {
  Write-PackFail 'docker save 失败'
  exit 5
}

$in = [System.IO.File]::OpenRead($tarPath)
try {
  $out = [System.IO.File]::Create($gzPath)
  try {
    $gzip = New-Object System.IO.Compression.GZipStream($out, [System.IO.Compression.CompressionMode]::Compress)
    try { $in.CopyTo($gzip) } finally { $gzip.Dispose() }
  } finally { $out.Dispose() }
} finally { $in.Dispose() }
Remove-Item -LiteralPath $tarPath -Force

# gzip 可读性自检
$probe = [System.IO.File]::OpenRead($gzPath)
try {
  $buf = New-Object byte[] 2
  $n = $probe.Read($buf, 0, 2)
  if ($n -lt 2 -or $buf[0] -ne 0x1f -or $buf[1] -ne 0x8b) { throw 'tar.gz 头部不是 gzip 魔数，产物异常' }
} finally { $probe.Dispose() }

$size = (Get-Item $gzPath).Length
$hash = Get-Sha256 $gzPath
Write-PackOk "已产出 $gzName（$(Format-Bytes $size)）"
Write-Host ""
Write-Host "  镜像 : $tag"
Write-Host "  文件 : artifacts/dist/$gzName"
Write-Host "  大小 : $size B ($(Format-Bytes $size))"
Write-Host "  SHA256: $hash"
Write-Host ""
Write-Host "  NAS 导入（等价命令）：" -ForegroundColor Gray
Write-Host "    docker load -i $gzName" -ForegroundColor Gray
Write-Host "    AH_IMAGE=$tag AH_INVITE=改成你的邀请码 docker compose -f packaging/docker-compose.yml up -d" -ForegroundColor Gray

$rows = Update-DistSums -Context $ctx
Write-PackOk "SHA256SUMS.txt 已更新（$(@($rows).Count) 个文件）"
