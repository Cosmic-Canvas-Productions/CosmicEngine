# CPU-only FBX and OBJ conversion, editable load, cook and pack validation.
# Verify the indexed streams against source records as well as running the
# importer. A successful conversion alone would miss discarded primitives.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Importer,
    [Parameter(Mandatory)][string]$Output,
    [string]$Reference
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=[IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $root) { throw 'Choose a new interchange geometry test directory.' }
$null=[IO.Directory]::CreateDirectory($root)
$testInputs=$PSScriptRoot
if (!$Reference) {
    $candidate=Join-Path (Split-Path (Get-Item -LiteralPath $Importer).FullName) 'CosmicFbxMorphReference.exe'
    if (Test-Path -LiteralPath $candidate -PathType Leaf) {$Reference=$candidate}
}
$cloud=@'
o Survey
v 1 4 2 0.125 0.5 0.75
v 2 7 9 0.25 1 0.125
v -1 -4 -2 0.5 0.75 1
v 8 -2 3 1 0 1
'@
$corner=@'
vt 0.125 0.25
vt 0.75 0.5
vt 0.375 0.25
vt 0.5 0.75
vn 0 0 1
vn 0 0 1
vn 0 0 1
vn 0 0 1
'@
$cases=[ordered]@{}
$cases['Points.obj']="$cloud`np 1 3 -1 2`n"
$cases['Lines.obj']="$cloud`n$corner`nl 4/1 1/2 2/3 -2/4`nl 1/4 3/2`n"
$cases['Mixed.obj']="$cloud`n$corner`n"+@'
p 3 1
l 2/3 1/2 4/4
f 2/2/1 4/3/2 1/1/1
l 3/2/1 4/3/2
p 4/3/2
'@
# Two faces with areas 2 and 1.5. Smoothing a shared position gives
# the normalized (0,3,4) irrespective of the independent UV indices.
$crease=@'
v 0 0 0
v 1 0 0
v 0 4 0
v 0 0 3
'@
$cases['HardEdge.obj']="$crease`ns 3`nf -4 -3 -2`ns 4`nf -3 -4 -1`n"
$cases['Zero.obj']="$crease`ns 0`nf 1 2 3`nf 2 1 4`n"
$cases['Smooth.obj']="$crease`n$corner`nvn 1 0 0`ng Front`ns 3`nf 1/1/5 2/2 3/3`ng Side`ns 03`nf 2/4 1/3 4/1`n"
$cases['SingleUV.obj']="$crease`rVT .25`rVT .5`rVT .75`rF -4/-3 -3/-2 -2/-1`r"
$cases['VertexOnly.obj']="$cloud`n"
$cases['VertexWithData.obj']="$cloud`n$corner`n"
$cases['Groups.obj']="o One`nv 1 0 0 1 0 1`nv 2 0 0 0 0 1`no Two`nv 3 0 0 0 1 1`n"
$cases['Materials.obj']="mtllib Strokes.mtl`n$cloud`n$corner`nusemtl Ink`np 1 2 3`nusemtl Chalk`nl 2/1 4/4 3/3`n"
[IO.File]::WriteAllText("$root/Strokes.mtl","newmtl Ink`nKd 1 0.125 0.5`nnewmtl Chalk`nKd 0.25 0.375 1`n")
$header=@'
; FBX 7.4.0 project file
FBXHeaderExtension: {
    FBXHeaderVersion: 1003
    FBXVersion: 7400
}
GlobalSettings: {
    Properties70: {
        P: "UnitScaleFactor", "double", "Number", "",100
    }
}
Objects: {
'@
$suffix=@'
    Model: 2, "Model::Cable", "Mesh" {
        Version: 232
        Properties70: {
            P: "Lcl Translation", "Lcl Translation", "", "A",3,2,1
        }
    }
    Model: 3, "Model::Assembly", "Null" {
        Version: 232
    }
    Material: 4, "Material::Copper", "" {
        Version: 102
        ShadingModel: "phong"
        Properties70: {
            P: "DiffuseColor", "Color", "", "A",1,0.5,0.25
        }
    }
}
Connections: {
    C: "OO",1,2
    C: "OO",2,3
    C: "OO",3,0
    C: "OO",4,2
}
'@
$fbx=@'
    Geometry: 1, "Geometry::Cable", "Mesh" {
        Vertices: *12 { a: 1,4,2,2,7,9,-1,-4,-2,8,-2,3 }
        PolygonVertexIndex: *6 { a: -1,3,-2,0,1,-4 }
    }
'@
$cases['Mixed.fbx']="$header`n$fbx`n$suffix"
$cases['Points.fbx']=$cases['Mixed.fbx'].Replace('*6 { a: -1,3,-2,0,1,-4 }','*4 { a: -3,-1,-4,-2 }')
$cases['Lines.fbx']=$cases['Mixed.fbx'].Replace('*6 { a: -1,3,-2,0,1,-4 }','*6 { a: 2,-1,0,-4,3,-2 }')
$cases['Bare.fbx']=$cases['Mixed.fbx'].Replace('*6 { a: -1,3,-2,0,1,-4 }','*0 { a: }')
$line=@'
    Geometry: 1, "Geometry::Cable", "Line" {
        Points: *12 { a: 1,4,2,2,7,9,-1,-4,-2,8,-2,3 }
        PointsIndex: *5 { a: 0,1,-3,3,-1 }
    }
'@
$cases['Curve.fbx']="$header`n$line`n"+$suffix.Replace('"Model::Cable", "Mesh"','"Model::Cable", "Line"')
$cases['Morph.fbx']=[IO.File]::ReadAllText("$testInputs/FbxMorphCurves.fbx").Replace('PolygonVertexIndex: *15 { a: 0,1,-3,0,2,-4,3,2,4,-6,5,4,6,7,-9 }','PolygonVertexIndex: *10 { a: -3,0,-3,3,2,4,-6,2,6,-9 }')
$cases['MorphStrokes.fbx']=$cases['Morph.fbx'].Replace(
    'PolygonVertexIndex: *10 { a: -3,0,-3,3,2,4,-6,2,6,-9 }',
    'PolygonVertexIndex: *6 { a: -3,0,-3,2,-2,-9 }')
$cases['Skin.fbx']=[IO.File]::ReadAllText("$testInputs/FbxMorphDrivers.fbx").Replace(
    'PolygonVertexIndex: *4 { a: 0,1,2,-4 }','PolygonVertexIndex: *7 { a: -3,0,-3,0,1,2,-4 }')
$cases['SkinCloud.fbx']=[IO.File]::ReadAllText("$testInputs/FbxMorphDrivers.fbx").Replace(
    'PolygonVertexIndex: *4 { a: 0,1,2,-4 }','PolygonVertexIndex: *0 { a: }')
$layers=@'
        LayerElementUV: 0 {
            Version: 101
            Name: "Layout"
            MappingInformationType: "ByVertice"
            ReferenceInformationType: "Direct"
            UV: *8 { a: 0.125,0.25,0.75,0.5,0.375,0.25,0.5,0.75 }
        }
        LayerElementColor: 0 {
            Version: 101
            Name: "VertexColor"
            MappingInformationType: "ByVertice"
            ReferenceInformationType: "Direct"
            Colors: *16 { a: 0.125,0.5,0.75,1,0.25,1,0.125,1,0.5,0.75,1,1,1,0,1,1 }
        }
        LayerElementNormal: 0 {
            Version: 101
            Name: ""
            MappingInformationType: "ByVertice"
            ReferenceInformationType: "Direct"
            Normals: *12 { a: 1,0,0,0,1,0,0,0,1,-1,0,0 }
        }
        Layer: 0 {
            Version: 100
            LayerElement: {
                Type: "LayerElementColor"
                TypedIndex: 0
            }
            LayerElement: {
                Type: "LayerElementUV"
                TypedIndex: 0
            }
            LayerElement: {
                Type: "LayerElementNormal"
                TypedIndex: 0
            }
        }
'@
foreach ($source in 'Mixed','Bare') {
    $cases["Authored$source.fbx"]=$cases["$source.fbx"].Replace('        PolygonVertexIndex:',"$layers`n        PolygonVertexIndex:")
}
$cases['Attached.fbx']="$header`n$fbx`n"+$line.Replace('1, "Geometry::Cable"','5, "Geometry::Lead"')+
    "`n"+$suffix.Replace('    C: "OO",1,2',"    C: `"OO`",1,2`n    C: `"OO`",5,2")
$cases['Breaks.fbx']=$cases['Curve.fbx'].Replace(
    'PointsIndex: *5 { a: 0,1,-3,3,-1 }','PointsIndex: *7 { a: 0,1,-3,-4,3,-1,-3 }')
$cases['AttachedMesh.fbx']=$cases['Attached.fbx'].Replace(
    $line.Replace('1, "Geometry::Cable"','5, "Geometry::Lead"'),
    $fbx.Replace('1, "Geometry::Cable"','5, "Geometry::Lead"').Replace('*6 { a: -1,3,-2,0,1,-4 }','*3 { a: -4,-1,-2 }'))
$cases['Shared.fbx']=$cases['Curve.fbx'].Replace('    Material: 4,',@'
    Model: 5, "Model::Coil", "Line" {
        Version: 232
        Properties70: {
            P: "Lcl Translation", "Lcl Translation", "", "A",-3,0,1
        }
    }
    Material: 4,
'@).Replace('    C: "OO",4,2',@'
    C: "OO",4,2
    C: "OO",1,5
    C: "OO",4,5
    C: "OO",5,3
'@)
$cases['Continued.obj']=@'
o Trail
v 1 4 \
  2 0.125 0.5 0.75
v 2 7 9 0.25 1 0.125 # second
'@
$indexedLayers=$layers.Replace(
    'ReferenceInformationType: "Direct"','ReferenceInformationType: "IndexToDirect"').Replace(
    'UV: *8 { a: 0.125,0.25,0.75,0.5,0.375,0.25,0.5,0.75 }',
    "UV: *4 { a: 0.125,0.25,0.75,0.5 }`n            UVIndex: *4 { a: 0,1,1,0 }").Replace(
    'Colors: *16 { a: 0.125,0.5,0.75,1,0.25,1,0.125,1,0.5,0.75,1,1,1,0,1,1 }',
    "Colors: *8 { a: 0.125,0.5,0.75,1,0.25,1,0.125,1 }`n            ColorIndex: *4 { a: 1,0,1,0 }").Replace(
    'Normals: *12 { a: 1,0,0,0,1,0,0,0,1,-1,0,0 }',
    "Normals: *6 { a: 1,0,0,0,1,0 }`n            NormalsIndex: *4 { a: 1,0,0,1 }")
$cases['CloudIndexed.fbx']=$cases['AuthoredBare.fbx'].Replace($layers,$indexedLayers)
$cases['SkinAuthored.fbx']=$cases['Skin.fbx'].Replace('        PolygonVertexIndex:',"$layers`n        PolygonVertexIndex:")
$cases['SkinIndexed.fbx']=$cases['SkinCloud.fbx'].Replace('        PolygonVertexIndex:',"$indexedLayers`n        PolygonVertexIndex:")
$cases['ColoredLine.fbx']=$cases['Curve.fbx'].Replace('        Points: *12',@'
        Properties70: {
            P: "Color", "ColorRGB", "Color", "",0.5,0.25,0.125
        }
        Points: *12
'@)
$cases['Unit.fbx']=$cases['Curve.fbx'].Replace('PointsIndex: *5 { a: 0,1,-3,3,-1 }','PointsIndex: *1 { a: -2 }')
$cases['Palette.obj']=@'
o Samples
v 1 4 2
v 2 7 9
v -1 -4 -2
v 8 -2 3
#MRGB FFFF0000FF00FF00FF0000FF00FFFFFF
'@
$cases['CloudPartial.fbx']=$cases['CloudIndexed.fbx'].Replace(
    'NormalsIndex: *4 { a: 1,0,0,1 }','NormalsIndex: *4 { a: 1,-1,0,-1 }')
$cases['CurveCloud.fbx']=$cases['Curve.fbx'].Replace('PointsIndex: *5 { a: 0,1,-3,3,-1 }','PointsIndex: *0 { a: }')
$transforms=[IO.File]::ReadAllText("$testInputs/FbxMorphTransforms.fbx")
$start=$transforms.IndexOf('    Geometry: 1,')
$end=$transforms.IndexOf('    Material: 3,')
$cases['CurveMotion.fbx']=($transforms.Substring(0,$start)+$line+"`n"+$transforms.Substring($end)).Replace(
    '"Model::Plate", "Mesh"','"Model::Plate", "Line"')
foreach ($entry in $cases.GetEnumerator()) {
    [IO.File]::WriteAllText("$root/$($entry.Key)",$entry.Value)
}
# Read the actual binary, including sparse shape rows. All expected coordinates
# and authored samples below are exactly representable in float32.
function Get-Accessor([int]$index) {
    $a=$doc.accessors[$index]
    $width=@{SCALAR=1;VEC2=2;VEC3=3;VEC4=4}[$a.type]
    if (!$width) {throw "$name unexpected stream shape $($a.type)"}
    $rows=[string[]]::new($a.count)
    $zero=(@(0)*$width) -join ','
    for ($i=0;$i -lt $a.count;$i++) { $rows[$i]=$zero }
    $sparse='sparse' -in $a.PSObject.Properties.Name
    if ($sparse) {
        $entries=$a.sparse.count
        $pos=$doc.bufferViews[$a.sparse.indices.bufferView].byteOffset
        $offset=$doc.bufferViews[$a.sparse.values.bufferView].byteOffset
        if ($a.sparse.indices.componentType -ne 5125) {throw "$name invalid shape rows"}
    } elseif ('bufferView' -in $a.PSObject.Properties.Name) {
        $entries=$a.count
        $offset=$doc.bufferViews[$a.bufferView].byteOffset
    } else {return $rows}
    for ($i=0;$i -lt $entries;$i++) {
        $id=if ($sparse) {[BitConverter]::ToUInt32($bytes,$pos+4*$i)} else {$i}
        $values=for ($j=0;$j -lt $width;$j++) {
            switch ($a.componentType) {
                5123 {[BitConverter]::ToUInt16($bytes,$offset);$offset+=2}
                5125 {[BitConverter]::ToUInt32($bytes,$offset);$offset+=4}
                5126 {[BitConverter]::ToSingle($bytes,$offset);$offset+=4}
                default {throw "$name unexpected component type $($a.componentType)"}
            }
        }
        $rows[$id]=$values -join ','
    }
    return $rows
}

$positions=@('1,4,2','2,7,9','-1,-4,-2','8,-2,3')
$colors=@('0.125,0.5,0.75,1','0.25,1,0.125,1','0.5,0.75,1,1','1,0,1,1')
$normals=@('1,0,0','0,1,0','0,0,1','-1,0,0')
$uvs=@('0.125,0.75','0.75,0.5','0.375,0.75','0.5,0.25')
function Test-Stream($part,[string]$channel,[string[]]$expected) {
    $accessor=$part.attributes.$channel
    $rows=@(Get-Accessor $accessor)
    $indices=[int[]]@(Get-Accessor $part.indices)
    if ($rows.Count -ne $doc.accessors[$part.attributes.POSITION].count -or
        ($rows[$indices] -join ' ') -cne ($expected -join ' ')) {
        throw "$name lost $channel data. Expected [$expected], decoded [$($rows[$indices])]."
    }
}
function Test-Section([int]$at,[int[]]$points,[int[]]$uv=@()) {
    $part=$parts[$at]
    Test-Stream $part POSITION $positions[$points]
    if ($name.EndsWith('.obj') -or $name.StartsWith('Authored')) {
        Test-Stream $part COLOR_0 $colors[$points]
    }
    if ($name.StartsWith('Authored')) {
        Test-Stream $part NORMAL $normals[$points]
        $uv=$points
    } elseif ($name.EndsWith('.obj') -and 'NORMAL' -in $part.attributes.PSObject.Properties.Name) {
        Test-Stream $part NORMAL (@('0,0,1')*$points.Count)
    }
    if ($uv.Count) { Test-Stream $part TEXCOORD_0 $uvs[$uv] }
}

function Test-Primitives([string]$expected) {
    $observed=foreach ($part in $parts) {
        $mode=if ('mode' -in $part.PSObject.Properties.Name) {$part.mode} else {4}
        $lit='NORMAL' -in $part.attributes.PSObject.Properties.Name
        $kind=switch ($mode) {
            0 {if ($lit) {'P'} else {'p'}}
            1 {if ($lit) {'L'} else {'l'}}
            4 {if ($lit) {'T'} else {throw "$name lost polygon normals"}}
            default {throw "$name produced an unexpected primitive mode $mode"}
        }
        "$kind$($doc.accessors[$part.indices].count)"
    }
    if (($observed -join ' ') -cne $expected) {
        throw "$name expected indexed point, line and triangle batches [$expected], decoded [$observed]."
    }
}

# Uppercase means authored or generated normals. The counts are index entries,
# after expanding each polyline segment but before indexing into the vertex data.
$expectedPrimitives=@{
    'Points.obj'='p4'
    'Lines.obj'='l8'
    'Mixed.obj'='p2 l4 T3 L2 P1'
    'HardEdge.obj'='T6'
    'Zero.obj'='T6'
    'Smooth.obj'='T3 T3'
    'SingleUV.obj'='T3'
    'VertexOnly.obj'='p4'
    'VertexWithData.obj'='P4'
    'Groups.obj'='p2 p1'
    'Materials.obj'='p3 l4'
    'Mixed.fbx'='p1 l2 T3'
    'Points.fbx'='p4'
    'Lines.fbx'='l6'
    'Bare.fbx'='p4'
    'Curve.fbx'='l6'
    'Morph.fbx'='p1 T6 l2 T3'
    'MorphStrokes.fbx'='p1 l2 l2 p1'
    'Skin.fbx'='p1 l2 T6'
    'SkinCloud.fbx'='p4'
    'SkinAuthored.fbx'='P1 L2 T6'
    'SkinIndexed.fbx'='P4'
    'AuthoredMixed.fbx'='P1 L2 T3'
    'AuthoredBare.fbx'='P4'
    'Attached.fbx'='p1 l2 T3 l6'
    'Breaks.fbx'='l6 p2'
    'Unit.fbx'='p1'
    'Shared.fbx'='l6'
    'ColoredLine.fbx'='l6'
    'CloudIndexed.fbx'='P4'
    'CloudPartial.fbx'='P2 p2'
    'CurveCloud.fbx'='p4'
    'CurveMotion.fbx'='l6'
    'AttachedMesh.fbx'='p3 p1 l2 T3'
    'Continued.obj'='p2'
    'Palette.obj'='p4'
}

function Test-Motion {
    $mesh=$doc.meshes[0]
    $skin=$name.StartsWith('Skin')
    $width=if ($skin) {2} else {5}
    $generated=$name -in 'Skin.fbx','Morph.fbx'
    if ($mesh.weights.Count -ne $width -or $doc.animations.Count -ne 1 -or
        'weights' -notin $doc.animations[0].channels.target.path -or
        ('COSMIC_morph_normals' -in $doc.extensionsRequired) -ne $generated) {
        throw "$name lost an animation or changed the source normal generation mode"
    }
    if ($skin) {
        if ($doc.nodes[1].skin -ne 0 -or $doc.nodes[$doc.skins[0].joints[0]].name -cne 'Mast' -or
            $mesh.extras.targetNames[0] -cne 'Bend') {throw "$name lost the skinned mesh binding"}
        $driven='1,1,0'
        $offset='0.25,0,0.25'
    } else {
        if (($parts.material -join ',') -ne '0,0,1,1' -or $mesh.extras.targetNames[0] -cne 'Target 11') {
            throw "$name changed material slots or blend order"
        }
        $driven='0.5,1,0'
        $offset='0.125,0,0.25'
    }
    $moved=0
    foreach ($part in $parts) {
        if ($part.targets.Count -ne $width) {throw "$name lost blend targets"}
        $pos=@(Get-Accessor $part.attributes.POSITION)
        $delta=@(Get-Accessor $part.targets[0].POSITION)
        if ($delta.Count -ne $pos.Count) {throw "$name lost shape corners"}
        for ($i=0;$i -lt $pos.Count;$i++) {
            $expected=if ($pos[$i] -eq $driven) {$moved++;$offset} else {'0,0,0'}
            if ($delta[$i] -cne $expected) {throw "$name bound a shape to the wrong control point"}
        }
        if ($skin) {
            $count=$doc.accessors[$part.indices].count
            Test-Stream $part JOINTS_0 (@('0,0,0,0')*$count)
            Test-Stream $part WEIGHTS_0 (@('1,0,0,0')*$count)
        }
    }
    if ($name -eq 'SkinAuthored.fbx') {
        Test-Stream $parts[0] NORMAL $normals[2]
        Test-Stream $parts[1] NORMAL $normals[@(0,2)]
        Test-Stream $parts[1] TEXCOORD_0 $uvs[@(0,2)]
        Test-Stream $parts[1] COLOR_0 $colors[@(0,2)]
    } elseif ($name -eq 'SkinIndexed.fbx') {
        Test-Stream $parts[0] NORMAL $normals[@(1,0,0,1)]
        Test-Stream $parts[0] TEXCOORD_0 $uvs[@(0,1,1,0)]
        Test-Stream $parts[0] COLOR_0 $colors[@(1,0,1,0)]
    }
    $affected=@{'Morph.fbx'=4;'MorphStrokes.fbx'=3;'Skin.fbx'=3;'SkinCloud.fbx'=1;'SkinAuthored.fbx'=3;'SkinIndexed.fbx'=1}
    if ($moved -ne $affected[$name]) {throw "$name affected the wrong number of source corners"}
}

foreach ($name in $cases.Keys) {
    $source="$root/$name"
    $dest="$root/$name.input"
    $format=[IO.Path]::GetExtension($name).Substring(1)
    $hash=(Get-FileHash -LiteralPath $source).Hash
    $log=& $Importer "convert-$format" $source $dest --size 64 2>&1
    if ($LASTEXITCODE -or "$log" -match 'Warning:') {throw "$name conversion failed or required review. $log"}
    $files=(Get-Content "$dest/Originals.json" -Raw | ConvertFrom-Json).files
    $dependencies=if ($name -eq 'Materials.obj') {2} else {1}
    if ($files.Count -ne $dependencies -or $name -cnotin $files.path -or (Get-FileHash $source).Hash -ne $hash) {
        throw "$name changed or lost source files"
    }
    foreach ($row in $files) {
        if ((Get-FileHash -LiteralPath "$root/$($row.path)").Hash -ne $row.sha256) {throw "$name source hash mismatch"}
    }
    $doc=Get-Content "$dest/Source.gltf" -Raw | ConvertFrom-Json
    $bytes=[IO.File]::ReadAllBytes("$dest/Geometry.bin")
    $parts=@(foreach ($mesh in $doc.meshes) { $mesh.primitives })
    Test-Primitives $expectedPrimitives[$name]
    $motion=$name -match '^(Morph|Skin|CurveMotion)'
    if ($format -eq 'fbx' -and !$motion) {
        if ($doc.nodes[1].name -cne 'Assembly' -or $doc.nodes[1].children[0] -ne 2 -or
            $doc.nodes[2].name -cne 'Cable' -or ($doc.nodes[2].translation -join ',') -ne '3,2,1' -or
            $doc.nodes[2].mesh -ne 0 -or $doc.materials[0].name -cne 'Copper' -or
            @($parts | Where-Object material -ne 0).Count) {throw "$name changed transforms or material bindings"}
    }
    switch ($name) {
        'Points.obj' { Test-Section 0 @(0,2,3,1) }
        'Continued.obj' { Test-Section 0 @(0,1) }
        'Palette.obj' {
            Test-Stream $parts[0] POSITION $positions
            Test-Stream $parts[0] COLOR_0 @('1,0,0,1','0,1,0,1','0,0,1,1','1,1,1,0')
        }
        'Lines.obj' { Test-Section 0 @(3,0,0,1,1,2,0,2) @(0,1,1,2,2,3,3,1) }
        {$_ -in 'HardEdge.obj','Zero.obj'} {
            Test-Stream $parts[0] NORMAL @('0,0,1','0,0,1','0,0,1','0,1,0','0,1,0','0,1,0')
        }
        'Smooth.obj' {
            $average=@(0,[single]0.6,[single]0.8) -join ','
            Test-Stream $parts[0] NORMAL @('1,0,0',$average,'0,0,1')
            Test-Stream $parts[1] NORMAL @($average,$average,'0,1,0')
            Test-Stream $parts[0] TEXCOORD_0 @($uvs[0],$uvs[1],$uvs[2])
            Test-Stream $parts[1] TEXCOORD_0 @($uvs[3],$uvs[2],$uvs[0])
        }
        'SingleUV.obj' { Test-Stream $parts[0] TEXCOORD_0 @('0.25,1','0.5,1','0.75,1') }
        'VertexOnly.obj' { Test-Section 0 @(0,1,2,3) }
        'VertexWithData.obj' { Test-Section 0 @(0,1,2,3) @(0,1,2,3) }
        'Groups.obj' {
            if ($doc.nodes[1].name -cne 'One' -or $doc.nodes[2].name -cne 'Two' -or
                $doc.nodes[1].mesh -ne 0 -or $doc.nodes[2].mesh -ne 1) {throw 'OBJ point groups were merged'}
            Test-Stream $parts[0] POSITION @('1,0,0','2,0,0')
            Test-Stream $parts[0] COLOR_0 @('1,0,1,1','0,0,1,1')
            Test-Stream $parts[1] POSITION @('3,0,0')
            Test-Stream $parts[1] COLOR_0 @('0,1,1,1')
        }
        'Materials.obj' {
            Test-Section 0 @(0,1,2)
            Test-Section 1 @(1,3,3,2) @(0,3,3,2)
            if ($doc.materials[$parts[0].material].name -cne 'Ink' -or
                $doc.materials[$parts[1].material].name -cne 'Chalk') {throw 'OBJ point and line materials changed'}
        }
        'Mixed.obj' {
            Test-Section 0 @(2,0)
            if ('TEXCOORD_0' -in $parts[0].attributes.PSObject.Properties.Name) {throw "$name invented point UVs"}
            Test-Section 1 @(1,0,0,3) @(2,1,1,3)
            Test-Section 2 @(1,3,0) @(1,2,0)
            Test-Section 3 @(2,3) @(1,2)
            Test-Section 4 @(3) @(2)
        }
        'Points.fbx' { Test-Section 0 @(2,0,3,1) }
        'Lines.fbx' { Test-Section 0 @(2,0,0,3,3,1) }
        'Curve.fbx' { Test-Section 0 @(0,1,1,2,3,0) }
        'CurveCloud.fbx' { Test-Section 0 @(0,1,2,3) }
        'CurveMotion.fbx' {
            Test-Section 0 @(0,1,1,2,3,0)
            if ($doc.animations.Count -ne 1 -or 'COSMIC_transform_curves' -notin $doc.extensionsRequired -or
                'translation' -notin $doc.animations[0].channels.target.path) {throw "$name lost its motion"}
        }
        'CloudPartial.fbx' {
            Test-Section 0 @(0,2) @(0,1)
            Test-Section 1 @(1,3) @(1,0)
            Test-Stream $parts[0] NORMAL $normals[@(1,0)]
            Test-Stream $parts[0] COLOR_0 $colors[@(1,1)]
            Test-Stream $parts[1] COLOR_0 $colors[@(0,0)]
        }
        'Breaks.fbx' {
            Test-Section 0 @(0,1,1,2,3,0)
            Test-Section 1 @(3,2)
        }
        'Unit.fbx' { Test-Section 0 @(1) }
        'ColoredLine.fbx' {
            Test-Section 0 @(0,1,1,2,3,0)
            Test-Stream $parts[0] COLOR_0 (@('0.5,0.25,0.125')*6)
        }
        'CloudIndexed.fbx' {
            Test-Section 0 @(0,1,2,3) @(0,1,1,0)
            Test-Stream $parts[0] NORMAL $normals[@(1,0,0,1)]
            Test-Stream $parts[0] COLOR_0 $colors[@(1,0,1,0)]
        }
        'Shared.fbx' {
            Test-Section 0 @(0,1,1,2,3,0)
            if ($doc.meshes.Count -ne 1 -or $doc.nodes[1].children[1] -ne 3 -or $doc.nodes[3].mesh -ne 0 -or
                ($doc.nodes[3].translation -join ',') -ne '-3,0,1') {throw "$name lost a line instance"}
        }
        'AttachedMesh.fbx' {
            Test-Section 0 @(3,0,1)
            Test-Section 1 @(0)
            Test-Section 2 @(3,1)
            Test-Section 3 @(0,1,3)
            if ($doc.nodes[2].children[0] -ne 3 -or $doc.nodes[3].mesh -ne 1) {throw "$name lost a second mesh"}
        }
        {$_ -in 'Bare.fbx','AuthoredBare.fbx'} { Test-Section 0 @(0,1,2,3) }
        {$_ -in 'Mixed.fbx','AuthoredMixed.fbx','Attached.fbx'} {
            Test-Section 0 @(0)
            Test-Section 1 @(3,1)
            Test-Section 2 @(0,1,3)
            if ($name -eq 'Attached.fbx') {
                Test-Section 3 @(0,1,1,2,3,0)
                if ($doc.nodes[2].children[0] -ne 3 -or $doc.nodes[3].mesh -ne 1 -or
                    $doc.nodes[3].name -cne 'Lead') {throw "$name lost an attached FBX Line"}
            }
        }
        default { if ($motion) {Test-Motion} else {throw "Unverified model $name"} }
    }

    # A model must survive editing and cooking with exactly the same element
    # counts. In particular a zero-triangle asset must stay zero-triangle.
    $counts=@{points=0;lines=0;triangles=0}
    foreach ($part in $parts) {
        $size=$doc.accessors[$part.indices].count
        $mode=if ('mode' -in $part.PSObject.Properties.Name) {$part.mode} else {4}
        switch ($mode) {
            0 { $counts.points+=$size }
            1 { $counts.lines+=$size/2 }
            4 { $counts.triangles+=$size/3 }
        }
    }
    $load=& $Importer create "$dest/Source.gltf" "$dest/Project" --size 64 --density 1 2>&1
    if ($LASTEXITCODE) {throw "$name ordinary project failed. $load"}
    $motionArgs=@()
    $library="$dest/Project/Game.library.json"
    if ($motion) {
        $log=& $Importer character "$dest/Source.gltf" "$dest/Character" --editable --scenery --size 64 --density 1 2>&1
        if ($LASTEXITCODE) {throw "$name motion import failed. $log"}
        $library="$dest/Character/Game.library.json"
        $motionArgs=@('--motion',"$dest/Output.crig")
    }
    $cook=& $Importer cook $library "$dest/Output.cpack" 2>&1
    if ($LASTEXITCODE) {throw "$name cook failed. $cook"}
    $pack=& $Importer check "$dest/Output.cpack" @motionArgs --repeat 2 2>&1
    if ($LASTEXITCODE) {throw "$name pack reload failed. $pack"}
    foreach ($report in @("$load","$pack")) {
        foreach ($kind in $counts.Keys) {
            $count=if ($report -match "\b$kind=(\d+)\b") {[int]$Matches[1]} else {0}
            if ($count -ne $counts[$kind]) {throw "$name lost $kind. $report"}
        }
    }
    if ($Reference -and $format -eq 'fbx' -and $doc.meshes.Count -eq 1 -and
        @($doc.nodes | Where-Object { 'mesh' -in $_.PSObject.Properties.Name }).Count -eq 1) {
        & $Reference $source "$dest/Project"
        if ($LASTEXITCODE) {throw "$name editable poses differ from ufbx"}
    }
    if ($Reference -and $motion) {
        $log=& $Importer character "$dest/Source.gltf" "$dest/Packed" --scenery --size 64 --density 1 2>&1
        if ($LASTEXITCODE) {throw "$name packed motion import failed. $log"}
        & $Reference $source "$dest/Packed"
        if ($LASTEXITCODE) {throw "$name cooked poses differ from ufbx"}
    }
    Write-Output "$name OK"
}
# Missing control points are invalid input. Never clamp them to the last
# available position, silently drop the stroke or publish a partial model.
foreach ($tag in 'p','l') {
    $source="$root/Invalid-$tag.obj"
    $dest="$root/Invalid-$tag"
    [IO.File]::WriteAllText($source,"$cloud`n$tag 1 2 5`n")
    $log=& $Importer convert-obj $source $dest 2>&1
    if (!$LASTEXITCODE -or (Test-Path -LiteralPath $dest)) {throw "Invalid $tag stream was published"}
}
$source="$root/Invalid-Line.fbx"
[IO.File]::WriteAllText($source,$cases['Curve.fbx'].Replace('0,1,-3,3,-1','0,1,-3,3,-8'))
$log=& $Importer convert-fbx $source "$root/Invalid-Line" 2>&1
if (!$LASTEXITCODE -or (Test-Path -LiteralPath "$root/Invalid-Line")) {throw 'Clamped an invalid FBX point reference'}
$source="$root/Invalid-Cloud.fbx"
[IO.File]::WriteAllText($source,$cases['CloudIndexed.fbx'].Replace('UVIndex: *4 { a: 0,1,1,0 }','UVIndex: *4 { a: 0,1,5,0 }'))
$log=& $Importer convert-fbx $source "$root/Invalid-Cloud" 2>&1
if (!$LASTEXITCODE -or (Test-Path -LiteralPath "$root/Invalid-Cloud")) {throw 'Clamped an invalid cloud UV index'}

# A stroke must never participate in a polygon smoothing group. Corrupt
# the first point marker in a separate copy and exercise the source loader.
$bad="$root/Invalid-Morph"
$null=[IO.Directory]::CreateDirectory($bad)
Copy-Item -LiteralPath "$root/Morph.fbx.input/Source.gltf" -Destination $bad
$doc=Get-Content "$bad/Source.gltf" -Raw | ConvertFrom-Json
$view=$doc.meshes[0].extensions.COSMIC_morph_normals.bufferView
$group=$doc.bufferViews[$view].byteOffset+4
$bytes=[IO.File]::ReadAllBytes("$root/Morph.fbx.input/Geometry.bin")
if ([BitConverter]::ToUInt32($bytes,$group) -ne [uint32]::MaxValue) {throw 'Expected a point marker'}
[Array]::Clear($bytes,$group,4)
[IO.File]::WriteAllBytes("$bad/Geometry.bin",$bytes)
$log=& $Importer create "$bad/Source.gltf" "$bad/Project" --size 64 --density 1 2>&1
if (!$LASTEXITCODE -or "$log" -notmatch 'morph primitive width') {throw "Invalid stroke smoothing group. $log"}
if (!$Reference) {Write-Output 'Native reference executable absent. Only stream, creation and pack checks ran.'}
Write-Output "Interchange geometry passed for $($cases.Count) models plus invalid position, UV and smoothing references."
