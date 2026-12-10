param(
    [Parameter(Mandatory = $true)][string]$Compiler,
    [string]$IsoPath,
    [string]$SdkVersion = '10.0.26100.0',
    [string]$PackagePath,
    [string]$CertificateThumbprint
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$build = Join-Path $root 'out\build\uwp-source-release'
$sdlConfig = Join-Path $root 'out\sdl-uwp-shared\cmake'
$archive = Join-Path $root 'out\deps\libarchive-uwp'
$codegen = Join-Path $root 'out\build\rexglue-host-release\bin\rexglue.exe'
$xex = Join-Path $root 'game_data_root\default.xex'

if (-not (Test-Path -LiteralPath $Compiler)) { throw 'Compiler not found.' }
if ($IsoPath) {
    & python (Join-Path $PSScriptRoot 'extract_xex.py') $IsoPath $xex
    if ($LASTEXITCODE -ne 0) { throw 'Could not extract default.xex.' }
}
if (-not (Test-Path -LiteralPath $xex)) {
    throw 'Provide -IsoPath or place the USA default.xex in game_data_root.'
}

& (Join-Path $PSScriptRoot 'prepare_source.ps1')
if (-not $?) { throw 'Source preparation failed.' }
& (Join-Path $PSScriptRoot 'build_host_tools.ps1') -Compiler $Compiler
if (-not $?) { throw 'Host tool build failed.' }
& (Join-Path $PSScriptRoot 'build_sdl.ps1') -SdkVersion $SdkVersion
if (-not $?) { throw 'SDL build failed.' }
& (Join-Path $PSScriptRoot 'build_libarchive.ps1') -Compiler $Compiler -SdkVersion $SdkVersion
if (-not $?) { throw 'Libarchive build failed.' }

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vsRoot = & $vswhere -latest -products '*' -property installationPath
$msvc = Get-ChildItem -LiteralPath (Join-Path $vsRoot 'VC\Tools\MSVC') -Directory |
    Sort-Object Name -Descending | Select-Object -First 1
$store = Join-Path $msvc.FullName 'lib\x64\store'
if (-not (Test-Path -LiteralPath (Join-Path $store 'msvcprt.lib'))) {
    throw 'Visual C++ Store libraries were not found.'
}

& cmake -S $root -B $build -G Ninja `
    '-DCMAKE_SYSTEM_NAME=WindowsStore' "-DCMAKE_SYSTEM_VERSION=$SdkVersion" `
    '-DCMAKE_SYSTEM_PROCESSOR=AMD64' `
    "-DCMAKE_C_COMPILER=$Compiler" "-DCMAKE_CXX_COMPILER=$Compiler" `
    '-DCMAKE_BUILD_TYPE=Release' `
    '-DCMAKE_C_FLAGS=/arch:AVX /DWINAPI_FAMILY=WINAPI_FAMILY_APP' `
    '-DCMAKE_CXX_FLAGS=/arch:AVX /EHsc /clang:-fno-char8_t /DWINAPI_FAMILY=WINAPI_FAMILY_APP' `
    '-DCMAKE_EXE_LINKER_FLAGS=WindowsApp.lib' `
    "-DUWP_STORE_LIB_DIR=$store" `
    "-DREXGLUE_CODEGEN_EXECUTABLE=$codegen" `
    "-DREXGLUE_OUTPUT_DIR=$build\bin" `
    "-DREXGLUE_SDL3_DIR=$sdlConfig" "-DSDL3_DIR=$sdlConfig" `
    "-DBURSTLIMIT_LIBARCHIVE_ROOT=$archive" `
    '-DREXGLUE_BUILD_TESTS=OFF' '-DREXGLUE_USE_VULKAN=OFF' `
    '-DREXGLUE_ENABLE_DLSS=OFF' '-DREXGLUE_ENABLE_FIDELITYFX=OFF' `
    '-DREXGLUE_ENABLE_FSR_SDK=OFF' `
    '-DBURSTLIMIT_VERSION_OVERRIDE=v0.8.4+e1bab78'
if ($LASTEXITCODE -ne 0) { throw 'UWP configuration failed.' }
& cmake --build $build --target burstlimit -j 8
if ($LASTEXITCODE -ne 0) { throw 'UWP build failed.' }

if ($PackagePath) {
    & (Join-Path $PSScriptRoot 'package.ps1') -BuildDirectory $build `
        -OutputPath $PackagePath -CertificateThumbprint $CertificateThumbprint
    if (-not $?) { throw 'Package creation failed.' }
}
