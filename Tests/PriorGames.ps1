# Run only with trusted engine, gameplay and historical check sources.
# Prepare a new private fixture or verify a previously prepared, unused one.
#requires -Version 7.4
[CmdletBinding(DefaultParameterSetName='Run')]
param(
    [Parameter(Mandatory)] [string] $TrustedHistory,
    [Parameter(Mandatory,ParameterSetName='Run')] [string] $OutputDirectory,
    [Parameter(ParameterSetName='Run')] [string] $TrustedKit,
    [Parameter(ParameterSetName='Run')] [switch] $UsePreparedInputs,
    [Parameter(ParameterSetName='Run')] [switch] $InputsOnly,
    [Parameter(Mandatory,ParameterSetName='Inspect')] [switch] $CheckOnly
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$history=(Get-Item -LiteralPath $TrustedHistory).FullName
$baseline=(Get-Item -LiteralPath "$history/Phase1B/Legacy").FullName
if (!$CheckOnly) {
    $out=[IO.Path]::TrimEndingDirectorySeparator($ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory))
    if (!$InputsOnly -and !$TrustedKit) { throw 'Supply a trusted Studio installation.' }
    $kit=if ($TrustedKit) { (Get-Item -LiteralPath $TrustedKit).FullName }
    foreach ($inputRoot in @($history,$kit)) {
        if (!$inputRoot) { continue }
        $prefix=[IO.Path]::TrimEndingDirectorySeparator($inputRoot)+[IO.Path]::DirectorySeparatorChar
        if ($out -eq $inputRoot -or $out.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase)) {
            throw 'Choose a private destination outside the history and installation.'
        }
    }
    for ($parent=[IO.DirectoryInfo]::new($out); $parent; $parent=$parent.Parent) {
        if ($parent.Exists -and $parent.Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw 'Use an ordinary output path.'
        }
    }
}
$games='Moonwake','Sunspire'
$manifest=Join-Path $baseline 'ProjectInputs.csv'
$files=@{}
function Add-LegacyInput([string] $Relative,[string] $Expected) {
    $name=$Relative.Replace('\','/')
    if ($name -match '(^|/)\.\.?(/|$)|^/|:' -or $files.ContainsKey($name)) { throw "Invalid fixture entry $name" }
    $path=Join-Path $baseline $name
    $info=Get-Item -LiteralPath $path -Force
    if ($info.PSIsContainer -or $info.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Expected regular file $name" }
    $digest=(Get-FileHash -LiteralPath $path).Hash
    if ($Expected -and $Expected -ne $digest) { throw "Historical source changed $name" }
    $files[$name]=$digest
}
$rows=@(Import-Csv -LiteralPath $manifest)
if ($rows.Count -ne 34) { throw 'Expected 34 original project files.' }
foreach ($row in $rows) {
    if ($row.Game -notin $games -or $row.SHA256 -notmatch '^[a-f0-9]{64}$') { throw 'Invalid source identity.' }
    Add-LegacyInput "$($row.Game)/$($row.File)" $row.SHA256
}
Add-LegacyInput 'ProjectInputs.csv'
foreach ($name in 'PlayerSaves.ps1','Program.cs','Recovery.cs','Restore.cs','StudioRun.py','SunspireChecks.csproj') {
    Add-LegacyInput "Checks/$name"
}
foreach ($name in 'Moonwake','Sunspire','Starline') {
    $folder=Join-Path $baseline "Historic/$name"
    foreach ($item in Get-ChildItem -LiteralPath $folder -Recurse -Force -File) {
        Add-LegacyInput ([IO.Path]::GetRelativePath($baseline,$item.FullName))
    }
}
if ($files.Count -lt 113) {throw [IO.FileNotFoundException]::new('Incomplete historical payload. Expected 113 files.')}
if ($files.Count -gt 113) {throw 'Unexpected historical payload count.'}
if ($CheckOnly) {
    # Never execute a historic program or copy its files during an inventory.
    # Hashes on unpinned references identify the inputs, without claiming that
    # their original publication or compatibility has been independently proven.
    $references=[ordered]@{}
    function Add-LegacyReference([string]$Relative,[string]$Expected) {
        $path=Join-Path $history $Relative
        $info=Get-Item -LiteralPath $path -Force
        if ($info.PSIsContainer -or $info.Attributes -band [IO.FileAttributes]::ReparsePoint -or !$info.Length) {
            throw "Expected a nonempty regular file $Relative"
        }
        $digest=(Get-FileHash -LiteralPath $path).Hash
        if ($Expected -and $digest -cne $Expected) { throw "Historical capture changed $Relative" }
        $references.Add($Relative,$digest)
    }
    foreach ($route in 'west','east','recovery') {
        $expected='Trace.csv','Input.json'
        if ($route -ne 'recovery') { $expected+='Sunspire.creplay','Restored.csv' }
        foreach ($name in $expected) { Add-LegacyReference "core270/Run4/${route}1/$name" }
    }
    $frames=@((Get-Content -LiteralPath "$PSScriptRoot/SunspireFrames.json" -Raw | ConvertFrom-Json).frames)
    if ($frames.Count -ne 14 -or @($frames.file | Sort-Object -Unique).Count -ne 14) {
        throw 'Expected fourteen distinct Sunspire reference captures.'
    }
    foreach ($frame in $frames) {
        Add-LegacyReference "core270/Run4/Review1/$($frame.file)" $frame.historic
    }
    foreach ($name in 'Recorded.creplay','Replay.png') { Add-LegacyReference "core270/Run4/Render1/$name" }
    foreach ($name in 'Player.creplay','Playback.png') { Add-LegacyReference "Windows-284/StudioKit/Moonwake/$name" }
    foreach ($name in 'Continuous','Daybreak','InFlight','Jump','Tide') {
        Add-LegacyReference "core270/Run4/PlaySaves1/$name.png"
    }
    foreach ($slot in 'Visits','Whole') {
        $saved=@(Get-ChildItem -LiteralPath "$history/core270/Run4/PlaySaves1/$slot" -Recurse -File -Filter '*.csave')
        if (!$saved.Count) { throw [IO.FileNotFoundException]::new("Missing historical $slot saves") }
        foreach ($save in $saved) {
            Add-LegacyReference ([IO.Path]::GetRelativePath($history,$save.FullName).Replace('\','/'))
        }
    }
    return [pscustomobject]@{
        source=$history;status='Available';projectFiles=$rows.Count;referenceImages=$frames.Count
        manifest=$files['ProjectInputs.csv'];payload=$files;references=$references
    }
}
if (!$UsePreparedInputs) {
    if (Test-Path -LiteralPath $out) { throw 'Choose a fresh workspace for legacy tests.' }
    $null=New-Item -ItemType Directory -Path $out
    foreach ($name in $files.Keys) {
        $path=Join-Path $out $name
        $null=[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($path))
        [IO.File]::Copy((Join-Path $baseline $name),$path,$false)
    }
    foreach ($game in $games) {
        foreach ($part in 'API','Incoming') { $null=[IO.Directory]::CreateDirectory("$out/$game/$part") }
    }
}
$seen=0
foreach ($item in Get-ChildItem -LiteralPath $out -Force -Recurse) {
    if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Unexpected link at $($item.FullName)" }
    if ($item.PSIsContainer) { continue }
    $name=[IO.Path]::GetRelativePath($out,$item.FullName).Replace('\','/')
    if (!$files.ContainsKey($name) -or $files[$name] -ne (Get-FileHash -LiteralPath $item.FullName).Hash) {
        throw "Unexpected or changed input $name"
    }
    ++$seen
}
if ($seen -ne $files.Count) { throw 'Missing historical files.' }
Write-Host 'Matched 34 project sources, their manifest, 6 harness files and 72 original export files.'
if ($InputsOnly) { return }
$check=Join-Path $out 'Checks'
$tool=Join-Path $kit 'bin/Cosmic.Tools/release'
$sun=Join-Path $history 'core270/Run4'
$moon=Join-Path $history 'Windows-284/StudioKit/Moonwake'

function Confirm-LegacyHash($a,$b){
    $first=(Get-FileHash -LiteralPath $a).Hash
    $second=(Get-FileHash -LiteralPath $b).Hash
    if($first -ne $second){throw "Different files $a and $b ($first vs $second)"}
    Write-Host "Matched $first $a"
}
function Assert-LegacyResult([string]$name) {
    if($LASTEXITCODE){throw "$name failed $LASTEXITCODE"}
}
function Test-LegacyReplay([string]$player,[string]$label,[string]$tape,[int]$ticks,[string]$world,[int]$poses) {
    $log="$out\$label.log"
    & "$player\Play.exe" --size 1280x720 --no-checkpoints --verify --validation --diagnostics --pipeline-cache "$out\ReplayCache" --replay $tape --capture "$out\$label.png" *> $log
    if($LASTEXITCODE){Get-Content $log -Tail 10;throw "Replay failed $label"}
    $report=Get-Content -Raw -LiteralPath $log
    foreach($line in 'Validation errors: 0','Managed fixed callback bytes=0',"ticks=$ticks retries=0 droppedTicks=0 world=$world","Headless replay matched all $poses world matrices at tick $ticks") {
        if (!$report.Contains($line)){throw "$label is missing $line"}
    }
    if ($report -match 'VUID-|Validation Error\b'){throw "Validation problem in $log"}
    Write-Host "$label passed $ticks ticks with $poses matrices at $world"
}
$harness="$out\Harness\bin\SunspireChecks\release\SunspireChecks.dll"

$descriptor=Get-Content -LiteralPath "$kit/CosmicStudio.json" -Raw | ConvertFrom-Json
$info=dotnet "$tool/Cosmic.Tools.dll" --engine-info | ConvertFrom-Json
Assert-LegacyResult 'Studio kit integrity'
if ($info.status -ne 'verified' -or $info.installation.contentId -cne $descriptor.contentId) {
    throw 'The verified installation does not match the Studio descriptor.'
}
Confirm-LegacyHash "$tool\Cosmic.dll" "$kit\bin\Cosmic.Player\release\Cosmic.dll"
foreach($name in $games) {
    $p="$out\$name"
    [IO.File]::Copy("$tool\Cosmic.dll","$p\API\Cosmic.dll",$false)
    Confirm-LegacyHash "$p\API\Cosmic.dll" "$tool\Cosmic.dll"
    & "$kit\Project.ps1" -GameDirectory $p -BuildOnly
    Assert-LegacyResult "Compile $name"
    $release="$out\New-$name"
    & "$kit\ExportGame.ps1" -TrustedProject $p -Destination $release | ConvertTo-Json | Set-Content -LiteralPath "$out\$name-Export.json"
    Assert-LegacyResult "Export $name"
    $old=Get-Content -LiteralPath "$out\Historic\$name\Game.cosmicbuild" -Raw | ConvertFrom-Json
    $new=Get-Content -LiteralPath "$release\Game.cosmicbuild" -Raw | ConvertFrom-Json
    if($new.id -ne $old.id -or $new.name -ne $old.name){throw "Project ID changed $name"}
    & "$release\Play.exe" --verify-build
    Assert-LegacyResult "Verify $name"
}
dotnet build "$check\SunspireChecks.csproj" --source "$out\Checks" -c Release -m:1 --disable-build-servers -p:UseSharedCompilation=false -p:NuGetAudit=false "-p:RuntimeBin=$tool" --artifacts-path "$out\Harness"
Assert-LegacyResult 'Sunspire checks'

foreach ($route in 'west','east','recovery'){
    dotnet $harness "$out\Sunspire" "$out\$route" $route *> "$out\$route.log"
    if ($LASTEXITCODE){Get-Content "$out\$route.log" -Tail 10; throw "Simulation failed $route"}
    Get-Content "$out\$route.log" -Tail 3
    $expected='Trace.csv','Input.json'
    if ($route -ne 'recovery') { $expected+='Sunspire.creplay','Restored.csv' }
    foreach ($file in $expected) {
        Confirm-LegacyHash "$out\$route\$file" "$sun\$($route)1\$file"
    }
}

python -B "$check\StudioRun.py" "$kit\bin\Cosmic.Studio\release\Cosmic.Studio.dll" "$out\Sunspire\Game.cosmicproject" "$out\west" "$out\Review" 86eb81680d9bf89f
Assert-LegacyResult 'Sunspire Studio'
# The two PNG encoders use different lossless containers. Both sets of
# hashes come from verified runs that predate the single-editor build.
$reference=Get-Content -LiteralPath "$PSScriptRoot/SunspireFrames.json" -Raw | ConvertFrom-Json
$frames=@($reference.frames)
if ($frames.Count -ne 14 -or @($frames.file | Sort-Object -Unique).Count -ne 14) {
    throw 'Expected fourteen distinct Sunspire reference captures.'
}
$encoding=if ($descriptor.files.path -ccontains 'bin/Cosmic.Studio/release/Avalonia.Win32.dll') {
    'avalonia'
} else { 'historic' }
foreach ($folder in "$sun\Review1","$out\Review") {
    $names=@(Get-ChildItem -LiteralPath $folder -File -Filter '*.png' | ForEach-Object Name)
    if ($names.Count -ne $frames.Count -or (Compare-Object $frames.file $names -CaseSensitive)) {
        throw "Unexpected Sunspire captures in $folder"
    }
}
foreach ($frame in $frames) {
    $before=(Get-FileHash -LiteralPath (Join-Path "$sun\Review1" $frame.file)).Hash
    $after=(Get-FileHash -LiteralPath (Join-Path "$out\Review" $frame.file)).Hash
    if ($before -cne $frame.historic -or $after -cne $frame.$encoding) {
        throw "Sunspire $($frame.file) differs from its verified reference (historic $before, $encoding capture $after)"
    }
}
Write-Host "Verified all 14 original and 14 $encoding Sunspire PNG hashes."

foreach ($name in $games) {
    foreach ($kind in 'Historic','New'){
        $source=if($kind -eq 'New'){"$out\New-$name"}else{"$out\Historic\$name"}
        $label="$name-$kind"
        if($name -eq 'Sunspire'){
            Test-LegacyReplay $source $label "$sun\Render1\Recorded.creplay" 1592 86eb81680d9bf89f 63
            Confirm-LegacyHash "$out\$label.png" "$sun\Render1\Replay.png"
        }else{
            Test-LegacyReplay $source $label "$moon\Player.creplay" 1848 4c5c911ff4fa9bce 60
            Confirm-LegacyHash "$out\$label.png" "$moon\Playback.png"
        }
    }
}

& "$check\PlayerSaves.ps1" -Game "$out\New-Sunspire" -Inputs "$out\west\Input.json" -OutputDirectory "$out\SaveRuns"
Assert-LegacyResult 'Sunspire player saves'
dotnet $harness "$out\Sunspire" "$out\SaveComparison" saves "$out\SaveRuns"
Assert-LegacyResult 'Sunspire save comparison'
foreach ($name in 'Continuous','Daybreak','InFlight','Jump','Tide') {
    Confirm-LegacyHash "$out\SaveRuns\$name.png" "$sun\PlaySaves1\$name.png"
}
$copy=New-Item -ItemType Directory -Path "$out\Saved"
foreach($slot in 'Visits','Whole'){ Copy-Item -LiteralPath "$sun\PlaySaves1\$slot" -Recurse -Destination $copy.FullName }
dotnet $harness "$out\Sunspire" "$out\OldSaves" saves "$out\Saved"
Assert-LegacyResult 'Original Sunspire save comparison'
foreach ($name in $files.Keys) {
    if ((Get-FileHash -LiteralPath (Join-Path $out $name)).Hash -ne $files[$name]) { throw "Input changed $name" }
}
foreach ($game in $games) {
    if (Test-Path -LiteralPath "$out/$game/Game.cosmicversion") { throw "Legacy project silently pinned $game" }
}
Write-Host 'Moonwake and Sunspire passed. Original inputs, private builds, Studio review, replay and save continuity verified.'
