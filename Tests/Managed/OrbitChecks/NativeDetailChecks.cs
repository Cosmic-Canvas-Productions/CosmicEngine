using Cosmic.Studio;
using Cosmic.Tools;
using SkiaSharp;
using System.Buffers.Binary;
using System.IO.Compression;
using System.Security.Cryptography;
using System.Text.Json;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // Two reusable scanlines keep fixture generation independent of the
    // 512 MiB decoded size. Alternate every native texel so even the
    // first reduction to 4096 loses the color and opacity pattern.
    private static string DetailPattern(string output,bool interlaced)
    {
        const int side=8192;
        var color=new byte[side*8];
        var mask=new byte[side*8];
        static void Set(Span<byte> target,ushort r,ushort g,ushort b,ushort a)
        {
            BinaryPrimitives.WriteUInt16BigEndian(target,r);
            BinaryPrimitives.WriteUInt16BigEndian(target[2..],g);
            BinaryPrimitives.WriteUInt16BigEndian(target[4..],b);
            BinaryPrimitives.WriteUInt16BigEndian(target[6..],a);
        }
        for (int x=0;x<side;x++)
        {
            if ((x&1)==0) Set(color.AsSpan(x*8),60000,1000,2200,65535);
            else Set(color.AsSpan(x*8),1300,1600,61000,65535);
            // Both opacities map to byte 128. Only the original 16-bit
            // samples fall on opposite sides of the alpha threshold.
            Set(mask.AsSpan(x*8),60000,1100,59000,(ushort)((x&1)==0 ? 32768 : 33023));
        }
        var png=interlaced ? Adam7Detail(side,color,mask) :
            SurfaceImages.EncodeRows16(side,side,y=>(y&128)==0 ? color : mask,default);
        Require(png.Length<16*1024*1024,"Unexpectedly large native texture fixture.");
        if (interlaced)
        {
            // Odd output dimensions exercise every source stripe and
            // alternate scanline parity with nearest minification.
            const int sample=257;
            var decoded=Host.MaterialInput16(png,sample,32,false,true);
            for (int y=0;y<sample;y++)
            for (int x=0;x<sample;x++)
            {
                int sx=(2*x+1)*side/(2*sample),sy=(2*y+1)*side/(2*sample);
                var row=(sy&128)==0 ? color : mask;
                for (int c=0;c<4;c++)
                    Require(decoded[(y*sample+x)*4+c]==BinaryPrimitives.ReadUInt16BigEndian(row.AsSpan(sx*8+c*2)),
                        "A sampled interlaced texel changed during import.");
            }
        }
        File.WriteAllBytes(Path.Combine(output,"Detail.png"),png);
        return Convert.ToHexString(SHA256.HashData(png));
    }

    // Each Adam7 pass has its own set of filtered rows. For a full 8K
    // RGBA16 input their total length exceeds the decoder's initial
    // non-interlaced estimate. Store only two rows per pass in the test.
    private static byte[] Adam7Detail(int side,byte[] color,byte[] mask)
    {
        const int streamStart=41;
        using var output=new MemoryStream();
        output.Position=streamStart;
        using (var zlib=new ZLibStream(output,CompressionLevel.Optimal,true))
        {
            void Pass(int x,int y,int dx,int dy)
            {
                byte[] Row(byte[] input)
                {
                    var row=new byte[1+8*((side-x+dx-1)/dx)];
                    for (int i=x,j=1;i<side;i+=dx,j+=8) input.AsSpan(i*8,8).CopyTo(row.AsSpan(j));
                    row[0]=1; // PNG Sub predictor relative to the preceding pixel of this pass.
                    for (int i=row.Length-1;i>8;--i) row[i]=unchecked((byte)(row[i]-row[i-8]));
                    return row;
                }
                var a=Row(color);
                var b=Row(mask);
                for (int i=y;i<side;i+=dy) zlib.Write((i&128)==0 ? a : b);
            }
            Pass(0,0,8,8);
            Pass(4,0,8,8);
            Pass(0,4,4,8);
            Pass(2,0,4,4);
            Pass(0,2,2,4);
            Pass(1,0,2,2);
            Pass(0,1,1,2);
        }
        int count=checked((int)output.Length)-streamStart;
        output.SetLength(count+57);
        var bytes=output.GetBuffer().AsSpan(0,count+57);
        ReadOnlySpan<byte> signature=[137,80,78,71,13,10,26,10];
        signature.CopyTo(bytes);
        BinaryPrimitives.WriteInt32BigEndian(bytes[16..],side);
        BinaryPrimitives.WriteInt32BigEndian(bytes[20..],side);
        bytes[24]=16;
        bytes[25]=6;
        bytes[28]=1;
        ViewportPng.Chunk(bytes[8..],"IHDR"u8,13);
        ViewportPng.Chunk(bytes[33..],"IDAT"u8,count);
        ViewportPng.Chunk(bytes[(45+count)..],"IEND"u8,0);
        return output.ToArray();
    }

    private static string DetailBoard(string output)
    {
        using (var data=new BinaryWriter(File.Create(Path.Combine(output,"Board.bin"))))
        {
            // Magnify a 16 by 16 patch straddling the color/mask boundary
            // at row 3200. Keep both derivatives below one source texel.
            const float left=3072f/8192,right=3088f/8192,top=3192f/8192,bottom=3208f/8192;
            foreach (float f in new float[]{-1,-1,0,1,-1,0,1,1,0,-1,1,0,
                left,bottom,right,bottom,right,top,left,top}) data.Write(f);
            foreach (ushort i in new ushort[]{0,1,2,2,3,0}) data.Write(i);
        }
        string source=Path.Combine(output,"Board.gltf");
        File.WriteAllText(source,"""
        {
          "asset":{"version":"2.0"},"extensionsUsed":["KHR_materials_unlit"],"scene":0,"scenes":[{"nodes":[0,1]}],
          "nodes":[{"name":"Pattern","mesh":0},{"name":"Backing","mesh":1,"translation":[0,0,-0.05],"scale":[1.1,1.1,1]}],
          "buffers":[{"uri":"Board.bin","byteLength":92}],
          "bufferViews":[{"buffer":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":32},
            {"buffer":0,"byteOffset":80,"byteLength":12}],
          "accessors":[{"bufferView":0,"componentType":5126,"type":"VEC3","count":4,"min":[-1,-1,0],"max":[1,1,0]},
            {"bufferView":1,"componentType":5126,"type":"VEC2","count":4},
            {"bufferView":2,"componentType":5123,"type":"SCALAR","count":6}],
          "images":[{"uri":"Detail.png"}],"textures":[{"source":0,"sampler":0}],
          "samplers":[{"magFilter":9728,"minFilter":9728,"wrapS":33071,"wrapT":33071}],
          "materials":[{"name":"Detail","extensions":{"KHR_materials_unlit":{}},"alphaMode":"MASK",
            "alphaCutoff":0.5025,"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}},
            {"name":"Green","extensions":{"KHR_materials_unlit":{}},"pbrMetallicRoughness":{"baseColorFactor":[0,1,0,1]}}],
          "meshes":[{"name":"Detail","primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":2,"material":0}]},
            {"name":"Backing","primitives":[{"attributes":{"POSITION":0},"indices":2,"material":1}]}]
        }
        """);
        return source;
    }

    private static async Task<int> NativeDetailChecks(string output,bool raster,bool interlaced)
    {
        if (Path.Exists(output)) throw new IOException("Choose a fresh native texture test directory.");
        Directory.CreateDirectory(output);
        string digest=DetailPattern(output,interlaced);
        string project=Path.Combine(output,"Project");
        await GameWorkspace.FromModel(project,"Native detail",new(DetailBoard(output),64,0));
        using (var session=new Session(Options.Read(["--project",project,"--trust-project","--stdio",
            "--profile",Path.Combine(output,"Profile")])))
        {
            await session.Start();
            Require(session.StartupIssue==null,session.StartupIssue+" "+session.CompilerOutput);
            var asset=ModelAssets(session.Project).Single(a=>a.Kind==AssetKind.Material && a.Name=="Detail");
            var doc=new GraphLibrary(session).Fork(asset.Id,"Detail",session.Token);
            var image=doc.Maps[doc.Graph.Current(1,0).Map!];
            Require(image is {Width:8192,Height:8192,HighPrecision:true} && image.Digest==digest &&
                image.Bytes==image.EncodedBytes,"The material graph replaced or expanded the original PNG16.");
            await ExportModel(session,output,ModelSnapshot(session.Project));
        }
        ModelTimings(output,"Exported");
        Console.WriteLine($"Verified an 8192 × 8192 RGBA16 source, graph fork and exported pack (Adam7 {interlaced}).");
        if (!raster) return 0;
        // The source session and packed verification project are closed
        // before starting this bounded offscreen, raster-only Player run.
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(3));
        await VerifyModelPlayer(output,true,limit.Token,6L<<30);
        VerifyDetailFrame(output);
        return 0;
    }

    private static void VerifyDetailFrame(string output)
    {
        using var bitmap=SKBitmap.Decode(Path.Combine(output,"Player.png"));
        Require(bitmap.Width==640 && bitmap.Height==360,"Unexpected detail capture extent.");
        int Bars(int y,bool mask)
        {
            int current=0,previous=0,length=0,count=0;
            for (int x=0;x<bitmap.Width;x++)
            {
                var c=bitmap.GetPixel(x,y);
                int r=c.Red,g=c.Green,b=c.Blue;
                int key=mask ?
                    Math.Min(r,b)>g+35 ? 1 : g>Math.Max(r,b)+35 ? 2 : 0 :
                    r>Math.Max(g,b)+35 ? 1 : b>Math.Max(r,g)+35 ? 2 : 0;
                if (key==current) length++;
                else {current=key;length=1;}
                if (length==3 && key!=0 && key!=previous) {previous=key;count++;}
            }
            return count;
        }
        var rows=Enumerable.Range(0,bitmap.Height).Select(y=>new {Y=y,Color=Bars(y,false),Mask=Bars(y,true)}).ToArray();
        File.WriteAllBytes(Path.Combine(output,"Bars.json"),JsonSerializer.SerializeToUtf8Bytes(rows,Json));
        int color=rows.Count(row=>row.Color>=12),mask=rows.Count(row=>row.Mask>=12);
        Console.WriteLine($"Resolved 12 or more color bars on {color} rows and 16-bit masks on {mask} rows.");
        Require(color>=12,"The exported Player did not resolve native high-frequency color.");
        Require(mask>=12,"The exported Player did not distinguish 16-bit opacity values that collapse to one byte.");
    }
}
