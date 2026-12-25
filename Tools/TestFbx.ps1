# Use generated data so the interchange tests work with samples disabled.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Blender,
    [Parameter(Mandatory)][string]$Importer,
    [Parameter(Mandatory)][string]$Output,
    [string]$Tools,
    [switch]$Render
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$root=[IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $root) { throw 'Choose a new test directory.' }
& $Blender --background --factory-startup --disable-autoexec --python-exit-code 1 --python "$PSScriptRoot/../Tests/Content/FbxFixture.py" -- $root
if ($LASTEXITCODE) {throw 'Could not produce the FBX fixtures'}
$external=Join-Path $root 'Arbitrary name.fbx'
$embedded=Join-Path $root 'Embedded.fbx'
$motion=Join-Path $root 'Motion.fbx'
foreach ($name in 'Arbitrary name','Embedded','Channels','EmbeddedChannels','Motion','Multiple') {
    $target=Join-Path $root $name
    & $Importer convert-fbx "$target.fbx" $target --size 64
    if ($LASTEXITCODE) {throw "Conversion of $name failed"}
    $path=Join-Path $target 'Source.gltf'
    $doc=Get-Content -LiteralPath $path -Raw | ConvertFrom-Json
    if ($name -eq 'Multiple') {
        $attrs=$doc.meshes[0].primitives[0].attributes
        if ($doc.skins.Count -ne 1 -or $doc.skins[0].joints.Count -ne 7 -or
            $doc.animations.Count -ne 2 -or ($doc.animations.name -join ' ') -notmatch 'Lean' -or
            ($doc.animations.name -join ' ') -notmatch 'Reach' -or
            $doc.accessors[$attrs.JOINTS_1].count -ne $doc.accessors[$attrs.POSITION].count -or
            $doc.accessors[$attrs.WEIGHTS_1].count -ne $doc.accessors[$attrs.POSITION].count) {
            throw 'Lost FBX actions, rigid points or additional influences'
        }
        $basis=$doc.accessors[$attrs.TANGENT]
        $start=$doc.bufferViews[$basis.bufferView].byteOffset
        $data=[IO.File]::ReadAllBytes("$target/Geometry.bin")
        $signs=@{}
        for ($i=0;$i -lt $basis.count;$i++) {
            $sign=[BitConverter]::ToSingle($data,$start+16*$i+12)
            if ([Math]::Abs($sign) -ne 1) {throw 'Invalid tangent handedness'}
            $signs[$sign]=$true
        }
        if ($basis.type -cne 'VEC4' -or $basis.count -ne $doc.accessors[$attrs.POSITION].count -or
            $signs.Count -ne 2) {throw 'FBX mirrored and regular tangent frames were collapsed'}
        $report=& $Importer character $path "$root/MultipleRig" --size 64 --density 0 --details
        if ($LASTEXITCODE -or "$report" -notmatch 'joints=7 clips=2' -or
            "$report" -notmatch 'duration=0.5 seconds' -or "$report" -notmatch 'duration=1 seconds') {
            throw "Extended character import failed. $report"
        }
    } elseif ($name -eq 'Motion') {
        if ($doc.skins.Count -ne 1 -or $doc.animations.Count -ne 1) {throw 'Missing skin or clip'}
        $report=& $Importer character $path "$root/Rig" --size 64 --density 0 --details
        if ($LASTEXITCODE -or "$report" -notmatch 'joints=1 clips=1' -or "$report" -notmatch 'duration=0.45833') {
            throw "Character import failed. $report"
        }
    } else {
        $instances=@($doc.nodes | Where-Object {$_.PSObject.Properties.Name -contains 'mesh'})
        $linked=$name.EndsWith('Channels')
        $expected=if ($linked) {4} else {1}
        if ($doc.meshes.Count -ne 1 -or $instances.Count -ne 2 -or $doc.cameras.Count -ne 1 -or
            $doc.extensions.KHR_lights_punctual.lights.Count -ne 1 -or $doc.images.Count -ne $expected) {
            throw 'Lost bindings, instances, camera or light'
        }
        $material=$doc.materials[0]
        $pbr=$material.pbrMetallicRoughness
        $indices=@{tint=$pbr.baseColorTexture}
        if ($linked) {
            $maps=$material.extensions.COSMIC_material_maps
            $indices.Roughness=$maps.roughnessTexture
            $indices.Metallic=$maps.metallicTexture
            $indices.Alpha=$maps.opacityTexture
            $attrs=$doc.meshes[0].primitives[0].attributes
            $base=$doc.accessors[$attrs.TEXCOORD_0]
            $rough=$doc.accessors[$attrs.TEXCOORD_1]
            if ($maps.roughnessTexture.texCoord -ne 1 -or $base.count -ne $rough.count -or $base.count -eq 0) {
                throw 'FBX texture transforms lost their separate UVs'
            }
            $data=[IO.File]::ReadAllBytes("$target/Geometry.bin")
            $u=$doc.bufferViews[$base.bufferView].byteOffset
            $r=$doc.bufferViews[$rough.bufferView].byteOffset
            for ($i=0; $i -lt $base.count; $i++) {
                $du=[BitConverter]::ToSingle($data,$r)-2*[BitConverter]::ToSingle($data,$u)
                $dv=[BitConverter]::ToSingle($data,$r+4)-(3*[BitConverter]::ToSingle($data,$u+4)-2)
                if ([Math]::Abs($du) -gt 1e-5 -or [Math]::Abs($dv) -gt 1e-5) {
                    throw 'FBX roughness UVs did not retain the authored transform'
                }
                $u+=8
                $r+=8
            }
            if ($material.alphaMode -cne 'BLEND' -or $doc.extensionsRequired -cnotcontains 'COSMIC_material_maps' -or
                $pbr.metallicFactor -ne 1 -or $pbr.roughnessFactor -ne 1 -or
                ($pbr.baseColorFactor | Where-Object {$_ -ne 1})) {throw 'Static values overrode linked FBX maps'}
            foreach ($binding in $indices.Values) {
                if ($binding.PSObject.Properties.Name -contains 'invert' -or
                    $binding.PSObject.Properties.Name -contains 'scale') {throw 'Changed a linked texture input'}
            }
        }
        foreach ($map in $indices.Keys) {
            $texture=$doc.textures[$indices[$map].index]
            $source=$doc.images[$texture.source].uri
            if ((Get-FileHash -LiteralPath "$target/$source").Hash -ne
                (Get-FileHash -LiteralPath "$root/maps/surface/$map.png").Hash) {throw "Incorrect FBX $map texture"}
        }
        $cooked=& $Importer create $path "$target-Cooked" --size 64 --density 0
        if ($LASTEXITCODE -or "$cooked" -notmatch 'blake3=([a-f0-9]{64})') {throw "Cook failed. $cooked"}
        if (!$name.StartsWith('Embedded')) {$first=$Matches[1]}
        elseif ($first -cne $Matches[1]) {throw 'Embedded and external maps produced different runtime data'}
    }
}
$orphan=New-Item -ItemType Directory -Path "$root/Orphan"
Copy-Item -LiteralPath $external -Destination "$orphan/Missing.fbx"
$failed=& $Importer convert-fbx "$orphan/Missing.fbx" "$orphan/Bad" 2>&1
if ($LASTEXITCODE -ne 1 -or "$failed" -notmatch 'tint.png' -or (Test-Path -LiteralPath "$orphan/Bad")) {
    throw "A required dependency was ignored or partially published. $failed"
}
Write-Output 'FBX conversion passed for nested and embedded maps, instances, camera, light, skin, animation and missing inputs.'
& "$PSScriptRoot/../Tests/Content/FbxMorphChecks.ps1" -Blender $Blender -Importer $Importer -Output "$root/Morphs"
if (!$Tools) {return}
foreach ($case in @(@('--source',$external,'Model'),@('--character',$motion,'Character'),
                     @('--character',"$root/Multiple.fbx",'MultipleActions'),
                     @('--source',$motion,'OrdinaryMotion'),
                     @('--source',"$root/Morphs/Skin.fbx",'OrdinaryShapes'),
                     @('--source',"$root/Morphs/Linked.fbx",'OrdinaryShapeInstances'),
                     @('--source',"$root/Morphs/Curves.fbx",'OrdinaryCurves'),
                     @('--source',"$root/Morphs/Transforms.fbx",'OrdinaryTransforms'),
                     @('--source',"$root/Multiple.fbx",'OrdinaryStack'))) {
    $project=Join-Path $root $case[2]
    $created=& $Tools --create-project $project --name $case[2] $case[0] $case[1] --size 64 --density 0 2>&1
    if ($LASTEXITCODE) {throw "New FBX project failed. $created"}
    $entry=Join-Path $project 'Game.cosmicproject'
    $destination="$project-Game"
    $result=& $Tools --export-project $entry --destination $destination 2>&1
    if ($LASTEXITCODE) {throw "FBX export failed. $result"}
    if ($case[2] -ne 'Model' -and !(Test-Path -LiteralPath "$destination/Assets/Game.crig" -PathType Leaf)) {
        throw "The exported FBX lost its motion data. $destination"
    }
    $play=Join-Path $destination 'Play.exe'
    $verify=& $play --verify-build 2>&1
    if ($LASTEXITCODE) {throw "FBX verification failed. $verify"}
    if ($case[2] -in 'OrdinaryMotion','OrdinaryStack','OrdinaryShapes','OrdinaryShapeInstances','OrdinaryCurves','OrdinaryTransforms') {
        $recipe=Join-Path $project 'Assets/Game.library.json'
        $model="$project.cpack"
        $sidecar="$project.crig"
        $log=& $Importer cook $recipe $model 2>&1
        if ($LASTEXITCODE -or !(Test-Path -LiteralPath $sidecar)) {throw "Cooking a source library lost its rig. $log"}
        $log=& $Importer check $model --repeat 2 --details 2>&1
        if ($LASTEXITCODE -or @($log | Where-Object {$_ -match 'Character node=.* clips=[1-9]'}).Count -ne 2) {
            throw "A cooked pair failed independent verification. $log"
        }
        foreach ($extension in 'cpack','crig') {
            if ((Get-FileHash -LiteralPath "$destination/Assets/Game.$extension").Hash -ne
                (Get-FileHash -LiteralPath "$project.$extension").Hash) {
                throw "The project and command-line cooks differ for $extension."
            }
        }
        $reserved="$project-Reserved.crig"
        [IO.File]::WriteAllText($reserved,'reserved')
        $log=& $Importer cook $recipe "$project-Reserved.cpack" 2>&1
        if ($LASTEXITCODE -ne 1 -or (Test-Path -LiteralPath "$project-Reserved.cpack") -or
            [IO.File]::ReadAllText($reserved) -ne 'reserved') {throw "Cook overwrote a motion file. $log"}
    }
    Write-Output "Verified $project"
    if ($Render) {
        $playback=& $play --frames 8 --no-checkpoints --size 320x180 --raster --pipeline-cache "$project-cache" 2>&1
        if ($LASTEXITCODE -or "$playback" -notmatch 'frames=8 ticks=32') { throw "FBX playback failed. $playback" }
        Write-Output "Played $project"
    }
}
$foreign=& $Importer check "$root/OrdinaryStack.cpack" --motion "$root/OrdinaryMotion.crig" 2>&1
if ($LASTEXITCODE -ne 1 -or "$foreign" -notmatch 'do not match') {
    throw "A motion file from another geometry pack was accepted. $foreign"
}
$correct=& $Importer check "$root/OrdinaryStack.cpack" --motion "$root/OrdinaryStack.crig" 2>&1
if ($LASTEXITCODE -or "$correct" -notmatch ' clips=2 ') {
    throw "A matching motion pair failed after rejecting a foreign pair. $correct"
}
Write-Output 'Validated both motion pairs and rejected mismatched or occupied destinations.'
