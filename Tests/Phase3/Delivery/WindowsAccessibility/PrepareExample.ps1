# Fresh, private test input from the earlier successful authoring exercise.
# The separate owner preview folder is never opened by this script.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$EarlierRun,[Parameter(Mandatory)][ValidatePattern('^[0-9a-zA-Z_-]+$')][string]$Name)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$root=[IO.Path]::GetFullPath("$PSScriptRoot/../../..")
$prior=(Get-Item -LiteralPath $EarlierRun).FullName
$tools="$prior/Installed/bin/Cosmic.Tools/release/Cosmic.Tools.dll"
$inputGame="$prior/human/Bellwater"
$folder="$root/out/Phase3/$Name"
$test="$folder/Authoring"
if([IO.Path]::Exists($folder)){throw 'Choose fresh output.'}
$metadata=dotnet $tools --project-health $inputGame|ConvertFrom-Json
if($LASTEXITCODE -or !$metadata.ready -or $metadata.truncated -or $metadata.objects.Count -ne 349) {throw 'Expected the prior complete game'}
$null=New-Item $folder -ItemType Directory
$files=@($metadata.files|Where-Object role -eq 'Shared')
if($files.Count -ne 36){throw 'Expected 36 files'}
foreach($entry in $files){
    $path=$entry.path
    if($entry.directory -or [IO.Path]::IsPathRooted($path) -or $path -match '(^|[\\/])\.\.?([\\/]|$)|:'){throw 'Review the source list'}
    $null=[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName("$test/$path"))
    [IO.File]::Copy("$inputGame/$path","$test/$path")
}
$script="$test/Scripts/Skipper.cs"
$screen="$test/Assets/UI/Voyage.cui"
$logic=[IO.File]::ReadAllText($script)
$layout=[IO.File]::ReadAllText($screen)
if(!$logic.Contains('public float Cruise=4;') -or !$layout.Contains('text="THE LANTERN RUN"')){throw 'Unexpected creator input'}
[IO.File]::WriteAllText($script,$logic.Replace('public float Cruise=4;','public float Cruise=4.25f;'))
[IO.File]::WriteAllText($screen,$layout.Replace('text="THE LANTERN RUN"','text="HARBOUR RUN"'))
& "$PSScriptRoot/PublishExample.ps1" -StudioKit "$prior/Installed" -Name $Name
$published=Get-Content -LiteralPath "$folder/Published.json" -Raw|ConvertFrom-Json
$authoring=$test
$test="$folder/Example"
foreach($entry in $files){
    $path=$entry.path
    $null=[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName("$test/$path"))
    [IO.File]::Copy("$authoring/$path","$test/$path")
}
$manifest=foreach ($entry in $files){
    $path=$entry.path
    [pscustomobject]@{path=$path;original=(Get-FileHash -LiteralPath "$inputGame/$path").Hash;edited=(Get-FileHash -LiteralPath "$test/$path").Hash}
}
$modified=@($manifest|Where-Object {$_.edited -cne $_.original})
$authored=@($modified|Where-Object path -ne 'Scripts/Screen_Voyage.cs')
if($modified.Count -ne 3 -or $authored.Count -ne 2 -or $authored.path -notcontains 'Scripts/Skipper.cs' -or
    $authored.path -notcontains 'Assets/UI/Voyage.cui' -or !$published.compiled -or
    (Get-FileHash -LiteralPath "$test/Scripts/Screen_Voyage.cs").Hash -cne $published.newDigest){
    throw 'Only the authored script, UI and published controller should change'
}
$manifest|Export-Csv "$folder/Inputs.csv" -NoTypeInformation -Encoding utf8
$source=Get-Content -LiteralPath "$test/Game.cosmicversion" -Raw|ConvertFrom-Json
$fresh=dotnet $tools --project-health $test|ConvertFrom-Json
if($LASTEXITCODE -or !$fresh.ready -or $fresh.truncated -or $fresh.objects.Count -ne 349){throw 'Check edited example'}
[ordered]@{
    project=$source.projectId;from=$source.preferredEngine.contentId;files=$files.Count;edits=$authored.path;generated=$published.generated
    savedSpeed=4.25;subtitle='HARBOUR RUN';hash=(Get-FileHash -LiteralPath "$folder/Inputs.csv").Hash
}|ConvertTo-Json|Tee-Object -FilePath "$folder/Source.json"
