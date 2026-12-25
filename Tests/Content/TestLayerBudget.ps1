# Verify material sharing and the working-layer budget without resampling
# runtime texels. Reuse an unmodified TestLargeSources.ps1 output folder.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Importer,
    [Parameter(Mandatory)][string]$Sources,
    [Parameter(Mandatory)][string]$Output,
    [string]$Renderer
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$root=[IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $root) { throw 'Choose a new test directory.' }
[void][IO.Directory]::CreateDirectory($root)
$original=(Get-FileHash -LiteralPath "$Sources/Tone-0.png").Hash
Copy-Item -LiteralPath "$Sources/Tone-0.png","$Sources/Shape.bin" -Destination $root
$model=Get-Content -LiteralPath "$Sources/Exterior.gltf" -Raw | ConvertFrom-Json -AsHashtable
$model.images=@(@{uri='Tone-0.png'})
$model.textures=@(@{source=0;sampler=0})
$model.materials=@();$model.meshes=@();$model.nodes=@();$model.scenes[0].nodes=@()
foreach ($slot in 0..16) {
    $material=@{name="Tint $slot";pbrMetallicRoughness=@{
        baseColorFactor=@([double](1-$slot/32),1,1,1);baseColorTexture=@{index=0}
    };extensions=@{KHR_materials_unlit=@{}}}
    $model.materials+=@($material)
    $model.meshes+=@(@{primitives=@(@{attributes=@{POSITION=0;TEXCOORD_0=1};material=$slot})})
    $model.nodes+=@(@{mesh=$slot;translation=@($slot,0,0)})
    $model.scenes[0].nodes+=$slot
    if ($slot -eq 0) {
        [IO.File]::WriteAllText("$root/Single.gltf",($model | ConvertTo-Json -Compress -Depth 30))
    }
}
[IO.File]::WriteAllText("$root/Many.gltf",($model | ConvertTo-Json -Compress -Depth 30))
foreach ($kind in 'Single','Many') {
    $project="$root/$kind"
    $count=if($kind -eq 'Single'){1}else{17}
    $side=if($kind -eq 'Single'){8192}else{2048}
    $cache="$root/$kind-Cache"
    $log=& $Importer create "$project.gltf" $project --size 8192 --density 0 --workers 4 --cache $cache --details 2>&1
    $log
    if ($LASTEXITCODE -or "$log" -notmatch "textureSize=$side\b" -or "$log" -notmatch "pixelStreams=$count\b" -or
        "$log" -notmatch "imagesDecoded=1\b") { throw "Wrong material or working set at $kind." }
    $recipe="$project/Game.library.json"
    if ((Get-Content -LiteralPath $recipe -Raw | ConvertFrom-Json).textureSize -ne 8192 -or
        (Get-FileHash -LiteralPath "$project/Source/Tone-0.png").Hash -ne $original) {
        throw 'Changed requested grid or source image.'
    }
    $ready=& $Importer check $recipe --cache $cache --workers 1 --details 2>&1
    $ready
    if ($LASTEXITCODE -or "$ready" -notmatch "textureSize=$side\b" -or "$ready" -notmatch "reusedMaterials=$count\b" -or
        "$ready" -notmatch "imagesDecoded=0\b" -or "$ready" -notmatch "cache=hit\b") { throw "Warm cache mismatch at $kind." }
    if ($kind -eq 'Many') {
        & $Importer cook $recipe "$project.cpack" --workers 2
        if ($LASTEXITCODE) {throw 'Failed cooking many material variants.'}
        $packed=& $Importer check "$project.cpack" --details --repeat 2 2>&1
        $packed
        if ($LASTEXITCODE -or "$packed" -notmatch "textureSize=$side\b" -or "$packed" -notmatch "pixelStreams=$count\b") {
            throw 'Cooked material layout changed.'
        }
        if ($Renderer) {
            & $Renderer --native-layer-grid $project "$project.cpack"
            if ($LASTEXITCODE) {throw 'Working layers changed the rendered detail.'}
        }
    }
}
if ((Get-FileHash -LiteralPath "$Sources/Tone-0.png").Hash -ne $original) {throw 'Original source was modified.'}
