# Reuse the evidence produced by Samples/Starline/Verify.ps1 on this kit.
# The editor, scripts, archive and comparison inputs must all be trusted.
# Run GPU checks serially. All writable game files and outputs are new.
#requires -Version 7.4
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Runtime,
    [Parameter(Mandatory)][string]$Reference,
    [Parameter(Mandatory)][string]$Destination,
    [string]$Python='python'
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=[IO.Path]::GetFullPath("$PSScriptRoot/../..")
$kit=(Get-Item -LiteralPath $Runtime).FullName
$ref=(Get-Item -LiteralPath $Reference).FullName
$dest=[IO.Path]::GetFullPath($Destination)
if ([IO.Path]::Exists($dest) -or !$dest.StartsWith("$root\out\",[StringComparison]::OrdinalIgnoreCase)) {
    throw 'Select an unused verification folder under out.'
}
$env:DOTNET_CLI_HOME="$root/out/Cache/Home"
$env:NUGET_PACKAGES="$root/out/Cache/Packages"
$env:DOTNET_CLI_TELEMETRY_OPTOUT='1'
$env:DOTNET_NOLOGO='1'
$tools="$kit/bin/Cosmic.Tools/release/Cosmic.Tools.dll"
$studio="$kit/bin/Cosmic.Studio/release/Cosmic.Studio.dll"
$driver="$root/out/Managed/bin/Cosmic.OrbitChecks/release/Cosmic.OrbitChecks.dll"
$archive="$ref/Starline-Editable.zip"
$checks="$root/Samples/Starline/Checks"
$source="$ref/Proof"
$game="$dest/Editable/Starline"
$timer=[Diagnostics.Stopwatch]::StartNew()
$events=[Collections.Generic.List[object]]::new()
$drive=[IO.DriveInfo]::new([IO.Path]::GetPathRoot($dest))
$start=$drive.AvailableFreeSpace
function Get-StarlineKitId {
    $metadata=dotnet $tools --engine-info
    if ($LASTEXITCODE) {throw 'Could not verify the Studio installation.'}
    $description=$metadata | ConvertFrom-Json
    if ($description.status -ne 'verified') {throw 'Expected a matched Studio installation.'}
    return $description.installation.contentId
}
$id=Get-StarlineKitId
foreach ($file in $studio,$driver,$archive,"$ref/Player/Play.exe","$source/clean/Trace.csv","$ref/Studio/clean/Review.json") {
    if (![IO.File]::Exists($file)) {throw "Required check input missing at $file"}
}
$null=[IO.Directory]::CreateDirectory("$dest/Logs")
$null=[IO.Directory]::CreateDirectory("$dest/Orbit")
[IO.Compression.ZipFile]::ExtractToDirectory($archive,"$dest/Editable")
$api=(Get-FileHash -LiteralPath "$game/API/Cosmic.dll").Hash
if ($api -ne (Get-FileHash -LiteralPath "$kit/bin/Cosmic.Studio/release/Cosmic.dll").Hash) {
    throw 'The packaged game and Avalonia host have different APIs.'
}
function Get-StarlineInputHashes {
    $files=@('Game.cosmicproject','Game.cosmicversion','Game.csproj','Starline.creplay')
    foreach ($sub in 'API','Assets','Scripts','Scenes') {
        $files+=Get-ChildItem -LiteralPath "$game/$sub" -Recurse -File -Force | ForEach-Object {[IO.Path]::GetRelativePath($game,$_.FullName)}
    }
    foreach ($name in $files | Sort-Object) {
        $hash=(Get-FileHash -LiteralPath "$game/$name").Hash
        "$hash $name"
    }
}
$before=@(Get-StarlineInputHashes)
$before | Set-Content -LiteralPath "$dest/Inputs.txt" -Encoding utf8
function Invoke-StarlineStage([string]$Stage,[string]$Program,[string[]]$Arguments) {
    $log="$dest/Logs/$Stage.log"
    Write-Host ("{0,6:N1}s  {1}" -f $timer.Elapsed.TotalSeconds,$Stage)
    $clock=[Diagnostics.Stopwatch]::StartNew()
    & $Program @Arguments *> $log
    $code=$LASTEXITCODE
    $events.Add([pscustomobject]@{stage=$Stage;exitCode=$code;seconds=$clock.Elapsed.TotalSeconds;log=$log
        freeBytes=$drive.AvailableFreeSpace;program=$Program;arguments=$Arguments})
    $events.ToArray() | ConvertTo-Json -AsArray -Depth 4 | Set-Content -LiteralPath "$dest/Stages.json" -Encoding utf8
    if ($code -ne 0) {
        Get-Content -LiteralPath $log -Tail 14 | Write-Host
        throw "$Stage exited with $code. See $log"
    }
}
Invoke-StarlineStage Compile pwsh @('-NoProfile','-File',"$kit/Project.ps1",'-GameDirectory',$game,'-BuildOnly')
$frames=0
foreach ($route in 'clean','practice','pause','miss') {
    Invoke-StarlineStage "Orbit-$route" $Python @('-B',"$checks/Studio.py",$studio,"$game/Game.cosmicproject",
        "$source/$route","$dest/Orbit/$route")
    Invoke-StarlineStage "Compare-$route" dotnet @($driver,'--compare-frames',"$ref/Studio/$route",
        "$dest/Orbit/$route","$dest/$route.json")
    $frames+=(Get-ChildItem -LiteralPath "$dest/Orbit/$route" -File -Filter '*.png').Count
}
Invoke-StarlineStage Editing $Python @('-B',"$checks/Edit.py",$studio,$game,"$dest/Editing",'--export-original')
$receipt=Get-Content -LiteralPath "$dest/Editing/Original/Build.json" -Raw | ConvertFrom-Json
$player=[IO.Path]::GetFullPath("$game/$($receipt.directory)")
if (![IO.Path]::GetDirectoryName($player).Equals([IO.Path]::GetFullPath("$game/Builds"),[StringComparison]::OrdinalIgnoreCase) -or
    (Get-FileHash -LiteralPath "$player/Game.cosmicbuild").Hash -ne $receipt.manifest) {
    throw 'The export receipt does not identify a build under this project.'
}
Invoke-StarlineStage Assemblies pwsh @('-NoProfile','-File',"$checks/Assemblies.ps1",'-Project',$game,
    '-Player',"$ref/Player",'-RepeatPlayer',$player)
Invoke-StarlineStage Distribute $Python @('-B',"$checks/Distribute.py",$player,"$ref/Player","$dest/Candidate")
Invoke-StarlineStage Trace $Python @('-B',"$checks/Trace.py",$source,"$dest/Orbit","$dest/Candidate/Starline",
    '--compare',"$ref/Headless")
Invoke-StarlineStage Player $Python @('-B',"$checks/Player.py","$dest/Candidate/Starline","$source/clean","$dest/Runs",
    'preview','tap','direct','replay','auto','split','--cache',"$dest/Pipeline")
if ((Get-StarlineKitId) -cne $id) {throw 'The Studio installation changed.'}
$after=@(Get-StarlineInputHashes)
$after | Set-Content -LiteralPath "$dest/After.txt" -Encoding utf8
if (Compare-Object -ReferenceObject $before -DifferenceObject $after) {throw 'Starline inputs changed during review.'}
$size=(Get-ChildItem -LiteralPath $dest -Recurse -File | Measure-Object -Property Length -Sum).Sum
$summary=[pscustomobject]@{status='Passed';kit=$id;api=$api;archive=(Get-FileHash -LiteralPath $archive).Hash
    reference=$ref;stages=$events.Count;seconds=$timer.Elapsed.TotalSeconds;frames=$frames
    player="$dest/Candidate/Starline/Play.exe";bytes=$size;freeBefore=$start;freeAfter=$drive.AvailableFreeSpace}
$summary | ConvertTo-Json | Set-Content -LiteralPath "$dest/Summary.json" -Encoding utf8
$summary
