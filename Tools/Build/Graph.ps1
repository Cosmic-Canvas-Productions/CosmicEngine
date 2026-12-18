# Selection only. CMake and project references own the file dependency graphs.
function Get-CosmicGraph([string] $Name) {
    $jobs = [ordered]@{}
    $projects = [ordered]@{}
    $desktop = [Collections.Generic.List[string]]::new()
    $hostTools = $Name -in 'CLI','MCP','StudioKit','Starline','Switchyard','ManagedTests','MCPTests','StudioTests'
    $studio = $Name -in 'Studio','StudioKit','StudioTests' -and !($Command -eq 'Package' -and $Target -eq 'Player')
    $player = $Name -in 'Player','StudioKit','Starline','Orbit','Relay','Meridian','Switchyard','StudioTests'
    $physics = $Name -in 'Physics','PhysicsTests','StudioKit','Starline','Relay','Studio','ManagedTests','MCPTests','StudioTests'
    if ($physics) { $jobs.Physics = @('CosmicPhysics') }
    if ($hostTools) {
        $jobs.Headless = @('CosmicHeadless')
        if ($Name -notin 'MCP','MCPTests') { $projects['Cosmic.Tools']='Tools/CommandLine/Cosmic.Tools.csproj' }
        if ($Name -in 'MCP','MCPTests','StudioKit') { $projects['Cosmic.MCP']='Tools/MCP/Cosmic.MCP.csproj' }
    }
    if ($player) {
        $projects['Cosmic.Player']='Player/Managed/Cosmic.Player.csproj'
    }
    if ($studio) {
        $projects['Cosmic.Studio']='Studio/Editor/Cosmic.Studio.csproj'
        $projects['Cosmic.Orbit']='Studio/Orbit/Cosmic.Orbit.csproj'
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
        'Scripting' { $projects['Cosmic']='Engine/Scripting/Cosmic.csproj' }
        'PhysicsTests' { $jobs.Physics=@() }
        'Lightwell' { $desktop.Add('CosmicLightwell') }
        'Sponza' { $desktop.Add('CosmicSandbox') }
        'RecorderTests' { $desktop.Add('CosmicFilmTests') }
        'RendererTests' { $desktop.Add('CosmicRendererChecks') }
        'Switchyard' {
            $jobs.Switchyard=@('Switchyard')
            $projects['Switchyard.Game']='Samples/Games/Switchyard/Switchyard.Game.csproj'
        }
        { $_ -in 'Relay','Meridian','Orbit' } { $projects[$Name]="Samples/Games/$Name/$Name.csproj" }
        { $_ -in 'ManagedTests','MCPTests','StudioTests' } { $projects['Cosmic.Checks']='Tests/Managed/Checks/Cosmic.Checks.csproj' }
        'StudioTests' {
            $desktop.Add('CosmicControlTests')
            $desktop.Add('CosmicCanvasTests')
            if ($IsWindows) {
                $desktop.Add('CosmicTextTests')
                $desktop.Add('CosmicStudioControllerTests')
            }
            $projects['Cosmic.StudioChecks']='Tests/Managed/StudioChecks/Cosmic.StudioChecks.csproj'
            $projects['Cosmic.OrbitChecks']='Tests/Managed/OrbitChecks/Cosmic.OrbitChecks.csproj'
            $projects['Relay']='Samples/Games/Relay/Relay.csproj'
        }
        'Windows' { $jobs.Desktop=@() }
    }
    if ($Name -eq 'StudioKit' -and $Command -eq 'Package') {
        $desktop[0] = if ($studio) { 'CosmicStudioPackage' } else { 'CosmicPlayerPackage' }
        $projects['Cosmic.Checks']='Tests/Managed/Checks/Cosmic.Checks.csproj'
        $projects['Relay']='Samples/Games/Relay/Relay.csproj'
        $projects['Meridian']='Samples/Games/Meridian/Meridian.csproj'
    }
    if ($Command -eq 'Studio' -and !$TrustedProject) { $projects['Relay']='Samples/Games/Relay/Relay.csproj' }
    if ($desktop.Count) { $jobs.Desktop=$desktop.ToArray() }
    if (!$jobs.Count -and !$projects.Count -and $Name -notin 'BuildPolicy','Shader') { throw "Unknown build target $Name" }
    [pscustomobject]@{
        Name=$Name; Native=$jobs; Managed=$projects; Player=$player; Studio=$studio
        Headless=$hostTools; Physics=$physics
        Demo=$Name -in 'Orbit','ManagedTests','MCPTests','StudioTests','StudioKit'
        Samples=$Name -in 'Sponza','Lightwell','Windows'
    }
}

function Get-CosmicSuite([string] $Name) {
    switch ($Name) {
        'Player' { 'Orbit' }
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
        'Managed' { 'ManagedTests' }
        'MCP' { 'MCPTests' }
        'Lightwell' { 'Lightwell' }
        default { throw "Unknown suite $Name" }
    }
}

function Select-CosmicSuites([string[]] $ChangedFiles) {
    $selected = foreach ($path in $ChangedFiles) {
        switch -Regex ($path.Replace('\','/')) {
            '^Documentation/(OrbitStudio|StudioPackages)\.md$|^Templates/Bellwater/README\.md$' { 'Studio'; continue }
            '\.md$|^Documentation/' { continue }
            '^Tools/Performance/|^Tests/(Performance.*|FailureReport|Telemetry(Play|Scene|Travel)|(Travel|Startup)Comparison)\.py$' { 'Performance'; continue }
            '^Engine/Core/(FailureJournal|TraceOutput|Telemetry)\.|^Tests/Telemetry\.cpp$' { 'Core'; 'Performance'; continue }
            '^Engine/Core/|^Tests/(Core|Actions|Playback|FrameScheduler|JobScheduler|ScratchArena|Diagnostics|Telemetry)\.' { 'Core'; continue }
            '^Engine/Physics/|^Tests/Physics' { 'Physics'; continue }
            '^Player/Recording/|^Tests/PlayerFilm' { 'Recorder'; continue }
            '^Player/|^Samples/Games/Orbit/' { 'Player'; continue }
            '^Engine/(Renderer|Diagnostics)/|^Tests/(RenderGraph|BenchmarkRecorder|Film)\.' { 'Renderer'; continue }
            '^Studio/|^Tests/Managed/(StudioChecks|OrbitChecks)/|^Tests/ViewportTransport/|^Tests/((Controls|StudioControllers)\.cpp|ControllerFixture\.hpp)$' { 'Studio'; continue }
            '^OpenOrbit\.ps1$|^Tools/StudioKit/|^Tests/Phase3/|^Tests/Managed/TestAssets/CheckDesktop\.cs$' { 'Studio'; continue }
            '^Tools/ManagedKit/Project\.ps1$' { 'Managed'; 'Studio'; continue }
            '^Engine/UI/|^Tests/(Canvas|WindowsText)\.cpp$' { 'Managed'; 'Player'; 'Studio'; continue }
            '^Tools/MCP/' { 'MCP'; continue }
            '^Tools/CommandLine/|^Tests/Managed/' { 'Managed'; continue }
            '^Tools/Authoring/|^Engine/(Scripting/|Version\.json)|^Templates/' { 'Managed'; 'MCP'; 'Studio'; continue }
            '^Samples/Lightwell/' { 'Lightwell'; continue }
            '^Samples/Starline/|^Tools/Build/Starline\.ps1$' { 'Starline'; continue }
            '^Samples/Games/' { 'Managed'; continue }
            '^Engine/(Storage|Scene|Content|Interop|Animation)/' { 'Headless'; continue }
            '^cmake/(FinishShader|CheckShaders|Shaders)\.cmake$|^Tests/ShaderIncremental\.ps1$' { 'Shader'; continue }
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
