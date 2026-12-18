# Matched installed run. Alternate AB and BA to expose launch order effects.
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
$legacyFolder="$kit/Verification/StudioChecks/release"
$null=New-Item $legacyFolder -ItemType Directory
$wpfProduct=(Get-Item -LiteralPath "$kit/bin/Cosmic.Studio/release").FullName
$binaryList=@(foreach($inputFile in Get-ChildItem -LiteralPath $wpfProduct -File -Recurse){
    $nameInKit=[IO.Path]::GetRelativePath($wpfProduct,$inputFile.FullName)
    $publish=[IO.Path]::GetFullPath("$legacyFolder/$nameInKit")
    $null=[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($publish))
    [IO.File]::Copy($inputFile.FullName,$publish)
    $hash=(Get-FileHash -LiteralPath $inputFile.FullName).Hash
    if((Get-FileHash -LiteralPath $publish).Hash -cne $hash){throw "WPF copy mismatch $nameInKit"}
    [pscustomobject]@{path=$nameInKit;sha256=$hash}
})
$binaryList|Export-Csv "$dest/WPF.csv" -NoTypeInformation -Encoding utf8
foreach($file in 'Cosmic.StudioChecks.dll','Cosmic.StudioChecks.deps.json','Cosmic.StudioChecks.runtimeconfig.json'){
    [IO.File]::Copy("$out/Managed/bin/Cosmic.StudioChecks/release/$file","$legacyFolder/$file")
}
$drivers=[ordered]@{WPF="$legacyFolder/Cosmic.StudioChecks.dll";Avalonia=$receipt.checks}
$hashes=[ordered]@{}
foreach($pair in $drivers.GetEnumerator()) {$hashes[$pair.Key]=(Get-FileHash -LiteralPath $pair.Value).Hash}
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
    $order=if($trial%2 -eq 1){@('Avalonia','WPF')}else{@('WPF','Avalonia')}
    foreach($kind in $order){
        $run="$dest/$trial-$kind"
        $null=[IO.Directory]::CreateDirectory("$run/Scenes")
        $argsForTest=@('--pair','--scene',"$kit/Meridian/Assets/Game.scene.json",
            '--library',"$kit/Meridian/Assets/Game.library.json",'--scripts',"$kit/Meridian/Compiled/Meridian.dll",
            '--reload-scripts','--save-directory',"$run/Scenes",'--cache',$cache,'--raster','--check',"$run/Samples")
        & dotnet $drivers[$kind] @argsForTest *> "$run/Run.log"
        if($LASTEXITCODE){Get-Content "$run/Run.log" -Tail 4;throw "Check $run"}
        $p=Get-Content -LiteralPath "$run/Samples/Pair.json" -Raw |ConvertFrom-Json
        if($p.host -ne $kind -or $p.scale -ne 1.5 -or $p.viewport -ne '1280x720' -or
            $p.trials -ne 120 -or !$p.raster -or $p.game -ne 'Meridian' -or $p.frames -ne 240){throw 'Inputs changed'}
        $entry=[pscustomobject]@{pair=$trial;host=$kind;wall=$clock.Elapsed.TotalSeconds;
            selection=$p.selection.arrival.Median;edit=$p.edit.arrival.Median;p99frame=$p.interval.P99;
            dropped=$p.dropped;idlePercent=$p.idlePercent;redraws=$p.idleFrames;peakBytes=$p.peakWorkingSet}
        $rows.Add($entry)
        $rows.ToArray()|ConvertTo-Json -AsArray|Set-Content "$dest/Runs.json" -Encoding utf8
        Write-Host "$trial $kind selection=$($entry.selection)ms edit=$($entry.edit)ms dropped=$($entry.dropped)"
    }
}
$verified=dotnet "$kit/bin/Cosmic.Tools/release/Cosmic.Tools.dll" --engine-info|ConvertFrom-Json
if($LASTEXITCODE -or $verified.status -ne 'verified' -or $verified.installation.contentId -cne $receipt.kit){throw 'Changed kit'}
foreach($pair in $drivers.GetEnumerator()){
    if($hashes[$pair.Key] -cne (Get-FileHash -LiteralPath $pair.Value).Hash){throw 'Changed driver'}
}
[ordered]@{status='Completed';kit=$receipt.kit;seconds=$clock.Elapsed.TotalSeconds;runs=$rows.Count;
    drops=($rows|Measure-Object -Property dropped -Sum).Sum;redraws=($rows|Measure-Object -Property redraws -Sum).Sum}
    |ConvertTo-Json|Tee-Object -FilePath "$dest/Status.json"
