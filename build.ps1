#requires -Version 5.1
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 QQK
<#
.SYNOPSIS
  Builds SVT-AV1, libaom and libavif (static) and the plavif front-end
  plavif.exe for Windows x64 and packages them into .\dist.

.DESCRIPTION
  Requirements:
    * Visual Studio 2022 Build Tools (or VS 2022) with the C++ x64 toolchain
      and the bundled CMake + Ninja (both ship with the VS installer).
    * Git, PowerShell 5.1+.
    * Perl for the libaom build. Git for Windows ships a suitable perl.exe.
  NASM is downloaded to .\deps\nasm (pinned version, SHA-256 verified) when
  it is not present yet.

.PARAMETER Clean
  Remove .\build and .\dist before building.

.PARAMETER SkipTests
  Do not run the Python end-to-end tests after packaging.

.NOTES
  The version is read from the repository-root VERSION file (single source of
  truth). Use tools\release.ps1 to update the version and create a release tag.
#>
[CmdletBinding()]
param(
  [switch]$Clean,
  [switch]$SkipTests
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$buildDir = Join-Path $root 'build'
$distDir = Join-Path $root 'dist'
$depsDir = Join-Path $root 'deps'

# Version: single source of truth is the repository-root VERSION file.
$versionFile = Join-Path $root 'VERSION'
if (-not (Test-Path -LiteralPath $versionFile)) {
  Write-Host 'ERROR: VERSION file not found.' -ForegroundColor Red
  exit 1
}
$plavifVersion = ([System.IO.File]::ReadAllText($versionFile)).Trim()
if ($plavifVersion -notmatch '^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?(\+[0-9A-Za-z.-]+)?$') {
  Write-Host "ERROR: invalid version '$plavifVersion' in VERSION (expected SemVer such as 0.1.0)" -ForegroundColor Red
  exit 1
}

function Write-Step([string]$msg) {
  Write-Host ''
  Write-Host "=== $msg ===" -ForegroundColor Cyan
}

function Fail([string]$msg) {
  Write-Host "ERROR: $msg" -ForegroundColor Red
  exit 1
}

# Verify VERSION / README.md / docs\build.md consistency before building.
$checkVersionScript = Join-Path $root 'tools\check-version.ps1'
if (-not (Test-Path -LiteralPath $checkVersionScript)) { Fail 'tools\check-version.ps1 not found.' }
& $checkVersionScript
if ($LASTEXITCODE -ne 0) { Fail 'version consistency check failed.' }

# Verify that the vendored common core matches its fixed-commit pin file.
$checkCommonScript = Join-Path $root 'common\pltools-common\tools\check-import.ps1'
if (-not (Test-Path -LiteralPath $checkCommonScript)) { Fail 'common core check-import.ps1 not found.' }
& $checkCommonScript
if ($LASTEXITCODE -ne 0) { Fail 'common core snapshot check failed.' }

# --- Locate Visual Studio Build Tools --------------------------------------
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path $vswhere)) { Fail 'vswhere.exe not found. Install Visual Studio 2022 Build Tools.' }
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) { Fail 'No Visual Studio installation with the C++ x64 toolchain was found.' }
$vsPath = ($vsPath | Select-Object -First 1).Trim()
$vsDevCmd = Join-Path $vsPath 'Common7\Tools\VsDevCmd.bat'
$cmake = Join-Path $vsPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$ninja = Join-Path $vsPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
if (-not (Test-Path $cmake)) { $cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source }
if (-not (Test-Path $ninja)) { $ninja = (Get-Command ninja -ErrorAction SilentlyContinue).Source }
if (-not $cmake -or -not $ninja) { Fail 'cmake.exe / ninja.exe not found.' }
if (-not (Test-Path $vsDevCmd)) { Fail "VsDevCmd.bat not found at $vsDevCmd" }

if ($Clean) {
  Write-Step 'Cleaning build/ and dist/'
  foreach ($d in @($buildDir, $distDir)) {
    if (Test-Path $d) { Remove-Item -Recurse -Force $d }
  }
}
if (-not (Test-Path $buildDir)) { New-Item -ItemType Directory -Path $buildDir | Out-Null }
if (-not (Test-Path $depsDir)) { New-Item -ItemType Directory -Path $depsDir | Out-Null }

# --- 1. NASM and Perl -------------------------------------------------------
Write-Step '1/7 Preparing NASM and Perl'
$nasmVersion = '2.16.03'
$nasmSha256 = '3EE4782247BCB874378D02F7EAB4E294A84D3D15F3F6EE2DE2F47A46AA7226E6'
$nasmZipName = "nasm-$nasmVersion-win64.zip"
$nasmZip = Join-Path $depsDir $nasmZipName
$nasmDir = Join-Path $depsDir "nasm\nasm-$nasmVersion"
$nasmExe = Join-Path $nasmDir 'nasm.exe'
if (-not (Test-Path -LiteralPath $nasmExe)) {
  if (-not (Test-Path -LiteralPath $nasmZip)) {
    $nasmUrl = "https://www.nasm.us/pub/nasm/releasebuilds/$nasmVersion/win64/$nasmZipName"
    Write-Host "  downloading $nasmUrl"
    try {
      Invoke-WebRequest -UseBasicParsing -Uri $nasmUrl -OutFile $nasmZip
    } catch {
      Fail "cannot download NASM: $_"
    }
  }
  $hash = (Get-FileHash -LiteralPath $nasmZip -Algorithm SHA256).Hash
  if ($hash -ne $nasmSha256) {
    Fail "NASM archive SHA-256 mismatch (expected $nasmSha256, got $hash)"
  }
  Expand-Archive -LiteralPath $nasmZip -DestinationPath (Join-Path $depsDir 'nasm') -Force
  if (-not (Test-Path -LiteralPath $nasmExe)) { Fail "nasm.exe not found at $nasmExe after extraction." }
}
Write-Host "  NASM : $nasmExe"

# libaom needs Perl. Prefer the perl.exe shipped with Git for Windows (Git is
# already required by this build) and fall back to a perl on PATH.
$perlDir = $null
$gitCmd = Get-Command git -ErrorAction SilentlyContinue
if ($gitCmd) {
  $gitRoot = Split-Path -Parent (Split-Path -Parent $gitCmd.Source)
  $gitPerlDir = Join-Path $gitRoot 'usr\bin'
  if (Test-Path -LiteralPath (Join-Path $gitPerlDir 'perl.exe')) { $perlDir = $gitPerlDir }
}
if (-not $perlDir) {
  $perlCmd = Get-Command perl -ErrorAction SilentlyContinue
  if ($perlCmd) { $perlDir = Split-Path -Parent $perlCmd.Source }
}
if (-not $perlDir) { Fail 'perl.exe not found. Install Git for Windows (which ships Perl) or Perl itself.' }
Write-Host "  Perl : $perlDir"

Write-Host "Visual Studio : $vsPath"
Write-Host "CMake         : $cmake"
Write-Host "Ninja         : $ninja"
Write-Host "Version       : $plavifVersion"

function Invoke-DevStep {
  param([string]$Name, [string]$CommandLine, [string]$ExtraPath = '')
  $bat = Join-Path $env:TEMP ("plavif_build_step_" + [guid]::NewGuid().ToString('N') + ".bat")
  $log = Join-Path $buildDir "$Name.log"
  if (-not (Test-Path $buildDir)) { New-Item -ItemType Directory -Path $buildDir | Out-Null }
  $pathLine = ''
  if ($ExtraPath) { $pathLine = "set `"PATH=$ExtraPath;%PATH%`"`r`n" }
  $content = "@echo off`r`ncall `"$vsDevCmd`" -arch=x64 -host_arch=x64 -no_logo >nul 2>&1`r`nif errorlevel 1 exit /b 1`r`n$pathLine$CommandLine`r`n"
  Set-Content -Path $bat -Value $content -Encoding OEM
  $prev = $ErrorActionPreference
  $ErrorActionPreference = 'Continue'
  try {
    & cmd.exe /d /c "`"$bat`"" *> $log
    $code = $LASTEXITCODE
  } finally {
    $ErrorActionPreference = $prev
    Remove-Item -Force -ErrorAction SilentlyContinue $bat
  }
  if ($code -ne 0) {
    Write-Host "--- last lines of $log ---" -ForegroundColor Yellow
    Get-Content $log -Tail 40 | ForEach-Object { Write-Host $_ }
    Fail "Step '$Name' failed with exit code $code"
  }
  Write-Host "  $Name : ok"
}

# --- 2. Submodules ----------------------------------------------------------
Write-Step '2/7 Preparing submodules'
$submodules = @('libavif', 'SVT-AV1', 'aom')
$missing = @()
foreach ($m in $submodules) {
  if (-not (Test-Path (Join-Path (Join-Path $root $m) 'CMakeLists.txt'))) { $missing += $m }
}
if ($missing.Count -gt 0) {
  if (Test-Path (Join-Path $root '.git')) {
    Write-Host "  initializing submodules: $($missing -join ', ')"
    & git -C $root submodule update --init --depth 1 --recommend-shallow @missing
    if ($LASTEXITCODE -ne 0) {
      Write-Host '  shallow update failed; retrying without --depth ...'
      & git -C $root submodule update --init @missing
    }
    if ($LASTEXITCODE -ne 0) { Fail 'git submodule update failed' }
  }
}
foreach ($m in $submodules) {
  if (-not (Test-Path (Join-Path (Join-Path $root $m) 'CMakeLists.txt'))) {
    Fail "submodule source not found at $m. Run 'git submodule update --init $m' first."
  }
}
Write-Host '  all submodules are present'

$rootFwd = $root -replace '\\', '/'
$trimInclude = (Join-Path $root 'plavif\trim_paths.cmake') -replace '\\', '/'
$trimArgs = "-DCMAKE_PROJECT_INCLUDE=`"$trimInclude`" -DPLAVIF_TRIM_ROOT=`"$rootFwd`""
$cmakeFwd = $cmake -replace '\\', '/'
$ninjaFwd = $ninja -replace '\\', '/'
$nasmFwd = $nasmExe -replace '\\', '/'
$perlNasmPath = "$perlDir;$nasmDir"

# --- 3. SVT-AV1 (static encoder) -------------------------------------------
Write-Step '3/7 Building SVT-AV1 (static, MSVC /MT)'
$svtBuild = Join-Path $buildDir 'svt'
$svtBin = Join-Path $svtBuild 'bin'
$svtCfg = @(
  "`"$cmakeFwd`" -S `"$rootFwd/SVT-AV1`" -B `"$($svtBuild -replace '\\','/')`" -G Ninja -DCMAKE_MAKE_PROGRAM=`"$ninjaFwd`"",
  '-DCMAKE_BUILD_TYPE=Release',
  '-DBUILD_SHARED_LIBS=OFF',
  '-DBUILD_APPS=OFF',
  '-DBUILD_TESTING=OFF',
  '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded',
  "-DCMAKE_ASM_NASM_COMPILER=`"$nasmFwd`"",
  "-DCMAKE_OUTPUT_DIRECTORY=`"$($svtBin -replace '\\','/')`"",
  $trimArgs
) -join ' '
Invoke-DevStep 'svt-configure' $svtCfg
Invoke-DevStep 'svt-build' ("`"$cmakeFwd`" --build `"$($svtBuild -replace '\\','/')`" --target SvtAv1Enc --parallel")
$svtLib = Join-Path $svtBin 'SvtAv1Enc.lib'
if (-not (Test-Path -LiteralPath $svtLib)) { Fail "SVT-AV1 library not found: $svtLib" }
# libavif's Findsvt looks for svt-av1/EbSvtAv1Enc.h under SVT_INCLUDE_DIR.
$svtInclude = Join-Path $svtBuild 'include'
$svtApiHeaders = Join-Path $svtInclude 'svt-av1'
if (Test-Path $svtApiHeaders) { Remove-Item -Recurse -Force $svtApiHeaders }
New-Item -ItemType Directory -Path $svtApiHeaders -Force | Out-Null
Copy-Item (Join-Path $root 'SVT-AV1\Source\API\*.h') $svtApiHeaders -Force

# --- 4. libaom (static encoder) ---------------------------------------------
Write-Step '4/7 Building libaom (static encoder, MSVC /MT)'
$aomBuild = Join-Path $buildDir 'aom'
$aomCfg = @(
  "`"$cmakeFwd`" -S `"$rootFwd/aom`" -B `"$($aomBuild -replace '\\','/')`" -G Ninja -DCMAKE_MAKE_PROGRAM=`"$ninjaFwd`"",
  '-DCMAKE_BUILD_TYPE=Release',
  '-DBUILD_SHARED_LIBS=OFF',
  '-DENABLE_TESTS=OFF',
  '-DENABLE_TOOLS=OFF',
  '-DENABLE_DOCS=OFF',
  '-DENABLE_EXAMPLES=OFF',
  '-DENABLE_NASM=ON',
  '-DCONFIG_AV1_DECODER=0',
  '-DCONFIG_AV1_ENCODER=1',
  '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded',
  $trimArgs
) -join ' '
Invoke-DevStep 'aom-configure' $aomCfg $perlNasmPath
Invoke-DevStep 'aom-build' ("`"$cmakeFwd`" --build `"$($aomBuild -replace '\\','/')`" --target aom --parallel") $perlNasmPath
$aomLib = Join-Path $aomBuild 'aom.lib'
if (-not (Test-Path -LiteralPath $aomLib)) { Fail "libaom library not found: $aomLib" }

# --- 5. libavif (static, merged) --------------------------------------------
Write-Step '5/7 Building libavif (static, MSVC /MT)'
$avifBuild = Join-Path $buildDir 'libavif'
$libavifSrc = Join-Path $root 'libavif'
$avifCfg = @(
  "`"$cmakeFwd`" -S `"$rootFwd/libavif`" -B `"$($avifBuild -replace '\\','/')`" -G Ninja -DCMAKE_MAKE_PROGRAM=`"$ninjaFwd`"",
  '-DCMAKE_BUILD_TYPE=Release',
  '-DBUILD_SHARED_LIBS=OFF',
  '-DAVIF_BUILD_APPS=OFF',
  '-DAVIF_BUILD_TESTS=OFF',
  '-DAVIF_BUILD_EXAMPLES=OFF',
  '-DAVIF_BUILD_MAN_PAGES=OFF',
  '-DAVIF_CODEC_DAV1D=OFF',
  '-DAVIF_CODEC_LIBGAV1=OFF',
  '-DAVIF_CODEC_RAV1E=OFF',
  '-DAVIF_CODEC_AVM=OFF',
  '-DAVIF_CODEC_SVT=SYSTEM',
  "-DSVT_INCLUDE_DIR=`"$($svtInclude -replace '\\','/')`"",
  "-DSVT_LIBRARY=`"$($svtLib -replace '\\','/')`"",
  '-DAVIF_CODEC_AOM=SYSTEM',
  '-DAVIF_CODEC_AOM_ENCODE=ON',
  '-DAVIF_CODEC_AOM_DECODE=OFF',
  "-DAOM_INCLUDE_DIR=`"$rootFwd/aom`"",
  "-DAOM_LIBRARY=`"$($aomLib -replace '\\','/')`"",
  '-DAVIF_LIBYUV=OFF',
  '-DAVIF_LIBSHARPYUV=OFF',
  '-DAVIF_ZLIBPNG=OFF',
  '-DAVIF_JPEG=OFF',
  '-DAVIF_LIBXML2=OFF',
  '-DAVIF_ARGPARSE=OFF',
  '-DAVIF_GTEST=OFF',
  '-DAVIF_ENABLE_WERROR=OFF',
  '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded',
  $trimArgs
) -join ' '
Invoke-DevStep 'libavif-configure' $avifCfg
Invoke-DevStep 'libavif-build' ("`"$cmakeFwd`" --build `"$($avifBuild -replace '\\','/')`" --target avif_static --parallel")
$avifLib = Join-Path $avifBuild 'avif.lib'
if (-not (Test-Path -LiteralPath $avifLib)) { Fail "libavif library not found: $avifLib" }

# --- 6. plavif (PhotoLab-compatible front-end) ------------------------------
Write-Step '6/7 Building plavif.exe (front-end)'
$wrapperSrc = (Join-Path $root 'plavif') -replace '\\', '/'
$wrapperBuild = (Join-Path $buildDir 'plavif') -replace '\\', '/'
$frontCfg = @(
  "`"$cmakeFwd`" -S `"$wrapperSrc`" -B `"$wrapperBuild`" -G Ninja -DCMAKE_MAKE_PROGRAM=`"$ninjaFwd`"",
  '-DCMAKE_BUILD_TYPE=Release',
  "-DLIBAVIF_ROOT=`"$rootFwd/libavif`"",
  "-DSVT_INCLUDE_DIR=`"$($svtInclude -replace '\\','/')`"",
  "-DAVIF_LIBRARY=`"$($avifLib -replace '\\','/')`"",
  "-DSVT_LIBRARY=`"$($svtLib -replace '\\','/')`"",
  "-DAOM_LIBRARY=`"$($aomLib -replace '\\','/')`"",
  $trimArgs
) -join ' '
Invoke-DevStep 'plavif-configure' $frontCfg
Invoke-DevStep 'plavif-build' ("`"$cmakeFwd`" --build `"$wrapperBuild`" --parallel")

# --- 7. Package dist/ --------------------------------------------------------
Write-Step '7/7 Packaging dist/'
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)

function Copy-RequiredFile {
  param([string]$Source, [string]$DestDir, [string]$Name)
  if (-not (Test-Path $Source)) { Fail "Missing file: $Source" }
  Copy-Item $Source (Join-Path $DestDir $Name) -Force
}

if (Test-Path $distDir) { Remove-Item -Recurse -Force $distDir }
New-Item -ItemType Directory -Path $distDir | Out-Null
New-Item -ItemType Directory -Path (Join-Path $distDir 'licenses') | Out-Null

$docsSrc = Join-Path $root 'docs'
if (-not (Test-Path $docsSrc)) { Fail "Missing docs directory: $docsSrc" }

Copy-RequiredFile (Join-Path $buildDir 'plavif\plavif.exe') $distDir 'plavif.exe'
Copy-RequiredFile (Join-Path $root 'plavif\plavif.ini') $distDir 'plavif.ini'
Copy-RequiredFile (Join-Path $root 'README.md') $distDir 'README.md'
Copy-RequiredFile (Join-Path $root 'LICENSE') $distDir 'LICENSE'
Copy-RequiredFile (Join-Path $root 'THIRD_PARTY_NOTICES.md') $distDir 'THIRD_PARTY_NOTICES.md'
Copy-Item $docsSrc (Join-Path $distDir 'docs') -Recurse -Force

# License texts for the statically linked components. fastfeat is compiled into
# both SvtAv1Enc and libaom; x86inc is the NASM macro header used by libaom's
# x86 assembly.
$licDir = Join-Path $distDir 'licenses'
Copy-RequiredFile (Join-Path $root 'LICENSE') $licDir 'LICENSE.plavif'
Copy-RequiredFile (Join-Path $root 'common\pltools-common\LICENSE') $licDir 'LICENSE.pltools-common'
Copy-RequiredFile (Join-Path $root 'libavif\LICENSE') $licDir 'LICENSE.libavif'
Copy-RequiredFile (Join-Path $root 'SVT-AV1\LICENSE.md') $licDir 'LICENSE.SVT-AV1'
Copy-RequiredFile (Join-Path $root 'SVT-AV1\PATENTS.md') $licDir 'PATENTS.SVT-AV1'
Copy-RequiredFile (Join-Path $root 'SVT-AV1\third_party\fastfeat\LICENSE') $licDir 'LICENSE.SVT-AV1-fastfeat'
Copy-RequiredFile (Join-Path $root 'aom\LICENSE') $licDir 'LICENSE.aom'
Copy-RequiredFile (Join-Path $root 'aom\PATENTS') $licDir 'PATENTS.aom'
Copy-RequiredFile (Join-Path $root 'aom\third_party\fastfeat\LICENSE') $licDir 'LICENSE.aom-fastfeat'
$x86inc = Join-Path $root 'aom\third_party\x86inc\x86inc.asm'
if (-not (Test-Path $x86inc)) { Fail "Missing file: $x86inc" }
$notice = @(
  'x86inc.asm (x264asm abstraction layer) license notice',
  '=====================================================',
  'The libaom x86 assembly build uses third_party/x86inc/x86inc.asm.',
  ''
) + (Get-Content -LiteralPath $x86inc -TotalCount 22)
[System.IO.File]::WriteAllLines((Join-Path $licDir 'LICENSE.aom-x86inc.txt'), $notice, $utf8NoBom)
$aomHighway = Join-Path $root 'aom\third_party\highway\LICENSE-BSD3'
if (Test-Path $aomHighway) {
  Copy-Item $aomHighway (Join-Path $licDir 'LICENSE.aom-highway') -Force
}

# Verify that the builder's absolute paths did not leak into the binary
# (trim_paths.cmake must reach every dependency, including SVT-AV1).
if ($root.Length -gt 3) {
  $exePath = Join-Path $distDir 'plavif.exe'
  $exeText = [System.Text.Encoding]::GetEncoding(28591).GetString(
    [System.IO.File]::ReadAllBytes($exePath))
  foreach ($leakNeedle in @(($root + '\'), (($root -replace '\\', '/') + '/'))) {
    if ($exeText.IndexOf($leakNeedle, [System.StringComparison]::Ordinal) -ge 0) {
      Fail "builder path '$leakNeedle' is embedded in plavif.exe (trim_paths.cmake not applied?)"
    }
  }
}

# Verify that the packaged executable reports the version from VERSION.
$versionOut = (& (Join-Path $distDir 'plavif.exe') --version | Out-String).Trim()
if ($LASTEXITCODE -ne 0 -or -not $versionOut.StartsWith("plavif $plavifVersion ")) {
  Fail "binary version check failed: expected 'plavif $plavifVersion ...', got '$versionOut'"
}

Write-Host ''
Write-Host '  dist\ (plavif)'
Get-ChildItem $distDir -File | Sort-Object Name | ForEach-Object {
  Write-Host ("    {0,-24} {1,12:N0} bytes" -f $_.Name, $_.Length)
}
Write-Host ("    licenses/                {0} files" -f (Get-ChildItem $licDir).Count)
Write-Host ("  version string: {0}" -f $versionOut)

# --- Optional tests ----------------------------------------------------------
if (-not $SkipTests) {
  $venvPy = Join-Path $root '.venv\Scripts\python.exe'
  if (Test-Path $venvPy) {
    Write-Step 'Running tests'
    if (-not (Test-Path (Join-Path $root 'tests\data\photo_orient6_8.png'))) {
      Write-Host '  generating tests/data ...'
      & $venvPy (Join-Path $root 'tests\make_testdata.py')
      if ($LASTEXITCODE -ne 0) { Fail 'tests\make_testdata.py failed' }
    }
    & $venvPy (Join-Path $root 'tests\run_tests.py')
    if ($LASTEXITCODE -ne 0) { Fail 'tests failed' }
  } else {
    Write-Host '(.venv not found: skipping Python tests)'
    Write-Host '  To run tests: python -m venv .venv; .\.venv\Scripts\python.exe -m pip install -r tests\requirements.txt; .\build.ps1'
  }
}

Write-Host ''
Write-Host "Build complete. Binaries are in: $distDir" -ForegroundColor Green
