# Exercise the standard source, deployment and reload paths with more than
# 2 GiB of unique 16-bit RGBA data. All generated files stay in a private
# output directory. Reserve about 14 GiB of free space for this stress test.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Importer,
    [Parameter(Mandatory)][string]$Output,
    [string]$Renderer,
    [string]$Tools,
    [switch]$RenderGame,
    [switch]$GenerateOnly,
    [switch]$UseGenerated
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$root=[IO.Path]::GetFullPath($Output)
if ($UseGenerated -and $GenerateOnly) {throw 'Choose either generation or reuse.'}
if (!$UseGenerated) {
    if (Test-Path -LiteralPath $root) { throw 'Choose a new texture stress directory.' }
    [void][IO.Directory]::CreateDirectory($root)
    Add-Type -TypeDefinition @'
using System;
using System.IO;
using System.IO.Compression;
using System.Buffers.Binary;
using System.Text;
public static class CosmicImagePages
{
    static readonly uint[] crc = new uint[256];
    static CosmicImagePages()
    {
        for (uint i=0;i<256;i++)
        {
            uint x=i;
            for (int j=0;j<8;j++) x=(x>>1)^((x&1)!=0 ? 0xedb88320u : 0);
            crc[i]=x;
        }
    }
    static void Word(Stream stream,uint n)
    {
        Span<byte> data=stackalloc byte[4];
        BinaryPrimitives.WriteUInt32BigEndian(data,n);
        stream.Write(data);
    }
    static uint Update(uint value,ReadOnlySpan<byte> data)
    {
        foreach (byte b in data) value=crc[(value^b)&255]^(value>>8);
        return value;
    }
    static void Chunk(Stream stream,string name,ReadOnlySpan<byte> data)
    {
        Word(stream,(uint)data.Length);
        byte[] tag=Encoding.ASCII.GetBytes(name);
        stream.Write(tag); stream.Write(data);
        Word(stream,~Update(Update(~0u,tag),data));
    }
    public static void Write(string file,int layer)
    {
        using var output=new FileStream(file,FileMode.CreateNew,FileAccess.Write);
        output.Write(Convert.FromHexString("89504E470D0A1A0A"));
        Chunk(output,"IHDR",Convert.FromHexString("00002000000020001006000000"));
        using var bytes=new MemoryStream(2<<20);
        void Drain()
        {
            if (bytes.Length!=0) Chunk(output,"IDAT",bytes.GetBuffer().AsSpan(0,(int)bytes.Length));
            bytes.SetLength(0);
        }
        byte[] line=new byte[1+8192*8];
        using (var z=new ZLibStream(bytes,CompressionLevel.NoCompression,true))
        {
            for (int y=0;y<8192;y++)
            {
                var row=line.AsSpan(1);
                for (int x=0;x<8192;x++)
                {
                    int i=x*8;
                    BinaryPrimitives.WriteUInt16BigEndian(row[i..],(ushort)(x*8+layer));
                    BinaryPrimitives.WriteUInt16BigEndian(row[(i+2)..],(ushort)(y*8+layer));
                    BinaryPrimitives.WriteUInt16BigEndian(row[(i+4)..],(ushort)(layer*16384+((x^y)&1)*16383));
                    BinaryPrimitives.WriteUInt16BigEndian(row[(i+6)..],65535);
                }
                z.Write(line);
                if (bytes.Length>=1048576) Drain();
            }
        }
        Drain();
        Chunk(output,"IEND",ReadOnlySpan<byte>.Empty);
    }
}
'@
    $positions=[single[]]@(0,0,0, 1,0,0, 0,1,0, 0,0, 1,0, 0,1)
    $block=[byte[]]::new(60)
    [Buffer]::BlockCopy($positions,0,$block,0,60)
    [IO.File]::WriteAllBytes("$root/Shape.bin",$block)
    $model=@{
        asset=@{version='2.0'}
        extensionsUsed=@('KHR_materials_unlit')
        buffers=@(@{uri='Shape.bin';byteLength=60})
        bufferViews=@(@{buffer=0;byteLength=36},@{buffer=0;byteOffset=36;byteLength=24})
        accessors=@(@{bufferView=0;componentType=5126;count=3;type='VEC3';min=@(0,0,0);max=@(1,1,0)},
            @{bufferView=1;componentType=5126;count=3;type='VEC2'})
        images=@();textures=@();materials=@();meshes=@();nodes=@()
        samplers=@(@{magFilter=9728;minFilter=9728})
        scenes=@(@{nodes=@(0,1,2,3)})
        scene=0
    }
    for ($i=0;$i -lt 4;++$i) {
        [CosmicImagePages]::Write("$root/Tone-$i.png",$i)
        $model.images+=@(@{uri="Tone-$i.png"})
        $model.textures+=@(@{source=$i;sampler=0})
        $model.materials+=@(@{name="Tone $i";pbrMetallicRoughness=@{baseColorTexture=@{index=$i}};extensions=@{KHR_materials_unlit=@{}}})
        $model.meshes+=@(@{primitives=@(@{attributes=@{POSITION=0;TEXCOORD_0=1};material=$i})})
        $model.nodes+=@(@{mesh=$i;translation=@($i,0,0)})
    }
    [IO.File]::WriteAllText("$root/Exterior.gltf",($model | ConvertTo-Json -Compress -Depth 30))
    $length=[long]60
    $model.buffers[0].Remove('uri')
    for ($i=0;$i -lt 4;++$i) {
        $size=(Get-Item -LiteralPath "$root/Tone-$i.png").Length
        $model.images[$i]=@{bufferView=$model.bufferViews.Count;mimeType='image/png'}
        $model.bufferViews+=@(@{buffer=0;byteOffset=$length;byteLength=$size})
        $length+=($size+3) -band (-bnot 3L)
    }
    $model.buffers[0].byteLength=$length
    $json=$model | ConvertTo-Json -Compress -Depth 30
    while ($json.Length%4) { $json+=' ' }
    $glb=[IO.BinaryWriter]::new([IO.File]::Open("$root/Embedded.glb",[IO.FileMode]::CreateNew))
    try {
        $glb.Write([uint32]0x46546c67)
        $glb.Write([uint32]2)
        $glb.Write([uint32]($json.Length+28+$length))
        $glb.Write([uint32]$json.Length)
        $glb.Write([uint32]0x4e4f534a)
        $glb.Write([Text.Encoding]::UTF8.GetBytes($json))
        $glb.Write([uint32]$length)
        $glb.Write([uint32]0x004e4942)
        $glb.Write($block)
        for ($i=0;$i -lt 4;++$i) {
            $inputFile=[IO.File]::OpenRead("$root/Tone-$i.png")
            try { $inputFile.CopyTo($glb.BaseStream) } finally { $inputFile.Dispose() }
            while ($glb.BaseStream.Position%4) { $glb.Write([byte]0) }
        }
        if ($glb.BaseStream.Position -ne $json.Length+28+$length) { throw 'Incorrect GLB length.' }
    } finally { $glb.Dispose() }
    # The same art with one animated node must fit without configuring a
    # character-specific memory profile. Keep the other panels as scenery.
    $model=Get-Content "$root/Exterior.gltf" -Raw | ConvertFrom-Json -AsHashtable
    $poses=[single[]]@(0,1, 0,0,0, .125,0,0)
    $bytes=[byte[]]::new(32)
    [Buffer]::BlockCopy($poses,0,$bytes,0,32)
    [IO.File]::WriteAllBytes("$root/Times.bin",$bytes)
    $model.buffers+=@(@{uri='Times.bin';byteLength=32})
    $model.bufferViews+=@(@{buffer=1;byteLength=8},@{buffer=1;byteOffset=8;byteLength=24})
    $model.accessors+=@(@{bufferView=2;componentType=5126;count=2;type='SCALAR';min=@(0);max=@(1)},
        @{bufferView=3;componentType=5126;count=2;type='VEC3'})
    $model.animations=@(@{name='Slide';channels=@(@{sampler=0;target=@{node=0;path='translation'}});samplers=@(@{input=2;output=3;interpolation='LINEAR'})})
    [IO.File]::WriteAllText("$root/Moving.gltf",($model | ConvertTo-Json -Compress -Depth 30))
    $model.scenes[0].nodes=@(0)
    [IO.File]::WriteAllText("$root/Single.gltf",($model | ConvertTo-Json -Compress -Depth 30))
}
if ($GenerateOnly) { return }
$fingerprints=@{}
foreach ($name in 'Tone-0.png','Tone-1.png','Tone-2.png','Tone-3.png','Exterior.gltf','Shape.bin','Embedded.glb') {
    $fingerprints[$name]=(Get-FileHash -LiteralPath "$root/$name").Hash
}
foreach ($name in 'Exterior.gltf','Embedded.glb') {
    $target=Join-Path $root ('Copy-'+$name)
    $log=& $Importer create "$root/$name" $target --size 64 --density 0 --details 2>&1
    $log
    if ($LASTEXITCODE) {throw "Failed to create a project from $name."}
    $copies=@(Get-ChildItem -LiteralPath "$target/Source" -File)
    if ($copies.Count -ne $(if ($name -eq 'Embedded.glb') {1} else {6})) {
        throw "The dependency set for $name is incomplete."
    }
    foreach ($item in $copies) {
        if (!$fingerprints.ContainsKey($item.Name) -or (Get-FileHash -LiteralPath $item.FullName).Hash -ne $fingerprints[$item.Name]) {
            throw "Published file changed for $($item.Name)."
        }
    }
    & $Importer cook "$target/Game.library.json" "$target.cpack" --workers 2
    if ($LASTEXITCODE) {throw "Failed to cook $name."}
    $log=& $Importer check "$target.cpack" --details --repeat 2 2>&1
    $log
    if ($LASTEXITCODE -or ($log -join ' ') -notmatch 'resourceBytes=(\d+)' -or [long]$Matches[1] -le 2GB) {
        throw "Failed to preserve full textures when reopening $name."
    }
    if ($Renderer) {
        & $Renderer --native-large $target "$target.cpack"
        if ($LASTEXITCODE) {throw "Rendered pixels from $name did not match the authored pattern."}
    }
}
if ($Tools) {
    $game="$root/Animated"
    & $Tools --create-project $game --name "Flexible actors" --character "$root/Moving.gltf" --size 64 --density 0 --scenery
    if ($LASTEXITCODE) {throw 'Failed to create a project with an animated panel.'}
    & $Tools --export-project "$game/Game.cosmicproject" --destination "$root/Build"
    if ($LASTEXITCODE) {throw 'Failed to export the automatic presentation profile.'}
    & "$root/Build/Play.exe" --verify-build
    if ($LASTEXITCODE) {throw 'Exported project verification failed.'}
    if ($RenderGame) {
        & "$root/Build/Play.exe" --frames 3 --no-checkpoints --size 320x180 --raster --pipeline-cache "$root/Cache"
        if ($LASTEXITCODE) {throw 'Failed to render the full-detail animated project.'}
    }
    $rejection=& $Tools --create-project "$root/Small" --name "Explicit limit" --character "$root/Single.gltf" --size 64 --density 0 --upload-limit-mib 512 2>&1
    if (!$LASTEXITCODE -or "$rejection" -notmatch 'upload bytes' -or (Test-Path -LiteralPath "$root/Small")) {
        throw 'An explicit project budget was bypassed or a partial project was published.'
    }
}
foreach ($name in $fingerprints.Keys) {
    if ((Get-FileHash -LiteralPath "$root/$name").Hash -ne $fingerprints[$name]) {throw "Changed original $name."}
}
