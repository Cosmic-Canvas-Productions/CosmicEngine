# A small mesh and its inlined texture. The binary buffer may include
# additional data for other tools. Only the referenced ranges are needed.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Tools,
    [Parameter(Mandatory)][string]$Output,
    [switch]$FullSize
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$app=(Get-Item -LiteralPath $Tools).FullName
$importer=Join-Path (Split-Path -Parent $app) 'CosmicImport.exe'
$root=[IO.Path]::GetFullPath($Output)
if(Test-Path -LiteralPath $root){throw 'Use a fresh embedded import test folder.'}
$null=[IO.Directory]::CreateDirectory($root)
$png=[byte[]](137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,1,0,0,0,1,8,6,0,0,0,31,21,196,137,0,0,0,13,73,68,65,84,120,156,99,72,217,114,162,1,0,5,193,2,97,109,7,214,135,0,0,0,0,73,69,78,68,174,66,96,130)
$vertices=[single[]](0,0,0, 1,0,0, 0,1,0, 0,1, 1,1, 0,0)
$bytes=[byte[]]::new(60)
[Buffer]::BlockCopy($vertices,0,$bytes,0,60)
$chunks=if($FullSize){36}else{1}
$prefix=$chunks*3MB
$length=60+$prefix
$source=Join-Path $root 'Embedded Ω.gltf'
$writer=[IO.StreamWriter]::new($source,$false,[Text.UTF8Encoding]::new($false))
try {
    $writer.Write(@'
{
  "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],
  "nodes":[{"mesh":0}],"meshes":[{"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"material":0}]}],
  "materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}],
  "textures":[{"source":0}],"images":[{"uri":"d\u0061ta\u003Aimage\/png;base64,
'@)
    $writer.Write([Convert]::ToBase64String($png))
    $writer.Write('"}],"buffers":[{"byteLength":'+$length+',"uri":"d\u0061ta:application\/octet-stream;base64,')
    $block=[string]::new([char]'A',4MB)
    for($i=0;$i -lt $chunks;++$i) { $writer.Write($block) }
    $writer.Write([Convert]::ToBase64String($bytes))
    $writer.Write('"}],"bufferViews":[{"buffer":0,"byteOffset":'+$prefix+',"byteLength":60}],')
    $writer.Write(@'
  "accessors":[{"bufferView":0,"type":"VEC3","componentType":5126,"count":3,"min":[0,0,0],"max":[1,1,0]},
    {"bufferView":0,"byteOffset":36,"type":"VEC2","componentType":5126,"count":3}]
}
'@)
} finally { $writer.Dispose() }
$hash=(Get-FileHash -LiteralPath $source).Hash
$created=& $app --create-project "$root/Model" --name Embedded --source $source --size 64 --density 8 2>&1
if($LASTEXITCODE){throw "Embedded project failed. $created"}
$entry="$root/Model/Game.cosmicproject"
$report=& $app --inspect-project $entry 2>&1
if($LASTEXITCODE){throw "Embedded dependency inspection failed. $report"}
$recipe="$root/Model/Assets/Game.library.json"
$results=@()
foreach($flags in @(@('check',$recipe),@('cook',$recipe,"$root/Game.cpack"),@('check',"$root/Game.cpack"))) {
    $out=& $importer @flags 2>&1
    if($LASTEXITCODE -or "$out" -notmatch 'triangles=1\b' -or "$out" -notmatch 'blake3=([a-f0-9]{64})'){
        throw "Failed to verify embedded mesh. $out"
    }
    $results+=$Matches[1]
}
$copy=Get-ChildItem -LiteralPath "$root/Model/Assets/Source" -Recurse -File -Filter '*.gltf'
if(@($copy).Count -ne 1 -or (Get-FileHash -LiteralPath $copy.FullName).Hash -cne $hash -or
   (Get-FileHash -LiteralPath $source).Hash -cne $hash -or @($results|Select-Object -Unique).Count -ne 1) {
    throw 'Embedded source bytes or the cooked result changed.'
}
Write-Output "Embedded data URI import, dependency scan and pack verified. Buffer bytes $length, digest $($results[0])"
