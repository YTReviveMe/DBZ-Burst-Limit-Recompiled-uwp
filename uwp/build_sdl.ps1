param(
    [string]$SdkVersion = '10.0.26100.0'
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$source = Join-Path $root 'out\deps\sdl3-uwp'
$build = Join-Path $root 'out\build\sdl-uwp-external'
$prefix = Join-Path $root 'out\sdl-uwp-shared'
$options = Join-Path $PSScriptRoot 'sdl_build_options.cmake'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vsRoot = & $vswhere -latest -products '*' -property installationPath
$vsDevCmd = Join-Path $vsRoot 'Common7\Tools\VsDevCmd.bat'
$settings = & cmd.exe /d /c "`"$vsDevCmd`" -arch=x64 -host_arch=x64 -app_platform=UWP >nul && set"
if ($LASTEXITCODE -ne 0) { throw 'Visual Studio tools were not found.' }
foreach ($name in @('INCLUDE', 'LIB', 'LIBPATH', 'PATH')) {
    $entry = $settings | Where-Object { $_ -match "^$name=" } | Select-Object -First 1
    if (-not $entry) { throw "Missing $name from Visual Studio tools." }
    [Environment]::SetEnvironmentVariable($name, $entry.Substring($name.Length + 1), 'Process')
}

& cmake -S $source -B $build -G Ninja `
    '-DCMAKE_SYSTEM_NAME=WindowsStore' `
    "-DCMAKE_SYSTEM_VERSION=$SdkVersion" `
    '-DCMAKE_BUILD_TYPE=Release' `
    "-DCMAKE_INSTALL_PREFIX=$prefix" `
    "-DCMAKE_PROJECT_INCLUDE=$options" `
    "-DSOURCE_RELEASE_ROOT=$root" `
    '-DCMAKE_C_FLAGS=/DWIN32 /D_WINDOWS /DUNICODE /D_UNICODE' `
    '-DCMAKE_CXX_FLAGS=/DWIN32 /D_WINDOWS /DUNICODE /D_UNICODE /EHsc' `
    '-DCMAKE_SHARED_LINKER_FLAGS=/PDBALTPATH:SDL3.pdb' `
    '-DSDL_SHARED=ON' '-DSDL_STATIC=OFF' '-DSDL_TEST_LIBRARY=OFF' '-DSDL_EXAMPLES=OFF'
if ($LASTEXITCODE -ne 0) { throw 'SDL configuration failed.' }

& cmake --build $build --target SDL3-shared -j 8
if ($LASTEXITCODE -ne 0) { throw 'SDL build failed.' }

& cmake --install $build --prefix $prefix
if ($LASTEXITCODE -ne 0) { throw 'SDL installation failed.' }

Write-Output $prefix
