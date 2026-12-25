# Exercise the standard offline importer with self-contained geometry, multiple
# material libraries, non-ASCII paths, relative maps and failure atomicity.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Importer,
    [Parameter(Mandatory)][string]$Output,
    [string]$Tools,
    [switch]$Render
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
if (Test-Path -LiteralPath $Output) { throw 'Choose a new test directory.' }
$root=(New-Item -ItemType Directory -Path $Output).FullName
$null=New-Item -ItemType Directory -Path "$root/Finishes","$root/Maps"
$leaf='Part Ω.obj'
$file="$root/$leaf"
[IO.File]::WriteAllText($file,@'
mtllib "Finishes/First paint.mtl" Second.mtl
o Left
v 0 0 0
v 1 0 0
v 1 1 0
v 0 1 0
vt 0 0
vt 1 0
vt 1 1
vt 0 1
vn 0 0 1
usemtl Painted
f -4/1/1 -3/2/1 -2/3/1 -1/4/1
o Right
v 2 0 0
v 3 0 0
v 3 1 0
usemtl Brushed
f 5/1/1 6/2/1 7/3/1
'@)
[IO.File]::WriteAllText("$root/Finishes/First paint.mtl",@'
newmtl Painted
Kd 1.0 0.5 0.25
map_Kd ../Maps/Original shade.png
'@)
[IO.File]::WriteAllText("$root/Second.mtl",@'
newmtl Brushed
Kd 0.25 0.5 1
Pr 0.375
Pm 0.75
'@)
$map="$root/Maps/Original shade.png"
[IO.File]::WriteAllBytes($map,[Convert]::FromBase64String('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGPwOan7HwAE6QJCMnM4KwAAAABJRU5ErkJggg=='))
$before=Get-FileHash -LiteralPath $map
$stage="$root/Converted"
& $Importer convert-obj $file $stage
if ($LASTEXITCODE) {throw 'OBJ conversion failed'}
$manifest=Get-Content -LiteralPath "$stage/Originals.json" -Raw | ConvertFrom-Json
if ($manifest.source -cne $leaf -or $manifest.files.Count -ne 4) {throw 'Expected OBJ, two MTLs and texture'}
foreach ($source in $manifest.files) {
    $actual=(Get-FileHash -LiteralPath "$root/$($source.path)").Hash
    if ($actual -ine $source.sha256) {throw "Source fingerprint changed $($source.path)"}
}
$doc=Get-Content -LiteralPath "$stage/Source.gltf" -Raw | ConvertFrom-Json
if ($doc.meshes.Count -ne 2 -or $doc.materials.Count -ne 2 -or $doc.images.Count -ne 1 -or
    ($before.Hash -ne (Get-FileHash -LiteralPath "$stage/Texture-0.png").Hash)) {throw 'Lost shape, material or texture data'}
$metal=($doc.materials | Where-Object name -eq 'Brushed').pbrMetallicRoughness
$paint=($doc.materials | Where-Object name -eq 'Painted').pbrMetallicRoughness
if ($metal.metallicFactor -ne .75 -or $metal.roughnessFactor -ne .375 -or
    $paint.baseColorFactor[1] -ne .5 -or $paint.baseColorTexture.index -ne 0) {throw 'MTL shading parameters changed'}
$project="$root/Cook"
& $Importer create "$stage/Source.gltf" $project --size 64 --density 8
if ($LASTEXITCODE) {throw 'Generated library failed to open'}
& $Importer cook "$project/Game.library.json" "$root/Cooked.cpack"
if ($LASTEXITCODE) {throw 'OBJ cooking failed'}
$summary=& $Importer check "$root/Cooked.cpack"
if ($LASTEXITCODE -or "$summary" -notmatch 'triangles=3\b') { throw "OBJ cook changed geometry $summary" }
& "$PSScriptRoot/../Tests/Content/TestObjMaps.ps1" -Importer $Importer -File $file
$plain="$root/Plain.obj"
[IO.File]::WriteAllText($plain,"v 0 0 0`nv 1 0 0`nv 0 1 0`nf 1 2 3`n")
& $Importer convert-obj $plain "$root/Untextured"
if ($LASTEXITCODE) {throw 'Missing optional normals, UVs and MTL should work'}
$bad=Join-Path $root 'Malformed.obj'
foreach ($invalid in 'mtllib Missing.mtl','mtllib ../Escape.mtl','usemtl Unknown','mtllib C:/private.mtl') {
    [IO.File]::WriteAllText($bad,$invalid+"`n"+[IO.File]::ReadAllText($plain))
    $message=& $Importer convert-obj $bad "$root/Rejected" 2>&1
    if (!$LASTEXITCODE -or (Test-Path -LiteralPath "$root/Rejected")) {throw "Published invalid OBJ $invalid $message"}
}
Write-Output 'OBJ source tracking, dependency resolution, geometry, MTL channels, cook and failure checks passed.'
if (!$Tools) {return}
$game="$root/Model"
$created=& $Tools --create-project $game --name Model --source $file --size 64 --density 8 2>&1
if ($LASTEXITCODE) {throw "New OBJ project failed. $created"}
$entry=Join-Path $game 'Game.cosmicproject'
$exported=& $Tools --export-project $entry --destination "$root/Player" 2>&1
if ($LASTEXITCODE) {throw "Export failed. $exported"}
$play="$root/Player/Play.exe"
& $play --verify-build
if ($LASTEXITCODE) {throw 'Export verification failed'}
if ($Render) {
    $playback=& $play --frames 8 --no-checkpoints --size 320x180 --raster --pipeline-cache "$root/Cache" 2>&1
    if ($LASTEXITCODE -or "$playback" -notmatch 'frames=8 ticks=32') { throw "OBJ playback failed. $playback" }
}
