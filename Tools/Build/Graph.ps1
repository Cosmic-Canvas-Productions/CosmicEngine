# Selection only. CMake and project references own the file dependency graphs.
function Get-CosmicGraph([string] $Name) {
    $jobs = [ordered]@{}
    $projects = [ordered]@{}
    $desktop = [Collections.Generic.List[string]]::new()
    $games=@('Orbit','Relay','Meridian','Highline','Moonwake','MarbleRack','Switchyard')
    $hostTools = $Name -in 'CLI','MCP','StudioKit','Starline','Switchyard','ManagedTests','MCPTests','StudioTests','InstallationTests','ProjectPlayer','PlayerTests'
    $studio = $Name -in 'Studio','StudioKit','StudioTests','ViewportTests','InstallationTests' -and !($Command -eq 'Package' -and $Target -eq 'Player')
    $player = $Name -in $games -or $Name -in 'Player','StudioKit','Starline','StudioTests','InstallationTests','ProjectPlayer','LoosePlayer','PlayerTests'
    $physics = $Name -in 'Physics','PhysicsTests','StudioKit','Starline','Relay','Studio','ManagedTests','MCPTests','StudioTests','ViewportTests',
        'Highline','Moonwake','MarbleRack','InstallationTests','ProjectPlayer','LoosePlayer','PlayerTests'
    if ($physics) { $jobs.Physics = @('CosmicPhysics') }
    if ($hostTools) {
        $jobs.Headless = @('CosmicHeadless')
        if ($Name -notin 'MCP','MCPTests') { $projects['Cosmic.Tools']='Tools/CommandLine/Cosmic.Tools.csproj' }
        if ($Name -in 'MCP','MCPTests','StudioKit','InstallationTests') { $projects['Cosmic.MCP']='Tools/MCP/Cosmic.MCP.csproj' }
    }
    if ($player) {
        $projects['Cosmic.Player']='Player/Managed/Cosmic.Player.csproj'
    }
    if ($studio) {
        $projects['Cosmic.Studio']='Studio/Orbit/Cosmic.Studio.csproj'
    }
    if ($studio -and $player) { $desktop.Add('CosmicDesktopHosts') }
    elseif ($studio) { $desktop.Add('CosmicEditorHost') }
    elseif ($player) { $desktop.Add('CosmicOrbitHost') }
    switch ($Name) {
        'Core' { $jobs.Core=@('CosmicCore') }
        'CoreTests' { $jobs.Core=@() }
        'PerformanceTests' { $jobs.Core=@('CosmicTelemetryTests') }
        'Scene' { $jobs.Headless=@('CosmicScene') }
        'Headless' { $jobs.Headless=@('CosmicHeadless') }
        'HeadlessTests' { $jobs.Headless=@() }
        'Runtime' { $desktop.Add('CosmicRuntime') }
        'Renderer' { $desktop.Add('CosmicRenderer') }
        'SDK' { $desktop.Add('CosmicNativeSDK') }
        'SDKTests' { $desktop.Add('CosmicNativeSDK') }
        'InstallationTests' {
            $projects['Cosmic.StudioChecks']='Tests/Managed/StudioChecks/Cosmic.StudioChecks.csproj'
            $projects['Cosmic.OrbitChecks']='Tests/Managed/OrbitChecks/Cosmic.OrbitChecks.csproj'
        }
        'Scripting' { $projects['Cosmic']='Engine/Scripting/Cosmic.csproj' }
        'PhysicsTests' { $jobs.Physics=@() }
        'Lightwell' { $desktop.Add('CosmicLightwell') }
        'Sponza' { $desktop.Add('CosmicSandbox') }
        'RecorderTests' { $desktop.Add('CosmicFilmTests') }
        'RendererTests' {
            $desktop.Add('CosmicRendererChecks')
            # These CPU comparisons exercise the renderer's animated poses.
            # The scene-only configuration cannot link the display bridge.
            $desktop.Add('CosmicFbxLightReference')
            $desktop.Add('CosmicFbxMaterialReference')
            $desktop.Add('CosmicCharacterViewTests')
        }
        'Switchyard' {
            $jobs.Switchyard=@('Switchyard')
            $projects['Switchyard.Game']='Samples/Games/Switchyard/Switchyard.Game.csproj'
        }
        { $_ -in $games -and $_ -ne 'Switchyard' } { $projects[$Name]="Samples/Games/$Name/$Name.csproj" }
        { $_ -in 'ManagedTests','MCPTests','StudioTests' } { $projects['Cosmic.Checks']='Tests/Managed/Checks/Cosmic.Checks.csproj' }
        'ViewportTests' {
            foreach ($targetName in 'CosmicGraphTests','CosmicStandardTests','CosmicLevelAssetsTests',
                    'CosmicStreamRendererTests','CosmicContentRendererTests','CosmicCharacterViewTests',
                    'CosmicNativeEditTests','CosmicSurfaceFilmTests','CosmicAttributeTests','CosmicPrefetchTests') {
                $desktop.Add($targetName)
            }
        }
        'StudioTests' {
            $desktop.Add('CosmicControlTests')
            $desktop.Add('CosmicCanvasTests')
            if ($IsWindows) {
                $desktop.Add('CosmicTextTests')
                $desktop.Add('CosmicStudioControllerTests')
            }
            $projects['Relay']='Samples/Games/Relay/Relay.csproj'
        }
        { $_ -in 'StudioTests','ViewportTests' } {
            $projects['Cosmic.StudioChecks']='Tests/Managed/StudioChecks/Cosmic.StudioChecks.csproj'
            $projects['Cosmic.OrbitChecks']='Tests/Managed/OrbitChecks/Cosmic.OrbitChecks.csproj'
            $projects['Meridian']='Samples/Games/Meridian/Meridian.csproj'
        }
        'Windows' { $jobs.Desktop=@() }
    }
    $examples=$Name -eq 'StudioKit' -and $Command -eq 'Package' -and $IncludeExamples
    if ($examples) {
        $desktop[0] = if ($studio) { 'CosmicStudioPackage' } else { 'CosmicPlayerPackage' }
        $projects['Cosmic.Checks']='Tests/Managed/Checks/Cosmic.Checks.csproj'
        $projects['Relay']='Samples/Games/Relay/Relay.csproj'
        $projects['Meridian']='Samples/Games/Meridian/Meridian.csproj'
    }
    if ($desktop.Count) { $jobs.Desktop=$desktop.ToArray() }
    if (!$jobs.Count -and !$projects.Count -and $Name -notin 'BuildPolicy','Shader','BuiltGame') { throw "Unknown build target $Name" }
    [pscustomobject]@{
        Name=$Name; Native=$jobs; Managed=$projects; Player=$player; Studio=$studio
        Headless=$hostTools; Physics=$physics
        Demo=$examples -or $Name -in 'Orbit','ManagedTests','MCPTests','StudioTests'
        Samples=$Name -in 'Sponza','Lightwell','Windows'
    }
}

function Get-CosmicSuite([string] $Name) {
    switch ($Name) {
        'Player' { 'PlayerTests' }
        'Installation' { 'InstallationTests' }
        'SDK' { 'SDKTests' }
        { $_ -in 'Orbit','Highline','Moonwake','Relay','Meridian','Switchyard','MarbleRack' } { $Name }
        'Starline' { 'Starline' }
        'BuildPolicy' { 'BuildPolicy' }
        'Shader' { 'Shader' }
        'Core' { 'CoreTests' }
        'Performance' { 'PerformanceTests' }
        'Headless' { 'HeadlessTests' }
        'Physics' { 'PhysicsTests' }
        'Renderer' { 'RendererTests' }
        'Recorder' { 'RecorderTests' }
        'Studio' { 'StudioTests' }
        'Viewport' { 'ViewportTests' }
        'Managed' { 'ManagedTests' }
        'MCP' { 'MCPTests' }
        'Lightwell' { 'Lightwell' }
        default { throw "Unknown suite $Name" }
    }
}

function Select-CosmicSuites([string[]] $ChangedFiles) {
    $selected = foreach ($path in $ChangedFiles) {
        switch -Regex ($path.Replace('\','/')) {
            '^Documentation/(Studio|StudioPackages)\.md$|^Templates/Bellwater/README\.md$' { 'Studio'; continue }
            '\.md$|^Documentation/' { continue }
            '^Tools/Performance/|^Tests/(Performance.*|FailureReport|Telemetry(Play|Scene|Travel)|(Travel|Startup)Comparison)\.py$' { 'Performance'; continue }
            '^Engine/Core/(FailureJournal|FailureLayout|TraceOutput|Telemetry)\.|^Tests/Telemetry\.cpp$' { 'Core'; 'Performance'; continue }
            '^Engine/Core/|^Tests/(Core|Actions|Playback|FrameScheduler|JobScheduler|ScratchArena|Diagnostics|Telemetry)\.' { 'Core'; continue }
            '^Engine/Physics/|^Tests/Physics' { 'Physics'; continue }
            '^Player/Recording/|^Tests/PlayerFilm' { 'Recorder'; continue }
            '^Player/' { 'Player'; continue }
            '^Samples/Games/(Orbit|Highline|Moonwake|Relay|Meridian|Switchyard|MarbleRack)/' { $Matches[1]; continue }
            '^Samples/Switchyard/' { 'Switchyard'; continue }
            '^Tools/(PackageRenderer|CompareNativeKit)\.ps1$|^Tests/SDK/|^cmake/(SDK\.cmake|CosmicConfig\.cmake\.in)$' { 'SDK'; continue }
            '^Tools/TestAssetCopy\.ps1$|^Tests/Content/TestAnimatedAssetCopy\.ps1$|^Tools/Authoring/Compatibility/AssetCopy.*\.cs$' { 'Studio'; 'Installation'; continue }
            '^Tools/(Package(Studio|Managed|Candidate)|StudioInfo|VerifyWindows|TestUpgradeContracts|TestEditableStarters|TestReplayInspection|TestIndependentGame|TestLaunch|TestArtworkReload|TestLighting)\.ps1$|^Tests/Compatibility\.py$|^Tools/Authoring/Compatibility/' { 'Installation'; continue }
            '^Engine/Version\.json$' { 'Installation'; 'Managed'; continue }
            '^Tests/(PlayerWindow\.cs|PlayerJournal\.py)$|^Tools/Test(CameraOutputs|PlayerWindow|ExportContracts|RuntimeContracts|ExportPaths|PlayerCompatibility)\.' { 'Player'; continue }
            '^Cosmic\.ps1$|^Tools/Build/(Actions|Graph|Driver)\.ps1$' { 'BuildPolicy'; 'Installation'; 'Player'; continue }
            '^Tools/Build/ValidateHosts\.ps1$' { 'BuildPolicy'; 'Installation'; continue }
            '^Tools/Import/|^Tests/Content/Fbx(Light|Material|Morph)' { 'Headless'; 'Renderer'; 'Studio'; continue }
            '^Tests/Content/(TestInterchange|TestObjMaps)|^Tools/TestObj\.ps1$' { 'Headless'; 'Studio'; continue }
            '^Engine/Content/(CharacterView|MaterialAnimation|MaterialSampling|CharacterScene)\.|^Engine/Animation/Parameters\.' { 'Headless'; 'Renderer'; continue }
            '^Tests/(Content|ContentFixture|ContentWorkflows|CompressedMeshes|CompressedImages|ClientCodecs|CodecMemory)\.' { 'Headless'; 'SDK'; continue }
            '^Engine/Scripting/GameDataFiles\.cs$|^Tools/Authoring/Projects/(ProjectDirectory|ProjectCompiler|ProjectBuild)\.cs$' { 'Installation'; 'Player'; 'Managed'; 'MCP'; 'Studio'; continue }
            '^Engine/Scripting/(GameDependencies|GameResources|BuiltGame|HostPath|ScriptImage|GameWindow|InputReplay|PagedReplay|ReplayVerification)\.cs$|^Tools/Authoring/Projects/(GameExport|BuildProfiles|ExportData|ExportLevels)\.cs$' { 'Player'; 'Managed'; 'MCP'; 'Studio'; continue }
            '^Tests/(StreamRenderer|ContentRenderer|Content/ManyMaterials|Pressure|Spotlights|NativeTextureEdits|RenderGraph|FilmRenderer|MaterialAttributes|Prefetch)\.' { 'Renderer'; 'Viewport'; continue }
            '^cmake/StandardShaders\.cmake$|^Engine/Renderer/(Standard/[^/]+\.slang$|Standard/Programs\.hpp$|(Renderer|Standard|NativeDecode|TextureQueue|TextureStreaming|Coverage|Deferred|Microfacet|Sheen|SurfaceCache|NativeTextures|PaneTransport|Trace)\.)' { 'Renderer'; 'Viewport'; continue }
            '^Engine/Renderer/Vulkan/(Materials|TransportMaterials|NativeTextures|Pipeline|PipelineCache|PipelineBlob|PipelineBatch|PassProfiler|RayQueue|LightingFilter|LightingMarkers|FrameGraph|Device|Renderer|SceneBuffers|SurfaceCache|VoxelLighting|WorkingLayers)\.' { 'Renderer'; 'Viewport'; continue }
            '^Engine/Scripting/Models\.cs$' { 'Managed'; 'MCP'; 'Studio'; 'Viewport'; continue }
            '^Studio/Viewport/|^Studio/Orbit/(Program|RenderQueue|WorldView|StudioWindow|Workspace/WorkspaceService|Views/(SceneNavigation|Navigation)|World/Branches)\.cs$' { 'Studio'; 'Viewport'; continue }
            '^Tests/Managed/(OrbitChecks/(Viewport|ViewTests|SceneCameraTests)|StudioChecks/ModelAdditionTests)' { 'Studio'; 'Viewport'; continue }
            '^Engine/(Renderer|Diagnostics)/|^Tests/(BenchmarkRecorder|Film)\.' { 'Renderer'; continue }
            '^Studio/|^Tests/Managed/(StudioChecks|OrbitChecks)/|^Tests/ViewportTransport/|^Tests/((Controls|StudioControllers)\.cpp|ControllerFixture\.hpp)$' { 'Studio'; continue }
            '^OpenStudio\.(cmd|ps1)$|^Tools/StudioKit/|^Tests/Phase3/|^Tests/Managed/TestAssets/(CheckDesktop|Orchard)\.cs$|^Tools/(BuildStudio|TestGamePortability|TestFbx)\.ps1$' { 'Studio'; continue }
            '^Tests/Managed/TestAssets/SampleRecording\.cs$' { 'Managed'; 'Studio'; continue }
            '^Tests/(PriorGames\.ps1|SunspireFrames\.json)$' { 'Studio'; continue }
            '^Tools/ManagedKit/Project\.ps1$' { 'Managed'; 'Studio'; continue }
            '^Engine/UI/|^Tests/(Canvas|WindowsText)\.cpp$' { 'Managed'; 'Player'; 'Studio'; continue }
            '^Tools/MCP/' { 'MCP'; continue }
            '^Tools/CommandLine/|^Tests/Managed/' { 'Managed'; continue }
            '^Tools/Authoring/|^Engine/(Scripting/|Version\.json)|^Templates/' { 'Managed'; 'MCP'; 'Studio'; continue }
            '^Samples/Lightwell/' { 'Lightwell'; continue }
            '^Samples/Starline/|^Tools/Build/Starline\.ps1$' { 'Starline'; continue }
            '^Samples/Games/' { 'Managed'; continue }
            '^Engine/(Storage|Scene|Content|Interop|Animation)/' { 'Headless'; continue }
            '^cmake/(FinishShader|CheckShaders|ShaderDigest|Shaders)\.cmake$|^Tests/ShaderIncremental\.ps1$' { 'Shader'; continue }
            '^Cosmic\.ps1$|^Tools/Build/|^Tests/BuildPolicy\.ps1$' { 'BuildPolicy'; continue }
            default { 'Core'; 'Headless'; 'Recorder'; 'Renderer' }
        }
    }
    $selected | Sort-Object -Unique
}

function Get-CosmicAffected([string] $Root) {
    $changed = @(& git -C $Root -c core.quotepath=false diff --no-renames --name-only HEAD --)
    if ($LASTEXITCODE) { throw 'Cannot determine modified files.' }
    $changed += @(& git -C $Root -c core.quotepath=false ls-files --others --exclude-standard)
    if ($LASTEXITCODE) { throw 'Cannot determine new files.' }
    Select-CosmicSuites $changed
}

# One dependency traversal for multiple affected suites. An empty native
# target list requests the default tree, which includes the focused targets.
function Merge-CosmicTestGraphs([object[]] $Graphs) {
    if ($Graphs.Count -eq 1) { return $Graphs[0] }
    $jobs = [ordered]@{}
    $projects = [ordered]@{}
    foreach ($graph in $Graphs) {
        foreach ($area in $graph.Native.Keys) {
            $targets=$graph.Native[$area]
            if (!$jobs.Contains($area)) { $jobs[$area]=$targets }
            elseif (!$targets.Count -or !$jobs[$area].Count) { $jobs[$area]=@() }
            else { $jobs[$area]=@(($jobs[$area]+$targets) | Sort-Object -Unique) }
        }
        foreach ($key in $graph.Managed.Keys) { $projects[$key]=$graph.Managed[$key] }
    }
    if ($jobs.Contains('Desktop') -and $jobs.Desktop -contains 'CosmicDesktopHosts') {
        $jobs.Desktop=@($jobs.Desktop | Where-Object { $_ -notin 'CosmicOrbitHost','CosmicEditorHost' })
    }
    [pscustomobject]@{
        Name='Affected'; Native=$jobs; Managed=$projects
        Player=$Graphs.Player -contains $true; Studio=$Graphs.Studio -contains $true
        Headless=$Graphs.Headless -contains $true; Physics=$Graphs.Physics -contains $true
        Demo=$Graphs.Demo -contains $true; Samples=$Graphs.Samples -contains $true
    }
}
