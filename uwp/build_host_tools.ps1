param(
    [string]$Compiler
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$sdl = Join-Path $root 'out\deps\sdl3-host'
$sdlBuild = Join-Path $root 'out\build\sdl-host-upstream'
$sdlPrefix = Join-Path $root 'out\sdl-host-release'
$sdk = Join-Path $root 'thirdparty\rexglue-sdk'
$sdkBuild = Join-Path $root 'out\build\rexglue-host-release'

if (-not $Compiler) {
    $command = Get-Command clang-cl.exe -ErrorAction SilentlyContinue
    if ($command) { $Compiler = $command.Source }
}
if (-not $Compiler -or -not (Test-Path -LiteralPath $Compiler)) {
    throw 'Pass the clang-cl.exe path with -Compiler.'
}

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vsRoot = & $vswhere -latest -products '*' -property installationPath
$vsDevCmd = Join-Path $vsRoot 'Common7\Tools\VsDevCmd.bat'
$settings = & cmd.exe /d /c "`"$vsDevCmd`" -arch=x64 -host_arch=x64 >nul && set"
if ($LASTEXITCODE -ne 0) { throw 'Visual Studio tools were not found.' }
foreach ($name in @('INCLUDE', 'LIB', 'LIBPATH', 'PATH')) {
    $entry = $settings | Where-Object { $_ -match "^$name=" } | Select-Object -First 1
    if (-not $entry) { throw "Missing $name from Visual Studio tools." }
    [Environment]::SetEnvironmentVariable($name, $entry.Substring($name.Length + 1), 'Process')
}

& cmake -S $sdl -B $sdlBuild -G Ninja `
    "-DCMAKE_C_COMPILER=$Compiler" "-DCMAKE_CXX_COMPILER=$Compiler" `
    '-DCMAKE_BUILD_TYPE=Release' `
    "-DCMAKE_INSTALL_PREFIX=$sdlPrefix" `
    '-DCMAKE_C_FLAGS=/DWIN32 /D_WINDOWS' `
    '-DCMAKE_CXX_FLAGS=/DWIN32 /D_WINDOWS /EHsc' `
    '-DSDL_SHARED=OFF' '-DSDL_STATIC=ON' '-DSDL_TEST_LIBRARY=OFF' '-DSDL_EXAMPLES=OFF'
if ($LASTEXITCODE -ne 0) { throw 'Host SDL configuration failed.' }
& cmake --build $sdlBuild --target SDL3-static -j 8
if ($LASTEXITCODE -ne 0) { throw 'Host SDL build failed.' }
& cmake --install $sdlBuild --prefix $sdlPrefix
if ($LASTEXITCODE -ne 0) { throw 'Host SDL installation failed.' }

$sdlConfig = Join-Path $sdlPrefix 'cmake'
& cmake -S $sdk -B $sdkBuild -G Ninja `
    "-DCMAKE_C_COMPILER=$Compiler" "-DCMAKE_CXX_COMPILER=$Compiler" `
    '-DCMAKE_BUILD_TYPE=Release' `
    '-DCMAKE_C_FLAGS=/arch:AVX' `
    '-DCMAKE_CXX_FLAGS=/arch:AVX /EHsc /clang:-fno-char8_t' `
    '-DCMAKE_EXE_LINKER_FLAGS=/machine:x64' `
    "-DREXGLUE_OUTPUT_DIR=$sdkBuild\bin" `
    "-DREXGLUE_SDL3_DIR=$sdlConfig" "-DSDL3_DIR=$sdlConfig" `
    '-DREXGLUE_BUILD_TESTS=OFF' '-DREXGLUE_USE_VULKAN=OFF' `
    '-DREXGLUE_ENABLE_DLSS=OFF' '-DREXGLUE_ENABLE_FIDELITYFX=OFF' `
    '-DREXGLUE_ENABLE_FSR_SDK=OFF'
if ($LASTEXITCODE -ne 0) { throw 'Host SDK configuration failed.' }
& cmake --build $sdkBuild --target rexglue -j 8
if ($LASTEXITCODE -ne 0) { throw 'Host code generator build failed.' }

Write-Output (Join-Path $sdkBuild 'bin\rexglue.exe')
