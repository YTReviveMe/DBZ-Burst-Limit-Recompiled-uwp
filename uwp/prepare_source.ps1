param()

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$sdk = Join-Path $root 'thirdparty\rexglue-sdk'
$cli = Join-Path $sdk 'thirdparty\cli11'
$sdl = Join-Path $root 'out\deps\sdl3-uwp'
$hostSdl = Join-Path $root 'out\deps\sdl3-host'
$patches = Join-Path $PSScriptRoot 'patches'
$sdkRevision = '4b9b99b6773ecf1ce324d16e67c33264196a4eae'
$cliRevision = 'bfffd37e1f804ca4fae1caae106935791696b6a9'
$sdlRevision = 'ec2e0e7c77ec9a04437eb3ae884d62ae0e6129b4'
$hostSdlRevision = '19e5df34ca5be929d2db33dee4864e84fe9373d8'

function Apply-SourcePatch([string]$repository, [string]$patch) {
    & git -C $repository apply --check $patch 2>$null
    if ($LASTEXITCODE -eq 0) {
        & git -C $repository apply $patch
        if ($LASTEXITCODE -ne 0) { throw "Could not apply $patch" }
        return
    }
    & git -C $repository apply -R --check $patch 2>$null
    if ($LASTEXITCODE -ne 0) { throw "Unexpected edits in $repository" }
}

& git -C $root submodule update --init -- thirdparty/rexglue-sdk
if ($LASTEXITCODE -ne 0) { throw 'Could not initialize the SDK.' }
if ((& git -C $sdk rev-parse HEAD).Trim() -ne $sdkRevision) {
    throw 'The SDK is at a different revision.'
}

$paths = @(
    'thirdparty/cli11', 'thirdparty/libmspack', 'thirdparty/FFmpeg',
    'thirdparty/tomlplusplus', 'thirdparty/simde', 'thirdparty/xxHash',
    'thirdparty/spdlog', 'thirdparty/fmt', 'thirdparty/utfcpp',
    'thirdparty/imgui', 'thirdparty/o1heap', 'thirdparty/inja'
)
& git -C $sdk submodule update --init -- @paths
if ($LASTEXITCODE -ne 0) { throw 'Could not initialize the SDK dependencies.' }
if ((& git -C $cli rev-parse HEAD).Trim() -ne $cliRevision) {
    throw 'CLI11 is at a different revision.'
}

if (-not (Test-Path -LiteralPath (Join-Path $sdl '.git'))) {
    New-Item -ItemType Directory -Path (Split-Path $sdl) -Force | Out-Null
    & git clone --depth 1 --branch uwp-3.4.20 https://github.com/XboxEmulationHub/SDL3-uwp.git $sdl
    if ($LASTEXITCODE -ne 0) { throw 'Could not download SDL.' }
}
if ((& git -C $sdl rev-parse HEAD).Trim() -ne $sdlRevision) {
    & git -C $sdl fetch --depth 1 origin $sdlRevision
    if ($LASTEXITCODE -ne 0) { throw 'Could not fetch the pinned SDL revision.' }
    & git -C $sdl checkout --detach $sdlRevision
    if ($LASTEXITCODE -ne 0) { throw 'Could not select the pinned SDL revision.' }
}

if (-not (Test-Path -LiteralPath (Join-Path $hostSdl '.git'))) {
    & git clone --depth 1 --branch release-3.4.x https://github.com/libsdl-org/SDL.git $hostSdl
    if ($LASTEXITCODE -ne 0) { throw 'Could not download host SDL.' }
}
if ((& git -C $hostSdl rev-parse HEAD).Trim() -ne $hostSdlRevision) {
    & git -C $hostSdl fetch --depth 1 origin $hostSdlRevision
    if ($LASTEXITCODE -ne 0) { throw 'Could not fetch the pinned host SDL revision.' }
    & git -C $hostSdl checkout --detach $hostSdlRevision
    if ($LASTEXITCODE -ne 0) { throw 'Could not select the pinned host SDL revision.' }
}

Apply-SourcePatch $sdk (Join-Path $patches 'rexglue-sdk-uwp.patch')
Apply-SourcePatch $cli (Join-Path $patches 'cli11-uwp.patch')
Apply-SourcePatch $sdl (Join-Path $patches 'sdl3-uwp.patch')
