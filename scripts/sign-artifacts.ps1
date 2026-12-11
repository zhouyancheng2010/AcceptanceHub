#requires -Version 5.1
<#
.SYNOPSIS
  用自签名证书给产物签名（建证书 → 签名 → 验证 → 导出 .cer 给客户信任）。
.DESCRIPTION
  自签名证书的作用与边界（必须告诉客户）：
    - 能证明「产物自发布后未被篡改」（签名覆盖整个文件字节）
    - **不能**证明「发布者身份可信」——客户机器默认不信任这张证书，仍会提示未知发布者
    - 客户导入 .cer 到「受信任的根证书颁发机构 / 受信任的发布者」后，提示才消失
  私钥只留在本机 artifacts/keys/（已在 .gitignore 内），不随交付物分发。

.EXAMPLE
  .\scripts\sign-artifacts.ps1 -CreateCert
  .\scripts\sign-artifacts.ps1 -SignServerExe
  .\scripts\sign-artifacts.ps1 -SignInstallers
  .\scripts\sign-artifacts.ps1 -Verify
#>
param(
  [switch]$CreateCert,
  [switch]$SignServerExe,
  [switch]$SignInstallers,
  [switch]$Verify,
  [string]$Subject = 'CN=AcceptanceHub (Self-Signed), O=AcceptanceHub, C=CN',
  [string]$KeyDir = 'artifacts/keys',
  [string]$Dist = 'artifacts/dist'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

$pfx = Join-Path $KeyDir 'accepthub-selfsigned.pfx'
$cer = Join-Path $KeyDir 'accepthub-selfsigned.cer'
$pwdFile = Join-Path $KeyDir 'pfx-password.txt'

function Find-SignTool {
  $kits = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10/bin'
  if (Test-Path $kits) {
    $c = Get-ChildItem $kits -Directory | Sort-Object Name -Descending |
      ForEach-Object { Join-Path $_.FullName 'x64/signtool.exe' } | Where-Object { Test-Path $_ }
    if ($c) { return $c[0] }
  }
  return $null
}

function Get-Cert {
  $c = Get-ChildItem Cert:\CurrentUser\My -CodeSigningCert -ErrorAction SilentlyContinue |
    Where-Object { $_.Subject -eq $Subject } | Select-Object -First 1
  return $c
}

if ($CreateCert) {
  New-Item -ItemType Directory -Force -Path $KeyDir | Out-Null
  $existing = Get-Cert
  if ($existing) {
    Write-Host "[复用] 已存在证书：$($existing.Thumbprint)" -ForegroundColor DarkGray
    $cert = $existing
  } else {
    $cert = New-SelfSignedCertificate `
      -Type CodeSigningCert `
      -Subject $Subject `
      -KeyUsage DigitalSignature `
      -KeyAlgorithm RSA -KeyLength 3072 `
      -HashAlgorithm SHA256 `
      -CertStoreLocation 'Cert:\CurrentUser\My' `
      -NotAfter (Get-Date).AddYears(3)
    Write-Host "[新建] 证书：$($cert.Thumbprint)" -ForegroundColor Green
  }

  # 密码：随机生成，落盘到 gitignored 目录
  $plain = -join ((48..57) + (65..90) + (97..122) | Get-Random -Count 24 | ForEach-Object { [char]$_ })
  if (Test-Path $pfx) {
    if (Test-Path $pwdFile) { $plain = (Get-Content $pwdFile -Raw).Trim() }
  } else {
    Set-Content -Path $pwdFile -Value $plain -Encoding utf8
  }
  $sec = ConvertTo-SecureString -String $plain -AsPlainText -Force
  Export-PfxCertificate -Cert $cert -FilePath $pfx -Password $sec | Out-Null
  Export-Certificate -Cert $cert -FilePath $cer | Out-Null
  Write-Host "[导出] PFX: $pfx" -ForegroundColor Green
  Write-Host "[导出] CER: $cer（给客户导入信任用）" -ForegroundColor Green
  Write-Host "[信息] 主体: $($cert.Subject)"
  Write-Host "[信息] 指纹: $($cert.Thumbprint)"
  Write-Host "[信息] 有效期至: $($cert.NotAfter)"
}

function Sign-File([string]$path) {
  if (-not (Test-Path $path)) { Write-Host "  [跳过] 不存在：$path" -ForegroundColor DarkGray; return }
  $cert = Get-Cert
  if (-not $cert) { throw "没有可用证书，请先跑 -CreateCert" }

  # 用 PowerShell 原生签名：自签名场景不需要时间戳，且不依赖 signtool 的路径解析
  $r = Set-AuthenticodeSignature -FilePath $path -Certificate $cert -HashAlgorithm SHA256
  if ($r.Status -notin 'Valid', 'UnknownError') {
    throw ("签名失败：{0}（{1}）" -f (Split-Path $path -Leaf), $r.StatusMessage)
  }
  $sig = Get-AuthenticodeSignature -FilePath $path
  Write-Host ("  [已签] {0}  状态={1}  主体={2}" -f (Split-Path $path -Leaf), $sig.Status,
    ($sig.SignerCertificate.Subject -replace '^CN=([^,]+).*', '$1')) -ForegroundColor Green
}

if ($SignServerExe) {
  Write-Host "`n== 签后端二进制（会被打进三个安装包）==" -ForegroundColor Cyan
  Sign-File 'server/build/accepthub-server.exe'

  # 签名改变了 exe 字节 → 必须把 build.json 里的哈希更新为「已签名版本」，
  # 否则打包链的哈希校验会判定「exe 在 build.json 之后被重建过」（实测会拦下）
  $bj = 'artifacts/build/build.json'
  if (Test-Path $bj) {
    $obj = Get-Content $bj -Raw -Encoding UTF8 | ConvertFrom-Json
    $exe = 'server/build/accepthub-server.exe'
    $newHash = (Get-FileHash $exe -Algorithm SHA256).Hash.ToLowerInvariant()
    $sig = Get-AuthenticodeSignature -FilePath $exe
    if ($obj.backend) {
      $obj.backend | Add-Member -NotePropertyName sha256 -NotePropertyValue $newHash -Force
      $obj.backend | Add-Member -NotePropertyName size -NotePropertyValue (Get-Item $exe).Length -Force
      $obj.backend | Add-Member -NotePropertyName signed -NotePropertyValue $true -Force
      $obj.backend | Add-Member -NotePropertyName signer -NotePropertyValue ([string]$sig.SignerCertificate.Subject) -Force
      $obj.backend | Add-Member -NotePropertyName signer_thumbprint -NotePropertyValue ([string]$sig.SignerCertificate.Thumbprint) -Force
      $obj.backend | Add-Member -NotePropertyName signed_at -NotePropertyValue (Get-Date).ToString('s') -Force
    }
    $json = $obj | ConvertTo-Json -Depth 6
    [System.IO.File]::WriteAllText((Resolve-Path 'artifacts/build').Path + '/build.json', $json, (New-Object System.Text.UTF8Encoding($false)))
    Write-Host "  [已更新] build.json backend.sha256 = $($newHash.Substring(0,16))…（signed=true）" -ForegroundColor Green
  }
}

if ($SignInstallers) {
  Write-Host "`n== 签安装包 ==" -ForegroundColor Cyan
  foreach ($f in (Get-ChildItem $Dist -File -ErrorAction SilentlyContinue | Where-Object { $_.Extension -in '.exe', '.msi' })) {
    Sign-File $f.FullName
  }
}

if ($Verify) {
  Write-Host "`n== 签名验证 ==" -ForegroundColor Cyan
  $targets = @('server/build/accepthub-server.exe') + @(
    Get-ChildItem $Dist -File -ErrorAction SilentlyContinue | Where-Object { $_.Extension -in '.exe', '.msi' } | ForEach-Object { $_.FullName }
  )
  $bad = 0
  foreach ($t in $targets) {
    if (-not (Test-Path $t)) { continue }
    $sig = Get-AuthenticodeSignature -FilePath $t
    $name = Split-Path $t -Leaf
    if ($sig.SignerCertificate) {
      Write-Host ("  {0,-58} {1}  {2}" -f $name, $sig.Status, $sig.SignerCertificate.Thumbprint) -ForegroundColor $(if ($sig.Status -eq 'Valid') { 'Green' } else { 'Yellow' })
    } else {
      Write-Host ("  {0,-58} 未签名" -f $name) -ForegroundColor Red
      $bad++
    }
  }
  if ($bad -gt 0) { Write-Host "`n有 $bad 个文件未签名" -ForegroundColor Red; exit 1 }
  Write-Host "`n自签名生效（本机证书未入根时状态会是 UnknownError，属正常；客户导入 .cer 后变 Valid）" -ForegroundColor DarkGray
}
