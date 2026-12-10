param(
    [string]$Compiler,
    [string]$SdkVersion = '10.0.26100.0'
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$source = Join-Path $root 'out\deps\libarchive'
$build = Join-Path $root 'out\deps\libarchive-uwp-build'
$prefix = Join-Path $root 'out\deps\libarchive-uwp'
$patch = Join-Path $PSScriptRoot 'libarchive-uwp.patch'
$revision = '03036ffa409a2aa1c5bbad35be2202641a040fda'

if (-not $Compiler) {
    $cache = Join-Path $root 'out\build\uwp-ninja2\CMakeCache.txt'
    if (Test-Path -LiteralPath $cache) {
        $line = Get-Content -LiteralPath $cache |
            Where-Object { $_ -match '^CMAKE_C_COMPILER:STRING=' } |
            Select-Object -First 1
        if ($line) { $Compiler = $line.Split('=', 2)[1] }
    }
    if (-not $Compiler) {
        $command = Get-Command clang-cl.exe -ErrorAction SilentlyContinue
        if ($command) { $Compiler = $command.Source }
    }
}
if (-not $Compiler -or -not (Test-Path -LiteralPath $Compiler)) {
    throw 'Pass the clang-cl.exe path with -Compiler.'
}

if (-not (Test-Path -LiteralPath (Join-Path $source '.git'))) {
    New-Item -ItemType Directory -Path (Split-Path $source) -Force | Out-Null
    & git clone --depth 1 --branch v3.8.11 https://github.com/libarchive/libarchive.git $source
    if ($LASTEXITCODE -ne 0) { throw 'Could not download libarchive.' }
}
if ((& git -C $source rev-parse HEAD).Trim() -ne $revision) {
    throw 'libarchive source is at a different revision.'
}

& git -C $source apply --check $patch 2>$null
if ($LASTEXITCODE -eq 0) {
    & git -C $source apply $patch
    if ($LASTEXITCODE -ne 0) { throw 'Could not apply the UWP patch.' }
} else {
    & git -C $source apply -R --check $patch
    if ($LASTEXITCODE -ne 0) { throw 'libarchive source has unexpected edits.' }
}

$options = @(
    '-S', $source, '-B', $build, '-G', 'Ninja',
    '-DCMAKE_SYSTEM_NAME=WindowsStore',
    "-DCMAKE_SYSTEM_VERSION=$SdkVersion",
    "-DCMAKE_C_COMPILER=$Compiler",
    '-DCMAKE_C_FLAGS=/DWINAPI_FAMILY=WINAPI_FAMILY_APP',
    '-DCMAKE_BUILD_TYPE=Release',
    '-DBUILD_SHARED_LIBS=OFF',
    '-DENABLE_TEST=OFF', '-DENABLE_TAR=OFF', '-DENABLE_CPIO=OFF',
    '-DENABLE_CAT=OFF', '-DENABLE_UNZIP=OFF',
    '-DENABLE_OPENSSL=OFF', '-DENABLE_CNG=OFF',
    '-DENABLE_ZLIB=OFF', '-DENABLE_LZMA=OFF', '-DENABLE_BZip2=OFF',
    '-DENABLE_LZ4=OFF', '-DENABLE_ZSTD=OFF',
    '-DENABLE_LIBXML2=OFF', '-DENABLE_BSDXML=OFF',
    '-DENABLE_EXPAT=OFF', '-DENABLE_WIN32_XMLLITE=OFF',
    '-DENABLE_ICONV=OFF', '-DENABLE_ACL=OFF', '-DENABLE_XATTR=OFF'
)
& cmake @options
if ($LASTEXITCODE -ne 0) { throw 'libarchive configuration failed.' }
& cmake --build $build --target archive_static -j 8
if ($LASTEXITCODE -ne 0) { throw 'libarchive build failed.' }
& cmake --install $build --prefix $prefix
if ($LASTEXITCODE -ne 0) { throw 'libarchive install failed.' }
Copy-Item -LiteralPath (Join-Path $source 'COPYING') -Destination (Join-Path $prefix 'share\libarchive-COPYING')
Write-Output $prefix
