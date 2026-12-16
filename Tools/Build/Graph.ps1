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
    }
    if ($studio -and $player) { $desktop.Add('CosmicDesktopHosts') }
    elseif ($studio) { $desktop.Add('CosmicEditorHost') }
    elseif ($player) { $desktop.Add('CosmicOrbitHost') }
    switch ($Name) {
        'Core' { $jobs.Core=@('CosmicCore') }
        'CoreTests' { $jobs.Core=@() }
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
            $projects['Cosmic.StudioChecks']='Tests/Managed/StudioChecks/Cosmic.StudioChecks.csproj'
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
    if (!$jobs.Count -and !$projects.Count) { throw "Unknown build target $Name" }
    [pscustomobject]@{
        Name=$Name; Native=$jobs; Managed=$projects; Player=$player; Studio=$studio
        Headless=$hostTools; Physics=$physics
        Demo=$Name -in 'Orbit','ManagedTests','MCPTests','StudioTests','StudioKit'
        Samples=$Name -in 'Sponza','Lightwell','Windows'
    }
}

function Get-CosmicSuite([string] $Name) {
    switch ($Name) {
        'Core' { 'CoreTests' }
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

function Get-CosmicAffected([string] $Root) {
    $paths = @(& git -C $Root diff --name-only HEAD --)
    if ($LASTEXITCODE) { throw 'Cannot determine modified files.' }
    $paths += @(& git -C $Root ls-files --others --exclude-standard)
    if ($LASTEXITCODE) { throw 'Cannot determine new files.' }
    $selected = foreach ($path in $paths) {
        switch -Regex ($path) {
            '\.md$|^Documentation/' { continue }
            '^Engine/Core/|^Tests/(Core|Actions|Playback|FrameScheduler|Diagnostics)\.' { 'Core'; continue }
            '^Engine/Physics/' { 'Physics'; continue }
            '^Player/Recording/|^Tests/PlayerFilm' { 'Recorder'; continue }
            '^Engine/(Renderer|Diagnostics)/|^Tests/(RenderGraph|BenchmarkRecorder|Film)\.' { 'Renderer'; continue }
            '^Studio/' { 'Studio'; continue }
            '^Tools/(Authoring|MCP|CommandLine)/' { 'MCP'; continue }
            '^Samples/Lightwell/' { 'Lightwell'; continue }
            '^Engine/(Storage|Scene|Content|Interop|Animation)/' { 'Headless'; continue }
            default { 'Core'; 'Headless'; 'Recorder'; 'Renderer' }
        }
    }
    $selected | Sort-Object -Unique
}
