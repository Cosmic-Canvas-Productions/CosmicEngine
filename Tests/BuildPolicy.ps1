# Run in a trusted checkout. All fixtures stay in a private test directory.
#requires -Version 7.4
[CmdletBinding()]
param()
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$repo=Split-Path -Parent $PSScriptRoot
$driver=Join-Path $repo 'Tools/Build'
. "$driver/Storage.ps1"
. "$driver/Graph.ps1"
. "$driver/Reference.ps1"
. "$driver/Actions.ps1"
. "$driver/Starline.ps1"
. "$driver/Checkpoints.ps1"
$Command='Build'
$IncludeExamples=$false
$Target='Runtime'
$TrustedProject=$null
function Assert-Rule([bool] $Pass,[string] $Label) {
    if (!$Pass) { throw "Failed policy check $Label" }
    Write-Host "Passed $Label"
}
function Assert-Refused([scriptblock] $Request,[string] $Label) {
    $rejected=$false
    try { & $Request } catch { $rejected=$true }
    Assert-Rule $rejected $Label
}
$base=& "$driver/Path.ps1" Root
Assert-Rule ($base -eq "$repo\out") 'output root'
foreach ($area in 'Headless','Desktop','Core','Physics','Switchyard','Managed','Cache','Tests','Staging','Logs','Temporary','Reports') {
    Assert-Rule ((& "$driver/Path.ps1" $area).StartsWith("$base\")) "output area $area"
}
Assert-Refused { & "$driver/Path.ps1" Root '../build/snapshots' } 'output traversal'
$player=Get-CosmicGraph Player
Assert-Rule (!$player.Samples -and !$player.Demo -and !$player.Studio -and !$player.Headless) 'standalone player'
Assert-Rule (!(Get-CosmicGraph Studio).Player) 'independent editor'
Assert-Rule (!(Get-CosmicGraph MCP).Native.Contains('Desktop')) 'headless MCP'
Assert-Rule ((Get-CosmicGraph MCP).Managed.Contains('Cosmic.MCP') -and
    !(Get-CosmicGraph MCP).Managed.Contains('Cosmic.Tools')) 'dedicated agent entry'
Assert-Rule ((Get-CosmicGraph CLI).Managed.Contains('Cosmic.Tools') -and
    !(Get-CosmicGraph CLI).Managed.Contains('Cosmic.MCP')) 'independent CLI'
Assert-Rule ((Get-CosmicGraph StudioKit).Managed.Contains('Cosmic.MCP')) 'kit includes dedicated agent'
$studioGraph=(Get-CosmicGraph StudioKit).Managed
Assert-Rule ($studioGraph['Cosmic.Studio'] -eq 'Studio/Orbit/Cosmic.Studio.csproj' -and
    !$studioGraph.Contains('Cosmic.Orbit') -and !(Test-Path "$repo/Studio/Editor/Cosmic.Studio.csproj")) 'single Studio project'
Assert-Rule (!(Get-CosmicGraph Player).Managed.Contains('Cosmic.Studio')) 'no desktop in player'
foreach ($key in 'Core','Headless','Runtime','Player','CLI','MCP','Studio','StudioKit','Orbit','Meridian','Relay','Switchyard','Starline','StudioTests') {
    foreach ($project in (Get-CosmicGraph $key).Managed.Values) {
        if (![IO.File]::Exists((Join-Path $repo $project))) { throw "Missing $key project at $project" }
    }
}
foreach ($project in 'Tools/Authoring/Cosmic.Authoring.csproj','Tools/MCP/Transport/Cosmic.Transport.csproj',
        'Tools/CommandLine/Cosmic.Tools.csproj','Tools/MCP/Cosmic.MCP.csproj',
        'Studio/Orbit/Cosmic.Studio.csproj','Studio/Api/Cosmic.Editor.UI.csproj','Studio/Advanced/Cosmic.Editor.Avalonia.csproj') {
    $file=Join-Path $repo $project
    $model=[xml](Get-Content -LiteralPath $file -Raw)
    foreach ($reference in $model.SelectNodes('//ProjectReference')) {
        $dependency=[IO.Path]::GetFullPath($reference.Include,(Split-Path -Parent $file))
        if (![IO.File]::Exists($dependency)) { throw "Missing project reference $dependency" }
        $info=[xml](Get-Content -LiteralPath $dependency -Raw)
        if ($info.SelectSingleNode('//OutputType[text()="Exe" or text()="WinExe"]')) {
            throw "$project references an executable at $dependency"
        }
    }
}
Assert-Rule (!(Select-String -LiteralPath "$repo/cmake/Hosts.cmake" -Pattern 'Samples/')) 'sample-free native hosts'
Assert-Rule (!(Get-CosmicGraph Scripting).Native.Count) 'independent scripting API'
Assert-Rule (!(Get-CosmicGraph Runtime).Managed.Count) 'native runtime'
Assert-Rule (@(Select-CosmicSuites @('README.md','Documentation/Phase1C.md')).Count -eq 0) 'documentation alone'
foreach ($resource in 'Documentation/Studio.md','Documentation/StudioPackages.md','Templates/Bellwater/README.md') {
    Assert-Rule ((Select-CosmicSuites @($resource)) -eq 'Studio') 'embedded Studio guide'
}
foreach ($change in 'Studio/Orbit/WorldView.cs','Studio/Orbit/Views/SceneNavigation.cs','Tests/Managed/StudioChecks/ModelAdditionTests.cs',
        'Studio/Orbit/Program.cs',
        'Studio/Orbit/StudioWindow.cs','Studio/Orbit/Workspace/WorkspaceService.cs','Tests/Managed/OrbitChecks/ViewTests.cs') {
    Assert-Rule (((Select-CosmicSuites @($change)) -join ',') -ceq 'Studio,Viewport') "viewport regression coverage for $change"
}
foreach ($change in 'Engine/Renderer/Standard/Background.slang','Engine/Renderer/Vulkan/PipelineCache.cpp','Tests/RenderGraph.cpp',
        'Engine/Renderer/TextureQueue.cpp','Engine/Renderer/Vulkan/WorkingLayers.hpp','Engine/Renderer/Vulkan/VoxelLighting.cpp',
        'Engine/Renderer/Vulkan/TransportMaterials.hpp','Engine/Renderer/Vulkan/Materials.cpp','Engine/Renderer/Renderer.hpp',
        'Engine/Renderer/SurfaceCache.slang','Engine/Renderer/Vulkan/SceneBuffers.cpp',
        'Engine/Renderer/Standard/Programs.hpp','Engine/Renderer/Standard/RayMaterial.slang','Engine/Renderer/Deferred.slang',
        'Engine/Renderer/Standard/SurfaceUpdate.slang','Engine/Renderer/Sheen.slang','Engine/Renderer/Vulkan/PassProfiler.cpp',
        'Engine/Renderer/Standard/CacheOverlay.slang','Engine/Renderer/Vulkan/LightingMarkers.hpp',
        'Tests/Prefetch.cpp','Tests/Spotlights.cpp','Tests/Content/ManyMaterials.hpp') {
    Assert-Rule (((Select-CosmicSuites @($change)) -join ',') -ceq 'Renderer,Viewport') "viewport renderer coverage for $change"
}
Assert-Rule (((Select-CosmicSuites @('Engine/Scripting/Models.cs')) -join ',') -ceq 'Managed,MCP,Studio,Viewport') 'model reader coverage'
$views=Get-CosmicGraph (Get-CosmicSuite Viewport)
Assert-Rule ($views.Studio -and $views.Managed.Contains('Cosmic.OrbitChecks') -and
    $views.Native.Desktop -contains 'CosmicStreamRendererTests' -and
    $views.Native.Desktop -contains 'CosmicAttributeTests' -and
    $views.Native.Desktop -contains 'CosmicStandardTests' -and
    $views.Native.Desktop -contains 'CosmicPrefetchTests' -and
    $views.Native.Desktop -contains 'CosmicSurfaceFilmTests' -and !$views.Samples) 'focused viewport checks'
$desktopChanges=@(Select-CosmicSuites @('Tests/Phase3/StageReview.ps1','Tests/Managed/TestAssets/CheckDesktop.cs',
    'Tests/PriorGames.ps1','Tests/SunspireFrames.json','Tests/Managed/TestAssets/Orchard.cs',
    'Tools/TestGamePortability.ps1','Tools/BuildStudio.ps1',
    'OpenStudio.cmd','OpenStudio.ps1','Tools/StudioKit/StageGuides.ps1','Tests/Controls.cpp','Tests/StudioControllers.cpp','Tests/ControllerFixture.hpp'))
Assert-Rule (($desktopChanges -join ',') -ceq 'Studio') 'desktop integration avoids unrelated targets'
if ($IsWindows) {
    $controls=(Get-CosmicGraph StudioTests).Native.Desktop
    Assert-Rule ('CosmicControlTests' -in $controls -and 'CosmicStudioControllerTests' -in $controls) 'separate SDK and editor controller checks'
}
Assert-Rule (((Select-CosmicSuites @('Tools/ManagedKit/Project.ps1')) -join ',') -ceq 'Managed,Studio') 'kit launcher'
Assert-Rule (((Select-CosmicSuites @('Engine/UI/Flow.hpp')) -join ',') -ceq 'Managed,Player,Studio') 'portable layout'
Assert-Rule ((Select-CosmicSuites @('Samples/Starline/Scripts/Boots.cs')) -eq 'Starline') 'Starline change'
Assert-Rule ((Select-CosmicSuites @('Player/Managed/Program.cs')) -eq 'Player') 'player change'
foreach ($test in 'RuntimeContracts','ExportContracts','ExportPaths') {
    Assert-Rule ((Select-CosmicSuites @("Tools/Test$test.ps1")) -eq 'Player') 'export tests select the Player suite'
}
Assert-Rule (((Select-CosmicSuites @('Tools/Build/ValidateHosts.ps1')) -join ',') -ceq 'BuildPolicy,Installation') 'installed host checks'
$rendererChecks=(Get-CosmicGraph RendererTests).Native.Desktop
foreach ($test in 'CosmicFbxLightReference','CosmicFbxMaterialReference','CosmicCharacterViewTests') {
    Assert-Rule ($rendererChecks -contains $test) "renderer builds $test"
}
foreach ($source in 'Tools/Import/FbxAnimation.cpp','Tests/Content/FbxMaterialRig.fbx','Tests/Content/FbxLightReference.cpp') {
    Assert-Rule (((Select-CosmicSuites @($source)) -join ',') -ceq 'Headless,Renderer,Studio') "model coverage for $source"
}
Assert-Rule (((Select-CosmicSuites @('Tests/CompressedMeshes.cpp')) -join ',') -ceq 'Headless,SDK') 'SDK content fixtures'
Assert-Rule (((Select-CosmicSuites @('Engine/Scripting/GameDependencies.cs')) -join ',') -ceq 'Managed,MCP,Player,Studio') 'scripting dependency coverage'
Assert-Rule ((Get-CosmicSuite Player) -eq 'PlayerTests') 'Player exercises independently exported authored projects'
Assert-Rule ((Select-CosmicSuites @('Tests/PlayerWindow.cs')) -eq 'Player') 'interactive Player runs on a private desktop'
Assert-Rule ((Select-CosmicSuites @('Tools/TestPlayerWindow.ps1')) -eq 'Player') 'independent window event and logical input comparisons'
Assert-Rule ((Select-CosmicSuites @('Tools/TestCameraOutputs.ps1')) -eq 'Player') 'camera framing and split view exports'
Assert-Rule ((Select-CosmicSuites @('Tools/TestReplayInspection.ps1')) -eq 'Installation') 'installed long recording and project identity'
Assert-Rule ((Select-CosmicSuites @('Tools/TestIndependentGame.ps1')) -eq 'Installation') 'independent installation coverage'
Assert-Rule ((Select-CosmicSuites @('Tools/TestLaunch.ps1')) -eq 'Installation') 'launch choices on an installed kit'
Assert-Rule ((Select-CosmicSuites @('Tools/TestArtworkReload.ps1')) -eq 'Installation') 'live artwork with mixer and checkpoints'
Assert-Rule ((Select-CosmicSuites @('Tools/TestLighting.ps1')) -eq 'Installation') 'emitter and light budgets in Studio and Player'
foreach ($file in 'Cosmic.ps1','Tools/Build/Actions.ps1','Tools/Build/Graph.ps1','Tools/Build/Driver.ps1') {
    Assert-Rule (((Select-CosmicSuites @($file)) -join ',') -ceq 'BuildPolicy,Installation,Player') "driver and launch changes for $file"
}
foreach ($change in 'Engine/Scripting/GameDataFiles.cs','Tools/Authoring/Projects/ProjectDirectory.cs',
                    'Tools/Authoring/Projects/ProjectCompiler.cs','Tools/Authoring/Projects/ProjectBuild.cs') {
    Assert-Rule (((Select-CosmicSuites @($change)) -join ',') -ceq 'Installation,Managed,MCP,Player,Studio') "runtime and installation tests for $change"
}
Assert-Rule (((Get-CosmicSuite 'Highline') -ne (Get-CosmicSuite 'Moonwake'))) 'specific game selection'
foreach ($game in 'Orbit','Highline','Moonwake','Meridian','Relay','Switchyard','MarbleRack') {
    $suite=@(Select-CosmicSuites @("Samples/Games/$game/Edited.cs"))
    $graph=Get-CosmicGraph (Get-CosmicSuite $game)
    Assert-Rule ($suite.Count -eq 1 -and $suite[0] -eq $game -and $graph.Player -and
        ($graph.Managed.Values -like "Samples/Games/$game/*")) "game-specific tests for $game"
}
Assert-Rule (((Select-CosmicSuites @('Engine/Version.json')) -join ',') -ceq 'Installation,Managed') 'installer and script compatibility versions'
Assert-Rule (((Select-CosmicSuites @('Tests/Managed/TestAssets/SampleRecording.cs')) -join ',') -ceq 'Managed,Studio') 'sample recording checks in both hosts'
foreach ($path in 'Tools/PackageManaged.ps1','Tools/PackageStudio.ps1','Tools/StudioInfo.ps1','Tests/Compatibility.py',
                  'Tools/Authoring/Compatibility/ProjectInventory.cs') {
    Assert-Rule ((Select-CosmicSuites @($path)) -eq 'Installation') "installation checks for $path"
}
Assert-Rule ((Select-CosmicSuites @('Tools/PackageRenderer.ps1')) -eq 'SDK') 'external SDK consumers'
Assert-Rule (!(Get-CosmicGraph BuiltGame).Native.Count) 'exported game launches without a source build'
Assert-Rule ((Select-CosmicSuites @('Player/Recording/Film.cpp')) -eq 'Recorder') 'recorder change'
Assert-Rule ((Select-CosmicSuites @('Tools/MCP/Program.cs')) -eq 'MCP') 'agent host change'
$probe=Get-CosmicGraph (Get-CosmicSuite 'Performance')
Assert-Rule ($probe.Native.Count -eq 1 -and $probe.Native.Core.Count -eq 1 -and
    $probe.Native.Core[0] -eq 'CosmicTelemetryTests' -and !$probe.Managed.Count) 'CPU-only performance target'
Assert-Rule (((Select-CosmicSuites @('Engine/Core/FailureLayout.inc')) -join ',') -eq 'Core,Performance') 'journal protocol changes'
Assert-Rule ((Select-CosmicSuites @('Tests/PlayerJournal.py')) -eq 'Player') 'journal in an exported Player'
$telemetry=@(Select-CosmicSuites @('Engine/Core/Telemetry.cpp','Engine/Core/FailureJournal.hpp','Tests/Telemetry.cpp'))
Assert-Rule (($telemetry -join ',') -eq 'Core,Performance') 'recorder changes include the comparison controls'
$performance=@(Select-CosmicSuites @('Tools/Performance/Trace.py','Tests/TravelComparison.py','Tests/StartupComparison.py',
                                   'Tests/FailureReport.py','Tests/TelemetryPlay.py','Tests/TelemetryScene.py'))
Assert-Rule (($performance -join ',') -eq 'Performance') 'trace tool changes avoid desktop builds'
$choices=@(Select-CosmicSuites @('Engine/Scripting/Project.cs','Studio/Orbit/InspectorPane.cs','Tools/MCP/Program.cs'))
Assert-Rule (($choices -join ',') -ceq 'Managed,MCP,Studio') 'shared API selects all managed suites once'
$withViewport=@(Select-CosmicSuites @('Engine/Scripting/Project.cs','Studio/Orbit/Program.cs','Tools/MCP/Program.cs'))
Assert-Rule (($withViewport -join ',') -ceq 'Managed,MCP,Studio,Viewport') 'editor startup adds the GPU checks to the shared suite selection'
$graphs=@(foreach ($choice in $choices) { Get-CosmicGraph (Get-CosmicSuite $choice) })
$combined=Merge-CosmicTestGraphs $graphs
Assert-Rule ($combined.Native.Count -eq 3 -and $combined.Native.Headless.Count -eq 1 -and
    $combined.Managed.Count -eq 9 -and $combined.Managed.Contains('Cosmic.OrbitChecks') -and
    $combined.Studio -and $combined.Physics -and $combined.Player) 'shared prerequisites'
$all=Merge-CosmicTestGraphs @((Get-CosmicGraph ManagedTests),(Get-CosmicGraph HeadlessTests))
Assert-Rule ($all.Native.Headless.Count -eq 0 -and $all.Native.Physics.Count -eq 1) 'default test build includes bridge'
$fixture=Join-Path $base "Tests/BuildPolicy-$([guid]::NewGuid().ToString('N'))"
$logs=Join-Path $fixture 'Temporary/BuildLogs'
$null=[IO.Directory]::CreateDirectory($logs)
& {
    $Command='Studio'
    $managedConfig='release'
    $paths=@{Managed="$fixture/Managed";Cache="$fixture/Cache"}
    $folder=[IO.Directory]::CreateDirectory("$fixture/Managed/bin/Cosmic.Studio/release").FullName
    $app=Join-Path $folder 'Cosmic.Studio.exe'
    $null=New-Item -ItemType File -Path $app
    $graph=Get-CosmicGraph Studio
    $picker=Get-CosmicLaunch $graph
    Assert-Rule ($picker.FileName -eq $app -and ($picker.ArgumentList -join ',') -ceq '--start') 'Studio starts with project inspection'
    $TrustedProject=[IO.Directory]::CreateDirectory("$fixture/Games & projects Ω").FullName
    $open=Get-CosmicLaunch $graph
    Assert-Rule ($open.FileName -eq $app -and $open.ArgumentList[0] -ceq '--project' -and
        $open.ArgumentList[1] -ceq $TrustedProject -and $open.ArgumentList[2] -ceq '--trust-project' -and
        !$open.UseShellExecute) 'explicit trust on the same Studio executable'
}
& {
    $sample=Join-Path $fixture 'Comparison'
    $null=[IO.Directory]::CreateDirectory("$sample/Assets")
    Assert-Refused { Get-CosmicReference $sample } 'incomplete sample comparison'
    foreach ($name in 'CosmicLightwell.exe','CosmicSandbox.exe','Assets/Display.clut','Assets/Gallery.level',
             'Assets/Sponza.cscene','Assets/Sponza.ctail','Assets/Sponza.ccards','Assets/Sponza.cbvh','Assets/Kloppenheim.cibl') {
        Set-Content -LiteralPath "$sample/$name" -Value 'fixture'
    }
    $plain=Get-CosmicReference $sample
    Assert-Rule (!$plain.Compressed -and $plain.Files.Count -eq 9) 'uncompressed reference inventory'
    Set-Content -LiteralPath "$sample/CMakeCache.txt" -Value 'COSMIC_BUILD_SAMPLES:BOOL=ON','COSMIC_BUILD_TESTS:BOOL=ON'
    Assert-Refused { Assert-CosmicReferenceBuild $plain $sample } 'missing reference sample graph'
    Add-Content -LiteralPath "$sample/CMakeCache.txt" -Value 'COSMIC_SPONZA:BOOL=ON'
    Assert-CosmicReferenceBuild $plain $sample
    Set-Content -LiteralPath "$sample/Assets/Sponza.cbc7" -Value 'fixture'
    Assert-Refused { Assert-CosmicReferenceBuild $plain $sample } 'mismatched cached blocks'
    $compressed=Get-CosmicReference $sample
    Assert-Rule ($compressed.Compressed -and $compressed.Files.Count -eq 10) 'compressed reference inventory'
    Assert-Refused { Assert-CosmicReferenceBuild $compressed $sample } 'missing reference compression'
    Add-Content -LiteralPath "$sample/CMakeCache.txt" -Value 'COSMIC_COOK_BC7:BOOL=ON'
    Assert-CosmicReferenceBuild $compressed $sample
}
$slot=Join-Path $fixture 'Interrupted'
$null=[IO.Directory]::CreateDirectory($slot)
Set-Content -LiteralPath "$slot/Partial" -Value 'preserve'
$retry=Get-CosmicCacheSlot $slot '/Complete'
Assert-Rule ($retry -ceq "$slot-retry1" -and [IO.File]::Exists("$slot/Partial")) 'interrupted preparation retained'
$null=[IO.Directory]::CreateDirectory($retry)
Set-Content -LiteralPath "$retry/Complete" -Value 'fixture'
Assert-Rule ((Get-CosmicCacheSlot $slot '/Complete') -ceq $retry) 'completed retry selected'
$mirror=Join-Path $fixture 'Mirror'
$null=[IO.Directory]::CreateDirectory("$mirror/Scripts")
Set-Content -LiteralPath "$mirror/Game.csproj" -Value 'trusted'
Set-Content -LiteralPath "$mirror/Scripts/Game.cs" -Value 'one'
$accepted=Get-CosmicMirrorDigest $mirror
Set-Content -LiteralPath "$mirror/Scripts/Game.cs" -Value 'two'
Assert-Rule ($accepted -cne (Get-CosmicMirrorDigest $mirror)) 'changed private source detected'
Set-Content -LiteralPath "$mirror/Directory.Build.props" -Value 'unexpected'
Assert-Refused { Get-CosmicMirrorDigest $mirror } 'private project build override'
$before=@{}
$after=@{}
$null=Get-CosmicFootprint $fixture $before
$native=Join-Path $fixture 'Build/Fixture'
$null=[IO.Directory]::CreateDirectory($native)
foreach ($leaf in 'new.obj','game.dll','game.lib','static.lib','tool.exe','readme.txt') {
    Set-Content -LiteralPath "$native/$leaf" -Value 'test'
}
$transcript=Join-Path $logs 'test.log'
Set-Content -LiteralPath $transcript -Value '  3>Generating shaders/example.h','  Baking textures','csc.dll /out:Game.dll',
    'Reusing Starline assets','Exporting Starline player'
$null=Get-CosmicFootprint $fixture $after
$counts=Get-CosmicWorkCounts $transcript $before $after
Assert-Rule ($counts.NativeSources -eq 1 -and $counts.Links -eq 2 -and $counts.Archives -eq 1) 'changed native outputs'
Assert-Rule ($counts.Shaders -eq 1 -and $counts.Cooks -eq 1 -and $counts.ManagedCompiles -eq 1) 'shader, cook and C# transcript'
Assert-Rule ($counts.GameExports -eq 1 -and $counts.CacheHits -eq 1) 'game export and cache hit'
$same=Get-CosmicWorkCounts "$logs/absent.log" $after $after
Assert-Rule (!(($same.PSObject.Properties.Value | Measure-Object -Sum).Sum)) 'no work on unchanged inputs'
$file=Join-Path $logs "$([guid]::NewGuid().ToString('N')).log"
Set-Content -LiteralPath $file -Value 'test log'
Save-CosmicLogReceipt $file 'policy fixture'
$receipt=[IO.Path]::ChangeExtension($file,'.json')
$usage=Get-CosmicFootprint $fixture
Assert-Rule (@(Get-CosmicCleanupPreview $usage).Count -eq 0) 'recent records retained'
$entry=Get-Content -LiteralPath $receipt -Raw | ConvertFrom-Json
$entry.lastUse=[datetimeoffset]::UtcNow.AddDays(-9).ToString('O')
$entry | ConvertTo-Json | Set-Content -LiteralPath $receipt
Set-Content -LiteralPath "$logs/unknown.log" -Value 'personal data'
Set-Content -LiteralPath "$logs/Game.cosmicproject" -Value 'unowned fixture'
$candidates=@(Get-CosmicCleanupPreview $usage)
Assert-Rule ($candidates.Count -eq 1 -and $candidates[0].Path -eq [IO.Path]::GetFullPath($file)) 'only an unchanged owned disposable transcript'
$lease=[IO.File]::Open($file,'Open','ReadWrite','None')
try { Assert-Rule (@(Get-CosmicCleanupPreview $usage).Count -eq 0) 'in-use output retained' }
finally { $lease.Dispose() }
Set-Content -LiteralPath $file -Value 'edit log'
[IO.File]::SetLastWriteTimeUtc($file,[datetime]::new($entry.ticks,[DateTimeKind]::Utc))
Assert-Rule (@(Get-CosmicCleanupPreview $usage).Count -eq 0) 'same-size replacement retained'
Assert-Rule ([IO.File]::Exists($file) -and [IO.File]::Exists("$logs/unknown.log")) 'preview preserves files'
$usage.Bytes=49GB
$usage.FreeBytes=60GB
Assert-Refused { Assert-CosmicBudget $usage 2GB $false -WarningAction SilentlyContinue } 'large operation over budget'
$usage.FreeBytes=1GB
Assert-Refused { Assert-CosmicBudget $usage 2GB $true } 'disk space floor'
$usage.SkippedLinks=@('redirected')
Assert-Refused { Get-CosmicCleanupPreview $usage } 'redirected paths'
& {
    $out=Join-Path $base "Tests/Windows-$([guid]::NewGuid().ToString('N'))"
    $logs=Join-Path $out 'Logs'
    $checkpoint=Join-Path $out 'Checkpoint.json'
    $null=[IO.Directory]::CreateDirectory($logs)
    $null=[IO.Directory]::CreateDirectory("$out/StudioKit")
    $started='fixture'
    $inputId='fixture'
    $graphics=Join-Path $fixture 'Desktop'
    $null=[IO.Directory]::CreateDirectory("$graphics/Release")
    $fixtureManaged=Join-Path $fixture 'Managed'
    $nativeEvidence=Get-VerificationStageDigest 'Build'
    Set-Content -LiteralPath "$graphics/Release/CosmicOrbitHost.dll" -Value 'player'
    Set-Content -LiteralPath "$graphics/Release/CosmicOrbitHost.lib" -Value 'player import'
    $playerEvidence=Get-VerificationStageDigest 'Managed' $fixtureManaged
    Set-Content -LiteralPath "$graphics/Release/CosmicStudioHost.dll" -Value 'editor'
    Set-Content -LiteralPath "$graphics/Release/CosmicStudioHost.exp" -Value 'editor exports'
    $studioEvidence=Get-VerificationStageDigest 'Studio' $fixtureManaged
    Assert-Rule ($nativeEvidence -ceq (Get-VerificationStageDigest 'Build')) 'later hosts preserve native checkpoint'
    Assert-Rule ($playerEvidence -ceq (Get-VerificationStageDigest 'Managed' $fixtureManaged)) 'editor preserves player checkpoint'
    Set-Content -LiteralPath "$graphics/Release/CosmicOrbitHost.dll" -Value 'edited'
    Set-Content -LiteralPath "$graphics/Release/CosmicStudioHost.dll" -Value 'edited'
    Assert-Rule ($playerEvidence -cne (Get-VerificationStageDigest 'Managed' $fixtureManaged)) 'changed player host detected'
    Assert-Rule ($studioEvidence -cne (Get-VerificationStageDigest 'Studio' $fixtureManaged)) 'changed editor host detected'
    Set-Content -LiteralPath "$graphics/Release/Unexpected.exe" -Value 'changed'
    Assert-Rule ($nativeEvidence -cne (Get-VerificationStageDigest 'Build')) 'additional native binary detected'
    $nativeEvidence=Get-VerificationStageDigest 'Build'
    $pipeline="$graphics/Release/PipelineCache"
    $null=[IO.Directory]::CreateDirectory($pipeline)
    Set-Content -LiteralPath "$pipeline/vk-4318-11269-64.cache" -Value 'cached after tests'
    Assert-Rule ($nativeEvidence -ceq (Get-VerificationStageDigest 'Build')) 'renderer cache created after native build'
    Set-Content -LiteralPath "$pipeline/vk-4318-11269-64.cache" -Value 'updated cache'
    Set-Content -LiteralPath "$pipeline/vk-4318-11269-64.cache.1234.tmp" -Value 'interrupted write'
    Assert-Rule ($nativeEvidence -ceq (Get-VerificationStageDigest 'Build')) 'renderer cache refresh and interrupted write'
    Set-Content -LiteralPath "$graphics/Release/vk-4318-11269-64.cache" -Value 'wrong folder'
    Assert-Rule ($nativeEvidence -cne (Get-VerificationStageDigest 'Build')) 'unrelated cache remains covered'
    Set-Content -LiteralPath "$pipeline/unexpected.dll" -Value 'unknown'
    Assert-Refused { Get-VerificationStageDigest 'Build' } 'unexpected output in renderer cache'
    $history=[Collections.Generic.List[object]]::new()
    Assert-Refused { Assert-VerificationRoot $fixture } 'checkpoint bounds'
    Assert-Refused { Get-VerificationProducts '../other' } 'unknown verification stage'
    Set-Content -LiteralPath "$logs/Identity.log" -Value 'passed'
    Set-Content -LiteralPath "$out/Binaries.csv" -Value 'one'
    $stamp=[IO.File]::GetLastWriteTimeUtc("$out/Binaries.csv")
    $history.Add([ordered]@{
        name='Identity';digest=Get-VerificationStageDigest 'Identity'
        record=@{State='Passed';Title='Binary identities';Log='Identity.log'};notes=@('verified')
    })
    Save-VerificationProgress 'StudioKit'
    Assert-Rule ((Read-VerificationProgress).passed.Count -eq 1) 'checkpoint readback'
    $inputId='changed'
    Assert-Refused { Read-VerificationProgress } 'different verification inputs'
    $inputId='fixture'
    Set-Content -LiteralPath "$out/Binaries.csv" -Value 'two'
    [IO.File]::SetLastWriteTimeUtc("$out/Binaries.csv",$stamp)
    Assert-Refused { Read-VerificationProgress } 'same-size changed verification evidence'
    Set-Content -LiteralPath "$out/Binaries.csv" -Value 'one'
    Set-Content -LiteralPath "$logs/StudioKit.log" -Value 'failed'
    Set-Content -LiteralPath "$out/StudioKit/Partial" -Value 'retained'
    Set-Content -LiteralPath "$out/Verification.md" -Value 'failed'
    Save-VerificationAttempt (Read-VerificationProgress).current
    $attempt=Get-ChildItem -LiteralPath $out -Directory -Filter 'Attempt-StudioKit-*'
    Assert-Rule ([IO.File]::Exists("$($attempt.FullName)/StudioKit/Partial") -and
        [IO.File]::Exists("$($attempt.FullName)/Logs/StudioKit.log") -and
        [IO.File]::Exists("$out/Binaries.csv") -and [IO.File]::Exists($checkpoint)) 'failed attempt retained'
    Save-VerificationProgress 'Complete'
    Assert-Refused { Read-VerificationProgress } 'completed verification protected'
}
Write-Host "Build policy checks passed. Fixtures at $fixture"
