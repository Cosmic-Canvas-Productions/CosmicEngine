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
dotnet build $project --no-restore -c Release -m:1 -p:UseSharedCompilation=false --disable-build-servers "-p:CosmicGraphicsBuild=$GraphicsBuild" "-p:CosmicPhysicsBuild=$PhysicsBuild"
if ($LASTEXITCODE) { throw 'Studio build failed.' }
$orbitProject = Join-Path $root 'Tests\Managed\OrbitChecks\Cosmic.OrbitChecks.csproj'
dotnet build $orbitProject --source $PackageSource -c Release -m:1 --disable-build-servers -p:UseSharedCompilation=false -p:NuGetAudit=false -p:RestoreLockedMode=true "-p:CosmicGraphicsBuild=$GraphicsBuild" "-p:CosmicPhysicsBuild=$PhysicsBuild"
if ($LASTEXITCODE) { throw 'Avalonia Studio build failed.' }

# The editor hosts the scene and renderer in one native module. Do not mix
# project handles with the headless runtime or ship the test harness.
$playerApi = (Get-FileHash -LiteralPath "$bin\Cosmic.Player\release\Cosmic.dll").Hash
foreach ($name in 'Cosmic.Studio','Cosmic.StudioChecks','Cosmic.OrbitChecks') {
    $target = Join-Path $bin "$name\release"
    if ((Get-FileHash -LiteralPath "$target\Cosmic.dll").Hash -ne $playerApi) {
        throw 'Studio and the player use different Cosmic.dll builds. Run BuildManaged.ps1 -Player -Physics at the same revision before testing exports.'
    }
    Copy-Item -LiteralPath $native -Destination "$target\CosmicNative.dll"
    Copy-Item -LiteralPath "$GraphicsBuild\Release\CosmicImport.exe" -Destination $target
    Copy-Item -LiteralPath $physics,$license -Destination $target
    & "$PSScriptRoot/Build/ValidateHosts.ps1" -HostName $name -Directory $target -ExpectedNative $native -Report "$out/$name.json"
    if ((Get-FileHash "$target\Assets\Display.clut").Hash -ne (Get-FileHash "$root\Engine\Renderer\Display.clut").Hash) {
        throw 'Studio display lookup table is missing or stale.'
    }
}
$checks = "$bin\Cosmic.StudioChecks\release\Cosmic.StudioChecks.exe"
foreach ($hostFolder in 'Cosmic.StudioChecks','Cosmic.OrbitChecks') {
    foreach ($file in 'Cosmic.Studio.dll','Cosmic.dll','CosmicNative.dll','CosmicPhysics.dll','Cosmic.Authoring.dll','Cosmic.Transport.dll','CosmicImport.exe') {
        if ((Get-FileHash -LiteralPath "$bin\$hostFolder\release\$file").Hash -ne
            (Get-FileHash -LiteralPath "$bin\Cosmic.Studio\release\$file").Hash) { throw "$hostFolder differs from Studio in $file" }
    }
}
# Run the shipping Avalonia shell and its real controls on disposable projects.
& "$bin\Cosmic.OrbitChecks\release\Cosmic.OrbitChecks.exe" --library "$out\Library"
if ($LASTEXITCODE) { throw 'Studio asset library checks failed.' }
& "$bin\Cosmic.OrbitChecks\release\Cosmic.OrbitChecks.exe" --graph-scale "$out\Graph" 128
if ($LASTEXITCODE) { throw 'Material graph checks failed.' }
# Imported DCC assets and checkout fixtures have a separate extended suite.
$groups='Edit','UI','Packages','Extensions','Recovery','Shell','Views','Hierarchy','World','Play',
    'Physics','Designer','Agent','Projects','Source','Build','Profiler','Timing'
& "$root\Tests\Phase3\VerifyOrbit.ps1" -Destination "$out\Workbench" -Group $groups -Objects 65536 -Cycles 32 -Frames 1200
function Invoke-StudioCheck {
    & $checks @args
    if ($LASTEXITCODE) { throw "Studio check failed ($args)." }
}
& "$bin\Cosmic.OrbitChecks\release\Cosmic.OrbitChecks.exe" --animated-drop "$out\AnimatedDrop"
if ($LASTEXITCODE) { throw 'AnimatedDrop failed.' }
& "$bin\Cosmic.OrbitChecks\release\Cosmic.OrbitChecks.exe" --pose-extension "$out\PoseExtension"
if ($LASTEXITCODE) { throw 'PoseExtension failed.' }
& "$bin\Cosmic.OrbitChecks\release\Cosmic.OrbitChecks.exe" --pose-lifetime "$out\PoseLifetime"
if ($LASTEXITCODE) { throw 'PoseLifetime failed.' }
& "$bin\Cosmic.OrbitChecks\release\Cosmic.OrbitChecks.exe" --timeline-sources "$out\TimelineSources"
if ($LASTEXITCODE) { throw 'TimelineSources failed.' }
& "$bin\Cosmic.OrbitChecks\release\Cosmic.OrbitChecks.exe" --timeline-editor-sources "$out\TimelineEditorSources"
if ($LASTEXITCODE) { throw 'TimelineEditorSources failed.' }
& "$bin\Cosmic.OrbitChecks\release\Cosmic.OrbitChecks.exe" --timeline-save-checks "$out\TimelineSaves"
if ($LASTEXITCODE) { throw 'Timeline checkpoints failed.' }
& "$bin\Cosmic.OrbitChecks\release\Cosmic.OrbitChecks.exe" --pooled-timeline "$out\PooledTimeline"
if ($LASTEXITCODE) { throw 'Pooled timeline checks failed.' }
& "$bin\Cosmic.OrbitChecks\release\Cosmic.OrbitChecks.exe" --physics-assembly "$out\PhysicsAssembly"
if ($LASTEXITCODE) { throw 'Studio physics and standalone assembly checks failed.' }
& "$bin\Cosmic.OrbitChecks\release\Cosmic.OrbitChecks.exe" --particles "$out\Particles"
if ($LASTEXITCODE) { throw 'Studio GPU particle and Player export checks failed.' }
Invoke-StudioCheck --handles
Invoke-StudioCheck --launch-feedback "$out\LaunchFeedback"
Invoke-StudioCheck --png
Invoke-StudioCheck --projects "$out\Projects"
Invoke-StudioCheck --prefab-project "$out\PrefabProject"
Invoke-StudioCheck --model-project "$root\Samples\Games\Meridian\Assets\Source" "$out\ModelProject"
Invoke-StudioCheck --project-agent "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\ProjectAgent" "$out\StudioCache"
Invoke-StudioCheck --checkpoint-agent "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\CheckpointAgent" "$out\StudioCache"
Invoke-StudioCheck --model-agent "$root\Samples\Games\Meridian\Assets\Source" "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\ModelAgent" "$out\StudioCache"
Invoke-StudioCheck --prefab-agent "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\PrefabAgent" "$out\StudioCache"
Invoke-StudioCheck --export-tests "$out\Exports"
Invoke-StudioCheck --export-agent "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\ExportAgent" "$out\StudioCache"
Invoke-StudioCheck --balance "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\Balance" "$out\StudioCache"
Invoke-StudioCheck --highline "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\Highline" "$out\StudioCache"
Invoke-StudioCheck --moonwake "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\Moonwake" "$out\StudioCache"
& "$PSScriptRoot/TestGamePortability.ps1" -StudioChecks $checks -Output "$out/GamePortability" -Render
& "$PSScriptRoot/TestObj.ps1" -Tools "$bin/Cosmic.Tools/release/Cosmic.Tools.exe" `
    -Importer "$bin/Cosmic.OrbitChecks/release/CosmicImport.exe" -Output "$out/ObjImport" -Render
& "$PSScriptRoot/TestAssetCopy.ps1" -Tools "$bin/Cosmic.Tools/release/Cosmic.Tools.exe" `
    -Checks "$bin/Cosmic.OrbitChecks/release/Cosmic.OrbitChecks.dll" -Output "$out/AssetCopy" -FullSize
& "$root/Tests/Content/TestEmbeddedUris.ps1" -Tools "$bin/Cosmic.Tools/release/Cosmic.Tools.exe" `
    -Output "$out/Embedded" -FullSize
& "$root/Tests/Content/TestDropInputs.ps1" -Output "$out/ObjImport" `
    -Importer "$bin/Cosmic.OrbitChecks/release/CosmicImport.exe" -FullSize
& "$bin/Cosmic.OrbitChecks/release/Cosmic.OrbitChecks.exe" --native-detail-interlaced "$out/Interlaced"
if ($LASTEXITCODE) { throw 'Interlaced texture verification failed.' }
& "$bin/Cosmic.OrbitChecks/release/Cosmic.OrbitChecks.exe" --source-graph-cpu "$out/SourceGraph"
if ($LASTEXITCODE) { throw 'Material graph source verification failed.' }
& "$bin/Cosmic.OrbitChecks/release/Cosmic.OrbitChecks.exe" --native-detail-raster "$out/NativeDetail"
if ($LASTEXITCODE) { throw 'Native texture verification failed.' }
Invoke-StudioCheck --storage "$out\Storage"
Invoke-StudioCheck --recovery $bin "$out\Recovery"
Invoke-StudioCheck --clock $root $bin
Invoke-StudioCheck --workspace-levels "$out\LevelWorkspace"
Invoke-StudioCheck --companion-travel "$out\CompanionTravel"
Invoke-StudioCheck --indexed-title "$out\IndexedTitle"
Invoke-StudioCheck --indexed-character "$out\IndexedCharacter"
Invoke-StudioCheck --starline-bindings $root "$out\StarlineBindings"
Invoke-StudioCheck --level-project-agent "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\LevelProject" "$out\StudioCache"
Invoke-StudioCheck --route-agent "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\Route" "$out\StudioCache"
Invoke-StudioCheck --streaming-agent "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\StreamAgent" "$out\StudioCache"
Invoke-StudioCheck --character-route "$out\CharacterStage"
Invoke-StudioCheck --character-agent "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\CharacterAgent" "$out\StudioCache"
Invoke-StudioCheck --scenery-agent "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\SceneryAgent" "$out\StudioCache"
& "$PSScriptRoot\TestAudioProject.ps1" -Runtime (& "$PSScriptRoot\Build\Path.ps1" Managed) -OutputDirectory $out
& "$PSScriptRoot\TestGameUI.ps1" -Runtime (& "$PSScriptRoot\Build\Path.ps1" Managed) -OutputDirectory $out
Invoke-StudioCheck --outline "$out\Hierarchy" 65536
Invoke-StudioCheck --outline-changes "$out\Changes"
Invoke-StudioCheck --id-index "$out\WideIds.json" 65535
Invoke-StudioCheck --ranges "$out\Ranges"
Invoke-StudioCheck --startup $root $bin "$out\Startup" faults
Invoke-StudioCheck --cancel-startup "$out\Interrupted" "$out\StudioCache"
Invoke-StudioCheck --roundtrip $root $bin "$bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\RoundTrips" 4
$games = 'Relay','Orbit','Meridian'
if ($Switchyard) { $games += 'Switchyard' }
foreach ($game in $games) {
    Invoke-StudioCheck --agent $root $bin "$out\$game" $game
}
Write-Host "Studio checks complete. See $out\Relay\Review\Studio.png. Run OpenStudio.cmd to choose a project."
