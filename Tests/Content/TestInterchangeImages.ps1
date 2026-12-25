# Windows Studio test. Compare the output PNG to known source samples
# through the system decoder, independently of the importer's own decoder.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Inputs,
    [Parameter(Mandatory)][string]$Importer,
    [switch]$FullSize
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$root=Join-Path $Inputs 'Bitmaps'
if(Test-Path -LiteralPath $root){throw 'Use a fresh bitmap fixture directory.'}
$null=[IO.Directory]::CreateDirectory($root)
$obj="$root/Card.obj"
[IO.File]::WriteAllText($obj,@'
mtllib Paint.mtl
v 0 0 0
v 1 0 0
v 0 1 0
vt 0 0
vt 1 0
vt 0 1
usemtl Glaze
f 1/1 2/2 3/3
'@)
$panel=[IO.File]::ReadAllText((Join-Path $Inputs 'Panel.fbx'))
function Test-CosmicBitmap([string]$name,[byte[]]$bytes,[byte[]]$expected,[switch]$Both) {
    $ext=if ($name.StartsWith('Bmp')) {'bmp'} else {'tga'}
    $file="Source Ω.$ext"
    $path=Join-Path $root $file
    [IO.File]::WriteAllBytes($path,$bytes)
    $hash=(Get-FileHash -LiteralPath $path).Hash
    [IO.File]::WriteAllLines("$root/Paint.mtl",[string[]]@('newmtl Glaze','Kd 1 1 1',"map_Kd $file"))
    $formats=if ($Both) {'obj','fbx'} else {'obj'}
    foreach ($format in $formats) {
        $source="$root/Card.$format"
        if ($format -eq 'fbx') {
            [IO.File]::WriteAllText($source,$panel.Replace('Maps/Original shade.png',$file))
        }
        $target="$root/$name-$format"
        $message=& $Importer "convert-$format" $source $target --size 64 2>&1
        if (!$expected) {
            if (!$LASTEXITCODE -or (Test-Path -LiteralPath $target)) {throw "Published a corrupt $name image."}
            continue
        }
        if ($LASTEXITCODE) {throw "Conversion of $name failed. $message"}
        $manifest=Get-Content -LiteralPath "$target/Originals.json" -Raw | ConvertFrom-Json
        $doc=Get-Content -LiteralPath "$target/Source.gltf" -Raw | ConvertFrom-Json
        if (@($manifest.files | Where-Object { $_.path -ceq $file -and $_.sha256 -eq $hash }).Count -ne 1 -or
            (Get-FileHash -LiteralPath $path).Hash -ne $hash -or $doc.images.Count -ne 1) {
            throw "Lost a source dependency for $name."
        }
        $image=[Drawing.Bitmap]::new("$target/$($doc.images[0].uri)")
        try {
            if ($image.Width -ne 3 -or $image.Height -ne 2) {throw 'Changed texture dimensions.'}
            $pixels=foreach ($y in 0..1) { foreach ($x in 0..2) {
                $c=$image.GetPixel($x,$y)
                $c.R,$c.G,$c.B,$c.A
            }}
            if (($pixels -join ' ') -ne ($expected -join ' ')) {
                throw "Incorrect $name pixels. Expected $expected. Got $pixels."
            }
        } finally {$image.Dispose()}
        $blend=$doc.materials[0].PSObject.Properties.Name -contains 'alphaMode' -and $doc.materials[0].alphaMode -eq 'BLEND'
        $alpha=@(3,7,11,15,19,23 | Where-Object {$expected[$_] -ne 255}).Count -gt 0
        if ($blend -ne $alpha) {throw "Unexpected opacity for $name-$format."}
        $check=& $Importer create "$target/Source.gltf" "$target/Project" --size 64 --density 0 2>&1
        if ($LASTEXITCODE) {throw "Could not import converted $name texture. $check"}
    }
}

# Static WebP, UASTC and DDS with authored mip levels. The
# converter must retain the encoded stream and describe the selected codec.
function Test-CosmicNativeMap([string]$suffix,[string]$extension,[string]$base64,
                              [string]$label='Direct',[switch]$Opaque) {
    $file="Direct Ω.$suffix"
    $path=Join-Path $root $file
    [IO.File]::WriteAllBytes($path,[Convert]::FromBase64String($base64))
    $hash=(Get-FileHash -LiteralPath $path).Hash
    [IO.File]::WriteAllLines("$root/Paint.mtl",[string[]]@('newmtl Glaze','Kd 1 1 1',"map_Kd $file"))
    [IO.File]::WriteAllText("$root/Card.fbx",$panel.Replace('Maps/Original shade.png',$file))
    foreach ($format in 'obj','fbx') {
        $target="$root/$label-$format-$suffix"
        $message=& $Importer "convert-$format" "$root/Card.$format" $target --size 64 2>&1
        if ($LASTEXITCODE) {throw "Conversion of $format with $suffix failed. $message"}
        $manifest=Get-Content -LiteralPath "$target/Originals.json" -Raw | ConvertFrom-Json
        $doc=Get-Content -LiteralPath "$target/Source.gltf" -Raw | ConvertFrom-Json
        $material=$doc.materials[0]
        $binding=$doc.textures[$material.pbrMetallicRoughness.baseColorTexture.index]
        $blend=$material.PSObject.Properties.Name -contains 'alphaMode' -and $material.alphaMode -eq 'BLEND'
        if (@($manifest.files | Where-Object { $_.path -ceq $file -and $_.sha256 -eq $hash }).Count -ne 1 -or
            (Get-FileHash -LiteralPath $path).Hash -ne $hash -or
            $doc.images.Count -ne 1 -or $blend -ne (!$Opaque) -or
            $doc.extensionsUsed -notcontains $extension -or $doc.extensionsRequired -notcontains $extension -or
            $binding.PSObject.Properties.Name -contains 'source' -or $binding.extensions.$extension.source -ne 0 -or
            (Get-FileHash -LiteralPath "$target/$($doc.images[0].uri)").Hash -ne $hash) {
            throw "Changed $label $suffix image, selected codec or opacity in $format."
        }
        $check=& $Importer create "$target/Source.gltf" "$target/Project" --size 64 --density 0 2>&1
        if ($LASTEXITCODE) {throw "Could not import converted $suffix texture. $check"}
    }
}
Test-CosmicNativeMap 'webp' 'EXT_texture_webp' ('UklGRnAAAABXRUJQVlA4WAoAAAAQAAAABwAAAwAAQUxQSAwAAAABD/Cw/4iI0IeI/gdWUDggPgAAALABAJ0BKggABAACADQl' +
    'qAJ0R/+D0YAA/Hv1IX/xi/+J90rUR/uuFfi3uP/+b899OH//rqH//zfnvpw/53QA')
# BC1 punch-through is only present in the last authored 1x1 level.
$dds='RERTIHwAAAAHEAoABAAAAAgAAAAQAAAAAAAAAAQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA' +
    'AAAAACAAAAAEAAAARFhUMQAAAAAAAAAAAAAAAAAAAAAAAAAACBBAAAAAAAAAAAAAAAAAAAAAAAAA+AAAAAAAAOAHAAAAAAAA' +
    'HwAAAAAAAAD//wAAAAAAAAAAAPj/////'
Test-CosmicNativeMap 'dds' 'MSFT_texture_dds' $dds 'Tail'
# A VP8L header may omit its transparency hint or set it on an opaque image.
Test-CosmicNativeMap 'webp' 'EXT_texture_webp' 'UklGRiQAAABXRUJQVlA4TBcAAAAvB8AAAA9wpOxLWH8C7GH/0YI+RPQ/AAA=' 'NoHint'
Test-CosmicNativeMap 'webp' 'EXT_texture_webp' 'UklGRh4AAABXRUJQVlA4TBEAAAAvB8AAEAfQlkbUq/+BiOh/AAA=' 'Hint' -Opaque
# The KTX2 carries both standard NUL-terminated orientation and swizzle metadata.
$ktx='q0tUWCAyMLsNChoKAAAAAAEAAAAIAAAABAAAAAAAAAAAAAAAAQAAAAQAAAAAAAAAsAAAACwAAADcAAAALAAAAAAAAAAAAAAA' +
    'AAAAAAAAAABAAQAAAAAAACAAAAAAAAAAIAAAAAAAAAAwAQAAAAAAABAAAAAAAAAAEAAAAAAAAAAgAQAAAAAAABAAAAAAAAAA' +
    'EAAAAAAAAAAQAQAAAAAAABAAAAAAAAAAEAAAAAAAAAAsAAAAAAAAAAIAKACmAQIAAwMAABAAAAAAAAAAAAB/AwAAAAAAAAAA' +
    '/////xIAAABLVFhvcmllbnRhdGlvbgByZAAAABAAAABLVFhzd2l6emxlAHJnYmEAAAAAAAAAAAB3FVQNNuGbAgAAAAAAAAAA' +
    'f4ZvRfXa2TEcGd/4z8/PD3+SZge5jU61XJhZPg8PDw8XPWQOLOjlAQAAAAAAAAAAVyIb7H8amwEAAAAAAAAAAA=='
Test-CosmicNativeMap 'ktx2' 'KHR_texture_basisu' $ktx
# Make the largest mip opaque while keeping the authored alpha on the smaller mips.
$painted=[Convert]::FromBase64String($ktx)
[Array]::Copy($painted,$painted.Length-16,$painted,$painted.Length-32,16)
Test-CosmicNativeMap 'ktx2' 'KHR_texture_basisu' ([Convert]::ToBase64String($painted)) 'MipAlpha'
Write-Output 'FBX and OBJ retained WebP and Basis KTX2 maps, declarations and alpha.'

$opaque=[byte[]](255,0,0,255, 0,255,0,255, 0,0,255,255, 31,68,124,255, 200,32,1,255, 19,47,92,255)
$mask=$opaque.Clone()
$mask[11]=48
$mask[15]=0
$tga=[byte[]](0,0,2, 0,0,0,0,0, 0,0,0,0, 3,0,2,0,32,8)
foreach ($origin in 0,16,32,48) {
    $tga[17]=$origin+8
    $rows=if ($origin -band 32) {0,1} else {1,0}
    $columns=if ($origin -band 16) {2,1,0} else {0,1,2}
    $bgra=foreach ($y in $rows) { foreach ($x in $columns) {
        $at=4*($x+$y*3)
        $mask[$at+2],$mask[$at+1],$mask[$at],$mask[$at+3]
    }}
    Test-CosmicBitmap "Tga$origin" ($tga+$bgra) $mask -Both
}
$rle=$tga.Clone()
$rle[2]=10
$rle[17]=32
$rle[16]=24
$runs=[byte[]](129,0,0,255,0,255,0,0,130,0,255,0)
Test-CosmicBitmap TgaRuns ($rle+$runs) (255,0,0,255, 255,0,0,255, 0,0,255,255, 0,255,0,255, 0,255,0,255, 0,255,0,255) -Both
Test-CosmicBitmap TgaShort ($rle+$runs[0..9]) @()
Test-CosmicBitmap TgaOverrun ($rle+([byte[]](134,33,44,55))) @()
$indexed=[byte[]](0,1,1, 5,0,3,0,24, 0,0,0,0, 3,0,2,0,8,32)
$table=[byte[]](0,0,255,0,255,0,255,0,0)
Test-CosmicBitmap TgaIndexed ($indexed+$table+([byte[]](5,6,7,7,6,5))) ($opaque[0..11]+$opaque[8..11]+$opaque[4..7]+$opaque[0..3])
Test-CosmicBitmap TgaBadIndex ($indexed+$table+([byte[]](5,6,7,8,6,5))) @()
$oneBit=[byte[]](0,0,2, 0,0,0,0,0, 0,0,0,0, 3,0,2,0,16,33)
Test-CosmicBitmap TgaMask ($oneBit+([byte[]](0,252,224,131,31,128,0,0,0,252,224,131))) ($opaque[0..11]+@(0,0,0,0)+$opaque[0..7])
$bmp=[byte[]]::new(54)
$bmp[0]=66
$bmp[1]=77
$bmp[2]=78
$bmp[10]=54
$bmp[14]=40
$bmp[18]=3
$bmp[22]=2
$bmp[26]=1
$bmp[28]=24
$lower=[byte[]](124,68,31,1,32,200,92,47,19,77,34,123)
$upper=[byte[]](0,0,255,0,255,0,255,0,0,254,31,12)
Test-CosmicBitmap Bmp ($bmp+$lower+$upper) $opaque -Both
Test-CosmicBitmap BmpShort ($bmp+$lower+$upper[0..4]) @()
[BitConverter]::GetBytes([int]-2).CopyTo($bmp,22)
Test-CosmicBitmap BmpTop ($bmp+$upper+$lower) $opaque -Both
# A supplemental palette in a direct-color TGA is metadata, not indices.
$attached=$tga.Clone()
$attached[1]=1
$attached[5]=3
$attached[7]=24
Test-CosmicBitmap TgaPaletteWithPixels ($attached+$table+$bgra) $mask -Both
$extension=[byte[]]::new(495)
$extension[0]=239
$extension[1]=1
$extension[494]=3
$footer=[byte[]]::new(26)
[Text.Encoding]::ASCII.GetBytes('TRUEVISION-XFILE.').CopyTo($footer,8)
$body=[byte[]]($tga+$bgra)
$footer[0]=$body.Length
Test-CosmicBitmap TgaExtended ($body+$extension+$footer) $mask
$extension[490]=$body.Length-5
$footer[0]=$body.Length+3
Test-CosmicBitmap TgaCutScanlines ($body[0..($body.Length-6)]+([byte[]]::new(8))+$extension+$footer) @()
$footer[0]=0
$footer[4]=255
Test-CosmicBitmap TgaMissingDirectory ($body+$footer) @()

$palette=$bmp.Clone()
$palette[22]=2
$palette[23]=$palette[24]=$palette[25]=0
$palette[10]=66
$palette[46]=3
$entries=[byte[]](0,0,255,0, 0,255,0,0, 255,0,0,0)
$colors=$opaque[0..11]+$opaque[8..11]+$opaque[4..7]+$opaque[0..3]
$palette[28]=8
$palette[30]=1
$codes=[byte[]](0,3,2,1,0,0, 0,0, 1,0,1,1,1,2, 0,1)
$palette[2]=$palette[10]+$codes.Length
Test-CosmicBitmap BmpRuns8 ($palette+$entries+$codes) $colors -Both
$codes[12]=2
Test-CosmicBitmap BmpLongRow ($palette+$entries+$codes) @()
$palette[28]=4
$palette[30]=2
$codes=[byte[]](0,3,33,0, 0,0, 0,2,1,0, 2,18, 0,1)
$palette[2]=$palette[10]+$codes.Length
Test-CosmicBitmap BmpRuns4 ($palette+$entries+$codes) $colors -Both
$codes[8]=4
Test-CosmicBitmap BmpDelta ($palette+$entries+$codes) @()
$palette[30]=0
$palette[2]=74
$packedRows=[byte[]](33,0,0,0, 1,32,0,0)
Test-CosmicBitmap BmpIndexed ($palette+$entries+$packedRows) $colors
$palette[46]=2
Test-CosmicBitmap BmpShortTable ($palette+$entries+$packedRows) @()
$palette[46]=4
Test-CosmicBitmap BmpMissingColors ($palette+$entries+$packedRows) @()

$fields=$bmp.Clone()
$fields[10]=66
$fields[14]=52
$fields[28]=16
$fields[30]=3
$channels=[byte[]](0,248,0,0,224,7,0,0,31,0,0,0)
$rgb565=[byte[]](0,248,224,7,31,0,0,0, 31,0,224,7,0,248,0,0)
$fields[2]=$fields[10]+$rgb565.Length
Test-CosmicBitmap Bmp565 ($fields+$channels+$rgb565) $colors -Both
$channels[4]=255
Test-CosmicBitmap BmpOverlappingMasks ($fields+$channels+$rgb565) @()
Write-Output 'Verified bitmap pixel orientation, palette indices, RLE, padding, alpha and malformed data.'

# System.Drawing commonly truncates PNGs to eight bits per channel.
# Decode this small RGBA16 fixture with .NET's independent inflater.
function Read-CosmicRgba16([byte[]]$png,[int]$width=3,[int]$height=2) {
    $stride=$width*8
    $stream=[IO.MemoryStream]::new()
    try {
        $at=8
        while ($at -lt $png.Length) {
            $count=[Net.IPAddress]::NetworkToHostOrder([BitConverter]::ToInt32($png,$at))
            $type=[Text.Encoding]::ASCII.GetString($png,$at+4,4)
            if ($type -eq 'IDAT') { $stream.Write($png,$at+8,$count) }
            $at+=12+$count
        }
        if ($png[24] -ne 16 -or $png[25] -ne 6 -or $png[28] -ne 0 -or
            [Net.IPAddress]::NetworkToHostOrder([BitConverter]::ToInt32($png,16)) -ne $width -or
            [Net.IPAddress]::NetworkToHostOrder([BitConverter]::ToInt32($png,20)) -ne $height) {
            throw 'Lost 16-bit pixel depth or dimensions.'
        }
        $stream.Position=0
        $reader=[IO.Compression.ZLibStream]::new($stream,[IO.Compression.CompressionMode]::Decompress)
        try {
            $previous=[byte[]]::new($stride)
            for ($y=0;$y -lt $height;++$y) {
                $filter=$reader.ReadByte()
                $row=[byte[]]::new($stride)
                for ($i=0;$i -lt $stride;++$i) {
                    $a=if ($i -ge 8) {[int]$row[$i-8]} else {0}
                    $b=[int]$previous[$i]
                    $c=if ($i -ge 8) {[int]$previous[$i-8]} else {0}
                    $delta=$reader.ReadByte()
                    if ($delta -lt 0) {throw 'Truncated 16-bit PNG row.'}
                    $predict=switch ($filter) {
                        0 {0}
                        1 {$a}
                        2 {$b}
                        3 {($a+$b) -shr 1}
                        4 {
                            $pa=[Math]::Abs($b-$c)
                            $pb=[Math]::Abs($a-$c)
                            $pc=[Math]::Abs($a+$b-2*$c)
                            if ($pa -le $pb -and $pa -le $pc) {$a} elseif ($pb -le $pc) {$b} else {$c}
                        }
                        default {throw 'Invalid 16-bit PNG filter.'}
                    }
                    $row[$i]=($predict+$delta) -band 255
                    if ($i % 2) {([int]$row[$i-1] -shl 8) -bor $row[$i]}
                }
                $previous=$row
            }
            if ($reader.ReadByte() -ne -1) {throw 'Extra PNG pixels.'}
        } finally { $reader.Dispose() }
    } finally { $stream.Dispose() }
}

& "$PSScriptRoot/TestInterchangeSurfaces.ps1" -Inputs $Inputs -Importer $Importer

# Embed a real 10:10:10:2 DIB in a Video object. No sidecar exists.
$pixel=[byte[]]::new(70+24)
$pixel[0]=66
$pixel[1]=77
$pixel[2]=$pixel.Length
$pixel[10]=70
$pixel[14]=56
$pixel[18]=3
$pixel[22]=2
$pixel[26]=1
$pixel[28]=32
$pixel[30]=3
foreach ($i in 0..3) {
    $mask=([UInt64]@(1023,1023,1023,3)[$i]) -shl (10*$i)
    [BitConverter]::GetBytes([uint32]$mask).CopyTo($pixel,(54+$i*4))
}
foreach ($i in 0..5) {
    $r=([UInt64]@(0,1,2,511,512,1023)[$i])
    $g=1023-$r
    $b=$r -bxor 8
    $a=([UInt64]@(1,2,3,3,3,0)[$i])
    $packed=$r -bor ($g -shl 10) -bor ($b -shl 20) -bor ($a -shl 30)
    [BitConverter]::GetBytes([uint32]$packed).CopyTo($pixel,(70+$i*4))
}
$b64=[Convert]::ToBase64String($pixel)
$video=@"
    Video: 5, "Video::Plate", "Clip" {
        Type: "Clip"
        Filename: "Embedded.bmp"
        RelativeFilename: "Embedded.bmp"
        Content: , "$b64"
    }
    Texture: 6, "Texture::Clamped", "" {
        Type: "TextureVideoClip"
        Version: 202
        TextureName: "Texture::Clamped"
        FileName: "Embedded.bmp"
        RelativeFilename: "Embedded.bmp"
        Properties70: {
            P: "WrapModeU", "enum", "", "",1
        }
    }
"@
$scene=$panel.Replace('    Texture: 4,',($video+[Environment]::NewLine+'    Texture: 4,'))
$scene=$scene.Replace('Maps/Original shade.png','Embedded.bmp')
$connections=@('    C: "OO",5,4','    C: "OO",5,6','    C: "OP",6,3,"NormalMap"','    C: "OO",1,2')
$scene=$scene.Replace('    C: "OO",1,2',($connections -join [Environment]::NewLine))
[IO.File]::WriteAllText("$root/Panel.fbx",$scene)
[IO.File]::WriteAllBytes("$root/Wide.bmp",$pixel)
[IO.File]::WriteAllLines("$root/Paint.mtl",[string[]]@('newmtl Glaze','Kd 1 1 1','map_Kd Wide.bmp'))
$values=@(32735,32800,32223,65535, 32800,32735,33312,65535, 65535,0,65023,0,
          0,65535,512,21845, 64,65471,577,43690, 128,65407,641,65535)
foreach ($format in 'fbx','obj') {
    $target="$root/HighBit-$format"
    $source=if ($format -eq 'fbx') {"$root/Panel.fbx"} else {$obj}
    $external=if ($format -eq 'fbx') {$source} else {"$root/Wide.bmp"}
    $hash=(Get-FileHash -LiteralPath $external).Hash
    $message=& $Importer "convert-$format" $source $target --size 64 2>&1
    if ($LASTEXITCODE) {throw "10-bit texture conversion failed. $message"}
    $manifest=Get-Content -LiteralPath "$target/Originals.json" -Raw | ConvertFrom-Json
    $doc=Get-Content -LiteralPath "$target/Source.gltf" -Raw | ConvertFrom-Json
    if (@($manifest.files | Where-Object { $_.path -ceq [IO.Path]::GetFileName($external) -and $_.sha256 -eq $hash }).Count -ne 1 -or
        ($format -eq 'fbx' -and $manifest.files.Count -ne 1) -or
        (Get-FileHash -LiteralPath $external).Hash -ne $hash -or
        $doc.materials[0].alphaMode -ne 'BLEND' -or $doc.images.Count -ne 1) {
        throw 'Changed the high precision source or its blend mode.'
    }
    if ($format -eq 'fbx') {
        $base=$doc.textures[$doc.materials[0].pbrMetallicRoughness.baseColorTexture.index]
        $normal=$doc.textures[$doc.materials[0].normalTexture.index]
        $wrap=$doc.samplers[$normal.sampler]
        if ($doc.textures.Count -ne 2 -or $base.source -ne $normal.source -or
            $base.PSObject.Properties.Name -contains 'sampler' -or $wrap.wrapS -ne 33071 -or $wrap.wrapT -ne 10497) {
            throw 'Lost independent sampler views of an embedded FBX image.'
        }
    }
    $png=[IO.File]::ReadAllBytes("$target/$($doc.images[0].uri)")
    $components=Read-CosmicRgba16 $png
    if (($components -join ' ') -ne ($values -join ' ')) {throw "10-bit samples changed. Found $components"}
    $check=& $Importer create "$target/Source.gltf" "$target/Project" --size 64 --density 0 2>&1
    if ($LASTEXITCODE) {throw "Cannot create 16-bit project. $check"}
    $check=& $Importer cook "$target/Project/Game.library.json" "$target/Game.cpack" 2>&1
    if ($LASTEXITCODE) {throw "Cannot cook 16-bit project. $check"}
    $check=& $Importer check "$target/Game.cpack" 2>&1
    if ($LASTEXITCODE) {throw "Cannot reopen 16-bit pack. $check"}
    $pack=[Convert]::ToHexString([IO.File]::ReadAllBytes("$target/Game.cpack"))
    if (!$pack.Contains([Convert]::ToHexString($png))) {throw 'The pack changed native 16-bit image bytes.'}
}
Write-Output 'Verified 10-bit channels for linked OBJ and embedded FBX images through the 16-bit pack.'

# A single opacity value of 65,534 must not be classified as fully opaque.
foreach ($i in 0..3) {
    [BitConverter]::GetBytes([uint32]@(31,2016,63488,4294901760)[$i]).CopyTo($pixel,(54+$i*4))
}
foreach ($i in 70..93) { $pixel[$i]=255 }
$pixel[72]=254
[IO.File]::WriteAllBytes("$root/Wide.bmp",$pixel)
# Three map bindings share one real dependency. A different file with the
# same bytes must remain independently replaceable on the next import.
[IO.File]::WriteAllBytes("$root/Other.bmp",$pixel)
$same=if (Test-Path -LiteralPath "$root/WIDE.BMP") {'WIDE.BMP'} else {'Wide.bmp'}
[IO.File]::WriteAllLines("$root/Paint.mtl",[string[]]@(
    'newmtl Glaze','Kd 1 1 1','map_Kd Wide.bmp',"map_Pr -imfchan g $same",
    'map_Pm -clamp on -imfchan b Wide.bmp','map_AO Other.bmp'))
$target="$root/LowAlphaBit"
$message=& $Importer convert-obj $obj $target --size 64 2>&1
if ($LASTEXITCODE) {throw "16-bit opacity conversion failed. $message"}
$doc=Get-Content -LiteralPath "$target/Source.gltf" -Raw | ConvertFrom-Json
$words=Read-CosmicRgba16 ([IO.File]::ReadAllBytes("$target/$($doc.images[0].uri)"))
if ($words[15] -ne 65534 -or $doc.materials[0].alphaMode -ne 'BLEND') {
    throw 'Lost the low alpha bit or its blend mode.'
}


$material=$doc.materials[0]
$maps=$material.extensions.COSMIC_material_maps
$base=$material.pbrMetallicRoughness.baseColorTexture.index
$clamped=$doc.textures[$maps.metallicTexture.index]
$other=$doc.textures[$material.occlusionTexture.index]
$wrap=$doc.samplers[$clamped.sampler]
if ($doc.images.Count -ne 2 -or $doc.textures.Count -ne 3 -or
    $maps.roughnessTexture.index -ne $base -or $maps.roughnessTexture.channel -cne 'g' -or
    $maps.metallicTexture.channel -cne 'b' -or $clamped.source -ne $doc.textures[$base].source -or
    $wrap.wrapS -ne 33071 -or $wrap.wrapT -ne 33071 -or $other.source -eq $clamped.source) {
    throw 'Changed packed OBJ channels, shared sampling or independent file identity.'
}
$check=& $Importer create "$target/Source.gltf" "$target/Project" --size 64 --density 0 2>&1
if ($LASTEXITCODE) {throw "Cannot create a project with shared texture inputs. $check"}
Write-Output 'Verified shared OBJ and FBX textures, distinct sampling and the low opacity bit.'

if (!$FullSize) {return}

# Repeated runs make a small encoded 8K texture. The independent hash
# still covers the full set of 67,108,864 pixels, including every row seam.
$path="$root/Bands.tga"
$expected=[Security.Cryptography.IncrementalHash]::CreateHash([Security.Cryptography.HashAlgorithmName]::SHA256)
$file=[IO.File]::Open($path,[IO.FileMode]::CreateNew)
try {
    $file.Write([byte[]](0,0,10, 0,0,0,0,0, 0,0,0,0, 0,32,0,32,32,40))
    $rows=foreach ($parity in 0,1) {
        $runs=[byte[]]::new(5*64)
        $pixels=[byte[]]::new(8192*4)
        foreach ($i in 0..63) {
            $color=[byte[]]($i,($parity*255),(255-$i),255)
            $runs[5*$i]=255
            $color.CopyTo($runs,5*$i+1)
            for ($x=0;$x -lt 128;++$x){$color.CopyTo($pixels,($i*128+$x)*4)}
        }
        @{Runs=$runs;Pixels=$pixels}
    }
    for ($y=0;$y -lt 8192;++$y) {
        $file.Write($rows[$y%2].Runs)
        $expected.AppendData($rows[$y%2].Pixels)
    }
    $digest=[Convert]::ToHexString($expected.GetHashAndReset())
} finally { $file.Dispose(); $expected.Dispose() }

[IO.File]::WriteAllLines("$root/Paint.mtl",[string[]]@('newmtl Glaze','Kd 1 1 1','map_Kd Bands.tga'))
$large="$root/Full"
$message=& $Importer convert-obj $obj $large 2>&1
if ($LASTEXITCODE) {throw "8K interchange image failed. $message"}
$png=[Drawing.Bitmap]::new("$large/Texture-0.png")
$actual=[Security.Cryptography.IncrementalHash]::CreateHash([Security.Cryptography.HashAlgorithmName]::SHA256)
try {
    if ($png.Width -ne 8192 -or $png.Height -ne 8192){throw '8K texture was downsampled.'}
    $surface=$png.LockBits([Drawing.Rectangle]::new(0,0,8192,8192),[Drawing.Imaging.ImageLockMode]::ReadOnly,
        [Drawing.Imaging.PixelFormat]::Format32bppArgb)
    try {
        $scan=[byte[]]::new(8192*4)
        for ($y=0;$y -lt 8192;++$y) {
            [Runtime.InteropServices.Marshal]::Copy([IntPtr]::Add($surface.Scan0,$y*$surface.Stride),$scan,0,$scan.Length)
            $actual.AppendData($scan)
        }
    } finally { $png.UnlockBits($surface) }
    if ([Convert]::ToHexString($actual.GetHashAndReset()) -ne $digest){throw '8K image bytes changed.'}
} finally { $png.Dispose(); $actual.Dispose() }
Write-Output "Original 8K TGA pixels and independent PNG readback matched. SHA-256 $digest"
