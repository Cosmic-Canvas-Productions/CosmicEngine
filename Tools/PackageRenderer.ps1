# After configuring the engine as a top-level MSVC x64 build, create a local
# Release development kit and verify a game built against the extracted ZIP.
[CmdletBinding()]
param(
    [string] $Build = (& "$PSScriptRoot\Build\Path.ps1" Desktop),
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Tests ("SDK-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))),
    [ValidateRange(1,1000)] [int] $Cycles = 2,
    [switch] $SkipGpu
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$buildDir = (Get-Item -LiteralPath $Build).FullName
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new directory for the kit and verification files.' }
$destination = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$stage = Join-Path $destination 'stage'
$extracted = Join-Path $destination 'Extracted kit'
$game = Join-Path $destination 'Standalone game'
$zip = Join-Path $destination 'Cosmic-Windows-x64-Release.zip'
$player = Join-Path $destination 'Lightwell-Windows-x64.zip'
$playerDir = Join-Path $destination 'Extracted player'

cmake --build $buildDir --target CosmicNativeSDK --config Release --parallel 1
if ($LASTEXITCODE) { throw 'Failed to build the engine libraries' }
cmake --install $buildDir --config Release --component CosmicSDK --prefix $stage |
    Out-File -LiteralPath (Join-Path $destination 'Install.log') -Encoding utf8
if ($LASTEXITCODE -or -not (Test-Path -LiteralPath "$stage\lib\cmake\Cosmic\CosmicConfig.cmake")) {
    throw 'Missing SDK component. Configure the top-level project with MSVC for Windows x64.'
}
$imports = Get-ChildItem -LiteralPath "$stage\lib\cmake\Cosmic" -File -Filter '*.cmake'
if ($imports | Select-String -Pattern '[a-zA-Z]:[\\/]') { throw 'SDK still contains absolute paths in its CMake imports.' }
$tools = foreach ($name in 'CosmicImport.exe','BakeEnvironment.exe') {
    $file = Join-Path $stage "bin\$name"
    if ((Get-FileHash -LiteralPath $file).Hash -ne (Get-FileHash -LiteralPath "$buildDir\Release\$name").Hash) {
        throw "Missing or stale SDK tool $name"
    }
    $file
}
if (Get-ChildItem -LiteralPath $stage -Recurse -File | Where-Object {
    ($_.Extension -in '.fbx','.gltf','.glb','.cpack','.cscene','.ctail','.spv','.slang','.exe','.dll' -and
     $_.FullName -notin $tools) -or $_.Name -match 'Sponza'
}) { throw 'Unexpected scene, shader source or binary in the development kit' }

Push-Location -LiteralPath $stage
try {
    cmake -E tar cf $zip --format=zip README.md Content.md AssetRevisions.md Animation.md Audio.md Canvas.md GameRendering.md Particles.md bin examples include lib share
    if ($LASTEXITCODE) { throw 'Cannot create kit ZIP' }
} finally { Pop-Location }

New-Item -ItemType Directory -Path $extracted, $game | Out-Null
Push-Location -LiteralPath $extracted
try {
    cmake -E tar xf $zip
    if ($LASTEXITCODE) { throw 'Cannot expand kit ZIP' }
} finally { Pop-Location }
& "$PSScriptRoot\CompareNativeKit.ps1" -Staging $stage -Extracted $extracted -Report (Join-Path $destination 'KitFiles.csv')
$revision = Get-Content -LiteralPath "$extracted\include\SDL3\SDL_revision.h" -Raw
if ($revision -notmatch '(?m)^\s*#define\s+SDL_REVISION\s+"[^"]+"' -or
    $revision -match '(?m)^\s*#define\s+SDL_REVISION\s+"[^"]*NOTFOUND') {
    throw 'The packaged SDL revision is missing or unresolved. Check SDL_REVISION in the graphics build.'
}
foreach ($notice in 'STB.txt','cgltf.txt','ufbx.txt','draco.txt','meshoptimizer.txt','TextureCodecs.txt','LICENSE_CC0') {
    if (!(Test-Path -LiteralPath "$extracted\share\Cosmic\licenses\$notice" -PathType Leaf)) {
        throw "Missing importer notice $notice"
    }
}
$demo=Join-Path $destination 'Generated source'
& "$extracted\bin\CosmicImport.exe" gallery $demo
if ($LASTEXITCODE) {throw 'Could not generate an independent source.'}
& "$extracted\bin\CosmicImport.exe" create "$demo/Source.gltf" "$destination/Library" --size 64 --density 0
if ($LASTEXITCODE) {throw 'Could not import a generated source.'}
& "$extracted\bin\CosmicImport.exe" cook "$destination/Library/Game.library.json" "$destination/Library.cpack"
if ($LASTEXITCODE) { throw 'Installed command-line import or verification failed.' }
# Check the application, scene, content pipeline and renderer adapters
# using external consumers with only installed headers and libraries.
$simulation=Join-Path $destination 'Simulation consumer'
cmake -S (Join-Path $PSScriptRoot '../Tests/SDK/CPU') -B $simulation -A x64 "-DCMAKE_PREFIX_PATH=$extracted" -DCMAKE_CONFIGURATION_TYPES=Release "-DCosmic_VULKAN_LIBRARY:FILEPATH=$simulation/absent.lib"
if ($LASTEXITCODE) {throw 'Simulation-only SDK configure failed'}
cmake --build $simulation --config Release --parallel 1
if ($LASTEXITCODE) {throw 'Simulation-only SDK build failed'}
ctest --test-dir $simulation -C Release --output-on-failure --no-tests=error
if ($LASTEXITCODE) {throw 'Simulation-only SDK check failed'}
$probe = Join-Path $destination 'Playback consumer'
$checkGpu = if ($SkipGpu) { 'OFF' } else { 'ON' }
cmake -S (Join-Path $PSScriptRoot '..\Tests\SDK') -B $probe -A x64 "-DCMAKE_PREFIX_PATH=$extracted" -DCMAKE_CONFIGURATION_TYPES=Release "-DCOSMIC_SDK_GPU_CHECKS=$checkGpu"
if ($LASTEXITCODE) { throw 'SDK consumer configure failed' }
cmake --build $probe --config Release --parallel 1
if ($LASTEXITCODE) { throw 'SDK consumer build failed' }
ctest --test-dir $probe -C Release -V | Tee-Object -FilePath (Join-Path $destination 'Playback.log')
if ($LASTEXITCODE) { throw 'SDK consumer checks failed' }
if (!(Test-Path -LiteralPath "$extracted/examples/Lightwell")) {
    Write-Host "Verified native SDK without the optional Lightwell example at $zip"
    return
}
Copy-Item -LiteralPath "$extracted\examples\Lightwell","$extracted\examples\Common" -Destination $game -Recurse
Push-Location -LiteralPath $game
try {
    cmake -S Lightwell -B out -A x64 -DLIGHTWELL_USE_SDK=ON "-DCMAKE_PREFIX_PATH=$extracted" -DCMAKE_CONFIGURATION_TYPES=Release
    if ($LASTEXITCODE) { throw 'Game configure failed' }
    cmake --build out --config Release --parallel 1
    if ($LASTEXITCODE) { throw 'Game build failed' }
    cmake --install out --config Release --prefix play
    if ($LASTEXITCODE) { throw 'Game install failed' }
    foreach ($file in 'Assets\Display.clut','Assets\Gallery.level','licenses\Display.md','licenses\SDL3.txt',
                       'licenses\GLM.txt','licenses\SPIRV-Reflect.txt','licenses\VulkanMemoryAllocator.txt',
                       'licenses\yyjson.txt') {
        if (-not (Test-Path -LiteralPath "play\$file" -PathType Leaf)) { throw "Missing runtime file $file" }
    }
    & .\play\CosmicLightwell.exe --self-test
    if ($LASTEXITCODE) { throw 'Standalone game logic failed' }
    if (-not $SkipGpu) {
        $editing = Join-Path $destination 'Editing.log'
        & .\play\CosmicLightwell.exe --edit-check $Cycles 2>&1 | Out-File -LiteralPath $editing -Encoding utf8
        if ($LASTEXITCODE -or
            -not (Select-String -LiteralPath $editing -Pattern "^Edit preview verified $Cycles cycles," -Quiet) -or
            -not (Select-String -LiteralPath $editing -Pattern '^Validation errors: 0$' -Quiet) -or
            (Select-String -LiteralPath $editing -Pattern 'VUID-' -Quiet)) { throw "Editing check failed. Inspect $editing" }
        $log = Join-Path $destination 'Validation.log'
        $image = Join-Path $destination 'Lightwell.png'
        & .\play\CosmicLightwell.exe --inset --cycles $Cycles --capture $image 2>&1 | Out-File -LiteralPath $log -Encoding utf8
        if ($LASTEXITCODE -or -not (Test-Path -LiteralPath $image) -or
            -not (Select-String -LiteralPath $log -Pattern "^Reload cycle $Cycles with " -Quiet) -or
            -not (Select-String -LiteralPath $log -Pattern '^Validation errors: 0$' -Quiet) -or
            (Select-String -LiteralPath $log -Pattern 'VUID-' -Quiet)) { throw "Game validation failed. Inspect $log" }
    }
} finally { Pop-Location }
# Package the game built by the external project. Only include its
# original board and runtime files, even after an editing test.
Push-Location -LiteralPath (Join-Path $game 'play')
try {
    cmake -E tar cf $player --format=zip CosmicLightwell.exe Lightwell.md Assets/Gallery.level Assets/Display.clut licenses
    if ($LASTEXITCODE) { throw 'Cannot create player ZIP' }
} finally { Pop-Location }

New-Item -ItemType Directory -Path $playerDir | Out-Null
Push-Location -LiteralPath $playerDir
try {
    cmake -E tar xf $player
    if ($LASTEXITCODE) { throw 'Cannot extract player ZIP' }
    & .\CosmicLightwell.exe --self-test
    if ($LASTEXITCODE) { throw 'Player simulation failed' }
    if (!$SkipGpu) {
        foreach ($mode in 'Automatic','Raster') {
            $log = Join-Path $destination "Player$mode.log"
            $image = Join-Path $destination "Player$mode.png"
            $options = @('--runtime-check', $Cycles, '--capture', $image)
            if ($mode -eq 'Raster') { $options += '--raster' }
            & .\CosmicLightwell.exe @options 2>&1 | Out-File -LiteralPath $log -Encoding utf8
            $status = $LASTEXITCODE
            $result = Get-Content -LiteralPath $log -Raw
            if ($status -or !(Test-Path -LiteralPath $image) -or
                $result -notmatch 'Runtime check with validation off' -or
                $result -notmatch "Edit preview verified $Cycles cycles," -or
                $result -notmatch "Reload cycle $Cycles with " -or
                $result -notmatch "Lightwell presented $($Cycles*36) frames" -or
                $result -notmatch "Runtime check passed $Cycles cycles" -or
                $result -match 'VUID-|Validation errors:') {
                throw "Extracted player verification failed. Inspect $log"
            }
        }
        $original = Join-Path $destination 'Lightwell.png'
        $checked = Join-Path $destination 'PlayerAutomatic.png'
        if ((Get-FileHash -LiteralPath $original).Hash -ne (Get-FileHash -LiteralPath $checked).Hash) {
            throw 'The verified and installed games produced different automatic-mode frames'
        }
    }
} finally { Pop-Location }
Get-FileHash -LiteralPath $zip,$player -Algorithm SHA256 | Format-List Path,Hash
