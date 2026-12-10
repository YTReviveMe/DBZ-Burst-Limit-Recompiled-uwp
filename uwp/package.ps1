param(
    [Parameter(Mandatory = $true)][string]$BuildDirectory,
    [Parameter(Mandatory = $true)][string]$OutputPath,
    [string]$CertificateThumbprint
)

$ErrorActionPreference = 'Stop'
$source = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$build = (Resolve-Path $BuildDirectory).Path
$exe = Join-Path $build 'burstlimit.exe'
if (-not (Test-Path -LiteralPath $exe)) {
    throw "Missing $exe"
}

$version = ([xml](Get-Content -LiteralPath (Join-Path $PSScriptRoot 'Package.appxmanifest') -Raw)).Package.Identity.Version
$stage = Join-Path $build ("package-$version-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path (Join-Path $stage 'Assets') | Out-Null
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'Package.appxmanifest') -Destination (Join-Path $stage 'AppxManifest.xml')
Copy-Item -LiteralPath (Join-Path $source 'res\burstlimit.png') -Destination (Join-Path $stage 'Assets\Logo.png')
Copy-Item -LiteralPath $exe -Destination $stage
Get-ChildItem -LiteralPath (Join-Path $build 'bin') -Filter '*.dll' | Copy-Item -Destination $stage
$sdlConfig = Get-Content (Join-Path $build 'CMakeCache.txt') |
    Where-Object { $_ -match '^SDL3_DIR:[^=]+=' } |
    Select-Object -First 1
if ($sdlConfig) {
    $sdlPrefix = Split-Path ($sdlConfig.Split('=', 2)[1])
    $sdlLibrary = Join-Path $sdlPrefix 'bin\SDL3.dll'
    if (Test-Path -LiteralPath $sdlLibrary) {
        Copy-Item -LiteralPath $sdlLibrary -Destination $stage
    }
}
foreach ($folder in @('sounds', 'licenses')) {
    $path = Join-Path $build $folder
    if (Test-Path -LiteralPath $path) {
        Copy-Item -LiteralPath $path -Destination $stage -Recurse -Force
    }
}
$archiveConfig = Get-Content (Join-Path $build 'CMakeCache.txt') |
    Where-Object { $_ -match '^BURSTLIMIT_LIBARCHIVE_ROOT:PATH=' } |
    Select-Object -First 1
if ($archiveConfig) {
    $archiveRoot = $archiveConfig.Split('=', 2)[1]
    $archiveLicense = Join-Path $archiveRoot 'share\libarchive-COPYING'
    if (Test-Path -LiteralPath $archiveLicense) {
        $licenses = Join-Path $stage 'licenses'
        New-Item -ItemType Directory -Path $licenses -Force | Out-Null
        Copy-Item -LiteralPath $archiveLicense -Destination $licenses
    }
}

$command = Get-Command makeappx.exe -ErrorAction SilentlyContinue
if ($command) {
    $tool = $command.Source
} else {
    $kits = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\bin'
    $tool = Get-ChildItem -LiteralPath $kits -Filter makeappx.exe -Recurse |
        Where-Object { $_.DirectoryName.EndsWith('\x64') } |
        Sort-Object FullName -Descending |
        Select-Object -First 1 -ExpandProperty FullName
    if (-not $tool) {
        throw 'makeappx.exe was not found.'
    }
}
& $tool pack /d $stage /p $OutputPath /o
if ($LASTEXITCODE -ne 0) {
    throw 'Package creation failed.'
}

if ($CertificateThumbprint) {
    $signingTool = Join-Path (Split-Path $tool) 'signtool.exe'
    & $signingTool sign /fd SHA256 /sha1 $CertificateThumbprint /s My $OutputPath
    if ($LASTEXITCODE -ne 0) {
        throw 'Package signing failed.'
    }
}
