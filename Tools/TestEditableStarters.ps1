# Exercise the starter inventory, compiler and independent built Player.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Tools,
    [Parameter(Mandatory)][string]$Output,
    [switch]$Render
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$app=(Get-Item -LiteralPath $Tools).FullName
$root=[IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $root) { throw 'Choose an unused directory for starter checks.' }
[void][IO.Directory]::CreateDirectory($root)
$all=& $app --list-templates | ConvertFrom-Json
if ($LASTEXITCODE -or !$all) { throw 'Missing template inventory.' }
foreach ($template in $all) {
    $id=$template.id
    if (!$template.available) {
        Write-Output "Unavailable $id ($($template.unavailableReason))"
        continue
    }
    if ($template.content -ne 'library' -or !$template.editableLibrary) {throw "Non-editable starter $id"}
    $game=Join-Path $root "$id Ω"
    $created=& $app --create-project $game --name "Starter $id" --template $id 2>&1
    if ($LASTEXITCODE) {throw "Failed to create $id. $created"}
    $entry=Join-Path $game 'Game.cosmicproject'
    $recipe=Join-Path $game 'Assets/Game.library.json'
    if ((Get-Content -LiteralPath $entry -Raw | ConvertFrom-Json).content -ne 'library' -or
        !(Test-Path -LiteralPath $recipe -PathType Leaf)) { throw "$id did not use an editable provider" }
    $health=& $app --project-health $entry 2>&1
    if ($LASTEXITCODE -or !($health | ConvertFrom-Json).ready) { throw "$id health failed. $health" }
    if ($id -eq 'empty') {
        $scene=Get-Content -LiteralPath "$game/Assets/Game.scene.json" -Raw | ConvertFrom-Json
        if ($scene.objects.Count -ne 1 -or !$scene.objects[0].camera -or
            (Get-ChildItem -LiteralPath $game -Filter '*.cs' -File -Recurse)) {
            throw 'An empty project must contain only the camera and no gameplay source.'
        }
    }
    $destination=Join-Path $root "Built $id"
    $result=& $app --export-project $entry --destination $destination 2>&1
    if ($LASTEXITCODE) {throw "$id export failed. $result"}
    $player=Join-Path $destination 'Play.exe'
    $checked=& $player --verify-build 2>&1
    if ($LASTEXITCODE) {throw "$id verification failed. $checked"}
    Write-Output "Verified $id"
    if ($Render) {
        $frame=& $player --frames 1 --no-checkpoints --size 320x180 --raster --pipeline-cache "$root/$id.cache" 2>&1
        if ($LASTEXITCODE -or "$frame" -notmatch 'frames=1 ticks=4') { throw "$id startup failed. $frame" }
        Write-Output "Drew $id"
    }
}
