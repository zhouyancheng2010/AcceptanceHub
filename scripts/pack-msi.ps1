#requires -Version 5.1
<#
.SYNOPSIS
  MSI 安装包（WiX v4/v5 CLI：wix build）。
.DESCRIPTION
  - 检测 wix；缺失时尝试 dotnet tool install --global wix --version 5.0.2
  - 用 payload 目录自动生成 Files.wxs（文件/目录/组件/快捷方式，GUID 稳定可升级）
  - 产出 artifacts/dist/AcceptanceHub-<Version>-<BuildId>-setup.msi
  - 失败时明确写「未产出，原因：…」并给出可复制命令，绝不伪造 msi
.EXAMPLE
  .\scripts\pack-msi.ps1
  .\scripts\pack-msi.ps1 -SkipVerify
#>
param(
  [string]$Version = '',
  [string]$WixPath = '',
  [switch]$SkipVerify,
  [switch]$SkipNginx,
  [switch]$SkipHashCheck
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\packaging\pack-common.ps1')

$ctx = Get-PackContext -Version $Version -SkipHashCheck:$SkipHashCheck
Initialize-ArtifactDirs -Context $ctx

Write-PackStep "MSI 安装包：$($ctx.Version) / $($ctx.BuildId)"

function Find-Wix {
  param([string]$Explicit)
  if ($Explicit) {
    if (Test-Path -LiteralPath $Explicit) { return (Resolve-Path -LiteralPath $Explicit).Path }
    throw "-WixPath 不存在：$Explicit"
  }
  $cmd = Get-Command wix -ErrorAction SilentlyContinue
  if ($cmd) { return $cmd.Source }
  $globalTool = Join-Path $env:USERPROFILE '.dotnet\tools\wix.exe'
  if (Test-Path -LiteralPath $globalTool) { return $globalTool }
  return $null
}

$wix = Find-Wix -Explicit $WixPath
if (-not $wix) {
  $dotnet = Get-Command dotnet -ErrorAction SilentlyContinue
  if ($dotnet) {
    Write-PackWarn '没有找到 wix，尝试安装 WiX v5（v4 语法的免费版本）：dotnet tool install --global wix --version 5.0.2'
    & dotnet tool install --global wix --version 5.0.2 2>&1 | ForEach-Object { Write-Host "     $_" }
    $wix = Find-Wix -Explicit ''
  }
}

if (-not $wix) {
  Write-PackFail 'MSI 未产出，原因：本机缺少 WiX（wix CLI），自动安装也失败（需要 .NET SDK + 可访问 nuget.org）。'
  Write-Host @"
  补救（复制即用）：

    1) 安装 .NET SDK（若没有）：https://dotnet.microsoft.com/download
    2) 安装 WiX v5（免费、支持本仓库的 v4 语法；v7 需要先接受 OSMF EULA，不建议用于交付）：
         dotnet tool install --global wix --version 5.0.2
         # 若已装过 v6/v7，先卸载：
         dotnet tool uninstall --global wix
    3) 把 %USERPROFILE%\.dotnet\tools 加进 PATH（只对当前会话生效）：
         `$env:PATH = "`$env:USERPROFILE\.dotnet\tools;`$env:PATH"
    4) 重跑：
         .\scripts\pack-msi.ps1
    5) 手工等价命令（payload 已按目录准备好时可照抄）：
         wix build -arch x64 -d Version=$($ctx.Version) -d BuildId=$($ctx.BuildId) `
           -d IconPath=<仓库>\server\build\accepthub-server.exe `
           -o AcceptanceHub-$($ctx.Version)-$($ctx.BuildId)-setup.msi `
           packaging\wix\Product.wxs <生成的 Files.wxs>
"@ -ForegroundColor Yellow
  exit 2
}
$wixVersion = (& $wix --version 2>&1 | Out-String).Trim()
Write-PackOk "wix: $wix（$wixVersion）"

# WiX v6/v7 需要接受 OSMF EULA：提前探测，给出可执行建议（不静默失败）
$probe = (& $wix build --help 2>&1 | Out-String)
if ($probe -match 'WIX7015') {
  Write-PackFail 'MSI 未产出，原因：当前 wix 版本需要先接受 OSMF EULA（WiX v7 的收费/授权要求）。'
  Write-Host @"
  处理（二选一）：
    a) 换用免费的 WiX v5（本脚本的默认路径）：
         dotnet tool uninstall --global wix
         dotnet tool install --global wix --version 5.0.2
         .\scripts\pack-msi.ps1
    b) 接受 v7 的 OSMF EULA 后重跑（按 https://wixtoolset.org/osmf/ 的说明操作）。
"@ -ForegroundColor Yellow
  exit 2
}

# ---------------- payload ----------------
Write-PackStep '准备 payload'
$folderName = '{0}-{1}-{2}' -f 'AcceptanceHub', $ctx.Version, $ctx.BuildId
$stage = Get-StagePath -Context $ctx -Name "msi/$folderName"
New-AppPayload -Context $ctx -StagePath $stage -SkipNginx:$SkipNginx | Out-Null

# ---------------- 生成 Files.wxs ----------------
Write-PackStep '生成 Files.wxs（目录/组件/稳定 GUID/快捷方式）'

function Get-StableHash([string]$Text) {
  $sha = [System.Security.Cryptography.SHA256]::Create()
  try {
    $bytes = $sha.ComputeHash([System.Text.Encoding]::UTF8.GetBytes("AcceptanceHub.MSI|$Text"))
    return ([System.BitConverter]::ToString($bytes)).Replace('-', '').ToLowerInvariant()
  } finally { $sha.Dispose() }
}

function Get-StableGuid([string]$Text) {
  $bytes = [System.Text.Encoding]::UTF8.GetBytes("AcceptanceHub.MSI.GUID|$Text")
  $sha = [System.Security.Cryptography.SHA256]::Create()
  try { $h = $sha.ComputeHash($bytes) } finally { $sha.Dispose() }
  $g = New-Object byte[] 16
  [System.Array]::Copy($h, $g, 16)
  return ([guid]::new($g)).ToString().ToUpperInvariant()
}

function ConvertTo-XmlText([string]$Text) {
  return $Text.Replace('&', '&amp;').Replace('<', '&lt;').Replace('>', '&gt;').Replace('"', '&quot;').Replace("'", '&apos;')
}

function Get-Id([string]$Prefix, [string]$Rel) {
  $hash = Get-StableHash $Rel
  return ('{0}_{1}' -f $Prefix, $hash.Substring(0, 24))
}

$sb = New-Object System.Text.StringBuilder
[void]$sb.AppendLine('<?xml version="1.0" encoding="utf-8"?>')
[void]$sb.AppendLine('<!-- 由 scripts/pack-msi.ps1 自动生成：不要手改，改打包脚本后重跑 -->')
[void]$sb.AppendLine('<Wix xmlns="http://wixtoolset.org/schemas/v4/wxs">')
[void]$sb.AppendLine('  <Fragment>')
[void]$sb.AppendLine('    <DirectoryRef Id="INSTALLFOLDER">')

$componentRefs = New-Object System.Collections.Generic.List[string]

function Add-FileComponent {
  param(
    [System.IO.FileInfo]$File,
    [string]$Rel,
    [System.Text.StringBuilder]$Builder,
    [System.Collections.Generic.List[string]]$Refs,
    [string]$Indent
  )
  $fileId = Get-Id 'Fil' $Rel
  $compId = Get-Id 'Cmp' $Rel
  $guid = Get-StableGuid $Rel
  $source = ConvertTo-XmlText $File.FullName
  [void]$Builder.AppendLine("$Indent<Component Id=`"$compId`" Guid=`"$guid`">")
  $shortcut = ($Rel -eq '启动.cmd')
  if ($shortcut) {
    [void]$Builder.AppendLine("$Indent  <File Id=`"$fileId`" Source=`"$source`" KeyPath=`"yes`">")
    [void]$Builder.AppendLine("$Indent    <Shortcut Id=`"ScDesktop`" Directory=`"DesktopFolder`" Name=`"AcceptanceHub`" Description=`"AcceptanceHub 验收与体检控制台`" WorkingDirectory=`"INSTALLFOLDER`" Advertise=`"no`" />")
    [void]$Builder.AppendLine("$Indent    <Shortcut Id=`"ScStartMenu`" Directory=`"AppMenuFolder`" Name=`"AcceptanceHub`" Description=`"AcceptanceHub 验收与体检控制台`" WorkingDirectory=`"INSTALLFOLDER`" Advertise=`"no`" />")
    [void]$Builder.AppendLine("$Indent  </File>")
    [void]$Builder.AppendLine("$Indent  <RemoveFolder Id=`"RmAppMenuFolder`" Directory=`"AppMenuFolder`" On=`"uninstall`" />")
  } else {
    [void]$Builder.AppendLine("$Indent  <File Id=`"$fileId`" Source=`"$source`" KeyPath=`"yes`" />")
  }
  [void]$Builder.AppendLine("$Indent</Component>")
  [void]$Refs.Add($compId)
}

function Add-Directory {
  param(
    [System.IO.DirectoryInfo]$Dir,
    [string]$Rel,
    [System.Text.StringBuilder]$Builder,
    [System.Collections.Generic.List[string]]$Refs,
    [string]$Indent
  )
  $dirId = Get-Id 'Dir' $Rel
  $name = ConvertTo-XmlText $Dir.Name
  [void]$Builder.AppendLine("$Indent<Directory Id=`"$dirId`" Name=`"$name`">")

  foreach ($file in @(Get-ChildItem -LiteralPath $Dir.FullName -File | Sort-Object Name)) {
    $fileRel = if ($Rel) { "$Rel/$($file.Name)" } else { $file.Name }
    Add-FileComponent -File $file -Rel $fileRel -Builder $Builder -Refs $Refs -Indent $Indent
  }
  foreach ($sub in @(Get-ChildItem -LiteralPath $Dir.FullName -Directory | Sort-Object Name)) {
    $subRel = if ($Rel) { "$Rel/$($sub.Name)" } else { $sub.Name }
    Add-Directory -Dir $sub -Rel $subRel -Builder $Builder -Refs $Refs -Indent "$Indent  "
  }
  [void]$Builder.AppendLine("$Indent</Directory>")
}

# 根目录文件（数据目录等运行期目录不参与 MSI，避免卸载时被强删）
foreach ($file in @(Get-ChildItem -LiteralPath $stage -File | Sort-Object Name)) {
  Add-FileComponent -File $file -Rel $file.Name -Builder $sb -Refs $componentRefs -Indent '      '
}
foreach ($dir in @(Get-ChildItem -LiteralPath $stage -Directory | Sort-Object Name)) {
  Add-Directory -Dir $dir -Rel $dir.Name -Builder $sb -Refs $componentRefs -Indent '      '
}

[void]$sb.AppendLine('    </DirectoryRef>')
[void]$sb.AppendLine('  </Fragment>')
[void]$sb.AppendLine('  <Fragment>')
[void]$sb.AppendLine('    <ComponentGroup Id="AppFiles">')
foreach ($ref in $componentRefs) { [void]$sb.AppendLine("      <ComponentRef Id=`"$ref`" />") }
[void]$sb.AppendLine('    </ComponentGroup>')
[void]$sb.AppendLine('  </Fragment>')
[void]$sb.AppendLine('</Wix>')

$filesWxs = Join-Path $ctx.StageDir 'msi/Files.wxs'
[System.IO.File]::WriteAllText($filesWxs, $sb.ToString(), (New-Object System.Text.UTF8Encoding($false)))
Write-PackOk "Files.wxs 已生成（$($componentRefs.Count) 个组件，$((Get-Item $filesWxs).Length) B）"

# ---------------- wix build ----------------
$msiName = Get-ArtifactName -Context $ctx -Suffix 'setup.msi'
$msiPath = Join-Path $ctx.DistDir $msiName
if (Test-Path -LiteralPath $msiPath) { Remove-Item -LiteralPath $msiPath -Force }

$productWxs = Join-Path $ctx.Root 'packaging/wix/Product.wxs'
$iconScratch = Join-Path $ctx.StageDir 'msi/accepthub-server.exe'
Copy-Item -LiteralPath $ctx.ExePath -Destination $iconScratch -Force

Write-PackStep 'wix build'
$buildArgs = @(
  'build',
  '-arch', 'x64',
  '-d', "Version=$($ctx.Version)",
  '-d', "BuildId=$($ctx.BuildId)",
  '-d', "IconPath=$iconScratch",
  '-o', $msiPath,
  $productWxs,
  $filesWxs
)
& $wix @buildArgs 2>&1 | ForEach-Object { Write-Host "     $_" }
$code = $LASTEXITCODE

if ($code -ne 0 -or -not (Test-Path -LiteralPath $msiPath)) {
  Write-PackFail "MSI 未产出，原因：wix build 失败（exit $code）。"
  Write-Host "  上面的输出含具体 WiX 诊断。常见原因：wix 版本过新（v6/v7 需 OSMF）、路径含特殊字符、重复组件。" -ForegroundColor Yellow
  Write-Host "  可复现命令：" -ForegroundColor Yellow
  Write-Host ("    wix " + ($buildArgs -join ' ')) -ForegroundColor Gray
  exit 3
}

# .wixpdb 是 WiX 调试符号，不是交付物：挪到 stage，避免污染 artifacts/dist/
$wixPdb = [System.IO.Path]::ChangeExtension($msiPath, '.wixpdb')
if (Test-Path -LiteralPath $wixPdb) {
  Move-Item -LiteralPath $wixPdb -Destination (Join-Path $ctx.StageDir "msi/$msiName.wixpdb") -Force
}

$size = (Get-Item $msiPath).Length
$hash = Get-Sha256 $msiPath
Write-PackOk "已产出 $msiName（$(Format-Bytes $size)）"
Write-Host "  文件 : artifacts/dist/$msiName"
Write-Host "  大小 : $size B ($(Format-Bytes $size))"
Write-Host "  SHA256: $hash"

# ---------------- 静默安装/卸载自检 ----------------
if (-not $SkipVerify) {
  Write-PackStep 'msiexec 静默安装 → 校验 → 静默卸载'
  $verifyRoot = Join-Path $ctx.StageDir 'msi-verify'
  if (Test-Path -LiteralPath $verifyRoot) { Remove-Item -LiteralPath $verifyRoot -Recurse -Force }
  $verifyDir = Join-Path $verifyRoot 'app'
  New-Item -ItemType Directory -Force -Path $verifyRoot | Out-Null
  $log = Join-Path $verifyRoot 'install.log'

  try {
    $p = Start-Process -FilePath 'msiexec.exe' -Wait -PassThru -ArgumentList @(
      '/i', "`"$msiPath`"", '/qn', '/norestart', "INSTALLFOLDER=`"$verifyDir`"", '/l*v', "`"$log`""
    )
    if ($p.ExitCode -ne 0) {
      Get-Content -LiteralPath $log -Tail 30 -ErrorAction SilentlyContinue | ForEach-Object { Write-Host "     $_" -ForegroundColor DarkGray }
      throw "msiexec /i 退出码 $($p.ExitCode)（见 $log）"
    }
    foreach ($rel in @('accepthub-server.exe', '启动.cmd', 'db\001_core.sql', 'web\index.html')) {
      if (-not (Test-Path -LiteralPath (Join-Path $verifyDir $rel))) { throw "MSI 安装后缺少 $rel" }
    }
    # 记录安装后清单（WB4-F08：卸载自检必须做清单级比对，而不是只看一个 exe）
    $sep = [System.IO.Path]::DirectorySeparatorChar
    $before = @(Get-ChildItem -LiteralPath $verifyDir -Recurse -File -ErrorAction SilentlyContinue |
      ForEach-Object { $_.FullName.Substring($verifyDir.Length).TrimStart($sep) })
    Write-PackOk "安装自检通过（$verifyDir，$($before.Count) 个文件）"

    # 卸载：1605=已卸载、3010=需重启，都算成功；其余重试 3 次
    $uninstallOk = $false
    $lastExit = $null
    for ($try = 1; $try -le 3; $try++) {
      $u = Start-Process -FilePath 'msiexec.exe' -Wait -PassThru -ArgumentList @('/x', "`"$msiPath`"", '/qn', '/norestart')
      $lastExit = $u.ExitCode
      if ($u.ExitCode -in 0, 1605, 3010) { $uninstallOk = $true; break }
      Start-Sleep -Seconds 3
    }
    if (-not $uninstallOk) { throw "msiexec /x 连续 3 次失败，最后一次退出码 $lastExit" }

    # 清单级比对：卸载后不得残留任何程序文件（data 目录属用户数据，允许保留）
    $after = @(Get-ChildItem -LiteralPath $verifyDir -Recurse -File -ErrorAction SilentlyContinue |
      ForEach-Object { $_.FullName.Substring($verifyDir.Length).TrimStart($sep) })
    $leftProgram = @($after | Where-Object { $_ -ne 'data' -and -not $_.StartsWith('data' + $sep) })
    if ($leftProgram.Count -gt 0) {
      $sample = ($leftProgram | Select-Object -First 10) -join '; '
      throw "MSI 卸载后仍残留 $($leftProgram.Count) 个程序文件（示例：$sample）"
    }
    Write-PackOk "卸载自检通过（安装 $($before.Count) 个 → 卸载后程序文件 0，仅保留 data）"

    # 卸载后目录应可删除（验证没有句柄占用）
    if (Test-Path -LiteralPath $verifyDir) {
      Remove-Item -LiteralPath $verifyDir -Recurse -Force -ErrorAction Stop
    }
    Write-PackOk '卸载后目录可删除（无句柄占用）'
  } catch {
    Write-PackFail "MSI 安装/卸载自检失败：$($_.Exception.Message)"
    Write-Host "  MSI 已产出，但安装体验未通过自动验证。" -ForegroundColor Yellow
    exit 4
  } finally {
    if (Test-Path -LiteralPath $verifyRoot) { Remove-Item -LiteralPath $verifyRoot -Recurse -Force -ErrorAction SilentlyContinue }
  }
} else {
  Write-PackWarn '已跳过 MSI 安装自检（-SkipVerify）'
}

$rows = Update-DistSums -Context $ctx
Write-PackOk "SHA256SUMS.txt 已更新（$(@($rows).Count) 个文件）"
