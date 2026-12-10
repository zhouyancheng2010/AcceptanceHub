#requires -Version 5.1
<#
.SYNOPSIS
  NSIS 安装器（setup.exe）：用户级安装到 %LOCALAPPDATA%\AcceptanceHub，中文界面。
.DESCRIPTION
  - 检测 makensis（PATH / AH_MAKENSIS / Program Files / 注册表安装路径）
  - 缺失时尝试 winget install NSIS.NSIS --silent；仍失败则明确报「未产出」并给出补救命令（绝不伪造 exe）
  - 产出 artifacts/dist/AcceptanceHub-<Version>-<BuildId>-setup.exe
  - 默认做静默安装/卸载自检（-SkipVerify 可跳过）
.EXAMPLE
  .\scripts\pack-nsis.ps1
  .\scripts\pack-nsis.ps1 -SkipVerify
#>
param(
  [string]$Version = '',
  [string]$MakensisPath = '',
  [switch]$SkipVerify,
  [switch]$SkipNginx,
  [switch]$SkipHashCheck
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\packaging\pack-common.ps1')

$ctx = Get-PackContext -Version $Version -SkipHashCheck:$SkipHashCheck
Initialize-ArtifactDirs -Context $ctx

Write-PackStep "NSIS 安装器：$($ctx.Version) / $($ctx.BuildId)"

function Find-Makensis {
  param([string]$Explicit)
  if ($Explicit) {
    if (Test-Path -LiteralPath $Explicit) { return (Resolve-Path -LiteralPath $Explicit).Path }
    throw "-MakensisPath 不存在：$Explicit"
  }
  if ($env:AH_MAKENSIS -and (Test-Path -LiteralPath $env:AH_MAKENSIS)) {
    return (Resolve-Path -LiteralPath $env:AH_MAKENSIS).Path
  }
  $cmd = Get-Command makensis -ErrorAction SilentlyContinue
  if ($cmd) { return $cmd.Source }

  $candidates = New-Object System.Collections.Generic.List[string]
  foreach ($base in @(${env:ProgramFiles(x86)}, ${env:ProgramFiles})) {
    if ($base) { $candidates.Add((Join-Path $base 'NSIS\makensis.exe')) }
  }
  foreach ($view in @('Registry::HKEY_LOCAL_MACHINE\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\NSIS',
                      'Registry::HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\NSIS')) {
    try {
      $item = Get-ItemProperty -Path $view -ErrorAction Stop
      if ($item.InstallLocation) { $candidates.Add((Join-Path $item.InstallLocation 'makensis.exe')) }
    } catch { }
  }
  foreach ($c in $candidates) {
    if (Test-Path -LiteralPath $c) { return (Resolve-Path -LiteralPath $c).Path }
  }
  return $null
}

$makensis = Find-Makensis -Explicit $MakensisPath
if (-not $makensis) {
  Write-PackWarn '没有找到 makensis（NSIS 编译器），尝试自动安装：winget install NSIS.NSIS'
  $winget = Get-Command winget -ErrorAction SilentlyContinue
  if ($winget) {
    & winget install --id NSIS.NSIS -e --silent --accept-package-agreements --accept-source-agreements --disable-interactivity 2>&1 |
      ForEach-Object { Write-Host "     $_" }
    $makensis = Find-Makensis -Explicit ''
  }
}

if (-not $makensis) {
  Write-PackFail 'NSIS 安装器未产出，原因：本机缺少 makensis（NSIS 编译器），自动安装也失败。'
  Write-Host @"
  这不是代码问题，是环境缺工具。补救（任选其一）：

    1) winget 安装（推荐，装完重跑本脚本）：
         winget install --id NSIS.NSIS -e --silent --accept-package-agreements --accept-source-agreements
         .\scripts\pack-nsis.ps1

    2) 手动安装：下载 https://nsis.sourceforge.io/Download 的 nsis-3.x-setup.exe，
       默认安装到 $(Join-Path $env:ProgramFiles 'Program') Files (x86)\NSIS，然后：
         .\scripts\pack-nsis.ps1

    3) 已装在非默认路径：用环境变量或参数指定
         `$env:AH_MAKENSIS = '<安装目录>\makensis.exe'; .\scripts\pack-nsis.ps1
         .\scripts\pack-nsis.ps1 -MakensisPath '<安装目录>\makensis.exe'
"@ -ForegroundColor Yellow
  exit 2
}
Write-PackOk "makensis: $makensis（$(& $makensis /VERSION 2>&1)）"

# ---------------- payload ----------------
Write-PackStep '准备 payload'
$folderName = '{0}-{1}-{2}' -f 'AcceptanceHub', $ctx.Version, $ctx.BuildId
$stage = Get-StagePath -Context $ctx -Name "nsis/$folderName"
New-AppPayload -Context $ctx -StagePath $stage -SkipNginx:$SkipNginx | Out-Null
$fileCount = (Get-ChildItem -LiteralPath $stage -Recurse -File | Measure-Object).Count
$totalBytes = (Get-ChildItem -LiteralPath $stage -Recurse -File | Measure-Object -Property Length -Sum).Sum
Write-PackOk "payload：$fileCount 个文件，$([math]::Round($totalBytes/1MB,2)) MB"

# ---------------- 编译 ----------------
$exeName = Get-ArtifactName -Context $ctx -Suffix 'setup.exe'
$exePath = Join-Path $ctx.DistDir $exeName
if (Test-Path -LiteralPath $exePath) { Remove-Item -LiteralPath $exePath -Force }

$nsiSource = Join-Path $ctx.Root 'packaging/installer.nsi'
# NSIS 3.x 对含中文的脚本要求 UTF-8 BOM（否则 "Bad text encoding"）。
# 这里编译一份补好 BOM 的副本，避免改仓内源文件。
$nsi = Join-Path $ctx.StageDir "nsis/installer-$($ctx.Tag).nsi"
$nsiText = [System.IO.File]::ReadAllText($nsiSource, [System.Text.Encoding]::UTF8)
[System.IO.File]::WriteAllText($nsi, $nsiText, (New-Object System.Text.UTF8Encoding($true)))

Write-PackStep 'makensis 编译'
$makensisArgs = @(
  '/V2',
  "/DCTX_VERSION=$($ctx.Version)",
  "/DCTX_BUILDID=$($ctx.BuildId)",
  "/DSTAGE=$stage",
  "/DOUTFILE=$exePath",
  $nsi
)
& $makensis @makensisArgs 2>&1 | ForEach-Object { Write-Host "     $_" }
$code = $LASTEXITCODE
if ($code -ne 0 -or -not (Test-Path -LiteralPath $exePath)) {
  Write-PackFail "makensis 编译失败（exit $code），未产出 setup.exe。"
  Write-Host "  上面的输出里通常已指出 .nsi 的行号；修正后重跑 .\scripts\pack-nsis.ps1" -ForegroundColor Yellow
  exit 3
}

$size = (Get-Item $exePath).Length
$hash = Get-Sha256 $exePath
Write-PackOk "已产出 $exeName（$(Format-Bytes $size)）"
Write-Host "  文件 : artifacts/dist/$exeName"
Write-Host "  大小 : $size B ($(Format-Bytes $size))"
Write-Host "  SHA256: $hash"

# ---------------- 静默安装 / 卸载自检 ----------------
if (-not $SkipVerify) {
  Write-PackStep '静默安装 → 校验 → 静默卸载'
  $verifyRoot = Join-Path $ctx.StageDir 'nsis-verify'
  if (Test-Path -LiteralPath $verifyRoot) { Remove-Item -LiteralPath $verifyRoot -Recurse -Force }
  $verifyDir = Join-Path $verifyRoot 'app'
  New-Item -ItemType Directory -Force -Path $verifyRoot | Out-Null

  try {
    $installArgs = @('/S', "/D=$verifyDir")
    $p = Start-Process -FilePath $exePath -ArgumentList $installArgs -Wait -PassThru
    if ($p.ExitCode -ne 0) { throw "setup.exe /S 退出码 $($p.ExitCode)" }
    foreach ($rel in @('accepthub-server.exe', '启动.cmd', '启动.ps1', '停止.cmd', '说明.txt', 'db\001_core.sql', 'web\index.html')) {
      if (-not (Test-Path -LiteralPath (Join-Path $verifyDir $rel))) { throw "静默安装后缺少 $rel" }
    }
    if (-not $SkipNginx -and -not (Test-Path -LiteralPath (Join-Path $verifyDir 'nginx\nginx.exe'))) {
      throw '静默安装后缺少 nginx\nginx.exe'
    }
    $reg = Get-ItemProperty -Path 'Registry::HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Uninstall\AcceptanceHub' -ErrorAction SilentlyContinue
    if (-not $reg) { throw '静默安装后 HKCU 卸载项不存在' }
    if ($reg.BuildId -ne $ctx.BuildId) { throw "注册表 BuildId=$($reg.BuildId) 与打包值 $($ctx.BuildId) 不一致" }
    Write-PackOk "安装自检通过（$verifyDir，卸载项 BuildId=$($reg.BuildId)）"

    $uninstaller = Join-Path $verifyDir 'uninstall.exe'
    if (-not (Test-Path -LiteralPath $uninstaller)) { throw '静默安装后没有 uninstall.exe' }
    $u = Start-Process -FilePath $uninstaller -ArgumentList @('/S') -Wait -PassThru
    if ($u.ExitCode -ne 0) { throw "uninstall.exe /S 退出码 $($u.ExitCode)" }
    Start-Sleep -Seconds 2
    if (Test-Path -LiteralPath (Join-Path $verifyDir 'accepthub-server.exe')) { throw '静默卸载后程序文件仍在' }
    if (-not (Test-Path -LiteralPath (Join-Path $verifyDir 'data'))) {
      Write-PackWarn '静默卸载后 data\ 不存在（卸载默认应保留数据目录；仅提示，不影响出包）'
    }
    Write-PackOk '卸载自检通过（程序文件已删除，data\ 默认保留）'
  } catch {
    Write-PackFail "安装/卸载自检失败：$($_.Exception.Message)"
    Write-Host "  setup.exe 已产出，但安装体验未通过自动验证；日志见 Windows 事件或人工复核。" -ForegroundColor Yellow
    exit 4
  } finally {
    if (Test-Path -LiteralPath $verifyRoot) { Remove-Item -LiteralPath $verifyRoot -Recurse -Force -ErrorAction SilentlyContinue }
  }
} else {
  Write-PackWarn '已跳过安装/卸载自检（-SkipVerify）'
}

$rows = Update-DistSums -Context $ctx
Write-PackOk "SHA256SUMS.txt 已更新（$(@($rows).Count) 个文件）"
