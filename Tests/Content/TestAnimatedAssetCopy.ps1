# Exercise the command-line copy against the real importer and native
# library reader. No renderer, project assembly or network is needed.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Tools,
    [Parameter(Mandatory)][string]$Output
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$app=(Get-Item -LiteralPath $Tools).FullName
$root=[IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $root) { throw 'Choose an unused directory for animated asset-copy evidence.' }
$null=[IO.Directory]::CreateDirectory($root)

function Invoke-AnimatedCopyTest([string[]]$Arguments,[int]$ExitCode=0) {
    $result=& $app @Arguments
    if ($LASTEXITCODE -ne $ExitCode) { throw "Unexpected exit $LASTEXITCODE from $Arguments. $result" }
    $result | ConvertFrom-Json
}
function Read-AnimatedCopyJson([string]$Path) {
    Get-Content -LiteralPath $Path -Raw | ConvertFrom-Json
}
function Write-AnimatedCopyJson([string]$Path,$Value) {
    [IO.File]::WriteAllText($Path,(ConvertTo-Json -InputObject $Value -Depth 40 -Compress))
}

# Two skinned placements have the same selector. A hand-held prop is
# another occurrence of the mesh used by the stationary stage.
$model=@'
{
 "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1,2,4]}],
 "nodes":[{"name":"Body","mesh":0,"skin":0},{"name":"Jacket","mesh":0,"skin":0},
          {"name":"Joint","children":[3]},{"name":"Tool","mesh":1},{"name":"Stage","mesh":1}],
 "meshes":[{"name":"Shared","primitives":[{"attributes":{"POSITION":0,"JOINTS_0":1,"WEIGHTS_0":2},"material":0}]},
           {"name":"Prop","primitives":[{"attributes":{"POSITION":0},"material":0}]}],
 "materials":[{"name":"Cloth"}],"skins":[{"skeleton":2,"joints":[2]}],
 "animations":[{"name":"Slide","samplers":[{"input":3,"output":4}],
                "channels":[{"sampler":0,"target":{"node":2,"path":"translation"}}]}],
 "buffers":[{"uri":"Data.bin","byteLength":92}],
 "bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":12},
                {"buffer":0,"byteOffset":48,"byteLength":12},{"buffer":0,"byteOffset":60,"byteLength":8},
                {"buffer":0,"byteOffset":68,"byteLength":24}],
 "accessors":[{"bufferView":0,"count":3,"componentType":5126,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
              {"bufferView":1,"count":3,"componentType":5121,"type":"VEC4"},
              {"bufferView":2,"count":3,"componentType":5121,"normalized":true,"type":"VEC4"},
              {"bufferView":3,"count":2,"componentType":5126,"type":"SCALAR","min":[0],"max":[1]},
              {"bufferView":4,"count":2,"componentType":5126,"type":"VEC3"}]
}
'@ | ConvertFrom-Json
$binary=[IO.BinaryWriter]::new([IO.File]::Create("$root/Data.bin"))
try {
    foreach ($value in @(0,0,0, 1,0,0, 0,1,0)) { $binary.Write([single]$value) }
    $binary.Write([byte[]]::new(12))
    $binary.Write([byte[]]@(255,0,0,0,255,0,0,0,255,0,0,0))
    foreach ($value in @(0,1, 0,0,0, 2,0,0)) { $binary.Write([single]$value) }
} finally { $binary.Dispose() }
Write-AnimatedCopyJson "$root/Original.gltf" $model
$updated=[IO.File]::ReadAllBytes("$root/Data.bin")
[BitConverter]::GetBytes([single]0.75).CopyTo($updated,12)
[BitConverter]::GetBytes([single]4).CopyTo($updated,80)
[IO.File]::WriteAllBytes("$root/Fresh.bin",$updated)
$model.buffers[0].uri='Fresh.bin'
$model.accessors[0].max[0]=0.75
$model.materials[0].name='Linen'
Write-AnimatedCopyJson "$root/Fresh.gltf" $model
$model.animations[0].name='Renamed'
Write-AnimatedCopyJson "$root/Lost.gltf" $model
$model.animations[0].name='Slide'
$model.nodes[2].name='Different joint'
Write-AnimatedCopyJson "$root/Wrong.gltf" $model
foreach ($kind in @('source','character')) {
    $project="$root/$kind"
    $destination="$root/$kind-copy"
    $arguments=@('--create-project',$project,'--name','Actor Ω',"--$kind","$root/Original.gltf",'--size','16','--density','0')
    if ($kind -eq 'character') { $arguments+=@('--mesh-id','71') }
    $null=Invoke-AnimatedCopyTest $arguments
    $path="$project/Assets/Game.library.json"
    $digest=(Get-FileHash -LiteralPath $path).Hash
    $original=(Read-AnimatedCopyJson $path).sources[0]
    if ($original.character.parts -ne 3 -or $original.meshes[0].select -ne $original.meshes[1].select) {
        throw 'Expected two skins on a shared mesh plus a prop.'
    }
    $request=@{cosmicAssetChange=1;model=@{source=$original.file;replacement='Fresh.gltf'}}
    $file="$root/$kind-change.json"
    Write-AnimatedCopyJson $file $request
    $options=@($project,'--changes',$file,'--destination',$destination)
    $review=Invoke-AnimatedCopyTest (@('--plan-asset-copy')+$options)
    if ($review.status -ne 'planned' -or $review.plan.slots.Count -ne $original.meshes.Count -or
        !($review.plan.notes -match 'Replaced keyframes for 1 uniquely named')) {
        throw 'The animated copy plan lost an occurrence.'
    }
    $published=Invoke-AnimatedCopyTest (@('--asset-copy')+$options+@('--confirm',$review.planId))
    $copy=Read-AnimatedCopyJson "$destination/Assets/Game.library.json"
    $incoming=Split-Path -Parent "$destination/Assets/$($copy.sources[0].file)"
    if ($published.status -ne 'copied' -or $copy.sources[0].character.parts -ne 3 -or
        ($copy.sources[0].meshes.id -join ',') -ne ($original.meshes.id -join ',') -or
        $copy.sources[0].materials[0].name -ne 'Linen' -or $copy.sources.Count -ne 2 -or
        $copy.sources[1].PSObject.Properties.Name -contains 'character' -or
        (Get-FileHash -LiteralPath "$incoming/Fresh.bin").Hash -ne (Get-FileHash -LiteralPath "$root/Fresh.bin").Hash -or
        (Get-FileHash -LiteralPath $path).Hash -ne $digest) {
        throw 'Copy changed an actor binding, retained a phantom rig or modified the original.'
    }
    foreach ($case in @(@{file='Wrong.gltf';reason='skeleton'},@{file='Lost.gltf';reason='action'})) {
        $request.model.replacement=$case.file
        Write-AnimatedCopyJson $file $request
        $options[-1]="$root/$kind-wrong"
        $blocked=Invoke-AnimatedCopyTest (@('--plan-asset-copy')+$options) 2
        if ($blocked.status -ne 'review-required' -or $blocked.message -notmatch $case.reason -or
            (Test-Path -LiteralPath $options[-1])) { throw "Incompatible replacement escaped validation. $blocked" }
    }
}
Write-Output 'Repeated animated mesh IDs, inherited props, sparse IDs and incompatible replacement checks passed.'
