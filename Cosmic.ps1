#requires -Version 7.4
# Trusted source checkout only. Installed games never invoke this driver.
[CmdletBinding()]
param(
    [Parameter(Position=0)][ValidateSet('Doctor','Status','Plan','Configure','Build','Run','Studio','Test','Verify','Package','Storage','Clean')]
    [string] $Command='Status',
    [ValidateSet('Core','Scene','Headless','Runtime','Renderer','Physics','Scripting','Player','CLI','MCP','Studio','StudioKit','SDK','Lightwell','Sponza','Orbit','Relay','Meridian','Switchyard','Starline','Highline','Moonwake','MarbleRack','Windows')]
    [string] $Target='Runtime',
    [ValidateSet('Debug','Development','Release')][string] $Configuration='Development',
    [ValidateSet('Lightwell','Sponza','Starline','Orbit','Relay','Meridian','Switchyard','Highline','Moonwake','MarbleRack')][string] $Sample,
    [ValidateSet('Core','Headless','Physics','Renderer','Recorder','Studio','Viewport','MCP','Managed','Lightwell','Player','Starline','BuildPolicy','Shader','Performance',
        'Installation','SDK','Highline','Moonwake','Orbit','Relay','Meridian','Switchyard','MarbleRack')][string[]] $Suite=@('Core'),
    [switch] $IncludeExamples,
    [string] $Game,[string] $Scene,[string] $Catalog,[string] $Library,[string] $Scripts,
    [switch] $Affected,[switch] $Offline,[switch] $Explain,[switch] $Json,
    [switch] $Sponza,[switch] $Full,[switch] $Preview,[switch] $AllowLarge,
    [string] $ReferenceDirectory,[string] $TrustedProject,
    [ValidatePattern('^[0-9a-f]{32}$')][string] $Resume,
    [string] $SponzaSource
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$repo=$PSScriptRoot
. "$repo/Tools/Build/Graph.ps1"
. "$repo/Tools/Build/Reference.ps1"
. "$repo/Tools/Build/Storage.ps1"
. "$repo/Tools/Build/Driver.ps1"
. "$repo/Tools/Build/Actions.ps1"
. "$repo/Tools/Build/Starline.ps1"
$paths=@{}
foreach ($part in 'Root','Core','Headless','Desktop','Physics','Switchyard','Managed','Cache','Reports','Temporary','Tests','Staging') {
    $paths[$part] = & "$repo/Tools/Build/Path.ps1" $part
}
function Write-CosmicResult($Value) {
    if ($Json) { $Value | ConvertTo-Json -Depth 12 -Compress }
    else { $Value }
}
$clock=[Diagnostics.Stopwatch]::StartNew()
if ($Command -eq 'Doctor') {
    $items = foreach ($name in 'git','cmake','ctest','dotnet','slangc','python') {
        $tool = Get-Command $name -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
        [pscustomobject]@{ Tool=$name; Found=[bool]$tool; Path=if ($tool) { $tool.Source } }
    }
    Write-CosmicResult $items
    return
}
$nativeBefore=@{}
$nativeAfter=@{}
$before=Get-CosmicFootprint $paths.Root $nativeBefore
if ($Command -eq 'Storage') { Write-CosmicResult $before; return }
if ($Command -eq 'Clean') {
    $eligible=@(Get-CosmicCleanupPreview $before)
    $bytes=0L
    foreach ($entry in $eligible) { $bytes+=$entry.Bytes }
    Write-CosmicResult ([pscustomobject]@{Preview=$true; EligibleBytes=$bytes; Files=$eligible; Removed=0})
    return
}
if ($Command -eq 'Status') {
    $last=Join-Path $paths.Reports 'LastBuild.json'
    Write-CosmicResult ([pscustomobject]@{
        Output=$before; Last=if (!$before.SkippedLinks.Count -and (Test-Path -LiteralPath $last)) {
            Get-Content -LiteralPath $last -Raw | ConvertFrom-Json
        }
    })
    return
}
if ($TrustedProject -and $Command -notin 'Studio','Run') { throw 'Use -TrustedProject with Studio or Run.' }
if (($Game -or $Sample -or $Scene -or $Catalog -or $Library -or $Scripts) -and $Command -ne 'Run') {
    throw 'Select games or samples with Run.'
}
if (@($Game,$Scene,$TrustedProject,$Sample | Where-Object {$_}).Count -gt 1) {
    throw 'Choose one of -Game, -Scene, -TrustedProject or -Sample.'
}
if (($Catalog -or $Library -or $Scripts) -and !$Scene -or ($Catalog -and $Library)) {
    throw 'Use -Scene with one provider (-Catalog or -Library) and optional -Scripts.'
}
if ($Scene -and !$Catalog -and !$Library) {throw 'Provide the -Catalog or -Library belonging to this scene.'}
if ($IncludeExamples -and $Command -ne 'Package') {throw 'Use -IncludeExamples with Package.'}
if ($ReferenceDirectory -and $Command -ne 'Verify') { throw 'Use -ReferenceDirectory only with Verify.' }
$comparison=$null
if ($ReferenceDirectory) {
    $comparison=Get-CosmicReference $ReferenceDirectory
    $ReferenceDirectory=$comparison.Directory
    $Sponza=$true
}
if ($SponzaSource) {
    $SponzaSource=(Get-Item -LiteralPath $SponzaSource).FullName
    if (![IO.File]::Exists("$SponzaSource/NewSponza_Main_Yup_003.fbx")) { throw 'Missing Sponza source FBX.' }
    $Sponza=$true
}
if ($Resume -and ($Command -ne 'Verify' -or !$Offline)) { throw 'Resume requires Verify -Full -Offline.' }
if ($Command -eq 'Verify' -and !$Full) { throw 'Request Verify -Full for full Windows verification or Test -Suite for a focused run.' }
if ($Command -eq 'Package' -and $Target -notin 'SDK','Studio','StudioKit','Player') { throw 'Select -Target SDK, Studio or Player.' }
if (($Affected -or $PSBoundParameters.ContainsKey('Suite')) -and $Command -notin 'Test','Plan') {
    throw 'Choose Test or Plan to select test suites.'
}
if ($Affected -and $PSBoundParameters.ContainsKey('Suite')) { throw 'Choose either affected or explicit tests.' }
$testing=$Command -eq 'Test' -or $Affected -or $PSBoundParameters.ContainsKey('Suite')
$selections = @(switch ($Command) {
    'Run' {
        if ($Game) { 'BuiltGame' }
        elseif ($TrustedProject) { 'ProjectPlayer' }
        elseif ($Scene) { 'LoosePlayer' }
        elseif ($Sample) { $Sample }
        else { 'StudioKit' }
    }
    'Studio' { 'StudioKit' }
    'Verify' { 'Windows' }
    'Package' { if ($Target -eq 'SDK') {'SDK'} else {'StudioKit'} }
    { $testing } {
        if ($Affected) { foreach ($choice in (Get-CosmicAffected $repo)) { Get-CosmicSuite $choice } }
        else { foreach ($choice in ($Suite | Select-Object -Unique)) { Get-CosmicSuite $choice } }
    }
    default { $Target }
})
if (!$selections.Count) { Write-CosmicResult ([pscustomobject]@{Status='No affected tests';Targets=@()}); return }
if ($Command -in 'Verify','Package' -or $selections -contains 'Starline' -or
    $selections -contains 'InstallationTests' -or $selections -contains 'SDKTests') {
    if ($PSBoundParameters.ContainsKey('Configuration') -and $Configuration -ne 'Release') {
        throw 'Verification, packaging, distribution tests and Starline require Release.'
    }
    $Configuration='Release'
}
$nativeConfig=if ($Configuration -eq 'Development') { 'RelWithDebInfo' } else { $Configuration }
$managedConfig=$Configuration.ToLowerInvariant()
$graphs=@(foreach ($selection in $selections) { Get-CosmicGraph $selection })
if ($testing) { $graphs=@(Merge-CosmicTestGraphs $graphs) }
$plans = @(foreach ($graph in $graphs) {
    $native=@(foreach ($area in $graph.Native.Keys) { Get-CosmicNativePlan $graph $area })
    [pscustomobject]@{Graph=$graph;Native=$native}
})
$forecast = switch ($Command) {
    Verify { 14GB }
    Package { 4GB }
    Test { 2GB }
    Configure { 512MB }
    default {
        if ($selections -contains 'Starline' -or $Sponza -or $selections -contains 'Sponza') { 4GB }
        elseif ($plans | ForEach-Object { $_.Native } | Where-Object { !(Test-Path -LiteralPath "$($_.build)/$nativeConfig") }) { 2GB }
        else { 256MB }
    }
}
if ($Command -eq 'Plan') {
    $info=[pscustomobject]@{Configuration=$Configuration;Targets=$selections;Plans=$plans;AdditionalBytes=$forecast;CurrentBytes=$before.Bytes}
    $info | ConvertTo-Json -Depth 10 -Compress:$Json
    return
}
Assert-CosmicBudget $before $forecast $AllowLarge
$null=[IO.Directory]::CreateDirectory($paths.Root)
try { $lease=[IO.File]::Open("$($paths.Root)/Build.lock",'OpenOrCreate','ReadWrite','None') }
catch { throw "Cannot acquire the build lock. Another build may be using $($paths.Root)." }
$save=@{}
$steps=[Collections.Generic.List[object]]::new()
$id=[guid]::NewGuid().ToString('N')
$transcript=Join-Path $paths.Temporary "BuildLogs/$id.log"
$phase='Failed'
$launch=$null
$artifact=$null
try {
    foreach ($key in 'NUGET_PACKAGES','DOTNET_CLI_HOME','DOTNET_NOLOGO','DOTNET_CLI_TELEMETRY_OPTOUT',
            'DOTNET_ADD_GLOBAL_TOOLS_TO_PATH','PYTHONUTF8','PYTHONDONTWRITEBYTECODE') {
        $save[$key]=[Environment]::GetEnvironmentVariable($key)
    }
    $env:NUGET_PACKAGES=Join-Path $paths.Cache 'Packages'
    $env:DOTNET_CLI_HOME=Join-Path $paths.Cache 'Home'
    $env:DOTNET_NOLOGO='1'
    $env:DOTNET_ADD_GLOBAL_TOOLS_TO_PATH='0'
    $env:DOTNET_CLI_TELEMETRY_OPTOUT='1'
    # Redirected Python diagnostics can include Unicode paths. Never
    # create __pycache__ in a source checkout during a build or test.
    $env:PYTHONUTF8='1'
    $env:PYTHONDONTWRITEBYTECODE='1'
    $null=[IO.Directory]::CreateDirectory((Split-Path -Parent $transcript))
    $null=[IO.Directory]::CreateDirectory($paths.Reports)
    foreach ($plan in $plans) {
        $graph=$plan.Graph
        if (!$Json) { Write-Host "$Command $($graph.Name) | $Configuration | $transcript" }
        foreach ($native in $plan.Native) {
            if ($Explain -and !$Json) { Write-Host "$($native.area) configuration changes  $($native.changes -join ', ')" }
            if ($Resume) {
                if ($native.changes.Count) { throw 'Native configuration changed. Start a fresh verification.' }
            } else { Invoke-CosmicNative $native -ConfigureOnly:($Command -in 'Configure','Verify') }
        }
        if ($Command -notin 'Configure','Verify') { Invoke-CosmicManaged $graph }
        switch ($Command) {
            Build { if ($graph.Name -eq 'Starline') { $artifact=Get-CosmicStarlinePlayer } }
            Test { foreach ($selection in $selections) { Invoke-CosmicTests $selection } }
            Verify { $artifact=Invoke-CosmicVerificationRun }
            Package { $artifact=New-CosmicPackage }
            { $_ -in 'Run','Studio' } { $launch=Get-CosmicLaunch $graph }
        }
    }
    $phase='Passed'
} finally {
    try {
        $after=Get-CosmicFootprint $paths.Root $nativeAfter
        $counts=Get-CosmicWorkCounts $transcript $nativeBefore $nativeAfter
        $report=[ordered]@{
            version=1; id=$id; command=$Command; targets=$selections; configuration=$Configuration
            status=$phase; utc=[datetimeoffset]::UtcNow.ToString('O'); seconds=[math]::Round($clock.Elapsed.TotalSeconds,3)
            addedBytes=$after.Bytes-$before.Bytes; totalBytes=$after.Bytes; forecastBytes=$forecast
            log=$transcript; work=$counts; steps=$steps.ToArray(); artifact=$artifact
        }
        if (Get-Command git -ErrorAction SilentlyContinue) {
            $report.revision=(& git -C $repo rev-parse --verify HEAD 2>$null)
        }
        $dest=Join-Path $paths.Reports 'LastBuild.json'
        $report | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath "$dest.$id.part" -Encoding utf8NoBOM
        [IO.File]::Move("$dest.$id.part",$dest,$true)
        if ($phase -eq 'Passed' -and (Test-Path -LiteralPath $transcript)) { Save-CosmicLogReceipt $transcript "$Command $($selections -join ',')" }
    } finally {
        foreach ($key in $save.Keys) { [Environment]::SetEnvironmentVariable($key,$save[$key]) }
        $lease.Dispose()
    }
}
if ($Json) { Write-CosmicResult $report }
else {
    Write-Host "$phase in $($report.seconds)s | $($report.addedBytes) new bytes | $($report.totalBytes) bytes retained"
    $counts | Format-Table -AutoSize
    if ($artifact) { Write-Host $artifact }
}
if ($launch) { [void][Diagnostics.Process]::Start($launch) }
