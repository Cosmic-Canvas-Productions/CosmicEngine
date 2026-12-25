# Join generated inputs from TestLargeSources and --graph-storage-large.
# The resulting pack crosses 4 GiB before its first draw page. A different
# sampler and an optical material reuse two previously bound images.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Sources,
    [Parameter(Mandatory)][string]$Maps,
    [Parameter(Mandatory)][string]$Output,
    [Parameter(Mandatory)][string]$Importer,
    [string]$Renderer,
    [string]$Verify
)
$ErrorActionPreference='Stop'
if ($Renderer -and !$Verify) { throw 'Supply the indexed test executable to generate the packed game.' }
Set-StrictMode -Version Latest
$root=[IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $root) { throw 'Choose a new large indexed test destination.' }
[void][IO.Directory]::CreateDirectory($root)
$model=Get-Content -LiteralPath "$Sources/Exterior.gltf" -Raw | ConvertFrom-Json -AsHashtable
if ($model.images.Count -ne 4) {throw 'Expected four original panels.'}
foreach ($image in $model.images) { Copy-Item -LiteralPath (Join-Path $Sources $image.uri) -Destination $root }
Copy-Item -LiteralPath "$Sources/Shape.bin" -Destination $root
$model.extensionsUsed+='KHR_materials_specular'
$model.samplers+=@(@{magFilter=9729;minFilter=9729;wrapS=33071})
for ($slot=4;$slot -le 12;++$slot) {
    $material=@{name="Panel $slot";pbrMetallicRoughness=@{baseColorTexture=@{index=$slot}}}
    if ($slot -lt 12) {
        $name='Map'+($slot-4)+'.png'
        Copy-Item -LiteralPath (Join-Path $Maps $name) -Destination $root
        $model.images+=@(@{uri=$name})
        $model.textures+=@(@{source=$slot;sampler=0})
        $material.extensions=@{KHR_materials_unlit=@{}}
    } else {
        $model.textures+=@(@{source=0;sampler=1})
        $material.extensions=@{KHR_materials_specular=@{specularColorTexture=@{index=11}}}
    }
    $model.materials+=@($material)
    $model.meshes+=@(@{primitives=@(@{attributes=@{POSITION=0;TEXCOORD_0=1};material=$slot})})
    $model.nodes+=@(@{mesh=$slot;translation=@($slot,0,0)})
    $model.scenes[0].nodes+=$slot
}
[IO.File]::WriteAllText("$root/Combined.gltf",($model | ConvertTo-Json -Compress -Depth 30))
& $Importer create "$root/Combined.gltf" "$root/Project" --size 64 --density 0 --details --workers 2
if ($LASTEXITCODE) {throw 'Failed to create a project from 12 independent 8K images.'}
if ($Verify) {
    & $Verify --large-index "$root/Project"
    if ($LASTEXITCODE) {throw 'The indexed asset test failed.'}
    if ($Renderer) {
        & $Renderer --native-large-index "$root/Project" "$root/Project/Wide.cpack"
        if ($LASTEXITCODE) {throw 'The rendered image set changed on crossing 4 GiB.'}
    }
}
