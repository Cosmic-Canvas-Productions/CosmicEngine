# Invoked by TestInterchangeImages.ps1 with its independent RGBA16 decoder.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Importer,
    [Parameter(Mandatory)][string]$Inputs
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$root=Join-Path $Inputs 'InterchangeSurfaces'
if (Test-Path -LiteralPath $root) { throw 'Use a fresh surface fixture directory.' }
$null=[IO.Directory]::CreateDirectory($root)
$images=@{
    Uniform='iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGMI0Kj4DwADrAHwvC0tnwAAAABJRU5ErkJggg=='
    Vertical='iVBORw0KGgoAAAANSUhEUgAAAAEAAAACCAYAAACZgbYnAAAAEklEQVR4nGOoCBD5z/Bfo+c/ABPTBI5XfYA+AAAAAElFTkSuQmCC'
    Stripe='iVBORw0KGgoAAAANSUhEUgAAAAIAAAABCAYAAAD0In+KAAAAEUlEQVR4nGNgOPDh/3+H/f8BFx0FrYm0qb0AAAAASUVORK5CYII='
    Bottom='iVBORw0KGgoAAAANSUhEUgAAAAMAAAACCAYAAACddGYaAAAAGElEQVR4nGP47yDwX8Ge4X9FQ8p/BmQOAJjBDA8TP6UUAAAAAElFTkSuQmCC'
    Top='iVBORw0KGgoAAAANSUhEUgAAAAMAAAACCAYAAACddGYaAAAAGElEQVR4nGNgOPCh4b/DfgbB/wH/GZA5AKenDRt1d/zoAAAAAElFTkSuQmCC'
    Detail='iVBORw0KGgoAAAANSUhEUgAAAAMAAAACEAYAAADN5LpZAAAAIklEQVR4nGNgYGxg/A8C/xjuHQ74+0K4Xd7BroHhPwMuCQCUoxoPm1fyEgAAAABJRU5ErkJggg=='
}
$hashes=@{}
foreach ($key in $images.Keys) {
    $file="$root/$key.png"
    [IO.File]::WriteAllBytes($file,[Convert]::FromBase64String($images[$key]))
    $hashes[$key]=(Get-FileHash -LiteralPath $file).Hash
}
$panel=[IO.File]::ReadAllText("$Inputs/Panel.fbx")
function Test-SurfaceFile([string]$name,[string]$format,[string]$source,[int]$count) {
    $file="$root/$name.$format"
    $dest="$root/$name"
    [IO.File]::WriteAllText($file,$source)
    $log=& $Importer "convert-$format" $file $dest --size 64 2>&1
    if ($count -eq 0) {
        if (!$LASTEXITCODE -or (Test-Path -LiteralPath $dest)) {throw "Published incomplete $name."}
        return
    }
    if ($LASTEXITCODE) {throw "Conversion of $name failed. $log"}
    $manifest=Get-Content -LiteralPath "$dest/Originals.json" -Raw | ConvertFrom-Json
    if ($manifest.files.Count -ne $count) {throw "Incorrect dependency count in $name."}
    foreach ($row in $manifest.files) {
        $path=$row.path
        if ((Get-FileHash -LiteralPath "$root/$path").Hash -ne $row.sha256) {throw "Changed dependency $path."}
    }
    $check=& $Importer create "$dest/Source.gltf" "$dest/Project" --size 64 --density 0 2>&1
    if ($LASTEXITCODE) {throw "Cannot create project for $name. $check"}
    $check=& $Importer cook "$dest/Project/Game.library.json" "$dest/Output.cpack" 2>&1
    if ($LASTEXITCODE) {throw "Cannot cook $name. $check"}
    $check=& $Importer check "$dest/Output.cpack" 2>&1
    if ($LASTEXITCODE) {throw "Cannot reopen $name. $check"}
    $document=Get-Content -LiteralPath "$dest/Source.gltf" -Raw | ConvertFrom-Json
    if ($document.asset.generator -cnotmatch '^Cosmic Interchange [1-9][0-9]*$') {
        throw "Missing conversion version in $name."
    }
    return $document
}
function Test-SourceTexture([string]$name,$doc,$binding,[string]$key) {
    $source=$doc.textures[$binding.index].source
    $uri=$doc.images[$source].uri
    if ((Get-FileHash -LiteralPath "$root/$name/$uri").Hash -ne $hashes[$key]) {
        throw "$name changed the $key map, sampling domain or source precision."
    }
}
function Test-SurfaceObj([string]$name,[string]$material,[int]$count) {
    [IO.File]::WriteAllText("$root/$name.mtl","newmtl Glaze`n$material`n")
    Test-SurfaceFile $name obj @"
mtllib $name.mtl
v 0 0 0
v 1 0 0
v 0 1 0
vt 0 0
vt 1 0
vt 0 1
usemtl Glaze
f 1/1 2/2 3/3
"@ $count
}
# A scalar DDS can carry its only authored sample in R or A. Ordinary
# color luminance would scale a red-only map by .2126 or erase A8.
function Test-ScalarDds([int]$format,[string]$channel,[byte[]]$data) {
    $words=[int[]]::new(37)
    $words[0]=0x20534444 # DDS
    $words[1]=124
    $words[2]=if ($format -eq 80) {0x81007} else {0x100F}
    $words[3]=$words[4]=$words[7]=1
    $words[5]=$data.Length
    $words[19]=32
    $words[20]=4
    $words[21]=0x30315844 # DX10
    $words[27]=0x1000
    $words[32]=$format
    $words[33]=3 # 2D
    $words[35]=1
    $bytes=[byte[]]::new(148+$data.Length)
    [Buffer]::BlockCopy($words,0,$bytes,0,148)
    $data.CopyTo($bytes,148)
    $file="Input-$format.dds"
    [IO.File]::WriteAllBytes("$root/$file",$bytes)
    $obj=Test-SurfaceObj "Scalar-$format" @"
Kd 1 1 1
map_d $file
bump $file
map_Pr -imfchan l $file
"@ 3
    $m=$obj.materials[0]
    $maps=$m.extensions.COSMIC_material_maps
    if ($m.alphaMode -cne 'BLEND' -or $maps.opacityTexture.channel -cne $channel -or
        $maps.heightTexture.channel -cne $channel -or $maps.roughnessTexture.channel -cne 'l') {
        throw "Wrong default or explicit scalar channel for OBJ DDS format $format."
    }
    $text=$panel.Replace('Maps/Original shade.png',$file)
    $text=$text.Replace('C: "OP",4,3,"DiffuseColor"','C: "OP",4,3,"TransparentColor"')
    $fbx=Test-SurfaceFile "Mask-$format" fbx $text 2
    $mask=$fbx.materials[0].extensions.COSMIC_material_maps.opacityTexture
    if ($mask.channel -cne $channel -or !$mask.invert) {
        throw "Wrong FBX transparency channel or polarity for DDS format $format."
    }
}
Test-ScalarDds 65 'a' @(195) # A8
Test-ScalarDds 61 'r' @(195) # R8
Test-ScalarDds 56 'r' @(17,195) # R16
Test-ScalarDds 80 'r' @(195,0,0,0,0,0,0,0) # BC4
Test-ScalarDds 28 'l' @(90,71,12,195) # RGBA keeps the existing luminance default.
Write-Output 'Verified scalar DDS channels and explicit overrides for OBJ and FBX.'

# In a legacy FBX material, a unit weight on black transparency is not
# a command to discard the entire surface. Keep explicit coverage and
# preserve a real colored transmission on the same material family.
function Test-LegacyCoverage([string]$name,[string]$shader,[string]$opacity,[string]$color,[bool]$glass) {
    $text=$panel.Replace('Maps/Original shade.png','Uniform.png').Replace('ShadingModel: "phong"',"ShadingModel: `"$shader`"")
    $reflection=if ($shader -eq 'phong') {'P: "SpecularColor", "Color", "", "A",0.5,0.25,0.125'} else {''}
    $text=$text.Replace('P: "DiffuseColor", "Color", "", "A",1,1,1',@"
P: "DiffuseColor", "Color", "", "A",1,1,1
            $reflection
            P: "TransparentColor", "Color", "", "A",$color
            P: "TransparencyFactor", "Number", "", "A",1
            P: "Opacity", "double", "Number", "",$opacity
"@)
    $doc=Test-SurfaceFile $name fbx $text 2
    $material=$doc.materials[0]
    $alpha=$material.pbrMetallicRoughness.baseColorFactor[3]
    $blend=$material.PSObject.Properties['alphaMode'] -and $material.alphaMode -ceq 'BLEND'
    $transmit=$material.PSObject.Properties['extensions'] -and
        $null -ne $material.extensions.PSObject.Properties['KHR_materials_transmission']
    if ($alpha -ne [double]$opacity -or $blend -ne ($alpha -lt 1) -or $transmit -ne $glass) {
        throw "Changed $shader coverage or optical transmission for $name."
    }
    Test-SourceTexture $name $doc $material.pbrMetallicRoughness.baseColorTexture Uniform
    if ($shader -eq 'phong') {
        $spec=$material.extensions.KHR_materials_pbrSpecularGlossiness
        if ($spec.diffuseFactor[3] -ne $alpha) {throw "Changed Phong diffuse coverage for $name."}
        Test-SourceTexture $name $doc $spec.diffuseTexture Uniform
    }
}
Test-LegacyCoverage SolidPhong phong 1 '0,0,0' $false
Test-LegacyCoverage FadedLambert lambert 0.375 '0,0,0' $false
Test-LegacyCoverage InvisiblePhong phong 0 '0,0,0' $false
Test-LegacyCoverage TintedPhong phong 1 '1,0.5,0.25' $true
# A vector named Opacity is not a scalar coverage value. Its first
# component must not erase the otherwise opaque material.
$vectorOpacity=$panel.Replace('Maps/Original shade.png','Uniform.png').Replace(
    'P: "DiffuseColor", "Color", "", "A",1,1,1',@'
P: "DiffuseColor", "Color", "", "A",1,1,1
            P: "Opacity", "Vector3D", "Vector", "U",0,1,1
'@)
$doc=Test-SurfaceFile VectorOpacity fbx $vectorOpacity 2
if ($doc.materials[0].pbrMetallicRoughness.baseColorFactor[3] -ne 1 -or
    $doc.materials[0].PSObject.Properties['alphaMode']) {throw 'Vector Opacity changed scalar coverage.'}
Write-Output 'Verified legacy FBX opacity, invisible materials and colored transmission.'

# A legacy Phong exporter can write the specular weight under an ambiguous
# name. The independent, already-weighted RGB must confirm every channel.
$phong=$panel.Replace('Maps/Original shade.png','Uniform.png').Replace(
    'P: "DiffuseColor", "Color", "", "A",1,1,1',@'
P: "DiffuseColor", "Color", "", "A",1,1,1
            P: "SpecularColor", "Color", "", "A",0.8,0.5,0.25
            P: "ShininessFactor", "Number", "", "A",0.25
            P: "Specular", "Vector3D", "Vector", "",0.2,0.125,0.0625
'@)
function Test-PhongWeight([string]$name,[string]$text,[double[]]$expected) {
    $doc=Test-SurfaceFile $name fbx $text 2
    $spec=$doc.materials[0].extensions.KHR_materials_pbrSpecularGlossiness
    foreach ($i in 0..2) {
        if ([Math]::Abs($spec.specularFactor[$i]-$expected[$i]) -gt 1e-6) {
            throw "$name changed Phong specular channel $i to $($spec.specularFactor[$i])."
        }
    }
    return $doc
}
$rawPhong=@(.8,.5,.25)
$null=Test-PhongWeight LegacyWeight $phong @(.2,.125,.0625)
$null=Test-PhongWeight RoundedWeight ($phong.Replace('0.2,0.125','0.200000003,0.125')) @(.2,.125,.0625)
$null=Test-PhongWeight ConflictingWeight ($phong.Replace('0.0625','0.0626')) $rawPhong
$null=Test-PhongWeight UnconfirmedWeight ($phong.Replace('"Specular",','"Other",')) $rawPhong
$vectorWeight=$phong.Replace('"ShininessFactor", "Number", "", "A",0.25','"ShininessFactor", "Vector3D", "", "A",0.25,1,1')
$null=Test-PhongWeight VectorWeight $vectorWeight $rawPhong
$explicit=$phong.Replace('P: "Specular",','P: "SpecularFactor", "Number", "", "A",0.5'+"`n"+'P: "Specular",')
$null=Test-PhongWeight ExplicitWeight $explicit @(.4,.25,.125)
$null=Test-PhongWeight ExplicitUnitWeight ($explicit.Replace('"A",0.5'+"`n",'"A",1'+"`n")) $rawPhong
$connection='C: "OP",4,3,"DiffuseColor"'
$mapped=$phong.Replace($connection,$connection+"`n"+'    C: "OP",4,3,"SpecularColor"')
$doc=Test-PhongWeight MappedSpecular $mapped $rawPhong
Test-SourceTexture MappedSpecular $doc $doc.materials[0].extensions.KHR_materials_pbrSpecularGlossiness.specularGlossinessTexture Uniform
# Matching the rest color is insufficient when the authored RGB is keyed.
$keyed=$phong.Replace('    Texture: 4,',@'
    AnimationStack: 10, "AnimStack::Glint", "" {
        Properties70: {
            P: "LocalStart", "KTime", "Time", "",0
            P: "LocalStop", "KTime", "Time", "",46186158000
        }
    }
    AnimationLayer: 11, "AnimLayer::Pass", "" {}
    AnimationCurveNode: 12, "AnimCurveNode::SpecularColor", "" {
        Properties70: {
            P: "d|X", "Number", "", "A",0.8
            P: "d|Y", "Number", "", "A",0.5
            P: "d|Z", "Number", "", "A",0.25
        }
    }
    AnimationCurve: 13, "AnimCurve::", "" {
        Default: 0.8
        KeyVer: 4008
        KeyTime: *2 { a: 0,46186158000 }
        KeyValueFloat: *2 { a: 0.8,0.3 }
        KeyAttrFlags: *1 { a: 4 }
        KeyAttrDataFloat: *4 { a: 0,0,0,0 }
        KeyAttrRefCount: *1 { a: 2 }
    }
    Texture: 4,
'@).Replace($connection,@'
C: "OP",4,3,"DiffuseColor"
    C: "OO",11,10
    C: "OO",12,11
    C: "OP",12,3,"SpecularColor"
    C: "OP",13,12,"d|X"
'@)
$doc=Test-PhongWeight AnimatedSpecular $keyed $rawPhong
if ('/materials/0/extensions/KHR_materials_pbrSpecularGlossiness/specularFactor' -cnotin
    $doc.animations[0].channels.target.extensions.KHR_animation_pointer.pointer) {
    throw 'The animated specular tint lost its material channel.'
}
Write-Output 'Verified legacy Phong specular weights, conflicts, texture and animation precedence.'

# A quoted hash belongs to the material label. A literal percent
# escape in another label must not alias it in the reader.
[IO.File]::WriteAllText("$root/Labels #4.mtl",@'
newmtl "Ink #1"
Kd 0.25 0 0
map_Kd Detail.png
newmtl "Ink #2"
Kd 0.5 0 0
map_Kd Top.png
newmtl Ink %232
Kd 0.75 0 0
map_Kd Bottom.png
'@)
$doc=Test-SurfaceFile Labels obj @'
mtllib "Labels #4.mtl"
v 0 0 0
v 1 0 0
v 0 1 0
vt 0 0
vt 1 0
vt 0 1
usemtl "Ink #1"
f 1/1 2/2 3/3
usemtl "Ink #2"
f 1/1 2/2 3/3
usemtl Ink %232
f 1/1 2/2 3/3
'@ 5
if ($doc.materials.Count -ne 3 -or $doc.meshes[0].primitives.Count -ne 3) {throw 'OBJ material labels collided.'}
foreach ($i in 0..2) {
    $material=$doc.materials[$doc.meshes[0].primitives[$i].material]
    if ($material.name -cne @('Ink #1','Ink #2','Ink %232')[$i] -or
        $material.pbrMetallicRoughness.baseColorFactor[0] -ne .25*($i+1)) {
        throw 'OBJ label or diffuse factor changed.'
    }
    Test-SourceTexture Labels $doc $material.pbrMetallicRoughness.baseColorTexture (@('Detail','Top','Bottom')[$i])
}
$doc=Test-SurfaceObj Woven @'
Kd 0.125 0.5 0.75
Ni 1
Ks 0.25 0.5 0.75
map_Ks Top.png
Pr 0.375
map_Pr -mm 0 0.5 Bottom.png
map_Ns Detail.png
Ps 0.25
map_Ps -s +2 +3 -o +0.125 -0.5 Bottom.png
aniso 0.75
anisor 0.25
map_aniso -imfchan b -clamp on -s 0.25 4 Detail.png
Pc 0.5
map_Pcr -imfchan m Top.png
Tr 0.625
map_Tr -imfchan g Bottom.png
'@ 5
$m=$doc.materials[0]
$e=$m.extensions
$x=$e.COSMIC_material_maps
$a=$e.KHR_materials_anisotropy
$s=$e.KHR_materials_sheen
if ($e.PSObject.Properties.Name -contains 'KHR_materials_pbrSpecularGlossiness' -or
    !$x.absoluteSpecular -or ($e.KHR_materials_specular.specularColorFactor -join ' ') -ne '0.25 0.5 0.75' -or
    $e.KHR_materials_ior.ior -ne 1 -or $x.roughnessTexture.scale -ne .375 -or
    $x.adjustments.roughnessTexture.gain -ne .5 -or $x.adjustments.roughnessTexture.bias -ne 0 -or
    $x.PSObject.Properties.Name -contains 'shininessTexture' -or $x.opacityTexture.scale -ne .625 -or
    !$x.opacityTexture.complement -or $x.opacityTexture.channel -cne 'g' -or
    $x.channels.clearcoatRoughnessTexture.channel -cne 'a' -or $x.channels.anisotropyTexture.channel -cne 'b' -or
    $a.anisotropyStrength -ne .75 -or [Math]::Abs($a.anisotropyRotation-[Math]::PI/2) -gt 1e-6 -or
    ($s.sheenColorFactor -join ' ') -ne '0.25 0.25 0.25' -or
    $s.sheenColorTexture.texCoord -ne 1 -or $a.anisotropyTexture.texCoord -ne 2) {
    throw 'Changed Wavefront reflectance, roughness, cloth, opacity or map channels.'
}
$wrap=$doc.samplers[$doc.textures[$a.anisotropyTexture.index].sampler]
if ($wrap.wrapS -ne 33071 -or $wrap.wrapT -ne 33071) {throw 'Lost anisotropy edge settings.'}
Test-SourceTexture Woven $doc $s.sheenColorTexture Bottom
Test-SourceTexture Woven $doc $a.anisotropyTexture Detail
Test-SourceTexture Woven $doc $e.KHR_materials_specular.specularColorTexture Top
# Corrupt metadata must not turn an absent, color or unrelated input
# into a scalar map. Keep each negative case independent of the others.
foreach ($change in @(
    {$settings.adjustments | Add-Member transmissionTexture @{bias=.5;gain=.5}},
    {$settings.adjustments.roughnessTexture.gain='bad'},
    {$settings | Add-Member halo 1.5},
    {$settings | Add-Member linearColorFactor @(1,2)},
    {$settings | Add-Member linearColorFactor @(1,-.25,2)},
    {$settings | Add-Member linearColorFactor @(1,65505,2)},
    {$controls.anisotropyTexture.channel='x'},
    {$controls.anisotropyTexture | Add-Member complement $true},
    {$controls | Add-Member occlusionTexture @{channel='r'}},
    {$controls | Add-Member transmissionTexture @{channel='r'}},
    {$controls | Add-Member specularColorTexture @{channel='b'}},
    {$settings.opacityTexture | Add-Member invert $true},
    {$extensions.KHR_materials_specular.specularColorFactor[0]=-0.25},
    {$extensions.KHR_materials_specular.specularColorFactor[0]=65505},
    {$extensions.PSObject.Properties.Remove('KHR_materials_specular')}
)) {
    $damaged=Get-Content -LiteralPath "$root/Woven/Source.gltf" -Raw | ConvertFrom-Json
    $extensions=$damaged.materials[0].extensions
    $settings=$extensions.COSMIC_material_maps
    $controls=$settings.channels
    & $change
    $source="$root/Woven/Rejected.gltf"
    [IO.File]::WriteAllText($source,($damaged | ConvertTo-Json -Depth 30))
    $log=& $Importer create $source "$root/Rejected" --size 64 --density 0 2>&1
    if (!$LASTEXITCODE -or (Test-Path -LiteralPath "$root/Rejected")) {
        throw "Published invalid surface controls. $change $log"
    }
}
# A bright authored multiplier can produce a modest F0 with a dark map.
$doc=Test-SurfaceObj Reflectance @'
Kd 0.125 0.25 0.5
Ks 2.5 4 0.5
Pr 0.625
map_Ks -mm 0 0.125 Detail.png
'@ 3
$e=$doc.materials[0].extensions
if (!$e.COSMIC_material_maps.absoluteSpecular -or
    ($e.KHR_materials_specular.specularColorFactor -join ' ') -ne '2.5 4 0.5' -or
    $e.COSMIC_material_maps.adjustments.specularColorTexture.gain -ne .125 -or
    $doc.materials[0].pbrMetallicRoughness.roughnessFactor -ne .625) {
    throw 'Clipped the authored specular multiplier before applying its map.'
}
Test-SourceTexture Reflectance $doc $e.KHR_materials_specular.specularColorTexture Detail
# Retain independent transforms and transfer functions when a single
# image feeds both the diffuse color and scalar sheen.
$doc=Test-SurfaceObj SheenMask @'
Kd 0.25 0.5 0.75
map_Kd Detail.png
Ps 0.75
map_Ps -s 2 4 -imfchan M -mm 0.75 -0.5 Detail.png
'@ 3
$m=$doc.materials[0]
$e=$m.extensions
$x=$e.COSMIC_material_maps
$s=$e.KHR_materials_sheen.sheenColorTexture
if ($x.channels.sheenColorTexture.channel -cne 'a' -or !$s.texCoord -or
    $x.adjustments.sheenColorTexture.bias -ne .75 -or $x.adjustments.sheenColorTexture.gain -ne -.5) {
    throw 'Lost the sheen mask channel, signed adjustment or independent coordinates.'
}
Test-SourceTexture SheenMask $doc $m.pbrMetallicRoughness.baseColorTexture Detail
Test-SourceTexture SheenMask $doc $s Detail
# Coordinates obtained by applying the D65 sRGB primary matrix to the
# reference linear RGB triples. Compare after conversion and recooking.
$doc=Test-SurfaceObj Tristimulus @'
Kd XYZ 0.4172504608098046 0.4648883273723058 0.7773292087634563
Ks xyz 0.3181515830291785 0.2941357120477859 0.1582806233376600
Ke xyz 3.698965263282105 3.863491249699914 8.119697974606972
'@ 2
$m=$doc.materials[0]
if (($m.pbrMetallicRoughness.baseColorFactor -join ' ') -ne '0.25 0.5 0.75 1' -or
    ($m.extensions.KHR_materials_pbrSpecularGlossiness.specularFactor -join ' ') -ne '0.5 0.25 0.125' -or
    ($m.emissiveFactor -join ' ') -ne '0.25 0.5 1' -or $m.extensions.KHR_materials_emissive_strength.emissiveStrength -ne 8) {
    throw 'Lost the Wavefront XYZ color basis or HDR intensity.'
}
$doc=Test-SurfaceObj EqualEnergy 'Kd xyz +0.5' 2
$rgb=$doc.materials[0].pbrMetallicRoughness.baseColorFactor
if ([math]::Abs($rgb[0]-.602488002) -gt .0000001 -or [math]::Abs($rgb[1]-.474139461) -gt .0000001 -or
    [math]::Abs($rgb[2]-.454312318) -gt .0000001) {throw 'Single-component XYZ should replicate the tristimulus value.'}
# Wavefront ambient occlusion uses red by default. Explicit channel
# choices belong to the sampler and must leave the image untouched.
foreach ($selection in @('r','g','b','m','l')) {
    $channel=if ($selection -eq 'm') {'a'} else {$selection}
    $name="Occlusion$channel"
    $doc=Test-SurfaceObj $name @"
Kd .5 .5 .5
map_Kd Uniform.png
Ke 1 1 1
map_Ke -clamp on Uniform.png
map_AO -s 2 3 -clamp on -mm .125 .75 -imfchan $selection Uniform.png
"@ 3
    $m=$doc.materials[0]
    $x=$m.extensions.COSMIC_material_maps
    if ($x.channels.occlusionTexture.channel -cne $channel -or
        $x.adjustments.occlusionTexture.bias -ne .125 -or $x.adjustments.occlusionTexture.gain -ne .75 -or
        $m.occlusionTexture.texCoord -ne 1) {throw "Changed ambient occlusion channel $selection."}
    Test-SourceTexture $name $doc $m.occlusionTexture Uniform
    Test-SourceTexture $name $doc $m.emissiveTexture Uniform
}
# Different bindings of the same high-precision image must retain
# different bias and gain. Dissolve multiplies the independent map.
$doc=Test-SurfaceObj Rim @'
d -halo +0.375
Kd 0.125 0.5 0.75
map_Kd -mm 0.125 0.625 Detail.png
map_d -mm 0.5 -0.375 -imfchan b Detail.png
map_Pr -mm 0.1 0.65 Detail.png
map_Pm -mm 0.5 0.25 Detail.png
map_Ks -mm 0.125 0.75 Detail.png
map_Ke -mm 0.25 0.5 Detail.png
'@ 3
$m=$doc.materials[0]
$x=$m.extensions.COSMIC_material_maps
$g=$x.adjustments
if ($m.alphaMode -cne 'BLEND' -or $x.halo -ne .375 -or $x.opacityTexture.channel -cne 'b' -or
    $x.opacityTexture.PSObject.Properties.Name -contains 'scale' -or
    $g.baseColorTexture.bias -ne .125 -or $g.baseColorTexture.gain -ne .625 -or
    $g.surfaceTexture.bias -ne .125 -or $g.surfaceTexture.gain -ne .75 -or
    $g.opacityTexture.bias -ne .5 -or $g.opacityTexture.gain -ne -.375 -or
    [Math]::Abs($g.roughnessTexture.bias-.1) -gt 1e-6 -or
    [Math]::Abs($g.roughnessTexture.gain-.65) -gt 1e-6 -or
    $g.metallicTexture.bias -ne .5 -or $g.metallicTexture.gain -ne .25 -or
    $g.emissiveTexture.bias -ne .25 -or $g.emissiveTexture.gain -ne .5) {
    throw 'The angular dissolve or independent Wavefront map adjustments were lost.'
}
Test-SourceTexture Rim $doc $x.opacityTexture Detail
Test-SourceTexture Rim $doc $x.roughnessTexture Detail
$doc=Test-SurfaceObj Frost "illum 0`nd -halo 0" 2
if ($doc.materials[0].extensions.COSMIC_material_maps.halo -ne 0 -or
    $doc.materials[0].pbrMetallicRoughness.baseColorFactor[3] -ne 1) {
    throw 'A textureless halo became invisible at every viewing angle.'
}
# Wavefront diffuse values may exceed one. The standard fallback retains
# chromaticity and opacity while the required extension carries linear RGB.
foreach ($name in 'Bright','Spark','Flare') {
    $material="Kd 4 .125 2.25`nd .625"
    $count=2
    if ($name -eq 'Spark') {$material+="`nKs .5 .25 .125"}
    if ($name -eq 'Flare') {$material+="`nillum 0"}
    else {$material+="`nmap_Kd Detail.png";$count=3}
    $doc=Test-SurfaceObj $name $material $count
    $m=$doc.materials[0]
    $factors=$m.extensions.COSMIC_material_maps.linearColorFactor
    if (($factors -join ' ') -ne '4 0.125 2.25' -or
        ($m.pbrMetallicRoughness.baseColorFactor -join ' ') -ne '1 0.03125 0.5625 0.625' -or
        $doc.extensionsRequired -cnotcontains 'COSMIC_material_maps') {throw "Changed HDR diffuse on $name."}
    if ($name -eq 'Spark' -and
        ($m.extensions.KHR_materials_pbrSpecularGlossiness.diffuseFactor -join ' ') -ne '1 0.03125 0.5625 0.625') {
        throw 'Changed the specular-glossiness fallback.'
    }
    if ($name -ne 'Flare') {Test-SourceTexture $name $doc $m.pbrMetallicRoughness.baseColorTexture Detail}
}
# Preserve path spelling when option and selector case vary, including
# continuation of a texture transform across physical lines.
$doc=Test-SurfaceObj Options @'
KD +.125 +.25 +.5
TR +0.125
MAP_KD -CLAMP ON -S +2 +3 \
       -O .2 -.25 Bottom.png
MAP_TR -IMFCHAN G Top.png
'@ 4
$m=$doc.materials[0]
$binding=$m.pbrMetallicRoughness.baseColorTexture
$sampler=$doc.samplers[$doc.textures[$binding.index].sampler]
$mask=$m.extensions.COSMIC_material_maps.opacityTexture
if (($m.pbrMetallicRoughness.baseColorFactor -join ' ') -ne '0.125 0.25 0.5 1' -or
    $sampler.wrapS -ne 33071 -or $sampler.wrapT -ne 33071 -or
    $mask.channel -cne 'g' -or !$mask.complement -or $mask.scale -ne .125 -or $mask.texCoord -ne 1) {
    throw 'Changed Wavefront map options, continuation or case-independent channel selection.'
}
Test-SourceTexture Options $doc $binding Bottom
Test-SourceTexture Options $doc $mask Top
$doc=Test-SurfaceObj MatteReuse @'
Kd 1 1 1
D .625
map_Kd Top.png
map_d -imfchan M Top.png
'@ 3
$m=$doc.materials[0]
if ($m.pbrMetallicRoughness.baseColorFactor[3] -ne .625 -or $m.alphaMode -cne 'BLEND' -or
    $m.PSObject.Properties.Name -contains 'extensions') {throw 'Diffuse alpha was applied more than once.'}
$doc=Test-SurfaceObj SeparateMatte @'
Kd 1 1 1
d .625
map_Kd Top.png
map_d -imfchan m -clamp on -o .25 Top.png
'@ 3
$m=$doc.materials[0]
$mask=$m.extensions.COSMIC_material_maps.opacityTexture
if ($mask.channel -cne 'a' -or $mask.scale -ne .625 -or $mask.texCoord -ne 1 -or
    $doc.samplers[$doc.textures[$mask.index].sampler].wrapS -ne 33071) {
    throw 'A separately sampled matte was folded into the diffuse alpha.'
}
$doc=Test-SurfaceObj Flat "illum 0`nMAP_KD Bottom.png" 3
if ($doc.extensionsRequired -cnotcontains 'KHR_materials_unlit') {throw 'Wavefront illumination model 0 acquired lighting.'}
Test-SourceTexture Flat $doc $doc.materials[0].pbrMetallicRoughness.baseColorTexture Bottom

# Illumination 6 and 7 keep separate Kd, Ks and Tf. A material that
# merely declares an unused filter must retain the file and remain solid.
$doc=Test-SurfaceObj Prismatic @'
illum 7
Kd .125 .375 .875
Ks .04 .08 .12
map_Kd Bottom.png
Tf .375 .5 .625
map_Tf -clamp on -mm .125 .75 -s 2 3 -o .5 .125 Detail.png
Ni 1.65
map_Ni -imfchan g -mm 1 -.5 -s 3 2 -o .625 .25 Top.png
Pr .375
'@ 5
$e=$doc.materials[0].extensions
$program=$e.COSMIC_material_maps.expressions
$dye=$program.transmissionFilterTexture[0]
$index=$program.iorTexture[0]
$r=$e.COSMIC_material_maps.refraction
if ($e.KHR_materials_transmission.transmissionFactor -ne 1 -or $e.KHR_materials_ior.ior -ne 1.65 -or
    $r.mode -ne 3 -or ($r.filter -join ' ') -ne '0.375 0.5 0.625' -or
    $r.iorChannel -cne 'g' -or $r.iorBias -ne 1 -or $r.iorGain -ne -.5 -or
    $r.filterBias -ne .125 -or $r.filterGain -ne .75 -or $r.PSObject.Properties['filterChannel'] -or
    $dye.texCoord -eq $index.texCoord -or $doc.samplers[$doc.textures[$dye.index].sampler].wrapS -ne 33071) {
    throw 'Refractive glass changed its authored inputs, transfer functions or independent UV layouts.'
}
Test-SourceTexture Prismatic $doc $dye Detail
Test-SourceTexture Prismatic $doc $index Top
Test-SourceTexture Prismatic $doc $e.KHR_materials_pbrSpecularGlossiness.diffuseTexture Bottom
$doc=Test-SurfaceObj HighFilter @'
illum 6
Tf 64 128 256
map_Tf -mm 1e38 3e38 Detail.png
'@ 3
$controls=$doc.materials[0].extensions.COSMIC_material_maps
if ([single]$controls.refraction.filterBias -ne [single]1e38 -or
    [single]$controls.refraction.filterGain -ne [single]3e38 -or
    ($controls.refraction.filter -join ' ') -ne '64 128 256') {
    throw 'GPU control normalization changed the authored transmission metadata.'
}
Test-SourceTexture HighFilter $doc $controls.expressions.transmissionFilterTexture[0] Detail
$doc=Test-SurfaceObj FilterMatte @'
illum 6
Tf .625
map_Tf -imfchan m -mm 1 -.875 Detail.png
map_Ni Top.png
'@ 4
$e=$doc.materials[0].extensions
$r=$e.COSMIC_material_maps.refraction
if ($r.mode -ne 2 -or ($r.filter -join ' ') -ne '0.625 0.625 0.625' -or
    $r.filterChannel -cne 'a' -or $r.filterBias -ne 1 -or $r.filterGain -ne -.875 -or
    $e.KHR_materials_ior.ior -ne 1 -or $r.iorChannel -cne 'r') {
    throw 'A monochrome transmission filter or standalone index map changed.'
}
$doc=Test-SurfaceObj GlassD65 "illum 6`nNi 1.42`nTf xyz .4 .375 .6" 2
$settings=$doc.materials[0].extensions.COSMIC_material_maps
$dye=$settings.refraction.filter
if ($settings.PSObject.Properties['expressions'] -or $settings.refraction.mode -ne 2 -or
    [Math]::Abs($dye[0]-.4207028) -gt .000001 -or [Math]::Abs($dye[1]-.3407234) -gt .000001 -or
    [Math]::Abs($dye[2]-.5799436) -gt .000001) {
    throw 'A constant D65 filter required a synthetic image or lost precision.'
}
$doc=Test-SurfaceObj DormantFilter "illum 2`nNi 1.4`nTf .75`nmap_Tf Detail.png" 3
$e=$doc.materials[0].extensions
if ($e.PSObject.Properties['KHR_materials_transmission'] -or $e.PSObject.Properties['COSMIC_material_maps']) {
    throw 'An unused filter made a solid material transparent.'
}

# Extend the generated ASCII FBX model with the shader's class IDs
# and native parameter names. No external exporter or test assets needed.
function Test-FbxShader([string]$name,[string]$fields,[System.Collections.IDictionary]$maps) {
    $text=$panel.Substring(0,$panel.IndexOf('    Material: 3,')) + @"
    Material: 3, "Material::Glaze", "" {
        Version: 102
        ShadingModel: "unknown"
        Properties70: {
$fields
        }
    }

"@
    $links=$panel.Substring($panel.IndexOf('Connections:'))
    $links=$links.Substring(0,$links.IndexOf('    C: "OP"'))
    $id=4
    foreach ($key in $maps.Keys) {
        $leaf=$maps[$key]
        $text+=@"
    Texture: $id, "Texture::Layer$id", "" {
        Type: "TextureVideoClip"
        FileName: "$leaf.png"
        RelativeFilename: "$leaf.png"
    }

"@
        $links+='    C: "OP",'+$id+',3,"'+$key+'"'+"`n"
        ++$id
    }
    Test-SurfaceFile $name fbx ($text+"}`n"+$links+"}`n") (1+@($maps.Values | Sort-Object -Unique).Count)
}

$doc=Test-FbxShader OpticalGlass @'
P: "3dsMax|ClassIDa","int","","A",4048887347
P: "3dsMax|ClassIDb","int","","A",939201335
P: "3dsMax|Parameters|base_color","Color","","A",0.125,0.5,0.75
P: "3dsMax|Parameters|specular_ior","double","","A",1.625
P: "3dsMax|Parameters|transmission_weight","double","","A",0.875
P: "3dsMax|Parameters|transmission_color","Color","","A",0.25,0.375,0.625
'@ ([ordered]@{
    '3dsMax|Parameters|base_color_map'='Bottom'
    '3dsMax|Parameters|specular_ior_map'='Detail'
    '3dsMax|Parameters|transmission_color_map'='Top'
    '3dsMax|Parameters|transmission_weight_map'='Detail'
})
$e=$doc.materials[0].extensions
$r=$e.COSMIC_material_maps.refraction
$program=$e.COSMIC_material_maps.expressions
if ($r.mode -ne 1 -or ($r.filter -join ' ') -ne '0.25 0.375 0.625' -or
    $e.KHR_materials_transmission.transmissionFactor -ne .875 -or $e.KHR_materials_ior.ior -ne 1.625) {
    throw 'FBX transmission color, weight and optical density did not remain independent.'
}
Test-SourceTexture OpticalGlass $doc $program.iorTexture[0] Detail
Test-SourceTexture OpticalGlass $doc $program.transmissionFilterTexture[0] Top
Test-SourceTexture OpticalGlass $doc $e.KHR_materials_transmission.transmissionTexture Detail
Test-SourceTexture OpticalGlass $doc $doc.materials[0].pbrMetallicRoughness.baseColorTexture Bottom

$doc=Test-FbxShader Ceramic @'
P: "3dsMax|ClassIDa","int","","A",4048887347
P: "3dsMax|ClassIDb","int","","A",939201335
P: "3dsMax|Parameters|base_color","Color","","A",0.125,0.5,0.75
P: "3dsMax|Parameters|specular_weight","double","","A",0.5
P: "3dsMax|Parameters|specular_color","Color","","A",0.875,0.75,0.25
P: "3dsMax|Parameters|specular_roughness_anisotropy","double","","A",0.375
P: "3dsMax|Parameters|fuzz_weight","double","","A",0.25
P: "3dsMax|Parameters|fuzz_color","Color","","A",1,0.5,0.25
P: "3dsMax|Parameters|fuzz_roughness","double","","A",0.75
P: "3dsMax|Parameters|thin_film_weight","double","","A",0.625
P: "3dsMax|Parameters|thin_film_thickness","double","","A",0.375
P: "3dsMax|Parameters|thin_film_ior","double","","A",1.25
'@ ([ordered]@{
    '3dsMax|Parameters|base_color_map'='Bottom'
    '3dsMax|Parameters|specular_weight_map'='Detail'
    '3dsMax|Parameters|specular_color_map'='Top'
    '3dsMax|Parameters|fuzz_color_map'='Top'
    '3dsMax|Parameters|fuzz_roughness_map'='Bottom'
    '3dsMax|Parameters|thin_film_thickness_map'='Detail'
})
$e=$doc.materials[0].extensions
$s=$e.KHR_materials_sheen
$i=$e.KHR_materials_iridescence
$r=$e.KHR_materials_specular
$c=$e.COSMIC_material_maps.channels
if (($s.sheenColorFactor -join ' ') -ne '0.25 0.125 0.0625' -or $s.sheenRoughnessFactor -ne .75 -or
    $i.iridescenceFactor -ne .625 -or $i.iridescenceIor -ne 1.25 -or
    $i.iridescenceThicknessMinimum -ne 0 -or $i.iridescenceThicknessMaximum -ne 375 -or
    $e.KHR_materials_anisotropy.anisotropyStrength -ne .375 -or
    $r.specularFactor -ne .5 -or ($r.specularColorFactor -join ' ') -ne '0.875 0.75 0.25' -or
    $c.specularTexture.channel -cne 'r' -or $c.sheenRoughnessTexture.channel -cne 'r' -or
    $c.iridescenceThicknessTexture.channel -cne 'r') {throw 'OpenPBR optical properties changed.'}
Test-SourceTexture Ceramic $doc $r.specularColorTexture Top
Test-SourceTexture Ceramic $doc $r.specularTexture Detail
Test-SourceTexture Ceramic $doc $s.sheenColorTexture Top
Test-SourceTexture Ceramic $doc $s.sheenRoughnessTexture Bottom
Test-SourceTexture Ceramic $doc $i.iridescenceThicknessTexture Detail

$doc=Test-FbxShader Polished @'
P: "3dsMax|ClassIDa","int","","A",1030429932
P: "3dsMax|ClassIDb","int","","A",3735928833
P: "3dsMax|Parameters|roughness","double","","A",0.875
P: "3dsMax|Parameters|roughness_inv","int","","A",1
P: "3dsMax|Parameters|coat","double","","A",0.625
P: "3dsMax|Parameters|coat_roughness","double","","A",0.375
P: "3dsMax|Parameters|coat_roughness_inv","int","","A",1
'@ ([ordered]@{
    '3dsMax|Parameters|roughness_map'='Top'
    '3dsMax|Parameters|coat_roughness_map'='Detail'
})
$e=$doc.materials[0].extensions
$x=$e.COSMIC_material_maps
$c=$e.KHR_materials_clearcoat
if ($x.roughnessTexture.scale -ne .875 -or !$x.roughnessTexture.complement -or
    !$x.channels.clearcoatRoughnessTexture.complement -or $c.clearcoatRoughnessFactor -ne .375) {
    throw 'Physical material lost or inverted a glossiness input before applying its multiplier.'
}
Test-SourceTexture Polished $doc $x.roughnessTexture Top
Test-SourceTexture Polished $doc $c.clearcoatRoughnessTexture Detail

$doc=Test-FbxShader Paper @'
P: "3dsMax|ClassIDa","int","","A",943849874
P: "3dsMax|ClassIDb","int","","A",1174294043
P: "3dsMax|main|DoubleSided","int","","A",1
P: "3dsMax|extension|enableClearCoat","int","","A",0
P: "3dsMax|extension|clearcoat","double","","A",0.75
P: "3dsMax|extension|unlit","int","","A",1
'@ ([ordered]@{'3dsMax|main|baseColorMap'='Bottom'})
if (!$doc.materials[0].doubleSided -or $doc.extensionsRequired -cnotcontains 'KHR_materials_unlit' -or
    $doc.extensionsUsed -ccontains 'KHR_materials_clearcoat') {throw 'FBX ignored explicit surface switches.'}

$doc=Test-SurfaceObj Angle @'
Kd .4 .125 .25
aniso .8
anisor .375
map_anisor -imfchan b -mm .5 -.25 -clamp on -s 2 .5 Detail.png
'@ 3
$settings=$doc.materials[0].extensions.COSMIC_material_maps
$angle=$settings.expressions.anisotropyRotationTexture
if ($angle.Count -ne 1 -or $settings.rotation.channel -cne 'b' -or
    $settings.rotation.scale -ne .375 -or $settings.rotation.bias -ne .5 -or $settings.rotation.gain -ne -.25 -or
    $doc.materials[0].extensions.KHR_materials_anisotropy.anisotropyRotation -ne 0) {
    throw 'The anisotropy angle was duplicated or lost its selector, multiplier or signed adjustment.'
}
Test-SourceTexture Angle $doc $angle[0] Detail
$view=$doc.textures[$angle[0].index]
if ($doc.samplers[$view.sampler].wrapS -ne 33071) {throw 'Angle map lost its sampler.'}

function Test-FbxLayers([string]$name,[int]$mode,[double]$weight,[string]$leaf,[int]$files) {
    $invariant=$weight.ToString([Globalization.CultureInfo]::InvariantCulture)
    $extra=@"
    Texture: 5, "Texture::Upper", "" {
        Type: "TextureVideoClip"
        FileName: "$leaf.png"
        RelativeFilename: "$leaf.png"
    }
    LayeredTexture: 6, "LayeredTexture::Paint", "" {
        Version: 100
        BlendModes: *2 {
            a: 5,$mode
        }
        Alphas: *2 {
            a: 1,$invariant
        }
    }
"@
    $text=$panel.Replace('Maps/Original shade.png','Bottom.png')
    $text=$text.Insert($text.LastIndexOf('}',$text.IndexOf('Connections:')),$extra+"`n")
    $text=$text.Replace('    C: "OP",4,3,"DiffuseColor"',@'
    C: "OO",4,6
    C: "OO",5,6
    C: "OP",6,3,"DiffuseColor"
'@)
    Test-SurfaceFile $name fbx $text $files
}
$doc=Test-FbxLayers Replaced 5 1 Detail 3
Test-SourceTexture Replaced $doc $doc.materials[0].pbrMetallicRoughness.baseColorTexture Detail
$doc=Test-FbxLayers Hidden 5 0 Top 3
Test-SourceTexture Hidden $doc $doc.materials[0].pbrMetallicRoughness.baseColorTexture Bottom
$doc=Test-FbxLayers Unavailable 5 0 Missing 2
Test-SourceTexture Unavailable $doc $doc.materials[0].pbrMetallicRoughness.baseColorTexture Bottom
Test-FbxLayers Broken 4 1 Missing 0
$emptyPath=[IO.File]::ReadAllText("$root/Unavailable.fbx").Replace('Missing.png','')
$doc=Test-SurfaceFile EmptyDormant fbx $emptyPath 2
Test-SourceTexture EmptyDormant $doc $doc.materials[0].pbrMetallicRoughness.baseColorTexture Bottom
$emptyPath=[IO.File]::ReadAllText("$root/Broken.fbx").Replace('Missing.png','')
Test-SurfaceFile EmptyActive fbx $emptyPath 0
# Some FBX exporters put the linked image path only on the Video.
$video=[IO.File]::ReadAllText("$root/Replaced.fbx").Replace('Detail.png','')
$clip=@'
    Video: 8, "Video::Leaf", "Clip" {
        Type: "Clip"
        FileName: "Detail.png"
        RelativeFilename: "Detail.png"
    }
'@
$video=$video.Insert($video.LastIndexOf('}',$video.IndexOf('Connections:')),$clip+"`n")
$video=$video.Replace('    C: "OO",5,6','    C: "OO",8,5'+"`n"+'    C: "OO",5,6')
$doc=Test-SurfaceFile LinkedVideo fbx $video 3
Test-SourceTexture LinkedVideo $doc $doc.materials[0].pbrMetallicRoughness.baseColorTexture Detail
Test-SurfaceFile UnsafeVideo fbx ($video.Replace('Detail.png','../OutsideSource.png')) 0
$stale=$video.Replace('FileName: ""','FileName: "Stale.png"').Replace('RelativeFilename: ""','RelativeFilename: "Stale.png"')
$doc=Test-SurfaceFile StaleTexture fbx $stale 3
Test-SourceTexture StaleTexture $doc $doc.materials[0].pbrMetallicRoughness.baseColorTexture Detail
Test-SurfaceFile ConflictingVideo fbx ($stale.Replace('Stale.png','Top.png')) 0
Test-SurfaceFile UnsafeLinkedVideo fbx ($stale.Replace('Stale.png','Top.png').Replace('Detail.png','../Outside.png')) 0
# A relocated archive can retain only the original absolute path. Match
# explicit trailing directories under the source, without a basename guess.
$null=[IO.Directory]::CreateDirectory("$root/Media/Maps")
[IO.File]::Copy("$root/Detail.png","$root/Media/Maps/Leaf.png")
$relocated=$panel.Replace('RelativeFilename: "Maps/Original shade.png"','RelativeFilename: ""').Replace(
    'Maps/Original shade.png','C:\Artist\Original\Media\Maps\Leaf.png')
$doc=Test-SurfaceFile RelocatedMedia fbx $relocated 2
Test-SourceTexture RelocatedMedia $doc $doc.materials[0].pbrMetallicRoughness.baseColorTexture Detail
[IO.File]::Copy("$root/Top.png","$root/Leaf.png")
Test-SurfaceFile AmbiguousMedia fbx $relocated 0
# Missing inactive leaves are optional. Traversal and non-files still
# fail, and unsupported inactive content remains byte-exact in the archive.
Test-FbxLayers UnsafeDormant 5 0 '../OutsideSource' 0
[void][IO.Directory]::CreateDirectory("$root/NotAnImage.png")
Test-FbxLayers DormantDirectory 5 0 NotAnImage 0
[IO.File]::WriteAllText("$root/OtherFormat.png",'Unsupported inactive image data.')
$doc=Test-FbxLayers UnsupportedDormant 5 0 OtherFormat 3
Test-SourceTexture UnsupportedDormant $doc $doc.materials[0].pbrMetallicRoughness.baseColorTexture Bottom
Test-FbxLayers UnsupportedActive 5 1 OtherFormat 0

function Test-LayerProgram([string]$name,$doc,[string]$first,[string]$second,[int]$blend,[double]$weight) {
    $material=$doc.materials[0]
    $base=$material.pbrMetallicRoughness.baseColorTexture
    $program=$material.extensions.COSMIC_material_maps.expressions.baseColorTexture
    if ($program.Count -ne 3 -or !$program[0].primary -or $program[2].blend -ne $blend -or
        ($weight -ne 1 -and $program[2].opacity -ne $weight) -or
        $doc.extensionsRequired -cnotcontains 'COSMIC_material_maps') {throw "Lost blend order or opacity in $name."}
    Test-SourceTexture $name $doc $base $first
    Test-SourceTexture $name $doc $program[1] $second
    if ($doc.images.Count -ne 2) {throw "Unexpected generated raster in $name."}
}
# The C++ texturePrograms test also evaluates these four operations
# numerically against an independent linear-light source-over calculation.
# Overlay is the highest valid enum. A truncated ufbx range used to
# silently change it to Replace before the importer saw the texture.
foreach ($mode in 2,4,12,22,30) {
    $name="Alpha$mode"
    $doc=Test-FbxLayers $name $mode .75 Top 3
    Test-LayerProgram $name $doc Bottom Top ($mode+1) .75
    if ($doc.materials[0].PSObject.Properties.Name -contains "alphaMode") {
        throw 'The opaque backdrop acquired partial coverage.'
    }
}
function Set-SurfaceDomain([string]$text,[string]$layer,[string]$properties) {
    $label='"Texture::'+$layer+'", "" {'
    $text.Replace($label,$label+"`n        Properties70: {`n"+$properties+"`n        }`n")
}
function Test-LayerDomain([string]$name,[string]$text,[string]$reference) {
    $doc=Test-SurfaceFile $name fbx $text 3
    $other=Get-Content -LiteralPath "$root/$reference/Source.gltf" -Raw | ConvertFrom-Json
    $material=$doc.materials[0]
    $expected=$other.materials[0]
    $inputs=$material.extensions.COSMIC_material_maps.expressions.baseColorTexture
    $prior=$expected.extensions.COSMIC_material_maps.expressions.baseColorTexture
    $a=@($material.pbrMetallicRoughness.baseColorTexture,$inputs[1])
    $b=@($expected.pbrMetallicRoughness.baseColorTexture,$prior[1])
    foreach ($index in 0..1) {
        $leaf=$doc.images[$doc.textures[$a[$index].index].source].uri
        $original=$other.images[$other.textures[$b[$index].index].source].uri
        if ((Get-FileHash -LiteralPath "$root/$name/$leaf").Hash -ne
            (Get-FileHash -LiteralPath "$root/$reference/$original").Hash) {
            throw "$name changed an original texture under a different UV mapping."
        }
    }
    if ($inputs[2].blend -ne $prior[2].blend -or $inputs[2].opacity -ne $prior[2].opacity) {
        throw "$name changed blend semantics under a different UV mapping."
    }
    return $doc
}
function Get-LayerCoordinates([string]$name,$doc,$binding,[int]$meshIndex=0) {
    $slot=if ($binding.PSObject.Properties.Name -contains 'texCoord') {$binding.texCoord} else {0}
    $attributes=$doc.meshes[$meshIndex].primitives[0].attributes
    $accessor=$doc.accessors[$attributes."TEXCOORD_$slot"]
    $uv=$doc.bufferViews[$accessor.bufferView].byteOffset
    $geometry=[IO.File]::ReadAllBytes("$root/$name/Geometry.bin")
    foreach ($i in 0..2) {
        [pscustomobject]@{U=[BitConverter]::ToSingle($geometry,$uv+8*$i)
                          V=[BitConverter]::ToSingle($geometry,$uv+8*$i+4)}
    }
}
$alpha=[IO.File]::ReadAllText("$root/Alpha4.fbx")
$translated=Set-SurfaceDomain $alpha Upper 'P: "Translation","Vector3D","","A",3,-2,0'
$doc=Test-LayerDomain Periods $translated Alpha4
# The default stream is Paint here. Verify both stack orders and a
# separate UV stream that happens to carry identical corner values.
$primary='P: "UVSet","KString","","","Paint"'
$doc=Test-LayerDomain NamedFirst (Set-SurfaceDomain $alpha Linked $primary) Alpha4
$doc=Test-LayerDomain NamedLast (Set-SurfaceDomain $alpha Upper $primary) Alpha4
$element=@'
        LayerElementUV: 1 {
            Version: 101
            Name: "Ink"
            MappingInformationType: "ByPolygonVertex"
            ReferenceInformationType: "Direct"
            UV: *6 {
                a: 0,0,1,0,0.5,1
            }
        }
'@
$layer=@'
        Layer: 1 {
            Version: 100
            LayerElement:  {
                Type: "LayerElementUV"
                TypedIndex: 1
            }
        }
'@
$paired=$alpha.Insert($alpha.IndexOf('        LayerElementMaterial: 0'),$element+"`n")
$paired=$paired.Insert($paired.LastIndexOf('    }',$paired.IndexOf('    Model: 2')),$layer+"`n")
$paired=Set-SurfaceDomain $paired Upper 'P: "UVSet","KString","","","Ink"'
$doc=Test-LayerDomain MatchingSets $paired Alpha4
$flipped=$paired.Replace($element,$element.Replace('a: 0,0,1,0,0.5,1','a: 1,0,0,0,0.5,1'))
$doc=Test-LayerDomain IndependentSets $flipped Alpha4
$material=$doc.materials[0]
$bottomUV=@(Get-LayerCoordinates IndependentSets $doc $material.pbrMetallicRoughness.baseColorTexture)
$upperUV=@(Get-LayerCoordinates IndependentSets $doc $material.extensions.COSMIC_material_maps.expressions.baseColorTexture[1])
foreach ($i in 0..2) {
    if ($bottomUV[$i].U+$upperUV[$i].U -ne 1 -or $bottomUV[$i].V -ne $upperUV[$i].V) {
        throw 'Independent named layer coordinates no longer reproduce the reflected source.'
    }
}
# A material can be shared by objects that renamed a UV set locally.
# Put the renamed stream on layer 1 so falling back to layer 0 fails.
function Add-UvWitness([string]$text,[int]$index,[string]$primary,[string]$secondary) {
    $from=$text.IndexOf('    Geometry: 1,')
    $until=$text.IndexOf('    Material: 3,')
    if ($text.Contains('    Geometry: 31,')) {$until=$text.IndexOf('    Geometry: 31,')}
    $model=$index+1
    $copy=$text.Substring($from,$until-$from).Replace('Geometry: 1,',"Geometry: $index,").Replace(
        'Model: 2,',"Model: $model,").Replace('Name: "Paint"','Name: "{0}"').Replace('Name: "Ink"','Name: "{1}"').Replace(
        'Name: "{0}"','Name: "'+$primary+'"').Replace('Name: "{1}"','Name: "'+$secondary+'"')
    $text=$text.Insert($text.IndexOf('    Material: 3,'),$copy)
    $text.Insert($text.LastIndexOf('}'),@"
    C: "OO",$index,$model
    C: "OO",$model,0
    C: "OO",3,$model
"@+"`n")
}
$shared=Add-UvWitness $flipped 31 'Paint' 'Other'
$doc=Test-SurfaceFile SharedAlias fbx $shared 3
if ($doc.meshes.Count -ne 2) { throw 'Missing shared UV witness geometry.' }
$upper=$doc.materials[0].extensions.COSMIC_material_maps.expressions.baseColorTexture[1]
$uv=@(Get-LayerCoordinates SharedAlias $doc $upper 1)
foreach ($i in 0..2) {
    if ($uv[$i].U -ne $upperUV[$i].U -or $uv[$i].V -ne $upperUV[$i].V) {
        throw 'A renamed secondary coordinate set was replaced by the primary set.'
    }
}
# Attaching an unused material slot must neither invalidate a real
# witness nor provide evidence for an otherwise unknown mapping.
function Add-UnusedWitness([string]$text) {
    $extra=Add-UvWitness $text 33 'Ink' 'Paint'
    $other=@'
    Material: 41, "Material::Blank", "" {
        Version: 102
        ShadingModel: "phong"
    }
'@
    $extra=$extra.Insert($extra.IndexOf('    Material: 3,'),$other+"`n")
    $extra.Replace('    C: "OO",3,34','    C: "OO",41,34'+"`n"+'    C: "OO",3,34')
}
$doc=Test-SurfaceFile DormantSlot fbx (Add-UnusedWitness $shared) 3
$upper=$doc.materials[0].extensions.COSMIC_material_maps.expressions.baseColorTexture[1]
$uv=@(Get-LayerCoordinates DormantSlot $doc $upper 1)
foreach ($i in 0..2) {
    if ($uv[$i].U -ne $upperUV[$i].U -or $uv[$i].V -ne $upperUV[$i].V) {
        throw 'An unused material slot changed a shared UV binding.'
    }
}
Test-SurfaceFile DormantOnly fbx (Add-UnusedWitness ($flipped.Replace('Name: "Ink"','Name: "Other"'))) 0
Test-SurfaceFile ConflictingAlias fbx (Add-UvWitness $shared 33 'Ink' 'Paint') 0
Test-SurfaceFile NoWitness fbx ($flipped.Replace('Name: "Ink"','Name: "Unrelated"')) 0
$unused=@'
P: "Translation","Vector3D","","A",0.125,-0.5,0
P: "UVSet","KString","","","Unused"
P: "WrapModeU","enum","","",1
P: "WrapModeV","enum","","",1
'@
$undercoat=$alpha.Replace('Bottom.png','Uniform.png')
$null=Test-SurfaceFile Undercoat fbx $undercoat 3
$doc=Test-LayerDomain FlatFirst (Set-SurfaceDomain $undercoat Linked $unused) Undercoat
$topcoat=$alpha.Replace('Top.png','Uniform.png')
$null=Test-SurfaceFile Topcoat fbx $topcoat 3
$doc=Test-LayerDomain FlatLast (Set-SurfaceDomain $topcoat Upper $unused) Topcoat
$cross=$alpha.Replace('Bottom.png','Stripe.png').Replace('Top.png','Vertical.png')
$null=Test-SurfaceFile Cross fbx $cross 3
$cross=Set-SurfaceDomain $cross Linked @'
P: "Translation","Vector3D","","A",0.25,0.875,0
P: "WrapModeU","enum","","",1
'@
$cross=Set-SurfaceDomain $cross Upper @'
P: "Translation","Vector3D","","A",0.125,-0.5,0
P: "WrapModeV","enum","","",1
'@
$doc=Test-LayerDomain CrossedAxes $cross Cross
$material=$doc.materials[0]
$lower=$material.pbrMetallicRoughness.baseColorTexture
$upper=$material.extensions.COSMIC_material_maps.expressions.baseColorTexture[1]
$underSampler=$doc.samplers[$doc.textures[$lower.index].sampler]
$overSampler=$doc.samplers[$doc.textures[$upper.index].sampler]
if ($underSampler.wrapS -ne 33071 -or $underSampler.wrapT -ne 10497 -or
    $overSampler.wrapS -ne 10497 -or $overSampler.wrapT -ne 33071) {throw 'Lost independent address modes.'}
$below=@(Get-LayerCoordinates CrossedAxes $doc $lower)
$above=@(Get-LayerCoordinates CrossedAxes $doc $upper)
if (($below.U | Measure-Object -Minimum).Minimum -ne -.25 -or
    ($above.V | Measure-Object -Minimum).Minimum -ne -.5) {throw 'Lost the independently selected U/V transforms.'}
# The 33 active layers below need one source UV stream. Every leaf
# requires its own mapping. Preserve the source images and the ordered
# samples even when their count exceeds the material UV slot count.
$ids=10..41
$extra=foreach ($id in $ids) {
    $tx=(($id-9)/64).ToString([Globalization.CultureInfo]::InvariantCulture)
    $ty=(($id-9)/128).ToString([Globalization.CultureInfo]::InvariantCulture)
    @"
    Texture: $id, "Texture::Layer$id", "" {
        Type: "TextureVideoClip"
        Properties70: {
            P: "Translation","Vector3D","","A",$tx,$ty,0
        }
        FileName: "Top.png"
        RelativeFilename: "Top.png"
    }
"@
}
$modes=(@('4')*$ids.Count) -join ','
$opacity=(@('0.5')*$ids.Count) -join ','
$extra+=@"
    LayeredTexture: 6, "LayeredTexture::Paint", "" {
        Version: 100
        BlendModes: *33 {
            a: 5,$modes
        }
        Alphas: *33 {
            a: 1,$opacity
        }
    }
"@
$links=@('    C: "OO",4,6')
foreach ($id in $ids) { $links+='    C: "OO",'+$id+',6' }
$links+='    C: "OP",6,3,"DiffuseColor"'
$text=$panel.Replace('Maps/Original shade.png','Bottom.png')
$text=$text.Insert($text.LastIndexOf('}',$text.IndexOf('Connections:')),($extra -join "`n")+"`n")
$text=$text.Replace('    C: "OP",4,3,"DiffuseColor"',($links -join "`n"))
$doc=Test-SurfaceFile SharedStream fbx $text 3
$ops=$doc.materials[0].extensions.COSMIC_material_maps.expressions.baseColorTexture
if ($ops.Count -ne 65 -or !$ops[0].primary -or $doc.images.Count -ne 2) {
    throw 'Layered inputs were merged or duplicated.'
}
for ($i=1;$i -le $ids.Count;$i++) {
    $step=$ops[2*$i-1]
    $matrix=$step.affine
    if ($matrix.Count -ne 6 -or $matrix[0] -ne 1 -or $matrix[1] -ne 0 -or $matrix[2] -ne (-$i/64) -or
        $matrix[3] -ne 0 -or $matrix[4] -ne 1 -or $matrix[5] -ne ($i/128) -or $ops[2*$i].blend -ne 5) {
        throw "Lost shared-stream affine or blend order at layer $i."
    }
    Test-SourceTexture SharedStream $doc $step Top
}
# Give the same layered material more named source UV sets than there
# are ordinary map slots. The last nine must retain both the raw source
# and their independent image affine through native and streamed packs.
$distinct=$text
foreach ($id in $ids) {
    $stream=$id-9
    $u=($stream/64).ToString([Globalization.CultureInfo]::InvariantCulture)
    $v=($stream/128).ToString([Globalization.CultureInfo]::InvariantCulture)
    $extraSet=$element.Replace('LayerElementUV: 1 {',"LayerElementUV: $stream {").Replace(
        'Name: "Ink"','Name: "Leaf'+$stream+'"').Replace('a: 0,0,1,0,0.5,1',"a: $u,$v,1,0,0.5,1")
    $extraLayer=$layer.Replace('Layer: 1 {',"Layer: $stream {").Replace('TypedIndex: 1',"TypedIndex: $stream")
    $distinct=$distinct.Insert($distinct.IndexOf('        LayerElementMaterial: 0'),$extraSet+"`n")
    $distinct=$distinct.Insert($distinct.LastIndexOf('    }',$distinct.IndexOf('    Model: 2')),$extraLayer+"`n")
    $source='P: "Translation","Vector3D","","A",'+$u+','+$v+',0'
    $distinct=$distinct.Replace($source,$source+"`n"+'            P: "UVSet","KString","","","Leaf'+$stream+'"')
}
$doc=Test-SurfaceFile NamedStreams fbx $distinct 3
$ops=$doc.materials[0].extensions.COSMIC_material_maps.expressions.baseColorTexture
for ($i=1;$i -le $ids.Count;$i++) {
    $step=$ops[2*$i-1]
    $coordinates=@(Get-LayerCoordinates NamedStreams $doc $step)
    if ($step.texCoord -ne $i -or $step.affine[2] -ne (-$i/64) -or $step.affine[5] -ne ($i/128) -or
        $coordinates[0].U -ne ($i/64) -or $coordinates[0].V -ne (1-$i/128)) {
        throw "Named source UV or affine changed at layer $i."
    }
    Test-SourceTexture NamedStreams $doc $step Top
}
# A single dissolve layer must still evaluate partial source alpha.
# The complete-coverage shortcut is valid for a regular first layer.
$single=$alpha.Replace('Bottom.png','Top.png').Replace('a: 5,4','a: 6,4').Replace('a: 1,0.75','a: 1,0')
$doc=Test-SurfaceFile SingleDissolve fbx $single 2
$material=$doc.materials[0]
$ops=$material.extensions.COSMIC_material_maps.expressions.baseColorTexture
if ($ops.Count -ne 2 -or !$ops[0].primary -or !$ops[1].isolated -or $ops[1].blend -ne 7 -or
    $material.alphaMode -cne 'BLEND') {throw 'Single-layer dissolve skipped stochastic coverage.'}
Test-SourceTexture SingleDissolve $doc $material.pbrMetallicRoughness.baseColorTexture Top
$reference=$null
foreach ($name in 'DitherA','DitherB') {
    $doc=Test-FbxLayers $name 6 1 Top 3
    Test-LayerProgram $name $doc Bottom Top 7 1
    $digest=(Get-FileHash -LiteralPath "$root/$name/Source.gltf").Hash
    if ($reference -and $digest -ne $reference) {throw 'Dissolve changed during reimport.'}
    $reference=$digest
}
# Nest the multiplication inside a second blend. No intermediate
# quantization or color-space conversion should leak through.
$nested=[IO.File]::ReadAllText("$root/Alpha2.fbx")
$nested=$nested.Insert($nested.LastIndexOf('}',$nested.IndexOf('Connections:')),@'
    LayeredTexture: 7, "LayeredTexture::Finish", "" {
        Version: 100
        BlendModes: *2 {
            a: 5,22
        }
        Alphas: *2 {
            a: 1,0.625
        }
    }
'@+"`n")
$nested=$nested.Replace('    C: "OP",6,3,"DiffuseColor"',@'
    C: "OO",6,7
    C: "OO",4,7
    C: "OP",7,3,"DiffuseColor"
'@)
$doc=Test-SurfaceFile Nested fbx $nested 3
$material=$doc.materials[0]
$ops=$material.extensions.COSMIC_material_maps.expressions.baseColorTexture
if ($ops.Count -ne 5 -or !$ops[0].primary -or $ops[2].blend -ne 3 -or $ops[2].opacity -ne .75 -or
    $ops[4].blend -ne 23 -or $ops[4].opacity -ne .625) {throw 'Nested group lost its order or weight.'}
Test-SourceTexture Nested $doc $material.pbrMetallicRoughness.baseColorTexture Bottom
Test-SourceTexture Nested $doc $ops[1] Top
Test-SourceTexture Nested $doc $ops[3] Bottom
# Stack ordering may change to bound the number of live inputs. Keep
# the first authored image as primary and restore semantic blend order.
$reverse=$nested.Replace("    C: `"OO`",6,7`n    C: `"OO`",4,7","    C: `"OO`",4,7`n    C: `"OO`",6,7")
$doc=Test-SurfaceFile ReverseNested fbx $reverse 3
$ops=$doc.materials[0].extensions.COSMIC_material_maps.expressions.baseColorTexture
if ($ops.Count -ne 5 -or !$ops[3].primary -or !$ops[4].reverse -or $ops[4].blend -ne 23) {
    throw 'Reversing a nested layer changed its blending order.'
}
$doc=Test-FbxLayers MixedGrid 4 .5 Stripe 3
Test-LayerProgram MixedGrid $doc Bottom Stripe 5 .5
$unit=@(Get-LayerCoordinates MixedGrid $doc $doc.materials[0].pbrMetallicRoughness.baseColorTexture)
if (($unit.U | Measure-Object -Minimum).Minimum -ne 0) {throw 'Sampling introduced a spurious texel phase.'}
# A texture can have a valid UV plane with Scaling.Z=0. Inspect the
# coordinates actually bound to both the Phong and fallback texture.
$planar=[IO.File]::ReadAllText("$root/SolidPhong.fbx").Replace('Uniform.png','Bottom.png')
foreach ($name in 'PlanarIdentity','PlanarTilt','PlanarSwap','PlanarCollapsed') {
    $properties=switch ($name) {
        PlanarIdentity {'P: "Scaling","Vector","","A",1,1,0'}
        PlanarCollapsed {'P: "Scaling","Vector","","A",0,1,0'}
        default {@'
P: "Scaling","Vector","","A",0.5,2,0
P: "Translation","Vector","","A",0.125,-0.25,0.375
P: "Rotation","Vector","","A",30,0,45
'@
        }
    }
    if ($name -eq 'PlanarSwap') {$properties+="`n"+'P: "UVSwap","bool","","",1'}
    $surface=Test-SurfaceFile $name fbx (Set-SurfaceDomain $planar Linked $properties) 2
    $painted=$surface.materials[0]
    foreach ($binding in $painted.pbrMetallicRoughness.baseColorTexture,
             $painted.extensions.KHR_materials_pbrSpecularGlossiness.diffuseTexture) {
        Test-SourceTexture $name $surface $binding Bottom
        $mapped=@(Get-LayerCoordinates $name $surface $binding)
        foreach ($i in 0..2) {
            $u=$unit[$i].U
            $v=1-$unit[$i].V
            if ($name -eq 'PlanarCollapsed') {$u=$v=0}
            elseif ($name -ne 'PlanarIdentity') {
                if ($name -eq 'PlanarSwap') {$u,$v=$v,$u}
                # Undo translation, Z and X rotations, then UV scale.
                $x=$u-.125
                $y=$v+.25
                $u=($x+$y)*[Math]::Sqrt(2)
                $v=(($y-$x)*[Math]::Sqrt(3/8)-.1875)/2
            }
            if ([Math]::Abs($mapped[$i].U-$u) -gt 1e-6 -or
                [Math]::Abs($mapped[$i].V-(1-$v)) -gt 1e-6) {throw "Wrong $name UVs at corner $i."}
        }
    }
}
# A compound scalar may select one component for the entire stack only
# when every participating input has that same component.
$paint=[IO.File]::ReadAllText("$root/MixedGrid.fbx").Replace('Bottom.png','Input-61.dds')
$paint=$paint.Replace('C: "OP",6,3,"DiffuseColor"','C: "OP",6,3,"TransparentColor"')
foreach ($upper in 80,65) {
    $layers=Test-SurfaceFile "MaskStack-$upper" fbx ($paint.Replace('Stripe.png',"Input-$upper.dds")) 3
    $mask=$layers.materials[0].extensions.COSMIC_material_maps.opacityTexture
    $expected=if ($upper -eq 80) {'r'} else {'l'}
    if ($mask.channel -cne $expected) {throw 'A layer replaced the selector of its entire stack.'}
}
# Check every vertex on each input independently. Linear interpolation
# then preserves the original affine domain for every sample between them.
function Test-LayerPlacement([string]$name,[string]$text,[scriptblock]$lower,[scriptblock]$upper,[bool]$vertical=$false) {
    $source=Test-SurfaceFile $name fbx $text 3
    $key=if ($vertical) {'Vertical'} else {'Stripe'}
    Test-LayerProgram $name $source Bottom $key 5 .5
    $m=$source.materials[0]
    $below=@(Get-LayerCoordinates $name $source $m.pbrMetallicRoughness.baseColorTexture)
    $above=@(Get-LayerCoordinates $name $source $m.extensions.COSMIC_material_maps.expressions.baseColorTexture[1])
    foreach ($i in 0..2) {
        $u=$unit[$i].U
        $expectedLower=& $lower $u
        $expectedUpper=& $upper $(if ($vertical) {$unit[$i].V} else {$u})
        $value=if ($vertical) {$above[$i].V} else {$above[$i].U}
        if ([Math]::Abs($below[$i].U-$expectedLower) -gt 1e-6 -or
            [Math]::Abs($value-$expectedUpper) -gt 1e-6) {throw "Mismatched $name mapping at corner $i."}
    }
}
$mix=[IO.File]::ReadAllText("$root/MixedGrid.fbx")
$tiled=Set-SurfaceDomain $mix Upper @'
P: "Scaling","Vector3D","","A",0.5,1,1
P: "Translation","Vector3D","","A",0.125,0,0
'@
Test-LayerPlacement Tiled $tiled {$args[0]} {2*$args[0]-.25}
$tiled=Set-SurfaceDomain $mix Linked 'P: "Scaling","Vector3D","","A",0.5,1,1'
Test-LayerPlacement TiledFirst $tiled {2*$args[0]} {$args[0]}
$tiled=Set-SurfaceDomain $tiled Upper 'P: "Scaling","Vector3D","","A",0.3333333333333333,1,1'
Test-LayerPlacement Periodic $tiled {2*$args[0]} {3*$args[0]}
$tiled=Set-SurfaceDomain $mix Linked 'P: "Scaling","Vector3D","","A",0.3333333333333333,1,1'
$tiled=Set-SurfaceDomain $tiled Upper 'P: "Scaling","Vector3D","","A",0.5,1,1'
Test-LayerPlacement PeriodicFirst $tiled {3*$args[0]} {2*$args[0]}
$tiled=Set-SurfaceDomain $mix Upper 'P: "Scaling","Vector3D","","A",-1,1,1'
Test-LayerPlacement Reflected $tiled {$args[0]} {-$args[0]}
$tiled=Set-SurfaceDomain $mix Upper 'P: "Translation","Vector3D","","A",0.125,0,0'
Test-LayerPlacement Shifted $tiled {$args[0]} {$args[0]-.125}
$tiled=Set-SurfaceDomain ($mix.Replace('Stripe.png','Vertical.png')) Upper 'P: "Translation","Vector3D","","A",0,0.125,0'
Test-LayerPlacement ShiftedV $tiled {$args[0]} {$args[0]+.125} $true
Write-Output 'Verified independent optical inputs, explicit FBX shading switches, source archives, layered colors and pack reloads.'
