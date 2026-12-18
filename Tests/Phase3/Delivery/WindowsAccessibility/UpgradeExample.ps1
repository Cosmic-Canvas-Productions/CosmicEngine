# Execute only the previously reviewed copy plan from the private creator test.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$StudioKit,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-zA-Z_-]+$')][string]$Source,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-zA-Z_-]+$')][string]$Run,
    [Parameter(Mandatory)][ValidatePattern('^[0-9A-F]{64}$')][string]$Approved
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$root=[IO.Path]::GetFullPath("$PSScriptRoot/../../..")
$kit=(Get-Item -LiteralPath $StudioKit).FullName
$cli="$kit/bin/Cosmic.Tools/release/Cosmic.Tools.dll"
$src=[IO.Path]::GetFullPath("$root/out/Phase3/$Source/Example")
$d=[IO.Path]::GetFullPath("$root/out/Phase3/$Run")
$dest=[IO.Path]::GetFullPath("$d/Bellwater")
$initial=Get-Content -LiteralPath "$root/out/Phase3/$Source/Source.json" -Raw |ConvertFrom-Json
$list="$root/out/Phase3/$Source/Inputs.csv"
$files=Import-Csv $list
$p=Get-Content -LiteralPath "$d/Plan.json" -Raw |ConvertFrom-Json
if($p.planId -cne $Approved -or $p.status -ne 'planned' -or $p.plan.source -ne $src -or $p.plan.kit -ne $kit -or
   $p.plan.destination -ne $dest -or $initial.project -ne $p.plan.projectId -or $p.plan.contentId -ceq $initial.from -or
   $p.plan.oldApi -cne $p.plan.newApi -or $initial.hash -cne (Get-FileHash -LiteralPath $list).Hash -or [IO.Path]::Exists($dest)) {
    throw 'Only use the approved fresh example copy.'
}
function Assert-TestFiles([switch]$OriginalsOnly) {
    if(@(Get-ChildItem -LiteralPath $src -File -Recurse -Force).Count -ne $files.Count){throw 'Source file count changed'}
    foreach($row in $files){
        $name=$row.path
        if($row.edited -cne (Get-FileHash -LiteralPath "$src/$name").Hash){throw "Changed input $name"}
        if(!$OriginalsOnly -and $name -notin 'Game.cosmicversion','API/Cosmic.dll' -and
            $row.edited -cne (Get-FileHash -LiteralPath "$dest/$name").Hash){throw "Unexpected difference $name"}
    }
}
Assert-TestFiles -OriginalsOnly
$receipt=dotnet $cli --upgrade-copy $src --kit $kit --destination $dest --confirm $Approved --trust-project
$code=$LASTEXITCODE
$receipt |Set-Content "$d/Receipt.json" -Encoding utf8
$result=$receipt|ConvertFrom-Json
if($code -or $result.status -ne 'published' -or $result.result.planId -cne $Approved -or $result.result.projectId -cne $initial.project -or
   $result.result.contentId -cne $p.plan.contentId){throw 'Review Receipt.json'}
Assert-TestFiles
$matched=dotnet $cli --project-health $dest|ConvertFrom-Json
if($LASTEXITCODE -or !$matched.ready -or $matched.objects.Count -ne 349){throw 'Upgraded copy failed the project check'}
$pin=Get-Content -LiteralPath "$dest/Game.cosmicversion" -Raw|ConvertFrom-Json
if($pin.preferredEngine.contentId -cne $p.plan.contentId -or $pin.projectId -cne $initial.project){throw 'Wrong new pin or project identity'}
$launch=[Diagnostics.ProcessStartInfo]::new("$kit/bin/Cosmic.Studio/release/Cosmic.Studio.exe")
$launch.UseShellExecute=$false
$launch.WorkingDirectory=$d
$launch.RedirectStandardError=$true
$launch.CreateNoWindow=$true
foreach($arg in @('--project',$dest,'--trust-project','--no-user-packages','--raster','--validation','--profile',"$d/Profile",
    '--cache',"$d/Cache",'--check',"$d/Window")){$launch.ArgumentList.Add($arg)}
$proc=[Diagnostics.Process]::Start($launch)
try{
    $log=$proc.StandardError.ReadToEndAsync()
    $proc.WaitForExit()
    $log.Result|Set-Content "$d/Studio.log" -Encoding utf8
    if($proc.ExitCode -or !(Test-Path -LiteralPath "$d/Window/Studio.png") -or !$log.Result.Contains('349 objects')){
        throw 'Check Studio.log'
    }
}finally{$proc.Dispose()}
$baseline=Get-Content -LiteralPath "$root/out/Phase3/$Source/BeforeUpgrade.json" -Raw|ConvertFrom-Json
$player="$($result.result.evidence)/Validation/Play.exe"
'[{"ticks":180,"taps":["Launch"]}]'|Set-Content -LiteralPath "$d/Launch.json" -Encoding utf8
Push-Location -LiteralPath $d
try{
    & $player --frames 45 --input "$d/Launch.json" --verify --validation --raster --diagnostics --no-checkpoints --size 1280x720 --pipeline-cache "$d/GameCache" --capture "$d/Edited.png" *> "$d/Player.log"
    if($LASTEXITCODE){throw 'Check Player.log'}
}finally{Pop-Location}
$check=Get-Content -LiteralPath "$d/Player.log" -Raw
foreach($phrase in 'Validation errors: 0','droppedTicks=0','matched all 349 world matrices',"Game UI tick=180 hash=$($baseline.ui)",
    "world=$($baseline.world)","Headless audio matched through tick 180 hash=$($baseline.audio)"){
    if(!$check.Contains($phrase)){throw "Missing $phrase"}
}
Assert-TestFiles
[ordered]@{
    status='Passed';source=$Source;comparison=$baseline;from=$initial.from;to=$pin.preferredEngine.contentId
    preservedProject=$true;sources=$files.Count;edits=$initial.edits;savedSpeed=$initial.savedSpeed
    subtitle=$initial.subtitle;objects=$matched.objects.Count;playerTicks=180
    export=$result.result.verifiedExport;png=(Get-FileHash -LiteralPath "$d/Edited.png").Hash
}|ConvertTo-Json|Tee-Object -FilePath "$d/Summary.json"
