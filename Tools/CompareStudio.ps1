# Compare deterministic Studio and exported-player results from two fresh
# installs. Real-time loading may present more frames on one machine.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Development,
    [Parameter(Mandatory)] [string] $Packaged,
    [Parameter(Mandatory)] [string] $OutputDirectory
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$left = (Get-Item -LiteralPath $Development).FullName
$right = (Get-Item -LiteralPath $Packaged).FullName
if ($left -eq $right) { throw 'Choose separate Studio runs.' }
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new comparison directory.' }
$out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName

$sample = 'Initial','Orbit','Play','LevelPlay','Stopped','Reopened','Replay'
$views = [ordered]@{
    Relay = $sample
    Orbit = $sample
    Meridian = $sample
    ProjectAgent = 'Initial','Original','Updated','Delayed','Split','Migrated'
    CheckpointAgent = 'First','Continuous','Restored','Continued','Reopened','Replayed'
    PrefabAgent = 'WriteOriginal','WritePlaced','WriteRunning','ReadOriginal','ReadPlaced','ReadRunning'
    ModelAgent = 'WriteInitial','WritePlaced','WriteRunning','ReadInitial','ReadPlaced','ReadRunning',
                 'ExportInitial','ExportPlaced','ExportRunning','Player','Playback'
    Balance = 'Initial','Tilt','First','Solved','Stopped'
    Highline = 'Initial','Stairs','Star1','Launch','Jump','Incline','Star2','Carriage','Descent','Star3','Finish','Stopped'
    Moonwake = 'Initial','Queued','Flight','Pair','Catch','Return','First','Second','Third','Finish','Stopped'
    StreamAgent = 'Demand','Preload','Return/Entry','Return/FirstFrame','Return/SameTick','Return/Resume','Return/Continuous'
    CharacterAgent = 'Drift','Half','Turn','Reach','Player','Replay',
                     'Duo','Returned','Ensemble','Held','Continued','SameTime','Home','Continuous'
    SceneryAgent = 'Straight','Blend','Turn','Player','Replay'
    AudioEditor = 'Bank','Playing','Small'
    AudioAgent = 'Desk','Player','Replay','Before','After'
    UiAgent = 'Active','Reverse','Stopped','Window','Replay'
    Route = 'Start','Evening','Moving','Back','Finish','LongStep','Across',
            'Player60','Player108','Player180','Player240','Playback',
            'Save/Before','Save/Restored','Save/Returned','Resume/Restored','Resume/Returned'
}
$files = @(
    foreach ($pair in $views.GetEnumerator()) {
        foreach ($name in $pair.Value) { "$($pair.Key)/$name.png" }
    }
    foreach ($game in 'Balance','Highline','Moonwake') {
        foreach ($name in 'Input.json','Run.creplay','Run.json') { "$game/$name" }
    }
    'StreamAgent/Course.creplay','StreamAgent/Publisher/Estimate.json','StreamAgent/Return/Estimate.json'
    'CharacterAgent/Input.json','CharacterAgent/Cursors.json','CharacterAgent/Sail.creplay','CharacterAgent/Input112.json'
    'SceneryAgent/Input.json','SceneryAgent/Cursors.json','SceneryAgent/Harbor.creplay'
    'AudioAgent/Mix.json','AudioAgent/Music.creplay','AudioAgent/Player.wav','AudioAgent/Replay.wav'
    'AudioAgent/Before.wav','AudioAgent/After.wav'
    'UiAgent/Commands.json','UiAgent/Controls.creplay'
    'Route/Expected.json'
    foreach ($tick in 60,108,180,240) {
        "Route/Input$tick.json"
        "Route/Play$tick.creplay"
    }
    foreach ($frames in 12,15,18,27,60) { "Route/SaveInput$frames.json" }
)
$records = foreach ($file in $files) {
    $a = Get-Item -LiteralPath (Join-Path $left $file)
    $b = Get-Item -LiteralPath (Join-Path $right $file)
    if (!$a.Length -or !$b.Length) { throw "Missing data in $file" }
    $first = (Get-FileHash -LiteralPath $a.FullName -Algorithm SHA256).Hash
    $second = (Get-FileHash -LiteralPath $b.FullName -Algorithm SHA256).Hash
    [pscustomobject]@{ File=$file; SHA256=$first; Other=$second; Match=($first -eq $second) }
}
$records | Export-Csv -LiteralPath "$out/Sequence.csv" -NoTypeInformation
$bad = @($records | Where-Object { !$_.Match })
if ($bad.Count) { throw "Development and packaged Studio disagree on $($bad.File -join ', ')" }

# The two live replays have independent wall clocks. Rendering can repeat
# a simulation state while a level loads. Compare every committed step
# and the final world instead of hashing temporal image history or timers.
function Read-CosmicLevelTrace([string] $Folder,[string] $Name,[int] $Total) {
    $trace = @(Import-Csv -LiteralPath "$Folder/Route/$Name.csv")
    if ($trace.Count -ne $Total) { throw "Incomplete tick profile in $Folder/Route/$Name" }
    $visit = 0
    $previous = $null
    for ($i=1; $i -le $Total; ++$i) {
        $row = $trace[$i-1]
        if ($row.Generation -ne $previous) {
            ++$visit
            $previous = $row.Generation
        }
        $origin = if ($i -le 60) { 0 } elseif ($i -le 180) { 60 } else { 180 }
        $expected = if ($i -le 60) { 1 } elseif ($i -le 180) { 2 } else { 3 }
        if ($row.Sequence -cne "$i" -or $row.Tick -cne "$($i-$origin)" -or $visit -ne $expected -or
            $row.FailedStage -cne 'Complete' -or $row.ManagedBytes -cne '0') {
            throw "Unexpected live tick $i in $Folder/Route/$Name"
        }
        [pscustomobject]@{
            Run=$Name; Sequence=$row.Sequence; LevelVisit=$visit; LocalTick=$row.Tick
            Bindings=$row.Bindings; Rows=$row.Rows; Changes=$row.Changes; Mode=$row.Mode
            Bodies=$row.Bodies; Commands=$row.Commands; Contacts=$row.ContactEvents
        }
    }
}
$worlds = Get-Content -LiteralPath "$left/Route/Expected.json" -Raw | ConvertFrom-Json
$traces = foreach ($test in @(@('LastEntry',60),@('Through',240))) {
    $name,$total = $test
    $a = @(Read-CosmicLevelTrace $left $name $total)
    $b = @(Read-CosmicLevelTrace $right $name $total)
    $columns = $a[0].PSObject.Properties.Name
    if (Compare-Object $a $b -Property $columns -SyncWindow 0) {
        throw "Live simulation results disagree in $name"
    }
    $world = $worlds."$total"
    if ($world -cnotmatch '^[a-f0-9]{16}$') { throw "No Studio result at tick $total" }
    foreach ($folder in $left,$right) {
        $lines = Get-Content -LiteralPath "$folder/Route/$name.log"
        $match = @($lines | Where-Object { $_ -cmatch " ticks=$total .* world=$world$" })
        if ($match.Count -ne 1 -or $lines -cnotcontains 'Validation errors: 0') {
            throw "Live player disagrees with Studio at tick $total in $folder"
        }
    }
    $a
}
$traces | Export-Csv -LiteralPath "$out/Live.csv" -NoTypeInformation
$images = @($records | Where-Object { $_.File.EndsWith('.png') }).Count
$summary = [pscustomobject]@{ Images=$images; OtherFiles=$records.Count-$images; LiveSteps=$traces.Count }
$summary | ConvertTo-Json | Set-Content -LiteralPath "$out/Summary.json" -Encoding utf8
Write-Host "Matched $images captures, $($summary.OtherFiles) data files and $($summary.LiveSteps) live steps."
