#requires -Version 5.1
<#
.SYNOPSIS
  准备 Docker 构建上下文（只含必需文件，不含 node_modules / build / artifacts）。
.DESCRIPTION
  Dockerfile 约定上下文根包含：server/、db/、packaging/、dist/（当前 dist）。
  本脚本把仓库里的对应内容复制到 artifacts/packaging/docker-context/，
  并把 web/dist 复制成上下文根的 dist/，供 final-prebuilt 目标使用。
.EXAMPLE
  .\scripts\pack-docker-context.ps1
#>
param([string]$OutDir = 'artifacts/packaging/docker-context')

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

if (Test-Path $OutDir) { Remove-Item $OutDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

# server（排除 build / 中间产物）
robocopy 'server' (Join-Path $OutDir 'server') /E /XD build build2 third_party\.git /XF *.obj *.exe *.old *.ilk *.pdb /NFL /NDL /NJH /NJS /NP | Out-Null
# db
Copy-Item 'db' (Join-Path $OutDir 'db') -Recurse -Force
# packaging
Copy-Item 'packaging' (Join-Path $OutDir 'packaging') -Recurse -Force
# 当前前端产物 → 上下文根 dist/
if (-not (Test-Path 'web/dist/index.html')) {
  throw '缺少 web/dist：请先运行 scripts/build-all.ps1'
}
Copy-Item 'web/dist' (Join-Path $OutDir 'dist') -Recurse -Force
# 版本信息（可选，供镜像内展示）
if (Test-Path 'artifacts/build/build.json') {
  Copy-Item 'artifacts/build/build.json' (Join-Path $OutDir 'build.json') -Force
}

# 上下文已由复制逻辑过滤；不再拷贝根 .dockerignore（它会排除 dist/，而 dist/ 正是要打进镜像的前端产物）
$ctxIgnore = @(
  '**/*.obj', '**/*.ilk', '**/*.pdb', '**/*.old',
  '**/build/', '**/build2/', '**/.git/', '**/__pycache__/'
)
Set-Content -Path (Join-Path $OutDir '.dockerignore') -Value $ctxIgnore -Encoding utf8
# 容器脚本必须是 LF：CRLF 会让 shebang 变成 `bash\r`，容器直接起不来（实测 502）
Get-ChildItem (Join-Path $OutDir 'packaging') -Filter *.sh -ErrorAction SilentlyContinue | ForEach-Object {
  $raw = [System.IO.File]::ReadAllText($_.FullName)
  if ($raw -match "`r`n") {
    [System.IO.File]::WriteAllText($_.FullName, ($raw -replace "`r`n", "`n"), (New-Object System.Text.UTF8Encoding($false)))
    Write-Host "  [LF] 规范化 $($_.Name)" -ForegroundColor DarkGray
  }
}

$files = (Get-ChildItem $OutDir -Recurse -File | Measure-Object).Count
$size = [math]::Round(((Get-ChildItem $OutDir -Recurse -File | Measure-Object Length -Sum).Sum / 1MB), 1)
Write-Host "上下文已准备：$OutDir （$files 个文件，$size MB）" -ForegroundColor Green
Write-Host "构建：docker build -f packaging/Dockerfile --build-arg BUILD_ID=<id> -t accepthub:1.0.0 --target final-prebuilt $OutDir" -ForegroundColor Gray