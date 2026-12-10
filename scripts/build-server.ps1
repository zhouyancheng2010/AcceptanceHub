# build-server.ps1 - one-command build for AcceptanceHub backend
#
# Usage:
#   powershell -ExecutionPolicy Bypass -File scripts/build-server.ps1
#   powershell -ExecutionPolicy Bypass -File scripts/build-server.ps1 -Clean
#
# Notes:
#   - Locates Visual Studio automatically (vswhere -> AH_VS_ROOT -> VSINSTALLDIR -> Program Files scan)
#   - Imports VsDevCmd environment, then uses Ninja (bundled with VS) or NMake
#   - Output: server/build/accepthub-server.exe
#   - No drive-letter paths are hardcoded; third-party deps live in server/third_party (offline build)
[CmdletBinding()]
param(
  [ValidateSet('Release', 'Debug')]
  [string]$Configuration = 'Release',
  [switch]$Clean,
  [switch]$NoNinja,
  [string]$BuildDirectory = ''
)


# ---- BUILD_ID：同一次发布注入前后端（DEP-B42）----
$gitSha = 'nogit'
try { $gitSha = (git rev-parse --short HEAD 2>$null); if (-not $gitSha) { $gitSha = 'nogit' } } catch { }
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
if (-not $env:AH_BUILD_ID) { $env:AH_BUILD_ID = "$gitSha-$stamp" }
$buildId = $env:AH_BUILD_ID
Write-Host "[build] BUILD_ID : $buildId"

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$serverDir = Join-Path $root 'server'
$buildDir = Join-Path $serverDir 'build'
if ($BuildDirectory) {
  if ([System.IO.Path]::IsPathRooted($BuildDirectory)) {
    $buildDir = $BuildDirectory
  } else {
    $buildDir = Join-Path $root $BuildDirectory
  }
}

if (-not (Test-Path (Join-Path $serverDir 'CMakeLists.txt'))) {
  throw 'server/CMakeLists.txt not found; run this script inside the repository.'
}

function Find-VsRoot {
  $candidates = New-Object System.Collections.Generic.List[string]

  foreach ($name in @('AH_VS_ROOT', 'VSINSTALLDIR')) {
    $value = [Environment]::GetEnvironmentVariable($name)
    if ($value) { $candidates.Add($value) }
  }

  $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
  if (Test-Path $vswhere) {
    # Prefer the newest (latest) installation; then fall back to all installations.
    $latest = & $vswhere -latest -prerelease -products * -property installationPath 2>$null
    foreach ($path in $latest) {
      if ($path) { $candidates.Add($path.Trim()) }
    }
    $found = & $vswhere -all -prerelease -products * -property installationPath 2>$null
    foreach ($path in $found) {
      if ($path) { $candidates.Add($path.Trim()) }
    }
  }

  foreach ($base in @(${env:ProgramFiles}, ${env:ProgramFiles(x86)})) {
    if (-not $base) { continue }
    $vsDir = Join-Path $base 'Microsoft Visual Studio'
    if (Test-Path $vsDir) {
      foreach ($major in Get-ChildItem $vsDir -Directory -ErrorAction SilentlyContinue) {
        foreach ($edition in Get-ChildItem $major.FullName -Directory -ErrorAction SilentlyContinue) {
          $candidates.Add($edition.FullName)
        }
      }
    }
  }

  foreach ($candidate in $candidates) {
    if (Test-Path (Join-Path $candidate 'Common7\Tools\VsDevCmd.bat')) {
      return $candidate
    }
  }
  return $null
}

$vsRoot = Find-VsRoot
if (-not $vsRoot) {
  throw 'Visual Studio not found. Set AH_VS_ROOT to the install dir containing Common7\Tools\VsDevCmd.bat.'
}

# Import VsDevCmd environment (cl.exe / link.exe / Windows SDK)
$vsDevCmd = Join-Path $vsRoot 'Common7\Tools\VsDevCmd.bat'
$envLines = cmd /c "`"$vsDevCmd`" -arch=x64 -host_arch=x64 -no_logo && set"
if ($LASTEXITCODE -ne 0) {
  throw "VsDevCmd.bat failed (exit $LASTEXITCODE)"
}
foreach ($line in $envLines) {
  if ($line -match '^([^=]+)=(.*)$') {
    $name = $matches[1]
    $value = $matches[2]
    if ($name -match '^[A-Za-z_][A-Za-z0-9_()]*$') {
      [Environment]::SetEnvironmentVariable($name, $value, 'Process')
    }
  }
}

$cl = Get-Command cl.exe -ErrorAction SilentlyContinue
if (-not $cl) {
  throw 'cl.exe not on PATH: VsDevCmd environment import failed.'
}

# Force English MSVC diagnostics so CMake can filter /showIncludes lines.
$env:VSLANG = '1033'

$ninjaDir = Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja'
$generator = 'NMake Makefiles'
if (-not $NoNinja -and (Test-Path (Join-Path $ninjaDir 'ninja.exe'))) {
  $env:PATH = $ninjaDir + ';' + $env:PATH
  $generator = 'Ninja'
}

if ($Clean -and (Test-Path $buildDir)) {
  Write-Host '[build] cleaning server/build ...'
  Remove-Item -Recurse -Force $buildDir
}

Write-Host "[build] VS         : $vsRoot"
Write-Host "[build] generator  : $generator"
Write-Host "[build] config     : $Configuration"

& cmake -S $serverDir -B $buildDir -G $generator "-DAH_BUILD_ID=$buildId" "-DCMAKE_BUILD_TYPE=$Configuration"
if ($LASTEXITCODE -ne 0) {
  throw "cmake configure failed (exit $LASTEXITCODE)"
}

$buildOutput = & cmake --build $buildDir --config $Configuration --parallel 2>&1
$buildExit = $LASTEXITCODE
# Filter localized MSVC /showIncludes lines (CMake fails to filter them on CJK code pages).
# Pattern is ASCII-only: "<localized prefix>:<spaces><drive>:\..." and excludes real diagnostics.
$buildOutput | Where-Object { $_ -notmatch '^[^\[\(]+:\s+[A-Za-z]:\\' } | ForEach-Object { Write-Host $_ }
$buildOutput | Out-File -FilePath (Join-Path $buildDir 'build.log') -Encoding utf8
if ($buildExit -ne 0) {
  throw "cmake build failed (exit $buildExit); see server/build/build.log"
}

$exe = Join-Path $buildDir 'accepthub-server.exe'
if (-not (Test-Path $exe)) {
  $exe = Join-Path (Join-Path $buildDir $Configuration) 'accepthub-server.exe'
}
if (-not (Test-Path $exe)) {
  throw 'build artifact accepthub-server.exe not found'
}

$item = Get-Item $exe
$rel = $exe
if ($exe.StartsWith($root, [System.StringComparison]::OrdinalIgnoreCase)) {
  $rel = $exe.Substring($root.Length).TrimStart('\', '/')
}
Write-Host ''
Write-Host "[done] artifact: $rel"
Write-Host ("[done] size    : {0:N0} bytes ({1:N2} MB)" -f $item.Length, ($item.Length / 1MB))