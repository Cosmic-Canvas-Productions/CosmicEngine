# Measure four fresh processes using the exact installed editor and sample.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Archive,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-zA-Z_-]+$')][string]$Name
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$root=[IO.Path]::GetFullPath("$PSScriptRoot/../../..")
$out="$root/out"
$dest="$out/Phase3/$Name"
$kit="$dest/Kit"
if([IO.Path]::Exists($dest)){throw 'Use a new check directory'}
$env:DOTNET_CLI_HOME="$out/Cache/Home"
$env:NUGET_PACKAGES="$out/Cache/Packages"
$env:DOTNET_CLI_TELEMETRY_OPTOUT='1'
$env:DOTNET_NOLOGO='1'
$env:COSMIC_CHECK_DESKTOP='separate'
$null=New-Item $dest -ItemType Directory
$receipt=& "$root/Tests/Phase3/PrepareChecks.ps1" -Archive $Archive -Destination $kit
$hashes=[ordered]@{driver=(Get-FileHash -LiteralPath $receipt.checks).Hash}
foreach($file in "Assets/Game.scene.json","Assets/Game.library.json","Compiled/Meridian.dll"){
    $ref=if($file.StartsWith('Assets/')){"$root/Samples/Games/Meridian/$file"}else{"$out/Managed/bin/Meridian/release/Meridian.dll"}
    $hashes[$file]=(Get-FileHash -LiteralPath "$kit/Meridian/$file").Hash
    if($hashes[$file] -cne (Get-FileHash -LiteralPath $ref).Hash){throw "Unmatched Meridian input $file"}
}
$hashes|ConvertTo-Json|Set-Content "$dest/Inputs.json" -Encoding utf8
$rows=[Collections.Generic.List[object]]::new()
$clock=[Diagnostics.Stopwatch]::StartNew()
$cache="$out/Phase3/Cache"
for($trial=1;$trial -le 4;++$trial){
    $kind='Avalonia'
    $run="$dest/$trial-$kind"
    $null=[IO.Directory]::CreateDirectory("$run/Scenes")
    $argsForTest=@('--pair','--scene',"$kit/Meridian/Assets/Game.scene.json",
        '--library',"$kit/Meridian/Assets/Game.library.json",'--scripts',"$kit/Meridian/Compiled/Meridian.dll",
        '--reload-scripts','--save-directory',"$run/Scenes",'--cache',$cache,'--raster','--check',"$run/Samples")
    & dotnet $receipt.checks @argsForTest *> "$run/Run.log"
    if($LASTEXITCODE){Get-Content "$run/Run.log" -Tail 4;throw "Check $run"}
    $p=Get-Content -LiteralPath "$run/Samples/Pair.json" -Raw |ConvertFrom-Json
    if($p.host -ne $kind -or $p.scale -le 0 -or $p.viewport -ne '1280x720' -or
        $p.trials -ne 120 -or !$p.raster -or $p.game -ne 'Meridian' -or $p.frames -ne 240){throw 'Inputs changed'}
    $entry=[pscustomobject]@{trial=$trial;host=$kind;scale=$p.scale;wall=$clock.Elapsed.TotalSeconds;
        selection=$p.selection.arrival.Median;edit=$p.edit.arrival.Median;p99frame=$p.interval.P99;
        dropped=$p.dropped;idlePercent=$p.idlePercent;redraws=$p.idleFrames;peakBytes=$p.peakWorkingSet}
    $rows.Add($entry)
    $rows.ToArray()|ConvertTo-Json -AsArray|Set-Content "$dest/Runs.json" -Encoding utf8
    Write-Host "$trial $kind selection=$($entry.selection)ms edit=$($entry.edit)ms dropped=$($entry.dropped)"
}
$verified=dotnet "$kit/bin/Cosmic.Tools/release/Cosmic.Tools.dll" --engine-info|ConvertFrom-Json
if($LASTEXITCODE -or $verified.status -ne 'verified' -or $verified.installation.contentId -cne $receipt.kit){throw 'Changed kit'}
if($hashes.driver -cne (Get-FileHash -LiteralPath $receipt.checks).Hash){throw 'Changed driver'}
[ordered]@{status='Completed';kit=$receipt.kit;seconds=$clock.Elapsed.TotalSeconds;runs=$rows.Count;
    drops=($rows|Measure-Object -Property dropped -Sum).Sum;redraws=($rows|Measure-Object -Property redraws -Sum).Sum}
    |ConvertTo-Json|Tee-Object -FilePath "$dest/Status.json"
