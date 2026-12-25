# Exercise the editor's actual published graph, project-copy CLI and standalone renderer.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Tools,
    [Parameter(Mandatory)][string]$Checks,
    [Parameter(Mandatory)][string]$Output,
    [switch]$FullSize
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$app=(Get-Item -LiteralPath $Tools).FullName
$root=[IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $root) { throw 'Use an unused revision evidence folder.' }
$null=[IO.Directory]::CreateDirectory($root)
& "$PSScriptRoot/../Tests/Content/TestAnimatedAssetCopy.ps1" -Tools $app -Output "$root/Animated"
$side=if($FullSize){4096}else{128}
dotnet $Checks --graph-scale "$root/Graph" $side
if ($LASTEXITCODE) {throw 'Graph creation or export failed.'}

function Read-AssetTestJson($path) {
    Get-Content -LiteralPath $path -Raw | ConvertFrom-Json
}
function Write-AssetTestJson($path,$value) {
    [IO.File]::WriteAllText($path,(ConvertTo-Json -InputObject $value -Depth 60 -Compress))
}
function Get-RevisionEvidence($path) {
    (Get-ChildItem -LiteralPath $path -File -Recurse | Sort-Object FullName | ForEach-Object {
        [IO.Path]::GetRelativePath($path,$_.FullName)+' '+(Get-FileHash -LiteralPath $_.FullName).Hash
    }) -join "`n"
}
function Get-AssetPlan($options) {
    $reply=& $app --plan-asset-copy @options
    if($LASTEXITCODE){throw "Review failed $reply"}
    $reply | ConvertFrom-Json
}
function Confirm-AssetPlan($options,$id) {
    $reply=& $app --asset-copy @options --confirm $id
    if($LASTEXITCODE){throw "Revision failed $reply"}
    if(($reply|ConvertFrom-Json).status -ne 'copied'){throw "No copy receipt $reply"}
}
function Assert-BlockedAssetCopy($options,$reason,$id=$null) {
    $reply=if ($id) {& $app --asset-copy @options --confirm $id} else {& $app --plan-asset-copy @options}
    $status=$LASTEXITCODE
    $result=$reply | ConvertFrom-Json
    if ($status -ne 2 -or $result.status -ne 'review-required' -or $result.message -notmatch $reason -or
        (Test-Path -LiteralPath $options[-1])) {throw "Expected refusal matching '$reason'. Received $reply"}
}

$w="$root/Graph/Workshop"
$base="$w/Assets"
$scene=Read-AssetTestJson "$base/Game.scene.json"
[void][IO.Directory]::CreateDirectory("$base/Levels")
Copy-Item -LiteralPath "$base/Game.scene.json" "$base/Levels/7.scene.json"
$hash=(Get-FileHash -LiteralPath "$base/Levels/7.scene.json").Hash.ToLowerInvariant()
Write-AssetTestJson "$base/Game.levels.json" @{cosmicLevels=1;levels=@(@{id=7;name='Clock';sha256=$hash})}
Copy-Item -LiteralPath "$base/Source" "$root/Remake" -Recurse
$gl=Read-AssetTestJson "$root/Remake/Signal.gltf"
$gl.materials+=@{name='Linen'}
$part=$gl.meshes[0].primitives[0]
$gl.meshes[0].primitives=@(@{attributes=$part.attributes;indices=2;material=1},$part)
Write-AssetTestJson "$root/Remake/Signal.gltf" $gl
$request=@{cosmicAssetChange=1;model=@{source='Source/Signal.gltf';replacement='Remake/Signal.gltf'};retire=@{material=3;replaceWith=2}}
Write-AssetTestJson "$root/Change.json" $request
# A material reference and an unrelated numeric string are indistinguishable
# without the script schema. The offline tool must ask the caller to classify them.
$scene.objects[0] | Add-Member -Force NoteProperty scripts @('923')
$scene.objects[0] | Add-Member -Force NoteProperty scriptFields @(
    @{script='923';id=5;type='text';value='3'},@{script='923';id=6;type='text';value='3'})
Write-AssetTestJson "$w/Scenes/Spare.scene.json" $scene
$sourceBefore=Get-RevisionEvidence $w
$options=@($w,'--changes',"$root/Change.json",'--destination',"$root/New")
$ambiguous=Get-AssetPlan $options
if ($ambiguous.status -ne 'conflict' -or $ambiguous.plan.conflicts.Count -ne 2) {throw 'Ambiguous text was guessed.'}
$blocked=& $app --asset-copy @options --confirm $ambiguous.planId
if (!$LASTEXITCODE -or (Test-Path -LiteralPath "$root/New")) {throw 'Ambiguous references were published.'}
$rules=@(@{script=923;field=5;material=$true},@{script=923;field=6;material=$false})
$request.fields=$rules
Write-AssetTestJson "$root/Change.json" $request
$review=Get-AssetPlan $options
Write-AssetTestJson "$root/Plan.json" $review
if ($review.status -ne 'planned' -or $review.plan.references.Count -ne 9 -or
    ($review.plan.slots[0].from -join ',') -ne '0,-1' -or (Test-Path -LiteralPath "$root/New")) {
    throw 'Missing migration evidence or early publication.'
}
foreach ($item in $review.plan.references) {
    if ($item.kind -eq 'script 923 field 5') {continue}
    if ($item.before -eq '1' -and $item.after -eq '1,4') {continue}
    if ($item.before -ne '3' -or $item.after -ne '2,4') {throw 'Override followed the wrong primitive.'}
}

# The importer owns only its own temporary directory, including on failure.
$temporary="$root/Temp"
$sentinel="$temporary/Cosmic-Asset-Existing/keep.txt"
$null=[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($sentinel))
[IO.File]::WriteAllText($sentinel,'unrelated')
$savedTemp=$env:TEMP
$savedTmp=$env:TMP
try {
    $env:TEMP=$env:TMP=$temporary
    $mesh=$review.plan.slots[0].mesh
    $mapping=@{mesh=$mesh;from=@(0,-1)}
    $probe=@{cosmicAssetChange=1;model=@{source=$request.model.source;replacement=$request.model.replacement}}
    $probeOptions=@($w,'--changes',"$root/Probe.json",'--destination',"$root/Repeated")
    foreach ($case in @(
        @{slots=@($null);reason='slots entry'},
        @{slots=@(@{mesh=$mesh;from=@()});reason='from array'},
        @{slots=@($mapping,$mapping);reason="one slot mapping for mesh $mesh"},
        @{slots=@(@{mesh=$mesh;from=@(0,0)});reason="Mesh $mesh needs one distinct old slot"},
        @{slots=@(@{mesh=929;from=@(0,-1)});reason='unknown mesh IDs.*929'}
    )) {
        $probe.model.slots=$case.slots
        Write-AssetTestJson "$root/Probe.json" $probe
        Assert-BlockedAssetCopy $probeOptions $case.reason
    }

    # One former primitive now has two candidates with the same material.
    # A user override must be assigned explicitly. Equal assignments are safe.
    $repeated=Read-AssetTestJson "$root/Remake/Signal.gltf"
    $repeated.meshes[0].primitives+=@($part)
    Write-AssetTestJson "$root/Remake/Repeated.gltf" $repeated
    $probe.model.replacement='Remake/Repeated.gltf'
    $probe.model.Remove('slots')
    Write-AssetTestJson "$root/Probe.json" $probe
    $conflict=Get-AssetPlan $probeOptions
    if ($conflict.status -ne 'conflict' -or
        !($conflict.plan.conflicts -match "Spare.scene.json.*Mesh $mesh.*model.slots")) {
        throw 'A repeated primitive silently inherited an override.'
    }
    Assert-BlockedAssetCopy $probeOptions 'ambiguous overrides' $conflict.planId
    $same=@{cosmicAssetChange=1;model=$probe.model;retire=@{material=3;replaceWith=1};fields=$rules}
    Write-AssetTestJson "$root/Probe.json" $same
    if ((Get-AssetPlan $probeOptions).status -ne 'planned') {throw 'Equivalent assignments were treated as ambiguous.'}
    $probe.model.slots=@(@{mesh=$mesh;from=@(-1,-1,0)})
    Write-AssetTestJson "$root/Probe.json" $probe
    $resolved=Get-AssetPlan $probeOptions
    if ($resolved.status -ne 'planned' -or ($resolved.plan.slots[0].from -join ',') -ne '-1,-1,0' -or
        !($resolved.plan.references | Where-Object { $_.file -eq 'Scenes/Spare.scene.json' -and $_.after -eq '4,1,3' })) {
        throw 'The explicit primitive mapping was ignored.'
    }
    Confirm-AssetPlan $probeOptions $resolved.planId
    $result=Read-AssetTestJson "$root/Repeated/Scenes/Spare.scene.json"
    if (($result.objects[0].mesh.materials -join ',') -ne '4,1,3') {throw 'Override moved after review.'}

    # In the opposite direction, collapsing two distinct overrides requires a
    # choice even though the arriving file has no repeated materials.
    $library=Read-AssetTestJson "$root/Repeated/Assets/Game.library.json"
    $probe.model=@{source=$library.sources[0].file;replacement=$request.model.replacement}
    $collapse=@("$root/Repeated",'--changes',"$root/Collapse.json",'--destination',"$root/Collapsed")
    Write-AssetTestJson "$root/Collapse.json" $probe
    $ambiguousCollapse=Get-AssetPlan $collapse
    if ($ambiguousCollapse.status -ne 'conflict' -or
        !($ambiguousCollapse.plan.conflicts -match 'ambiguous overrides')) {throw 'An override was silently dropped.'}
    $probe.model.slots=@(@{mesh=$mesh;from=@(0,2)})
    Write-AssetTestJson "$root/Collapse.json" $probe
    $chosen=Get-AssetPlan $collapse
    if ($chosen.status -ne 'planned' -or
        !($chosen.plan.references | Where-Object { $_.file -eq 'Scenes/Spare.scene.json' -and $_.after -eq '4,3' })) {
        throw 'The chosen override was silently dropped.'
    }
} finally {
    $env:TEMP=$savedTemp
    $env:TMP=$savedTmp
}
if ([IO.File]::ReadAllText($sentinel) -cne 'unrelated' -or
    @(Get-ChildItem -LiteralPath $temporary -Directory -Filter 'Cosmic-Asset-*').Count -ne 1) {
    throw 'Import scratch cleanup leaked files or removed an unrelated directory.'
}

# Change the replacement between review and acceptance. A failed operation
# must leave both the old project and the destination alone.
$gl.materials[1].name='Changed'
Write-AssetTestJson "$root/Remake/Signal.gltf" $gl
$declined=& $app --asset-copy @options --confirm $review.planId
if ($LASTEXITCODE -eq 0 -or ($declined|ConvertFrom-Json).status -ne 'review-required' -or
    (Test-Path -LiteralPath "$root/New")) {throw 'A stale plan was published.'}
$gl.materials[1].name='Linen'
Write-AssetTestJson "$root/Remake/Signal.gltf" $gl
Confirm-AssetPlan $options $review.planId

foreach ($name in 'Assets/Game.scene.json','Assets/Levels/7.scene.json','Prefabs/Panel.cosmicprefab') {
    if (((Read-AssetTestJson "$root/New/$name").objects[0].mesh.materials -join ',') -ne '2,4') {
        throw "The assigned variant or added slot is wrong in $name"
    }
}
$fields=(Read-AssetTestJson "$root/New/Scenes/Spare.scene.json").objects[0].scriptFields
if ($fields[0].value -ne '2' -or $fields[1].value -ne '3') {throw 'Script asset semantics were lost.'}
$sceneHash=(Get-FileHash -LiteralPath "$root/New/Assets/Game.scene.json").Hash
$index=@(Get-ChildItem -LiteralPath "$root/New/Settings/Placement" -Recurse -Filter "$sceneHash.json")
if ($index.Count -ne 1) {throw 'Placement provenance is no longer linked to the scene.'}
$baseline=(Read-AssetTestJson $index[0].FullName).records[0].members[0]
if (($baseline.components.mesh.materials -join ',') -ne '2,4') {throw 'Lost the prefab comparison baseline.'}
$levelDigest=(Get-FileHash -LiteralPath "$root/New/Assets/Levels/7.scene.json").Hash
if ((Read-AssetTestJson "$root/New/Assets/Game.levels.json").levels[0].sha256 -ne $levelDigest) {
    throw 'The registered level digest is stale.'
}
# Retire the highest material in a different branch, then add a slot. The
# new ID must still advance past the deleted variant.
Write-AssetTestJson "$root/Retire.json" @{cosmicAssetChange=1;retire=$request.retire;fields=$rules}
$branch=@($w,'--changes',"$root/Retire.json",'--destination',"$root/Retired")
Confirm-AssetPlan $branch (Get-AssetPlan $branch).planId
Write-AssetTestJson "$root/Add.json" @{cosmicAssetChange=1;model=$request.model}
$after=@("$root/Retired",'--changes',"$root/Add.json",'--destination',"$root/Later")
$next=Get-AssetPlan $after
if (($next.plan.slots[0].current -join ',') -ne '1,4') {throw 'Retired material ID reused.'}
# Exercise malformed input during review and a semantic error that can only
# be found by compiling a nested, saved scene against the staged library.
Copy-Item -LiteralPath "$root/Retired" -Destination "$root/Damaged" -Recurse
$badOptions=@("$root/Damaged",'--changes',"$root/Add.json",'--destination',"$root/Refused")
$null=[IO.Directory]::CreateDirectory("$root/Damaged/Scenes/Chapter")
$broken="$root/Damaged/Scenes/Chapter/Broken.scene.json"
Write-AssetTestJson $broken @{cosmicScene=6;lastId='1';objects=@($null)}
Assert-BlockedAssetCopy $badOptions 'Scenes/Chapter/Broken.scene.json.*objects\[0\]'
$badParent=Read-AssetTestJson "$root/Retired/Scenes/Spare.scene.json"
$badParent.objects[0].parent='9999999'
Write-AssetTestJson $broken $badParent
$beforeRefusal=Get-RevisionEvidence "$root/Damaged"
$invalid=Get-AssetPlan $badOptions
if (!($invalid.plan.references | Where-Object { $_.file -eq 'Scenes/Chapter/Broken.scene.json' })) {
    throw 'A nested scene copy was skipped during review.'
}
Assert-BlockedAssetCopy $badOptions 'Scenes/Chapter/Broken.scene.json.*parent' $invalid.planId
if ((Get-RevisionEvidence "$root/Damaged") -cne $beforeRefusal) {throw 'A refused revision changed its source.'}
if((Get-RevisionEvidence $w) -cne $sourceBefore) {throw 'Source project changed.'}

$log=& $app --export-project "$root/New" --destination "$root/Playable" 2>&1
$log | Set-Content -LiteralPath "$root/Export.log"
if($LASTEXITCODE){throw "Revised game did not export. $log"}
$log=& "$root/Playable/Play.exe" --frames 2 --verify --size 320x180 --raster --mute --diagnostics --validation --no-checkpoints --pipeline-cache "$root/PlayerCache" --capture "$root/Last.png" 2>&1
$log | Set-Content -LiteralPath "$root/Player.log"
if ($LASTEXITCODE -or !($log -match 'Headless replay matched') -or !($log -match 'Validation errors: 0') -or
    ($log -match 'VUID-')) {throw "Revised game failed verification. $log"}
Write-Host 'Passed graph fork, model replacement, slot conflicts, retired variants, levels, saved scenes, prefabs, scratch isolation, stale plan, export and replay.'
