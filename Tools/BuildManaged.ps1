# Windows x64 preview. The editor tools and C# components are opt-in. The
# standard game build and installed native SDK do not require dotnet.
[CmdletBinding()]
param(
    [string] $NativeBuild = (& "$PSScriptRoot\Build\Path.ps1" Headless),
    [string] $PackageSource = 'https://api.nuget.org/v3/index.json',
    [switch] $Player,
    [switch] $Physics,
    [string] $RelayOutput,
    [string] $PhysicsBuild = (& "$PSScriptRoot\Build\Path.ps1" Physics),
    [string] $GraphicsBuild = (& "$PSScriptRoot\Build\Path.ps1" Desktop),
    [ValidateRange(1,256)][int] $PhysicsLaunches = 4,
    [switch] $Offline
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = (Get-Item -LiteralPath (Join-Path $PSScriptRoot '..')).FullName
$output = (& "$PSScriptRoot\Build\Path.ps1" Managed)
$bin = Join-Path $output 'bin'
if ($Physics) {
    $module = (Get-Item -LiteralPath "$PhysicsBuild\Release\CosmicPhysics.dll").FullName
    $license = (Get-Item -LiteralPath "$PhysicsBuild\Jolt.txt").FullName
}
if ($Player -and -not (Test-Path -LiteralPath (Join-Path $GraphicsBuild 'CMakeCache.txt'))) {
    throw 'Configure the desktop CMake build with COSMIC_DESKTOP_HOSTS enabled before building the player.'
}

$networkFlags=@()
if ($PSBoundParameters.ContainsKey('Offline')) {
    $networkFlags+=if ($Offline) { '-DCOSMIC_OFFLINE=ON' } else { '-DCOSMIC_OFFLINE=OFF' }
}
cmake -S $root -B $NativeBuild -A x64 @networkFlags -DCOSMIC_SCENE_ONLY=ON -DCOSMIC_MANAGED=ON -DCOSMIC_BUILD_SAMPLES=OFF -DCOSMIC_BUILD_TESTS=ON
if ($LASTEXITCODE) { throw 'Scene configuration failed.' }
cmake --build $NativeBuild --config Release --parallel 1
if ($LASTEXITCODE) { throw 'Scene or native bridge build failed.' }
ctest --test-dir $NativeBuild -C Release --parallel 1 --output-on-failure
if ($LASTEXITCODE) { throw 'Native core or scene checks failed.' }
foreach ($name in 'Tools','MCP','Checks') {
    $project = switch ($name) {
        Tools { Join-Path $root 'Tools\CommandLine\Cosmic.Tools.csproj' }
        MCP { Join-Path $root 'Tools\MCP\Cosmic.MCP.csproj' }
        Checks { Join-Path $root 'Tests\Managed\Checks\Cosmic.Checks.csproj' }
    }
    dotnet restore $project --source $PackageSource --locked-mode -m:1 --disable-parallel --disable-build-servers
    if ($LASTEXITCODE) { throw "Restore failed for $name." }
    dotnet build $project -c Release -m:1 --no-restore -p:UseSharedCompilation=false --disable-build-servers
    if ($LASTEXITCODE) { throw "Build failed for $name." }
    Copy-Item -LiteralPath (Join-Path $NativeBuild 'Release\CosmicNative.dll') -Destination "$bin\Cosmic.$name\release"
    if ($Physics) { Copy-Item -LiteralPath $module,$license -Destination "$bin\Cosmic.$name\release" }
    & "$PSScriptRoot/Build/ValidateHosts.ps1" -HostName "Cosmic.$name" -Directory "$bin/Cosmic.$name/release" -ExpectedNative "$NativeBuild/Release/CosmicNative.dll"
}
$hostDll = Join-Path $bin 'Cosmic.Tools\release\Cosmic.Tools.dll'
$importer = Join-Path $NativeBuild 'Release\CosmicImport.exe'
Copy-Item -LiteralPath $importer -Destination "$bin\Cosmic.Tools\release"
Copy-Item -LiteralPath $importer -Destination "$bin\Cosmic.MCP\release"
$meridian = Join-Path $root 'Samples\Games\Meridian'
$scripts = Join-Path $bin 'Meridian\release\Meridian.dll'
dotnet build "$meridian\Meridian.csproj" --source $PackageSource -c Release -m:1 --disable-build-servers -p:UseSharedCompilation=false
if ($LASTEXITCODE) { throw 'Meridian game scripts failed to build.' }
$scene = Join-Path $root 'Samples\Games\Orbit\Orbit.scene.json'
dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" $scene $output $hostDll
if ($LASTEXITCODE) { throw 'Managed lifecycle or MCP checks failed.' }
dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --profile-checks $output
if ($LASTEXITCODE) { throw 'Fixed tick profiling checks failed.' }
# Identity checks create their output exclusively. Keep each invocation
# independent, including consecutive builds in the same checkout.
$identityOutput=Join-Path $output ('Identity-' + [Guid]::NewGuid().ToString('N'))
dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --id-checks "$identityOutput\WideIds.json" 4096
if ($LASTEXITCODE) { throw '64-bit identity checks failed.' }
dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --id-batches "$identityOutput\ObservedIds.json" 4097
if ($LASTEXITCODE) { throw 'Batch observation checks failed.' }
dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --save-checks $output
if ($LASTEXITCODE) { throw 'Managed game save checks failed.' }
dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --component-upgrades $output
if ($LASTEXITCODE) { throw 'Component save migration checks failed.' }
dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --fixed-batches $output
if ($LASTEXITCODE) { throw 'Fixed batch dispatch checks failed.' }
dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --animation-checks $output
if ($LASTEXITCODE) { throw 'Animation controller checks failed.' }
dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --sound-checks $output
if ($LASTEXITCODE) { throw 'Sound bank, mixer, checkpoint and level checks failed.' }
dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --ui-checks $output
if ($LASTEXITCODE) { throw 'In-game canvas, interaction and continuation checks failed.' }
# Editable copy checks must publish outside the managed installation.
$characterOutput = Join-Path (Split-Path -Parent $output) 'CharacterChecks'
dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --character-checks $characterOutput $hostDll
if ($LASTEXITCODE) { throw 'Character project checks failed.' }
dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --prefab-checks $output
if ($LASTEXITCODE) { throw 'Prefab authoring or continuation checks failed.' }
dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --checkpoint-client $output $hostDll
if ($LASTEXITCODE) { throw 'Gameplay checkpoint CLI or MCP checks failed.' }
& "$PSScriptRoot\TestScriptReload.ps1" -Bin $bin
if ($Physics) {
    # Each launch gets a new CLR. A warmed process alone can hide a
    # one-time allocation in the first tick or on the first contact.
    for ($pass=1; $pass -le $PhysicsLaunches; ++$pass) {
        Write-Host "Managed physics launch $pass of $PhysicsLaunches"
        dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --physics-checks $output
        if ($LASTEXITCODE) { throw "Managed physics checks failed on launch $pass." }
    }
    dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --body-checks $output $hostDll
    if ($LASTEXITCODE) { throw 'Scene body integration checks failed.' }
    dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --spawn-checks $output $hostDll
    if ($LASTEXITCODE) { throw 'Spawn lifecycle checks failed.' }
    dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --level-checks $output
    if ($LASTEXITCODE) { throw 'Play level transitions failed.' }
    dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --level-save-checks $output
    if ($LASTEXITCODE) { throw 'Level checkpoint restoration failed.' }
    dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --level-writer-checks $output
    if ($LASTEXITCODE) { throw 'Level checkpoint writes failed.' }
    dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --game-state-checks $output
    if ($LASTEXITCODE) { throw 'Game-wide state checks failed.' }
    dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --game-state-agent $output $hostDll
    if ($LASTEXITCODE) {throw 'Could not verify MCP game observations.'}
    dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --live-level-checks $output
    if ($LASTEXITCODE) { throw 'Real-time level transitions failed.' }
    dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --level-input-checks $output
    if ($LASTEXITCODE) {throw 'Button continuity checks failed.'}
}
Write-Host "Local tool host is ready at $hostDll"
if ($Player) {
    cmake --build $GraphicsBuild --config Release --target CosmicOrbitHost --parallel 1
    if ($LASTEXITCODE) { throw 'Native game player build failed.' }
    $project = Join-Path $root 'Player\Managed\Cosmic.Player.csproj'
    dotnet restore $project --source $PackageSource -m:1 --disable-parallel --disable-build-servers
    if ($LASTEXITCODE) { throw 'Player restore failed.' }
    dotnet build $project -c Release -m:1 --no-restore -p:UseSharedCompilation=false --disable-build-servers
    if ($LASTEXITCODE) { throw 'Player build failed.' }
    $target = Join-Path $bin 'Cosmic.Player\release'
    if ($Physics) { Copy-Item -LiteralPath $module,$license -Destination $target }
    # Player and project callbacks must share one native scene runtime.
    Copy-Item -LiteralPath (Join-Path $GraphicsBuild 'Release\CosmicOrbitHost.dll') -Destination "$target\CosmicNative.dll"
    cmake --install $GraphicsBuild --config Release --component CosmicGameData --prefix $output
    if ($LASTEXITCODE) { throw 'Copying the game runtime notices failed.' }
    if ($Physics) { Copy-Item -LiteralPath $license -Destination "$output\licenses" }
    $executable = Join-Path $target 'Cosmic.Player.exe'
    & "$PSScriptRoot/Build/ValidateHosts.ps1" -HostName Cosmic.Player -Directory $target -ExpectedNative "$GraphicsBuild/Release/CosmicOrbitHost.dll"
    & (Join-Path $PSScriptRoot 'CheckManagedPlayer.ps1') -Executable $executable
    dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --imported-player "$meridian\Assets" $scripts $hostDll "$meridian\Unlock.input.json" $output
    if ($LASTEXITCODE) { throw 'Imported player, live asset edits or MCP gameplay checks failed.' }
    Write-Host 'Run PlayMeridian.cmd to play Meridian or PlayOrbit.cmd to visit the Observatory.'
} else {
    dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --meridian "$meridian\Assets" $scripts $hostDll $output
    if ($LASTEXITCODE) { throw 'Headless Meridian gameplay checks failed.' }
}
if ($Physics) {
    $project = "$root\Samples\Games\Relay\Relay.csproj"
    dotnet build $project --source $PackageSource -c Release -m:1 --disable-build-servers -p:UseSharedCompilation=false
    if ($LASTEXITCODE) { throw 'Relay scripts failed to build.' }
    if (!$RelayOutput) { $RelayOutput = Join-Path $output ('Relay-' + [guid]::NewGuid().ToString('N')) }
    & "$PSScriptRoot\TestRelay.ps1" -Bin $bin -OutputDirectory $RelayOutput -Player:$Player `
        -PlayerModule (Join-Path $GraphicsBuild 'Release\CosmicOrbitHost.dll')
    if ($Player) { Write-Host 'Run PlayRelay.cmd to play Relay.' }
}
$mode = if ($Player) { '--content-preview' } else { '--content' }
dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" $mode $output $importer $hostDll
if ($LASTEXITCODE) { throw 'Imported asset, script or MCP checks failed.' }
