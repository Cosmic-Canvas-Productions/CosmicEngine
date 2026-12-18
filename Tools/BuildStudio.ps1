# Windows x64. Configure graphics, build the physics module and run
# BuildManaged.ps1 -Player -Physics first. Exports verify that player.
[CmdletBinding()]
param(
    [string] $GraphicsBuild = (& "$PSScriptRoot\Build\Path.ps1" Desktop),
    [string] $PhysicsBuild = (& "$PSScriptRoot\Build\Path.ps1" Physics),
    [string] $PackageSource = 'https://api.nuget.org/v3/index.json',
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Tests ("Studio-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))),
    [switch] $Switchyard
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = (Get-Item -LiteralPath (Join-Path $PSScriptRoot '..')).FullName
$bin = (& "$PSScriptRoot\Build\Path.ps1" Managed 'bin')
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new directory for the Studio checks.' }
$physics = (Get-Item -LiteralPath "$PhysicsBuild\Release\CosmicPhysics.dll").FullName
$license = (Get-Item -LiteralPath "$PhysicsBuild\Jolt.txt").FullName
if (!(Test-Path -LiteralPath "$GraphicsBuild\CMakeCache.txt")) { throw 'Configure the full graphics project first.' }
foreach ($file in 'Cosmic.Player.exe','Cosmic.dll','CosmicNative.dll','CosmicPhysics.dll') {
    if (!(Test-Path -LiteralPath "$bin\Cosmic.Player\release\$file" -PathType Leaf)) {
        throw 'Studio export checks need a player. Run BuildManaged.ps1 -Physics -Player first.'
    }
}
if ($Switchyard -and !(Test-Path -LiteralPath "$bin\Switchyard.Game\release\Switchyard.dll")) {
    throw 'Build Switchyard before testing it with Studio.'
}
$out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
cmake --build $GraphicsBuild --config Release --target CosmicEditorHost --parallel 1
if ($LASTEXITCODE) { throw 'Native Studio host build failed.' }
$native = (Get-Item -LiteralPath "$GraphicsBuild\Release\CosmicStudioHost.dll").FullName
foreach ($name in 'Orbit','Meridian','Relay') {
    dotnet build "$root\Samples\Games\$name\$name.csproj" --source $PackageSource -c Release -m:1 --disable-build-servers -p:UseSharedCompilation=false
    if ($LASTEXITCODE) { throw "Could not build $name." }
}
$project = Join-Path $root 'Tests\Managed\StudioChecks\Cosmic.StudioChecks.csproj'
dotnet restore $project --source $PackageSource --locked-mode -m:1 --disable-parallel --disable-build-servers
if ($LASTEXITCODE) { throw 'Could not restore Studio and its checks.' }
dotnet build $project --no-restore -c Release -m:1 -p:UseSharedCompilation=false --disable-build-servers
if ($LASTEXITCODE) { throw 'Studio build failed.' }
$orbitProject = Join-Path $root 'Tests\Managed\OrbitChecks\Cosmic.OrbitChecks.csproj'
dotnet build $orbitProject --source $PackageSource -c Release -m:1 --disable-build-servers -p:UseSharedCompilation=false -p:NuGetAudit=false -p:RestoreLockedMode=true "-p:CosmicGraphicsBuild=$GraphicsBuild" "-p:CosmicPhysicsBuild=$PhysicsBuild"
if ($LASTEXITCODE) { throw 'Avalonia Studio build failed.' }

# The editor hosts the scene and renderer in one native module. Do not mix
# project handles with the headless runtime or ship the test harness.
$playerApi = (Get-FileHash -LiteralPath "$bin\Cosmic.Player\release\Cosmic.dll").Hash
foreach ($name in 'Cosmic.Studio','Cosmic.StudioChecks') {
    $target = Join-Path $bin "$name\release"
    if ((Get-FileHash -LiteralPath "$target\Cosmic.dll").Hash -ne $playerApi) {
        throw 'Studio and the player use different Cosmic.dll builds. Run BuildManaged.ps1 -Player -Physics at the same revision before testing exports.'
    }
    Copy-Item -LiteralPath $native -Destination "$target\CosmicNative.dll"
    Copy-Item -LiteralPath $physics,$license -Destination $target
    if ((Get-FileHash "$target\Assets\Display.clut").Hash -ne (Get-FileHash "$root\Engine\Renderer\Display.clut").Hash) {
        throw 'Studio display lookup table is missing or stale.'
    }
}
$checks = "$bin\Cosmic.StudioChecks\release\Cosmic.StudioChecks.exe"
$orbitChecks = "$bin\Cosmic.OrbitChecks\release\Cosmic.OrbitChecks.dll"
foreach ($hostFolder in 'Cosmic.Orbit','Cosmic.OrbitChecks') {
    foreach ($file in 'Cosmic.dll','CosmicNative.dll','CosmicPhysics.dll','Cosmic.Authoring.dll','Cosmic.Transport.dll') {
        if ((Get-FileHash -LiteralPath "$bin\$hostFolder\release\$file").Hash -ne
            (Get-FileHash -LiteralPath "$bin\Cosmic.Studio\release\$file").Hash) { throw "$hostFolder differs from Studio in $file" }
    }
}
dotnet $orbitChecks --edit $root "$out\OrbitEdit"
if ($LASTEXITCODE) { throw 'Avalonia Studio edit and agent verification failed.' }
function Invoke-StudioCheck {
    & $checks @args
    if ($LASTEXITCODE) { throw "Studio check failed ($args)." }
}
Invoke-StudioCheck --handles
Invoke-StudioCheck --launch-feedback "$out\LaunchFeedback"
Invoke-StudioCheck --png
Invoke-StudioCheck --projects "$out\Projects"
Invoke-StudioCheck --prefab-project "$out\PrefabProject"
Invoke-StudioCheck --model-project "$root\Samples\Games\Meridian\Assets\Source" "$out\ModelProject"
Invoke-StudioCheck --model-editor "$root\Samples\Games\Meridian\Assets\Source\Meridian.gltf" "$out\ModelEditor" "$out\StudioCache"
Invoke-StudioCheck --model-library "$root\Samples\Games\Meridian\Assets\Source" "$out\ModelLibrary" "$out\StudioCache"
Invoke-StudioCheck --project-editor "$out\ProjectEditor" "$out\StudioCache"
Invoke-StudioCheck --prefab-editor "$out\PrefabEditor" "$out\StudioCache"
Invoke-StudioCheck --project-agent "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\ProjectAgent" "$out\StudioCache"
Invoke-StudioCheck --checkpoint-agent "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\CheckpointAgent" "$out\StudioCache"
Invoke-StudioCheck --model-agent "$root\Samples\Games\Meridian\Assets\Source" "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\ModelAgent" "$out\StudioCache"
Invoke-StudioCheck --prefab-agent "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\PrefabAgent" "$out\StudioCache"
Invoke-StudioCheck --export-tests "$out\Exports"
Invoke-StudioCheck --export-agent "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\ExportAgent" "$out\StudioCache"
Invoke-StudioCheck --balance "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\Balance" "$out\StudioCache"
Invoke-StudioCheck --highline "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\Highline" "$out\StudioCache"
Invoke-StudioCheck --moonwake "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\Moonwake" "$out\StudioCache"
Invoke-StudioCheck --storage "$out\Storage"
Invoke-StudioCheck --recovery $bin "$out\Recovery"
Invoke-StudioCheck --clock $root $bin
Invoke-StudioCheck --query-panel $root $bin "$out\Probe" "$out\StudioCache"
Invoke-StudioCheck --pool-panel "$out\Spawn" "$out\StudioCache"
Invoke-StudioCheck --level-panel "$out\Levels" "$out\StudioCache"
Invoke-StudioCheck --game-progress-editor "$out\GameProgress" "$out\StudioCache"
Invoke-StudioCheck --level-editor "$out\LevelEditor" "$out\StudioCache"
Invoke-StudioCheck --workspace-levels "$out\LevelWorkspace"
Invoke-StudioCheck --level-project-agent "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\LevelProject" "$out\StudioCache"
Invoke-StudioCheck --route-agent "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\Route" "$out\StudioCache"
Invoke-StudioCheck --streaming-editor "$out\StreamPanel" "$out\StudioCache"
Invoke-StudioCheck --streaming-agent "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\StreamAgent" "$out\StudioCache"
Invoke-StudioCheck --character-route "$out\CharacterStage"
Invoke-StudioCheck --character-editor "$out\CharacterEditor" "$out\StudioCache"
Invoke-StudioCheck --scenery-editor "$out\SceneryEditor" "$out\StudioCache"
Invoke-StudioCheck --character-agent "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\CharacterAgent" "$out\StudioCache"
Invoke-StudioCheck --scenery-agent "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\SceneryAgent" "$out\StudioCache"
& "$PSScriptRoot\TestAudioProject.ps1" -Runtime (& "$PSScriptRoot\Build\Path.ps1" Managed) -OutputDirectory $out
& "$PSScriptRoot\TestGameUI.ps1" -Runtime (& "$PSScriptRoot\Build\Path.ps1" Managed) -OutputDirectory $out
Invoke-StudioCheck --display-panel "$out\Visibility" "$out\StudioCache"
Invoke-StudioCheck --path-panel $root $bin "$out\Trajectory" "$out\StudioCache"
Invoke-StudioCheck --timing-studio $root $bin "$out\Timing" "$out\StudioCache"
Invoke-StudioCheck --outline "$out\Hierarchy" 65536
Invoke-StudioCheck --outline-changes "$out\Changes"
Invoke-StudioCheck --id-index "$out\WideIds.json" 65535
Invoke-StudioCheck --ranges "$out\Ranges"
Invoke-StudioCheck --membership "$out\Membership" 65536 3
Invoke-StudioCheck --bursts $root "$out\Bursts" 65536 3
Invoke-StudioCheck --burst-view $root "$out\BurstView" 65536 2
Invoke-StudioCheck --burst-arrival $root "$out\BurstArrival" 65536 2
Invoke-StudioCheck --readers $root $bin
Invoke-StudioCheck --inspector $root $bin
Invoke-StudioCheck --body-editor $root "$out\BodyPanel" "$out\StudioCache"
Invoke-StudioCheck --drafts $root $bin "$out\Drafts"
Invoke-StudioCheck --startup $root $bin "$out\Startup" faults
Invoke-StudioCheck --cancel-startup "$out\Interrupted" "$out\StudioCache"
Invoke-StudioCheck --roundtrip $root $bin "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\RoundTrips" 4
Invoke-StudioCheck --tree-costs "$out\Hierarchy\Outline.scene.json" "$out\Search" 3
Invoke-StudioCheck --document-costs $root "$out\Hierarchy\Outline.scene.json" "$out\Large" 2
Invoke-StudioCheck --view $root $bin "$out\Viewport"
Invoke-StudioCheck --shell $root $bin "$out\Shell"
Invoke-StudioCheck --documents $root $bin "$out\Documents"
if ((Get-FileHash "$out\Shell\Dragging.png").Hash -eq (Get-FileHash "$out\Shell\Restored.png").Hash) {
    throw 'The preview and restored scene did not change.'
}
Invoke-StudioCheck --shutdown $root $bin "$out\Shutdown"
$games = 'Relay','Orbit','Meridian'
if ($Switchyard) { $games += 'Switchyard' }
foreach ($game in $games) {
    Invoke-StudioCheck --agent $root $bin "$out\$game" $game
}
Write-Host "Studio checks complete. See $out\Relay\Review\Studio.png. Run OpenStudio.cmd for Relay."
