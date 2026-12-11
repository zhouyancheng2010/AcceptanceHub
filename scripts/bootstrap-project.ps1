#requires -Version 5.1
<#
.SYNOPSIS
  把 AcceptanceHub 的规范"装"到一个新项目（或存量项目）里。
.DESCRIPTION
  做七件事：
    1 复制标准范本与工作簿范本（两份基线）
    2 复制门禁脚本（相对路径 / 标准基线 / VCS / 证据 / 形态基线 / 审计链校验）
    3 复制探针与修复单工具（probe.py / fix-record.py / check-evidence.py）
    4 复制 AGENTS.md 模板与 .githooks/pre-commit，并配置 core.hooksPath
    5 若目标不是 git 仓库则 git init 并做首次提交（标准 §14）
    6 生成 .gitignore（排除密钥/数据库/构建产物）
    7 跑一遍门禁，输出结果

.EXAMPLE
  .\scripts\bootstrap-project.ps1 -Target <新项目目录>
  .\scripts\bootstrap-project.ps1 -Target <同盘新项目目录> -SkipGit
#>
param(
  [Parameter(Mandatory = $true)][string]$Target,
  [switch]$SkipGit,
  [switch]$Force
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$dst = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Target)

if (-not (Test-Path $dst)) { New-Item -ItemType Directory -Force -Path $dst | Out-Null }
$dst = (Resolve-Path $dst).Path
Write-Host "目标项目：$dst" -ForegroundColor Cyan

function Copy-IfMissing([string]$rel) {
  $src = Join-Path $root $rel
  $to = Join-Path $dst $rel
  if (-not (Test-Path $src)) { Write-Host "  [跳过] 源不存在：$rel" -ForegroundColor DarkGray; return }
  if ((Test-Path $to) -and -not $Force) { Write-Host "  [保留] 已存在：$rel" -ForegroundColor DarkGray; return }
  New-Item -ItemType Directory -Force -Path (Split-Path -Parent $to) | Out-Null
  Copy-Item $src $to -Force -Recurse
  Write-Host "  [复制] $rel" -ForegroundColor Green
}

Write-Host "`n== 1/7 两份基线（标准 + 工作簿）==" -ForegroundColor Cyan
Copy-IfMissing 'docs/企业级开发标准_V1.0.0.md'
Copy-IfMissing 'docs/企业项目验收工作簿_模版_V1.0.0.xlsx'
Copy-IfMissing 'docs/企业级开发标准_模版_V1.0.0.md'
Copy-IfMissing 'docs/企业项目验收工作簿_AcceptanceHub_V0.1.0.xlsx'

Write-Host "`n== 2/7 门禁脚本 ==" -ForegroundColor Cyan
foreach ($f in @(
    'check-relative-paths.py', 'check-standards-baseline.py',
    'check-vcs-baseline.py', 'check-evidence.py',
    'probe.py', 'fix-record.py',
    'build-form-baseline.py', 'build-review-checklist.py',
    'verify-audit.py'
  )) { Copy-IfMissing "scripts/$f" }

Write-Host "`n== 3/7 数据基线（可裁剪）==" -ForegroundColor Cyan
foreach ($f in @('形态基线_V0.1.csv', '评审清单_V1.0.csv')) { Copy-IfMissing "docs/$f" }

Write-Host "`n== 4/7 AGENTS 与 git hook ==" -ForegroundColor Cyan
Copy-IfMissing 'AGENTS.md'
Copy-IfMissing '.githooks/pre-commit'

Write-Host "`n== 5/7 .gitignore ==" -ForegroundColor Cyan
$gi = Join-Path $dst '.gitignore'
if ((Test-Path $gi) -and -not $Force) {
  Write-Host "  [保留] 已有 .gitignore" -ForegroundColor DarkGray
} else {
  @'
# 生成产物与依赖
node_modules/
dist/
build/
release/
server/build*/
web/dist/
web/.vite/

# 运行数据与密钥（标准 §14.5 / §15）
artifacts/
data/
*.db
*.db-wal
*.db-shm
*.sqlite
.env
*.pem
*.pfx
*.key

# 调试产物
*_tmp/
tmp-*/
__pycache__/
*.pyc
.vs/
'@ | Set-Content -Path $gi -Encoding utf8
  Write-Host "  [生成] .gitignore" -ForegroundColor Green
}

Write-Host "`n== 6/7 git 初始化（标准 §14）==" -ForegroundColor Cyan
Push-Location $dst
try {
  # 注意：目标目录可能落在另一个仓库里（例如在父仓库的子目录里做演示）。
  # 必须比较 toplevel 是否等于目标目录本身，否则会误判"已是仓库"而跳过 git init。
  $isRepo = $false
  try {
    $top = (git rev-parse --show-toplevel 2>$null)
    if ($LASTEXITCODE -eq 0 -and $top) {
      $topNorm = (Resolve-Path $top).Path.TrimEnd('\', '/')
      $dstNorm = $dst.TrimEnd('\', '/')
      $isRepo = ($topNorm -ieq $dstNorm)
      if (-not $isRepo) { Write-Host "  [注意] 目标位于另一个仓库（$topNorm）内，将在目标目录新建独立仓库" -ForegroundColor Yellow }
    }
  } catch { }
  if ($isRepo) {
    Write-Host "  [保留] 已是 git 仓库" -ForegroundColor DarkGray
  } elseif ($SkipGit) {
    Write-Host "  [跳过] 按参数 -SkipGit" -ForegroundColor Yellow
  } else {
    git init -q
    git add -A
    git -c user.name='AcceptanceHub' -c user.email='dev@accepthub.local' commit -q -m "chore: bootstrap from AcceptanceHub 规范（标准 §14/§15）"
    Write-Host "  [完成] git init + 首次提交" -ForegroundColor Green
  }
  if (Test-Path '.githooks/pre-commit') {
    git config core.hooksPath .githooks
    Write-Host "  [完成] core.hooksPath = .githooks" -ForegroundColor Green
  }
} finally { Pop-Location }

Write-Host "`n== 7/7 跑门禁 ==" -ForegroundColor Cyan
$py = (Get-Command python -ErrorAction SilentlyContinue)
if (-not $py) { Write-Host "  未找到 python，跳过门禁" -ForegroundColor Yellow; return }
Push-Location $dst
try {
  foreach ($s in @('check-standards-baseline.py', 'check-relative-paths.py', 'check-vcs-baseline.py')) {
    if (Test-Path "scripts/$s") {
      Write-Host "`n--- $s ---" -ForegroundColor DarkGray
      & python "scripts/$s"
      Write-Host ("  exit=" + $LASTEXITCODE) -ForegroundColor DarkGray
    }
  }
} finally { Pop-Location }

Write-Host "`n完成。下一步：`n  1) 改 AGENTS.md 的「当前状态」`n  2) 按形态裁剪 docs/形态基线_V0.1.csv`n  3) 开工前先 git init 提交（已完成）`n  4) 任何调试先跑 scripts/probe.py 留证据" -ForegroundColor Cyan
