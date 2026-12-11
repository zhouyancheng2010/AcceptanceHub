#requires -Version 5.1
<#
.SYNOPSIS
  五种交付形态一键打包（Docker tar.gz / 便携版 zip / NSIS setup.exe / MSI），并汇总校验和。
.DESCRIPTION
  - 只从 artifacts/build/build.json 读 build_id；没有就提示先跑 .\scripts\build-all.ps1
  - 编号一次校验通过后依次调用各 pack-*.ps1；单个失败不会中断其余（最后统一报「未产出 + 原因」）
  - 产物统一落在 artifacts/dist/，并生成 SHA256SUMS.txt 与 打包报告.md
  - 退出码：0 = 请求的形态全部产出；1 = 有形态未产出（报告里写明原因与补救命令）
.EXAMPLE
  .\scripts\pack-all.ps1
  .\scripts\pack-all.ps1 -Only docker,portable
  .\scripts\pack-all.ps1 -SkipMsi -SkipVerify
#>
param(
  [string]$Version = '',
  [string[]]$Only = @(),
  [switch]$SkipVcsCheck,
  [switch]$SkipDocker,
  [switch]$SkipOffline,
  [switch]$SkipPortable,
  [switch]$SkipNsis,
  [switch]$SkipMsi,
  [switch]$SkipVerify,
  [switch]$SkipHashCheck
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\packaging\pack-common.ps1')

$ctx = Get-PackContext -Version $Version -SkipHashCheck:$SkipHashCheck
Initialize-ArtifactDirs -Context $ctx

Write-Host ""
Write-Host "=============================================================" -ForegroundColor Cyan
Write-Host " AcceptanceHub 交付打包" -ForegroundColor Cyan
Write-Host "   版本    : $($ctx.Version)"
Write-Host "   BUILD_ID: $($ctx.BuildId)"
Write-Host "   后端 exe: $($ctx.ExePath) ($(Format-Bytes (Get-Item $ctx.ExePath).Length))"
Write-Host "   前端 dist: $($ctx.WebDist)"
Write-Host "   输出目录: artifacts/dist/"
Write-Host "=============================================================" -ForegroundColor Cyan

# ---- 标准 §14：打包前必须有干净的仓库与可追溯的提交 ----
if (-not $SkipVcsCheck) {
  Write-PackStep '版本控制基线（标准 §14）'
  $py = (Get-Command python -ErrorAction SilentlyContinue)
  if ($py) {
    & python scripts/check-vcs-baseline.py
    if ($LASTEXITCODE -ne 0) {
      Write-PackFail '工作区不干净或不可追溯：请先提交并打 release tag（或加 -SkipVcsCheck）'
      exit 5
    }
    Write-PackOk 'VCS 基线通过'
  } else {
    Write-PackWarn '未找到 python，跳过 VCS 基线检查'
  }
}

$steps = @(
  [pscustomobject]@{ Key = 'offline'; Name = '离线交付包 offline.zip'; Script = 'pack-offline.ps1'; Suffix = 'offline.zip'; Skip = [bool]$SkipOffline },
  [pscustomobject]@{ Key = 'docker'; Name = 'Docker 镜像 + tar.gz'; Script = 'pack-docker.ps1'; Suffix = 'docker.tar.gz'; Skip = [bool]$SkipDocker }
  [pscustomobject]@{ Key = 'portable'; Name = '便携版 zip'; Script = 'pack-portable.ps1'; Suffix = 'portable.zip'; Skip = [bool]$SkipPortable }
  [pscustomobject]@{ Key = 'nsis'; Name = 'NSIS 安装器 setup.exe'; Script = 'pack-nsis.ps1'; Suffix = 'setup.exe'; Skip = [bool]$SkipNsis }
  [pscustomobject]@{ Key = 'msi'; Name = 'MSI 安装包'; Script = 'pack-msi.ps1'; Suffix = 'setup.msi'; Skip = [bool]$SkipMsi }
)

if ($Only.Count -gt 0) {
  $unknown = @($Only | Where-Object { $steps.Key -notcontains $_ })
  if ($unknown.Count -gt 0) { throw "-Only 只接受 docker,portable,nsis,msi；收到：$($Only -join ',')" }
}

$results = New-Object System.Collections.Generic.List[object]
$started = Get-Date

foreach ($step in $steps) {
  $enabled = $true
  if ($Only.Count -gt 0) { $enabled = ($Only -contains $step.Key) }
  if ($step.Skip) { $enabled = $false }

  $artifactPath = Join-Path $ctx.DistDir (Get-ArtifactName -Context $ctx -Suffix $step.Suffix)
  if (-not $enabled) {
    $results.Add([pscustomobject]@{
        Key = $step.Key; Name = $step.Name; Status = 'skipped'; ExitCode = $null
        File = $null; Size = $null; Sha256 = $null
        Note = '按参数跳过（-Skip / -Only）'
      })
    continue
  }

  Write-PackStep "$($step.Name) → $($step.Key)"
  $scriptPath = Join-Path $PSScriptRoot $step.Script
  $childArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $scriptPath)
  if ($Version) { $childArgs += @('-Version', $Version) }
  if ($SkipHashCheck) { $childArgs += '-SkipHashCheck' }
  if ($SkipVerify -and $step.Key -in @('nsis', 'msi')) { $childArgs += '-SkipVerify' }

  & powershell @childArgs
  $code = $LASTEXITCODE
  $ok = ($code -eq 0) -and (Test-Path -LiteralPath $artifactPath)
  if ($ok) {
    $results.Add([pscustomobject]@{
        Key = $step.Key; Name = $step.Name; Status = 'produced'; ExitCode = 0
        File = (Split-Path -Leaf $artifactPath); Size = (Get-Item $artifactPath).Length
        Sha256 = (Get-Sha256 $artifactPath); Note = ''
      })
    Write-PackOk "$($step.Name) 完成"
  } else {
    $results.Add([pscustomobject]@{
        Key = $step.Key; Name = $step.Name; Status = 'failed'; ExitCode = $code
        File = $null; Size = $null; Sha256 = $null
        Note = '见该步骤上方的输出（环境缺工具时脚本会打印补救命令）'
      })
    Write-PackWarn "$($step.Name) 未产出（exit $code）——继续处理其它形态"
  }
}

# ---------------- 汇总 ----------------
$sumsRows = Update-DistSums -Context $ctx
$produced = @($results | Where-Object Status -eq 'produced')
$failed = @($results | Where-Object Status -eq 'failed')
$skipped = @($results | Where-Object Status -eq 'skipped')

Write-Host ""
Write-Host "=============================================================" -ForegroundColor Cyan
Write-Host " 打包汇总" -ForegroundColor Cyan
Write-Host "=============================================================" -ForegroundColor Cyan
foreach ($r in $results) {
  switch ($r.Status) {
    'produced' { Write-Host ("   [OK]   {0,-24} {1,-60} {2}" -f $r.Name, $r.File, (Format-Bytes $r.Size)) -ForegroundColor Green }
    'failed' { Write-Host ("   [FAIL] {0,-24} 未产出（exit {1}）" -f $r.Name, $r.ExitCode) -ForegroundColor Red }
    'skipped' { Write-Host ("   [SKIP] {0,-24} {1}" -f $r.Name, $r.Note) -ForegroundColor DarkGray }
  }
}
Write-Host ""
Write-Host "  产物目录 : artifacts/dist/"
& powershell -NoProfile -ExecutionPolicy Bypass -File scripts/gen-sha256sums.ps1 | Out-Null
Write-Host "  校验文件 : artifacts/dist/SHA256SUMS.txt（$(@($sumsRows).Count) 个文件）"
Write-Host "  打包耗时 : $([int]((Get-Date) - $started).TotalSeconds)s"

# ---------------- 报告 ----------------
$report = New-Object System.Text.StringBuilder
[void]$report.AppendLine('# AcceptanceHub 打包报告')
[void]$report.AppendLine('')
[void]$report.AppendLine("- 版本：$($ctx.Version)")
[void]$report.AppendLine("- BUILD_ID：$($ctx.BuildId)")
[void]$report.AppendLine("- 时间：$((Get-Date).ToString('yyyy-MM-dd HH:mm:ss'))")
[void]$report.AppendLine("- 主机：$env:COMPUTERNAME")
[void]$report.AppendLine("- 后端：$($ctx.ExePath)（sha256 $($ctx.ExeSha256)）")
[void]$report.AppendLine("- 前端：$($ctx.WebDist)")
[void]$report.AppendLine('')
[void]$report.AppendLine('| 形态 | 状态 | 文件 | 大小(B) | SHA256 |')
[void]$report.AppendLine('| --- | --- | --- | ---: | --- |')
foreach ($r in $results) {
  if ($r.Status -eq 'produced') {
    [void]$report.AppendLine("| $($r.Name) | 已产出 | $($r.File) | $($r.Size) | $($r.Sha256) |")
  } elseif ($r.Status -eq 'failed') {
    [void]$report.AppendLine("| $($r.Name) | 未产出（exit $($r.ExitCode)） | - | - | - |")
  } else {
    [void]$report.AppendLine("| $($r.Name) | 跳过 | - | - | - |")
  }
}
[void]$report.AppendLine('')
[void]$report.AppendLine('## 产物校验')
[void]$report.AppendLine('')
[void]$report.AppendLine('```')
foreach ($row in @($sumsRows | Sort-Object Name)) {
  [void]$report.AppendLine(('{0}  {1}' -f $row.Hash, $row.Name))
}
[void]$report.AppendLine('```')
[void]$report.AppendLine('')
[void]$report.AppendLine('> 未产出的形态一律以脚本实际报错为准，禁止手工放一个同名空文件冒充。')
$reportPath = Join-Path $ctx.DistDir '打包报告.md'
[System.IO.File]::WriteAllText($reportPath, $report.ToString(), (New-Object System.Text.UTF8Encoding($false)))
Write-PackOk "报告：artifacts/dist/打包报告.md"

if ($failed.Count -gt 0) {
  Write-PackFail "有 $($failed.Count) 种形态未产出：$((($failed | ForEach-Object Name) -join '、'))"
  exit 1
}
Write-PackOk '请求的交付形态全部产出'
exit 0
