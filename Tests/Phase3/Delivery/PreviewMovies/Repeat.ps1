# Fresh inputs for another two-player recording check without another 4.9 GB copy.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-zA-Z_-]+$')][string]$Review,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-zA-Z_-]+$')][string]$Starline,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-zA-Z_-]+$')][string]$Run
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=[IO.Path]::GetFullPath("$PSScriptRoot/../../..")
$prior="$root/out/Phase3/$Starline"
$first="$root/out/Phase3/$Review"
$work="$root/out/Phase3/$Run"
$copy="$work-Starline"
$output="$root/out/Staging"
foreach($dest in $copy,$work,"$work-Film","$output/$Run-Bellwater.zip","$output/$Run-Bellwater.mp4","$output/$Run-Starline.mp4") {
    if([IO.Path]::Exists($dest)){throw 'Choose a new run name'}
}
function Copy-CheckedInput([string]$File,[string]$NewFile) {
    $null=[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($NewFile))
    [IO.File]::Copy($File,$NewFile)
    if((Get-FileHash -LiteralPath $File).Hash -cne (Get-FileHash -LiteralPath $NewFile).Hash) {throw "Mismatch $File"}
}
# This is a private copy of test data. The reviewer's editable project is never opened.
Copy-CheckedInput "$first/Review.json" "$work/Review.json"
$controls='Studio & game Ω/Replays/Crossing.creplay'
Copy-CheckedInput "$first/$controls" "$work/$controls"
Copy-CheckedInput "$output/$Review-Bellwater.zip" "$output/$Run-Bellwater.zip"
$null=New-Item -ItemType Directory -Path "$copy/Candidate"
foreach ($item in 'Film.json','Film/Film.json','Film/Mix.wav') {Copy-CheckedInput "$prior/$item" "$copy/$item"}
# Match the version-controlled Starline checker. An added key frame will fail closed there.
foreach ($n in 1,48,61,125,179,181,292,415,601,699,800,1025,1141,1316,1550,1802,1938,2101,2270,2491,2705,2960,3059,3061,3120,3210) {
    $path='Film/Frames/Frame-{0:000000}.png' -f $n
    Copy-CheckedInput "$prior/$path" "$copy/$path"
}
& "$PSScriptRoot/Encode.ps1" -Game Bellwater -Name $Run
& "$PSScriptRoot/Encode.ps1" -Game Starline -Name $Run -Source "$Run-Starline" -StarlineFrames $Starline
$results=foreach($game in 'Bellwater','Starline') {
    $before=if($game -eq 'Bellwater'){"$first-Film"}else{$prior}
    $after=if($game -eq 'Bellwater'){"$work-Film"}else{$copy}
    $a=Get-Content -LiteralPath "$before/Candidate/Movie.json" -Raw |ConvertFrom-Json
    $b=Get-Content -LiteralPath "$after/Candidate/Movie.json" -Raw |ConvertFrom-Json
    if((Get-FileHash -LiteralPath "$output/$Run-$game.mp4").Hash -ne $b.sha256) {throw 'Failed final hash'}
    foreach($field in 'frames','ticks','width','height','fps','seconds') {if($a.$field -ne $b.$field){throw "Different $field"}}
    foreach($key in $a.sampleFrameMeanAbsoluteError.PSObject.Properties.Name) {
        if ($a.sampleFrameMeanAbsoluteError.$key -ne $b.sampleFrameMeanAbsoluteError.$key) {throw "Frame sample changed at $key"}
    }
    for($i=0;$i -lt 2;$i++){
        if ($a.channels[$i].correlation -ne $b.channels[$i].correlation) {throw "Audio correlation changed at channel $i"}
    }
    [pscustomobject]@{game=$game;original=$a.sha256;repeat=$b.sha256;frames=$b.frames;frameSamples=@($a.sampleFrameMeanAbsoluteError.PSObject.Properties.Name).Count;audioChannels=2}
}
$results|ConvertTo-Json|Tee-Object -FilePath "$work/Comparison.json"
