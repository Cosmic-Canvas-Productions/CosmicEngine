using Cosmic.Studio;
using System.Buffers.Binary;
using System.Diagnostics;
using System.IO.Compression;
using System.Security.Cryptography;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // A real RGBA PNG, with stored deflate blocks. Bounded scanline and
    // chunk buffers keep the fixture itself from consuming a second image.
    private static void StoredPng(string path,int side,int seed)
    {
        using var output=File.Create(path);
        Span<byte> header=stackalloc byte[33];
        header.Clear();
        ReadOnlySpan<byte> signature=[137,80,78,71,13,10,26,10];
        signature.CopyTo(header);
        BinaryPrimitives.WriteInt32BigEndian(header[16..],side);
        BinaryPrimitives.WriteInt32BigEndian(header[20..],side);
        header[24]=8;
        header[25]=6;
        ViewportPng.Chunk(header[8..],"IHDR"u8,13);
        output.Write(header);
        using var data=new MemoryStream((2<<20)+12);
        data.Position=8;
        void FlushBlock()
        {
            int length=(int)data.Position-8;
            if (length==0) return;
            var bytes=data.GetBuffer().AsSpan(0,length+12);
            ViewportPng.Chunk(bytes,"IDAT"u8,length);
            output.Write(bytes);
            data.Position=8;
        }
        byte[] row=new byte[side*4+1];
        for (int x=0;x<side;x++)
        {
            row[x*4+1]=(byte)(101+(x+seed*3)%48);
            row[x*4+2]=(byte)(103+(x/5+seed)%38);
            row[x*4+3]=245;
            row[x*4+4]=255;
        }
        using (var zlib=new ZLibStream(data,CompressionLevel.NoCompression,true))
        {
            for (int y=0;y<side;y++)
            {
                row[2]=(byte)(102+(y+seed)%38);
                zlib.Write(row);
                if (data.Position>1<<20) FlushBlock();
            }
        }
        FlushBlock();
        ViewportPng.Chunk(header,"IEND"u8,0);
        output.Write(header[..12]);
    }

    private static int GraphStorageChecks(string output,bool large)
    {
        if (Path.Exists(output)) throw new IOException("Choose a fresh material storage test directory.");
        string scratch=Path.Combine(output,"Temporary"),file=Path.Combine(output,"Image.png");
        Directory.CreateDirectory(scratch);
        var space=new DiskBudget();
        int Count()=>Directory.EnumerateFiles(scratch).Count();
        void Clean()=>Require(Count()==0 && space.Pending(scratch)==0,"A temporary image or reservation survived its owner.");
        static void Throws<T>(Action action) where T:Exception
        {
            try {action();}
            catch (T) {return;}
            throw new InvalidOperationException("Expected "+typeof(T).Name);
        }
        // Force even a tiny source through the low-memory path.
        using (var work=new GraphInputs(space:space,resident:GraphLibrary.MapLimit,scratch:scratch))
        {
            using var cancel=new CancellationTokenSource();
            Throws<OperationCanceledException>(()=>work.Capture(8192,true,span=>cancel.Cancel(),cancel.Token));
            Clean();
            Throws<IOException>(()=>work.Capture(8192,true,span=>throw new IOException(),default));
            Clean();
            Throws<InvalidDataException>(()=>work.Capture(8192,true,span=>span.Clear(),default));
            Clean();
            Throws<InvalidDataException>(()=>work.Capture(GraphMap.MaximumEncodedBytes+1L,true,span=>{},default));
            Clean();
            var pixel=SurfaceImages.Encode16([64,63,255,254,1,2,127,128],1,1,default);
            var high=work.Capture(pixel.Length,true,span=>pixel.CopyTo(span),default);
            Require(high is {ResidentBytes:0,HighPrecision:true} && high.WorkingBytes(512)==8 && Count()==1,
                "A one-pixel 16-bit snapshot expanded.");
            var duplicate=work.Capture(pixel.Length,true,span=>pixel.CopyTo(span),default);
            Require(high==duplicate && Count()==1,"A repeated image kept two files.");
            var inline=new GraphMap(pixel,source:true);
            Require(inline.ResidentBytes==pixel.Length && inline.Digest==high.Digest &&
                high.Working(128,0,true,false).Pixel(0,0,true)==inline.Working(128,0,true,false).Pixel(0,0,true),
                "Memory and disk disagree on a 16-bit pixel.");
            using var stop=new CancellationTokenSource();
            stop.Cancel();
            Throws<OperationCanceledException>(()=>high.ReadBytes(data=>
            {
                GraphImage.WriteNew(Path.Combine(scratch,"Canceled.image"),data,stop.Token);
                return true;
            }));
        }
        Clean();
        var tiny=GraphMap.Encode([1,2,3,255],1);
        GraphImage.WriteNew(file,tiny,default);
        Throws<IOException>(()=>GraphImage.WriteNew(file,[1,2,3],default));
        Require(File.ReadAllBytes(file).SequenceEqual(tiny) && !Directory.EnumerateFiles(output,"*.tmp").Any(),
            "Retrying a write replaced an existing file or left a staged image behind.");
        using (var work=new GraphInputs(available:tiny.Length,space:space,scratch:scratch))
        {
            var a=work.Capture(tiny.Length,true,target=>tiny.CopyTo(target),default);
            var b=work.Capture(tiny.Length,true,target=>tiny.CopyTo(target),default);
            Require(a==b && a.ResidentBytes==tiny.Length,"Identical in-memory content used the quota twice.");
        }
        StoredPng(file,1536,25);
        using (var work=new GraphInputs(space:space,scratch:scratch))
        {
            var image=work.Read(file,false,default);
            using var eager=new GraphMap(File.ReadAllBytes(file));
            var graph=SurfaceGraph.New("Brush").Change(new(1,SurfaceOp.Texture,"Pattern",28,38,[],Map:image.Digest));
            var reference=new SurfaceProgram(graph,0,new Dictionary<string,GraphMap>{{eager.Digest,eager}}).Bake(107,default);
            Require(image is {OriginalPixels:true,ResidentBytes:0} && image.WorkingBytes(107)==1536L*1536*4 &&
                image.Digest==eager.Digest && Count()==1,"Loading a graph retained a large file or lost its native grid.");
            StoredPng(file,1536,26);
            var other=work.Read(file,false,default);
            var branch=graph.Change(graph.Current(1,0) with {Map=other.Digest});
            using var draft=new GraphDocument(branch,work.Take(),null);
            draft.Prune([graph]);
            Require(Count()==2,"An undo image was released too soon.");
            var restored=draft with {Graph=graph};
            restored.Prune([branch]);
            Require(Count()==2 && new SurfaceProgram(graph,0,restored.Maps).Bake(107,default).Base.SequenceEqual(reference.Base),
                "Undo or source replacement changed the procedural pixel grid.");
            restored.Prune([]);
            Require(Count()==1 && !restored.Maps.ContainsKey(other.Digest),"A discarded redo branch left an unused image.");
            Throws<ObjectDisposedException>(()=>other.ReadBytes(data=>data.Length));
            var saved=new GraphDocument(graph,new(){{image.Digest,image}},new("Document","Review"));
            draft.ReleaseExcept(saved);
            Require(Count()==1 && image.ReadBytes(data=>data.Length)==image.EncodedBytes,
                "Saving closed a retained input.");
        }
        Clean();
        Console.WriteLine("Passed cancellation, invalid inputs, shared images, 16-bit planes, native pixels, undo, redo and cleanup.");
        if (!large) return 0;

        long start=GC.GetTotalAllocatedBytes(true);
        using (var work=new GraphInputs(space:space,scratch:scratch))
        {
            for (int i=0;i<8;i++)
            {
                StoredPng(file,8192,i);
                var captured=work.Read(file,true,default);
                Require(captured is {Width:8192,Height:8192,ResidentBytes:0,Deferred:true} && Count()==i+1,
                    "An 8K image was resized, duplicated or left in managed memory.");
            }
            long logical=work.Maps.Values.Sum(x=>x.Bytes);
            Require(logical>2L<<30 && work.Maps.Count==8 && work.Maps.Values.Sum(x=>x.ResidentBytes)==0,
                "Did not exercise more than 2 GiB of independent encoded input.");
            int index=0;
            foreach (var map in work.Maps.Values)
            {
                string saved=Path.Combine(output,$"Map{index++}.png");
                map.ReadBytes(data=>{GraphImage.WriteNew(saved,data,default);return true;});
                using var result=File.OpenRead(saved);
                Require(result.Length==map.EncodedBytes && Convert.ToHexString(SHA256.HashData(result))==map.Digest,
                    "Streaming changed the bytes of a stored 8K texture.");
            }
            long allocated=GC.GetTotalAllocatedBytes(true)-start;
            Require(allocated<128L<<20,"The storage check copied full encoded arrays into managed memory.");
            Console.WriteLine($"Verified {logical:N0} encoded bytes from eight 8K maps, {allocated:N0} managed bytes allocated, " +
                $"{Process.GetCurrentProcess().PeakWorkingSet64:N0} peak process working set bytes.");
        }
        Clean();
        return 0;
    }
}
