# Verify channel fidelity in converted Wavefront materials and cooked packs.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Importer,
    [Parameter(Mandatory)][string]$File
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$root=Split-Path -LiteralPath $File
# All nine maps have distinct pixel data and extent, including a 3x1
# translucent albedo. A packed ORM texture would lose at least one grid.
$channels=@{
    Color='iVBORw0KGgoAAAANSUhEUgAAAAMAAAABCAYAAAAb4BS0AAAADklEQVR4nGPQCFgQBMMAGmsEP+SjY3wAAAAASUVORK5CYII='
    Alpha='iVBORw0KGgoAAAANSUhEUgAAAAQAAAABCAYAAAD5PA/NAAAAD0lEQVR4nGPQDFz4HxkDAEHhCGn14CnQAAAAAElFTkSuQmCC'
    Height='iVBORw0KGgoAAAANSUhEUgAAAAEAAAAFCAYAAACEhIafAAAAEElEQVR4nGPQClr0nwELAQB9KAqSgrFGRwAAAABJRU5ErkJggg=='
    Normal='iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAYAAABytg0kAAAAEUlEQVR4nGPQDl78H4QZYAwARvoIgZNwwZEAAAAASUVORK5CYII='
    Rough='iVBORw0KGgoAAAANSUhEUgAAAAUAAAACCAYAAACQahZdAAAAEklEQVR4nGPQCVnyHx0zYBMEALMCFV9WsXrEAAAAAElFTkSuQmCC'
    Metal='iVBORw0KGgoAAAANSUhEUgAAAAIAAAADCAYAAAC56t6BAAAAEUlEQVR4nGPQDV36H4QZMBgApc8M5cLatT4AAAAASUVORK5CYII='
    Spec='iVBORw0KGgoAAAANSUhEUgAAAAcAAAADCAYAAABfwxXFAAAAEklEQVR4nGPQC1v2HxdmIFsSAJkOLV7WmYaLAAAAAElFTkSuQmCC'
    Shine='iVBORw0KGgoAAAANSUhEUgAAAAMAAAAFCAYAAACAcVaiAAAAEklEQVR4nGPQD1/+H4YZyOAAAA6nIJV7jKayAAAAAElFTkSuQmCC'
    Transparent='iVBORw0KGgoAAAANSUhEUgAAAAIAAAABCAYAAAD0In+KAAAADklEQVR4nGMwiFjxH4QBEPMEX/ECXwEAAAAASUVORK5CYII='
}
foreach ($key in $channels.Keys) {
    [IO.File]::WriteAllBytes("$root/Maps/$key.png",[Convert]::FromBase64String($channels[$key]))
}
[IO.File]::WriteAllText("$root/Scalar.obj",([IO.File]::ReadAllText($File) -replace '^mtllib .*','mtllib Scalar.mtl'))
[IO.File]::WriteAllText("$root/Scalar.mtl",@'
newmtl Painted
Kd 1 1 1
map_Kd Maps/Color.png
d 0.625
map_d -imfchan g Maps/Alpha.png
bump -bm 0.75 -imfchan b Maps/Height.png
norm Maps/Normal.png
Pr 0.5
Pm 0.75
map_Pr -imfchan g Maps/Rough.png
map_Pm -clamp on -imfchan b Maps/Metal.png
newmtl Brushed
Kd 0.7 0.3 0.1
Ks 0.25 0.4 0.75
Ns 128
map_Ks Maps/Spec.png
map_Ns Maps/Shine.png
map_Tr Maps/Transparent.png
'@)
$surfaces="$root/Surfaces"
& $Importer convert-obj "$root/Scalar.obj" $surfaces --size 64
if ($LASTEXITCODE) {throw 'Separate OBJ material conversion failed'}
$source="$surfaces/Source.gltf"
$mapped=Get-Content -LiteralPath $source -Raw | ConvertFrom-Json
$painted=$mapped.materials | Where-Object name -eq 'Painted'
$brushed=$mapped.materials | Where-Object name -eq 'Brushed'
$pbr=$painted.pbrMetallicRoughness
$maps=$painted.extensions.COSMIC_material_maps
$legacy=$brushed.extensions.COSMIC_material_maps
$spec=$brushed.extensions.KHR_materials_pbrSpecularGlossiness
$clamp=$mapped.samplers[$mapped.textures[$maps.metallicTexture.index].sampler]
if ($mapped.images.Count -ne 9 -or $mapped.extensionsRequired -cnotcontains 'COSMIC_material_maps' -or
    $mapped.extensionsRequired -cnotcontains 'KHR_materials_pbrSpecularGlossiness' -or
    $painted.alphaMode -cne 'BLEND' -or $brushed.alphaMode -cne 'BLEND' -or
    $maps.roughnessTexture.scale -ne .5 -or $maps.metallicTexture.scale -ne .75 -or
    $maps.roughnessTexture.channel -cne 'g' -or $maps.metallicTexture.channel -cne 'b' -or
    $maps.heightTexture.scale -ne .75 -or $maps.heightTexture.channel -cne 'b' -or
    $maps.opacityTexture.channel -cne 'g' -or $maps.opacityTexture.scale -ne .625 -or !$legacy.opacityTexture.invert -or
    $clamp.wrapS -ne 33071 -or $clamp.wrapT -ne 33071 -or
    $legacy.shininessTexture.scale -ne 128 -or $spec.specularFactor[0] -ne .25 -or
    $spec.specularFactor[2] -ne .75 -or [Math]::Abs($spec.glossinessFactor-(1-[Math]::Pow(2/130,.25))) -gt 1e-6) {
    throw 'Changed MTL shading factors, sampler, channel or inversion'
}
$indices=@{
    Color=$pbr.baseColorTexture
    Alpha=$maps.opacityTexture
    Height=$maps.heightTexture
    Normal=$painted.normalTexture
    Rough=$maps.roughnessTexture
    Metal=$maps.metallicTexture
    Spec=$spec.specularGlossinessTexture
    Shine=$legacy.shininessTexture
    Transparent=$legacy.opacityTexture
}
& $Importer create $source "$root/Mapped" --size 64 --density 8
if ($LASTEXITCODE) {throw 'Separate OBJ maps failed to open'}
& $Importer cook "$root/Mapped/Game.library.json" "$root/Mapped.cpack"
if ($LASTEXITCODE) {throw 'Separate OBJ maps failed to cook'}
$summary=& $Importer check "$root/Mapped.cpack"
if ($LASTEXITCODE -or "$summary" -notmatch 'triangles=3\b') {throw "Mapped OBJ cook changed geometry $summary"}
$packed=[Convert]::ToHexString([IO.File]::ReadAllBytes("$root/Mapped.cpack"))
foreach ($key in $channels.Keys) {
    $texture=$mapped.textures[$indices[$key].index]
    $fileName=$mapped.images[$texture.source].uri
    $original=[Convert]::FromBase64String($channels[$key])
    if ([Convert]::ToBase64String([IO.File]::ReadAllBytes("$surfaces/$fileName")) -cne $channels[$key] -or
        !$packed.Contains([Convert]::ToHexString($original))) {throw "Changed or dropped $key image"}
}
# Reject malformed channel descriptions before publishing a project.
foreach ($change in @(
    {$binding.index=99},
    {$binding.channel='x'},
    {$binding.scale=-1},
    {$binding | Add-Member -NotePropertyName invert -NotePropertyValue 1},
    {$bindings | Add-Member -NotePropertyName shininessTexture -NotePropertyValue $binding}
)) {
    $badDoc=Get-Content -LiteralPath $source -Raw | ConvertFrom-Json
    $bindings=($badDoc.materials | Where-Object name -eq 'Painted').extensions.COSMIC_material_maps
    $binding=$bindings.roughnessTexture
    & $change
    [IO.File]::WriteAllText("$surfaces/Rejected.gltf",($badDoc | ConvertTo-Json -Depth 30))
    $message=& $Importer create "$surfaces/Rejected.gltf" "$root/Rejected" --size 64 --density 0 2>&1
    if (!$LASTEXITCODE -or (Test-Path -LiteralPath "$root/Rejected")) {throw "Published invalid map $change $message"}
}
# File format alone cannot determine whether a surface needs blending.
[IO.File]::WriteAllText("$root/Alpha.obj",([IO.File]::ReadAllText($File) -replace '^mtllib .*','mtllib Alpha.mtl'))
[IO.File]::WriteAllText("$root/Alpha.mtl",@'
newmtl Painted
map_Kd Maps/Color.png
newmtl Brushed
map_Kd Maps/Original shade.png
'@)
& $Importer convert-obj "$root/Alpha.obj" "$root/AlphaOnly" --size 512
if ($LASTEXITCODE) {throw 'Albedo opacity conversion failed'}
$alpha=Get-Content -LiteralPath "$root/AlphaOnly/Source.gltf" -Raw | ConvertFrom-Json
if (($alpha.materials | Where-Object name -eq 'Painted').alphaMode -cne 'BLEND' -or
    ($alpha.materials | Where-Object name -eq 'Brushed').PSObject.Properties.Name -contains 'alphaMode') {
    throw 'The albedo alpha samples did not determine opacity'
}
# Texture options are per binding. Different transforms must survive
# conversion even with comments, escaped spaces and quoted paths.
$named="$root/Names Ω.OBJ"
[IO.File]::WriteAllText($named,([IO.File]::ReadAllText($File) -replace '^mtllib .*',
    'mtllib "Finishes/Plan #2.mtl"'))
[IO.File]::WriteAllBytes("$root/Maps/Painter's mat #2.png",[Convert]::FromBase64String($channels.Color))
[IO.File]::WriteAllText("$root/Finishes/Plan #2.mtl",@'
newmtl Painted
Ni 0
map_aat on
map_Kd -s 2 3 -o 0.125 0.25 -clamp on "../Maps/Painter's mat #2.png" # paint
map_Pr -imfchan b ../Maps/Original\ shade.png
newmtl Brushed
MAP_AAT off
Ks 0.25 0.5 0.75
Pr 0.375
Pm 0.625
Ni 1.4
Pc 0.45
Pcr 0.125
'@)
# A Wavefront texture antialiasing switch must never collect a neighboring
# file with the same spelling as its value, or diagnose a missing map.
[IO.File]::WriteAllText("$root/Finishes/on",'Unrelated document')
$layout="$root/Layouts"
$converted=& $Importer convert-obj $named $layout
if ($LASTEXITCODE) {throw 'Failed to read quoted and escaped OBJ material paths'}
if ("$converted" -notmatch 'zero index of refraction') {throw 'Missing zero Ni diagnostic'}
$manifest=Get-Content -LiteralPath "$layout/Originals.json" -Raw | ConvertFrom-Json
if ($manifest.files.path -contains 'Finishes/on' -or "$converted" -match 'unavailable inactive image' -or
    "$converted" -notmatch 'Painted retains map_aat' -or "$converted" -notmatch 'Brushed retains map_aat') {
    throw 'Treated a Wavefront antialiasing switch as a texture dependency'
}
$desc=Get-Content -LiteralPath "$layout/Source.gltf" -Raw | ConvertFrom-Json
$paint=$desc.materials | Where-Object name -eq 'Painted'
$surface=$desc.materials | Where-Object name -eq 'Brushed'
$physical=$surface.extensions.COSMIC_material_maps
$coat=$surface.extensions.KHR_materials_clearcoat
if ($paint.extensions.COSMIC_material_maps.roughnessTexture.texCoord -ne 1 -or
    $paint.extensions.COSMIC_material_maps.roughnessTexture.channel -ne 'b' -or
    $paint.extensions.PSObject.Properties.Name -contains 'KHR_materials_ior' -or
    $physical.metallicFactor -ne .625 -or $physical.roughnessFactor -ne .375 -or
    [Math]::Abs($surface.extensions.KHR_materials_ior.ior-1.4) -gt 1e-6 -or
    [Math]::Abs($coat.clearcoatFactor-.45) -gt 1e-6 -or $coat.clearcoatRoughnessFactor -ne .125) {
    throw 'Changed the independent Wavefront material settings'
}
$attrs=$desc.meshes[0].primitives[0].attributes
$uv0=$desc.bufferViews[$desc.accessors[$attrs.TEXCOORD_0].bufferView].byteOffset
$uv1=$desc.bufferViews[$desc.accessors[$attrs.TEXCOORD_1].bufferView].byteOffset
$bytes=[IO.File]::ReadAllBytes("$layout/Geometry.bin")
for ($index=0;$index -lt 4;++$index) {
    $u0=[BitConverter]::ToSingle($bytes,$uv0+$index*8)
    $v0=[BitConverter]::ToSingle($bytes,$uv0+$index*8+4)
    $u1=[BitConverter]::ToSingle($bytes,$uv1+$index*8)
    $v1=[BitConverter]::ToSingle($bytes,$uv1+$index*8+4)
    if ($u0 -ne (2*$u1+.125) -or $v0 -ne (3*$v1-2.25)) {throw 'Wavefront UV transform did not reach geometry'}
}
& $Importer create "$layout/Source.gltf" "$root/NamedProject" --size 64 --density 0
if ($LASTEXITCODE) {throw 'The transformed map project did not open'}
# Reject malformed indices of refraction before writing an intermediate file.
foreach ($value in '-0.25','NaN','1e40') {
    [IO.File]::WriteAllText("$root/Finishes/Plan #2.mtl","newmtl Painted`nNi $value`nnewmtl Brushed`n")
    $message=& $Importer convert-obj $named "$root/InvalidIor" 2>&1
    if (!$LASTEXITCODE -or (Test-Path -LiteralPath "$root/InvalidIor")) {throw "Published invalid IOR $value $message"}
}
# Distinguish retained source sidecars from sampled shader inputs. A dormant
# preset must not force a missing texture into this model's input set.
$sidecars=[ordered]@{
    map_Ka='Color'
    map_Tf='Alpha'
    map_Ni='Height'
    disp='Normal'
    decal='Rough'
    refl='Metal'
    map_Ps='Spec'
    map_aniso='Shine'
    map_disp='Transparent'
}
$clauses=foreach ($key in $sidecars.Keys) {
    $option=if ($key -eq 'refl') {'-type sphere '} else {''}
    "$key $($option)../Maps/$($sidecars[$key]).png"
}
$materialFile="$root/Finishes/Plan #2.mtl"
[IO.File]::WriteAllLines($materialFile,[string[]](@('newmtl Painted')+$clauses+
    @('newmtl Brushed','Kd 1 1 1','newmtl Spare','map_Ka ../Maps/Missing.png')))
$warnings=& $Importer convert-obj $named "$root/Retained"
if ($LASTEXITCODE) {throw 'Failed to retain linked Wavefront image inputs'}
$manifest=Get-Content -Raw -LiteralPath "$root/Retained/Originals.json" | ConvertFrom-Json
if ($manifest.files.Count -ne 2+$sidecars.Count) {throw 'Wrong number of original Wavefront inputs'}
$sampled=Get-Content -Raw -LiteralPath "$root/Retained/Source.gltf" | ConvertFrom-Json
$layers=($sampled.materials | Where-Object name -eq 'Painted').extensions
$inputs=@{map_Ps=$layers.KHR_materials_sheen.sheenColorTexture
          map_Ni=$layers.COSMIC_material_maps.expressions.iorTexture[0]
          map_aniso=$layers.KHR_materials_anisotropy.anisotropyTexture}
if ($layers.COSMIC_material_maps.refraction.iorChannel -cne 'r' -or
    $layers.KHR_materials_ior.ior -ne 1 -or
    $layers.COSMIC_material_maps.expressions.PSObject.Properties.Name -contains 'transmissionFilterTexture') {
    throw 'An opaque finish must use the authored index map and leave transmission dormant.'
}
if ($layers.COSMIC_material_maps.channels.anisotropyTexture.channel -cne 'r') {
    throw 'Standalone anisotropy strength must not use a packed RG direction.'
}
foreach ($key in $sidecars.Keys) {
    $path="Maps/$($sidecars[$key]).png"
    $record=@($manifest.files | Where-Object path -eq $path)
    $retained=("$warnings").Contains("OBJ $key on Painted ($path) was retained")
    if ($record.Count -ne 1 -or $retained -eq $inputs.ContainsKey($key)) {
        throw "Missing $key dependency or diagnostic for $path"
    }
    if ($inputs.ContainsKey($key)) {
        $map=$sampled.textures[$inputs[$key].index].source
        $uri=$sampled.images[$map].uri
        if ((Get-FileHash -LiteralPath "$root/Retained/$uri").Hash -ne (Get-FileHash -LiteralPath "$root/$path").Hash) {
            throw "Changed $key texture binding or payload."
        }
    }
    if ($record[0].PSObject.Properties.Name -contains 'sha256' -and
        $record[0].sha256 -ne (Get-FileHash -LiteralPath "$root/$path" -Algorithm SHA256).Hash) {
        throw "Changed $key image bytes"
    }
}
# Dormant sockets do not prevent an otherwise complete model from
# opening. A present, unsupported file still belongs to the archive.
[IO.File]::WriteAllText("$root/Maps/Unrelated.png",'This is not an image.')
[IO.File]::WriteAllLines($materialFile,[string[]]@('newmtl Painted','illum 2','map_Kd ../Maps/Color.png',
    'map_Ka ../Maps/Missing.png','map_Tf ../Maps/Unrelated.png','newmtl Brushed'))
$reason=& $Importer convert-obj $named "$root/Dormant" 2>&1
if ($LASTEXITCODE -or
    !("$reason").Contains("OBJ map_Ka on Painted (Maps/Missing.png) has an unavailable inactive image") -or
    !("$reason").Contains("OBJ map_Tf on Painted (Maps/Unrelated.png) was retained")) {
    throw "Incorrect dormant Wavefront dependency handling. $reason"
}
$manifest=Get-Content -Raw -LiteralPath "$root/Dormant/Originals.json" | ConvertFrom-Json
$record=@($manifest.files | Where-Object path -eq 'Maps/Unrelated.png')
if ($manifest.files.Count -ne 4 -or $record.Count -ne 1 -or
    $manifest.files.path -contains 'Maps/Missing.png' -or
    ($record[0].PSObject.Properties.Name -contains 'sha256' -and
     $record[0].sha256 -ne (Get-FileHash -LiteralPath "$root/Maps/Unrelated.png" -Algorithm SHA256).Hash)) {
    throw 'The dormant map was dropped, changed or replaced with a synthetic dependency.'
}
& $Importer create "$root/Dormant/Source.gltf" "$root/DormantProject" --size 64 --density 0
if ($LASTEXITCODE) {throw 'Dormant sidecars blocked the active texture.'}
foreach ($invalid in 'Missing.png','Unrelated.png') {
    foreach ($inputMap in 'map_Kd','map_Ni','map_Tf') {
        [IO.File]::WriteAllLines($materialFile,[string[]]@('newmtl Painted','illum 7',
            "$inputMap ../Maps/$invalid",'newmtl Brushed'))
        $reason=& $Importer convert-obj $named "$root/BadSidecar" 2>&1
        if (!$LASTEXITCODE -or (Test-Path -LiteralPath "$root/BadSidecar") -or
            !("$reason").Contains($invalid)) {
            throw "No precise rejection for invalid active Wavefront $inputMap $invalid ($reason)"
        }
    }
}
foreach ($invalid in '../../Outside.png','../Maps') {
    [IO.File]::WriteAllLines($materialFile,[string[]]@('newmtl Painted',"map_Ka $invalid",'newmtl Brushed'))
    $reason=& $Importer convert-obj $named "$root/BadSidecar" 2>&1
    if (!$LASTEXITCODE -or (Test-Path -LiteralPath "$root/BadSidecar")) {
        throw "An unsafe or non-file dormant path was accepted. $invalid"
    }
}
# Case-insensitive hosts can expose the same file with several spellings.
[IO.File]::WriteAllText($named,([IO.File]::ReadAllText($File) -replace '^mtllib .*',
    "mtllib A painter's choice.mtl"))
$alternate=if (Test-Path -LiteralPath "$root/Maps/METAL.PNG") {'METAL.PNG'} else {'Metal.png'}
[IO.File]::WriteAllText("$root/A painter's choice.mtl",@"
newmtl Painted
map_Kd Maps/Metal.png
map_Pr Maps/$alternate
newmtl Brushed
Kd 1 1 1
"@)
& $Importer convert-obj $named "$root/Apostrophe"
if ($LASTEXITCODE) {throw 'Apostrophe in material filename failed'}
$sourceList=Get-Content -Raw -LiteralPath "$root/Apostrophe/Originals.json" | ConvertFrom-Json
if ($sourceList.files.Count -ne 3) {throw 'Duplicate dependencies in Wavefront archive'}
# A leading number can look like the optional third -s component.
# Unquoted hashes in file names are also common in exported map paths.
[IO.File]::WriteAllText($named,([IO.File]::ReadAllText($File) -replace '^mtllib .*',
    'mtllib Finish #3.mtl'))
[IO.File]::WriteAllBytes("$root/2 walls #1.png",[Convert]::FromBase64String($channels.Color))
[IO.File]::WriteAllText("$root/Finish #3.mtl",@'
newmtl Painted
map_Kd -s 2 3 2 walls #1.png
map_AO Maps/Metal.png
norm -s 0.5 0.25 -bm 0.375 Maps/Normal.png
newmtl Brushed
map_Pc Maps/Spec.png
map_Pcr Maps/Rough.png
'@)
$finish="$root/Finish"
& $Importer convert-obj $named $finish
if ($LASTEXITCODE) {throw 'Failed to read numeric or unquoted OBJ material paths'}
$desc=Get-Content -LiteralPath "$finish/Source.gltf" -Raw | ConvertFrom-Json
$paint=$desc.materials | Where-Object name -eq 'Painted'
$coat=($desc.materials | Where-Object name -eq 'Brushed').extensions.KHR_materials_clearcoat
if ($paint.normalTexture.scale -ne .375 -or $paint.normalTexture.texCoord -ne 1 -or
    $paint.occlusionTexture.texCoord -ne 2 -or
    $coat.clearcoatFactor -ne 1 -or $coat.clearcoatRoughnessFactor -ne 1) {
    throw 'Changed the authored normal strength, occlusion mapping or clearcoat weights'
}
$attrs=$desc.meshes[0].primitives[0].attributes
$uv0=$desc.bufferViews[$desc.accessors[$attrs.TEXCOORD_0].bufferView].byteOffset
$uv1=$desc.bufferViews[$desc.accessors[$attrs.TEXCOORD_1].bufferView].byteOffset
$uv2=$desc.bufferViews[$desc.accessors[$attrs.TEXCOORD_2].bufferView].byteOffset
$bytes=[IO.File]::ReadAllBytes("$finish/Geometry.bin")
for ($index=0;$index -lt 4;++$index) {
    $u2=[BitConverter]::ToSingle($bytes,$uv2+$index*8)
    $v2=[BitConverter]::ToSingle($bytes,$uv2+$index*8+4)
    if ([BitConverter]::ToSingle($bytes,$uv0+$index*8) -ne 2*$u2 -or
        [BitConverter]::ToSingle($bytes,$uv0+$index*8+4) -ne (3*$v2-2) -or
        [BitConverter]::ToSingle($bytes,$uv1+$index*8) -ne .5*$u2 -or
        [BitConverter]::ToSingle($bytes,$uv1+$index*8+4) -ne (.25*$v2+.75)) {
        throw 'More than two map transforms were collapsed'
    }
}
$checks=@{
    '2 walls #1.png'=$paint.pbrMetallicRoughness.baseColorTexture
    'Maps/Metal.png'=$paint.occlusionTexture
    'Maps/Normal.png'=$paint.normalTexture
    'Maps/Spec.png'=$coat.clearcoatTexture
    'Maps/Rough.png'=$coat.clearcoatRoughnessTexture
}
foreach ($source in $checks.Keys) {
    $texture=$desc.textures[$checks[$source].index]
    $copied=$desc.images[$texture.source].uri
    if ((Get-FileHash -LiteralPath "$finish/$copied").Hash -ne
        (Get-FileHash -LiteralPath "$root/$source").Hash) {throw "Incorrect OBJ $source texture"}
}
& $Importer create "$finish/Source.gltf" "$root/FinishProject" --size 64 --density 0
if ($LASTEXITCODE) {throw 'The occlusion and clearcoat project did not open'}

# These RGBA16 pixels differ only in the lowest alpha bit. Converting
# alpha to 8 bits before deciding coverage would classify both as opaque.
[IO.File]::WriteAllBytes("$root/Maps/Fine.png",[Convert]::FromBase64String(
    'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABEAYAAABPhRjKAAAAEUlEQVR4AWNkEXz39oDk/38AESUEyEBMOZsAAAAASUVORK5CYII='))
[IO.File]::WriteAllBytes("$root/Maps/Solid.png",[Convert]::FromBase64String(
    'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABEAYAAABPhRjKAAAAEUlEQVR4AWNkEXz39oDk//8AESYEySu9o4wAAAAASUVORK5CYII='))
[IO.File]::WriteAllText("$root/Fine.obj",([IO.File]::ReadAllText($File) -replace '^mtllib .*','mtllib Fine.mtl'))
[IO.File]::WriteAllText("$root/Fine.mtl",@'
newmtl Painted
map_Kd Maps/Fine.png
newmtl Brushed
map_Kd Maps/Solid.png
'@)
& $Importer convert-obj "$root/Fine.obj" "$root/FineAlpha"
if ($LASTEXITCODE) {throw '16-bit albedo opacity conversion failed'}
$fine=Get-Content -LiteralPath "$root/FineAlpha/Source.gltf" -Raw | ConvertFrom-Json
if (($fine.materials | Where-Object name -eq 'Painted').alphaMode -cne 'BLEND' -or
    ($fine.materials | Where-Object name -eq 'Brushed').PSObject.Properties.Name -contains 'alphaMode') {
    throw 'The importer did not distinguish alpha 65534 from 65535'
}
