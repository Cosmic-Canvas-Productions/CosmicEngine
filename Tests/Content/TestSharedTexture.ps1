# 8K RGB10A2 bitmap, five bindings and two independent samplers. A naive
# implementation allocating the source for every role exceeds 2 GiB.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Importer,
    [Parameter(Mandatory)][string]$Output,
    [string]$Renderer
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$root=[IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $root) {throw 'Choose a new texture test destination.'}
[void][IO.Directory]::CreateDirectory($root)
$source=Join-Path $root 'Frequency.bmp'
$stream=[IO.File]::Open($source,[IO.FileMode]::CreateNew)
try {
    # BITMAPV3INFOHEADER, top down. Contiguous 10, 10, 10 and 2 bit masks.
    $stream.Write([Convert]::FromHexString('424D460000100000000046000000380000000020000000E0FFFF01002000030000000000001000000000000000000000000000000000FF03000000FC0F000000F03F000000C0'))
    $random=[Random]::new(8228)
    $block=[byte[]]::new(1MB)
    for ($i=0;$i -lt 256;++$i) {
        $random.NextBytes($block)
        $stream.Write($block)
    }
} finally { $stream.Dispose() }
$hash=(Get-FileHash -LiteralPath $source).Hash
[IO.File]::WriteAllLines("$root/Shared.obj",[string[]]@(
    'mtllib Shared.mtl','v 0 0 0','v 1 0 0','v 0 1 0','vt 0 0','vt 1 0','vt 0 1','usemtl Plate','f 1/1 2/2 3/3'))
[IO.File]::WriteAllLines("$root/Shared.mtl",[string[]]@(
    'newmtl Plate','Kd 1 1 1','Ke 0.1 0.1 0.1','Pr 1','Pm 1','map_Kd Frequency.bmp',
    'map_Pr -imfchan g Frequency.bmp','map_Pm -clamp on -imfchan b Frequency.bmp',
    'map_AO Frequency.bmp','map_Ke Frequency.bmp'))
& $Importer convert-obj "$root/Shared.obj" "$root/Converted"
if ($LASTEXITCODE) {throw 'Failed to convert a shared high-precision texture.'}
$doc=Get-Content -LiteralPath "$root/Converted/Source.gltf" -Raw | ConvertFrom-Json -AsHashtable
if ($doc.images.Count -ne 1 -or $doc.textures.Count -ne 2 -or $doc.materials[0].alphaMode -ne 'BLEND') {
    throw 'The material did not retain both sampling modes and alpha.'
}
# Create a distinct controlled variant for an unblended comparison
# with the original bits, using nearest sampling at the pixel centers.
$doc.materials[0].alphaMode='OPAQUE'
$doc.samplers[0].magFilter=9728
$doc.samplers[0].minFilter=9728
$doc.textures[0].sampler=$doc.samplers.Count
$doc.samplers+=@(@{magFilter=9728;minFilter=9728})
[IO.File]::WriteAllText("$root/Converted/Opaque.gltf",($doc | ConvertTo-Json -Depth 40))
& $Importer create "$root/Converted/Opaque.gltf" "$root/Project" --size 64 --density 0
if ($LASTEXITCODE) {throw 'Failed to import a shared 8K image.'}
& $Importer cook "$root/Project/Game.library.json" "$root/Game.cpack"
if ($LASTEXITCODE) {throw 'Failed to cook shared 8K image bindings.'}
if ((Get-FileHash -LiteralPath $source).Hash -ne $hash) {throw 'The original bitmap was rewritten.'}
if ($Renderer) {
    & $Renderer --native-shared $root
    if ($LASTEXITCODE) {throw 'Unexpected pixel values in the shared material.'}
}
