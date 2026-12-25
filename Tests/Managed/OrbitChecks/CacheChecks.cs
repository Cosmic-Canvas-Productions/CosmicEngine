using System.Diagnostics;
using System.Security.Cryptography;
using Cosmic.Studio;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static int PreviewCapacity(string output)
    {
        if (Path.Exists(output)) throw new IOException("Use a new preview capacity folder.");
        Directory.CreateDirectory(output);
        var pixels=new byte[PreviewStore.Side*PreviewStore.Side*4];
        new Random(73).NextBytes(pixels);
        var folder=Path.Combine(output,"Profile");
        var first=new PreviewStore(folder,new(),_=>true);
        var other=new PreviewStore(folder,new(),_=>true,false);
        string Key(int id)=>PreviewStore.Hash("Preview "+id);
        foreach (int side in new[]{0,31,PreviewStore.Side+1})
        {
            try {first.Store(Key(0),pixels,side);throw new Exception("Invalid CPU sampling size entered the cache.");}
            catch (ArgumentException) {}
        }
        Require(first.Store(Key(0),pixels,72),"Could not write first preview");
        using (var tile=other.TryRead(Key(0)))
            Require(tile is {Cached:true,RasterSide:72} && tile.Bgra.SequenceEqual(pixels),
                "The shared cache lost its actual sampling size or expanded pixels.");
        long size=first.Scan().Occupied;
        var p=first.Policy;
        first.Configure(p.Store,false,2*size,p.KeepFree);
        Require(other.Store(Key(1),pixels),"Could not fill shared cache");
        bool overflow=first.Store(Key(2),pixels);
        var full=other.Scan();
        int trims=0;
        var offline=new PreviewStore(folder,new(),_=>false,false);
        offline.Trimmed+=receipt=>
        {
            Require(receipt.Reclaimed==0 && receipt.Shortfall>0,"Removed previews without regeneration inputs");
            trims++;
        };
        first.Configure(p.Store,true,2*size,p.KeepFree);
        for (int i=0;i<24;i++) Require(!offline.Store(Key(100+i),pixels),"Cached over protected entries");
        Require(trims==1 && other.Scan().Occupied==full.Occupied,"Repeated scans or changed protected bytes on a full cache");
        first.Configure(p.Store,false,64*size,p.KeepFree);
        for (int i=full.Entries.Length;i<64;i++)
            Require(first.Store(Key(i),pixels),"Thumbnail population failed");
        var rows=first.Scan();
        Require(rows.Entries.Length==64 && rows.Reclaimable==64*size,"Expected 64 verified previews");
        var times=new List<double>(30);
        var allocations=new List<long>(30);
        for (int i=0;i<32;i++)
        {
            long baseline=GC.GetAllocatedBytesForCurrentThread(),start=Stopwatch.GetTimestamp();
            var measured=other.Scan();
            double ms=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            long allocated=GC.GetAllocatedBytesForCurrentThread()-baseline;
            Require(measured.Occupied==64*size && measured.Reclaimable==64*size,"Scan changed a cache entry");
            if (i>=2) {times.Add(ms);allocations.Add(allocated);}
        }
        allocations.Sort();
        var summary=new{size,overflow,sharedLimit=2*size,afterWrite=full.Occupied,fullCacheScans=trims,perScan=rows.Occupied,
            samples=times.Count,ms=Pace.Times(times),medianBytes=allocations[15],worstBytes=allocations[^1]};
        string report=System.Text.Json.JsonSerializer.Serialize(summary,Json);
        File.WriteAllText(Path.Combine(output,"Capacity.json"),report);
        Console.WriteLine(report);
        Require(!overflow && full.Occupied==2*size,"A second editor exceeded the shared thumbnail budget.");
        Require(allocations[15]<size*12,"Scans are retaining or allocating full thumbnails per row.");
        return 0;
    }

    private static object CacheCheck(string output,byte[] pixels)
    {
        var folder=Path.Combine(output,"Storage");
        var budget=new DiskBudget();
        var keys=Enumerable.Range(0,12).Select(i=>PreviewStore.Hash("Test "+i)).ToArray();
        var live=keys[..^1].ToHashSet();
        var first=new PreviewStore(folder,budget,live.Contains);
        var other=new PreviewStore(folder,new(),live.Contains,false);
        var policy=first.Policy;
        string PathOf(int index)=>Path.Combine(first.Location,keys[index]+".cthumb");
        var elapsed=new List<double>();
        int[] indexes=[0,1,2,3,4,5,11];
        foreach (var index in indexes)
            Require(first.Store(keys[index],pixels),"Failed to populate test preview "+index);
        long size=new FileInfo(PathOf(0)).Length;
        string unknown=Path.Combine(first.Location,"Authored.txt");
        File.WriteAllText(unknown,"Never remove this file.");
        string partial=Path.Combine(first.Location,".interrupted.part");
        File.WriteAllText(partial,"Interrupted conversion");
        for (int i=0;i<110;++i)
        {
            long start=Stopwatch.GetTimestamp();
            using var reader=other.TryRead(keys[1]) ?? throw new Exception("Could not verify the retained bytes");
            if (i>=10) elapsed.Add(Stopwatch.GetElapsedTime(start).TotalMilliseconds);
            Require(reader.Bgra.SequenceEqual(pixels),"Changed image");
        }
        first.Pin(policy.Store,keys[0],true);
        using var lease=other.TryRead(keys[1]) ?? throw new Exception("Missing second reader.");
        var preview=first.Scan();
        Require(!preview.Automatic && preview.Pinned==size && preview.Active==size && preview.Reclaimable==4*size,
            "Preview misclassified pinned, active or offline entries");
        using var later=other.TryRead(keys[2]);
        using (var writer=File.OpenWrite(PathOf(3))) writer.WriteByte(0x33);
        var changed=SHA256.HashData(File.ReadAllBytes(PathOf(3)));
        var result=first.Clean(preview,preview.Reclaimable);
        Require(result is {Removed:2,Skipped:2} && result.Shortfall==2*size && result.Reclaimed==2*size &&
            new[]{0,1,2,3,11}.All(i=>File.Exists(PathOf(i))) && !File.Exists(PathOf(4)) && !File.Exists(PathOf(5)) &&
            File.Exists(unknown) && File.Exists(partial) && changed.SequenceEqual(SHA256.HashData(File.ReadAllBytes(PathOf(3)))),
            "Cleanup failed closed-loop verification");
        first.Configure(policy.Store,true,7*size,policy.KeepFree);
        var approved=other.Scan();
        first.Configure(policy.Store,false,7*size,policy.KeepFree);
        bool denied=false;
        try {other.Clean(approved,size,true);}
        catch (InvalidOperationException) {denied=true;}
        Require(denied && !other.Policy.Automatic,"Stale consent accepted");
        first.Pin(policy.Store,keys[0],false);
        Require(first.Store(keys[4],pixels),"Regeneration failed");
        TrimReceipt? automatic=null;
        first.Trimmed+=x=>automatic=x;
        first.Configure(policy.Store,true,7*size,policy.KeepFree);
        Require(first.Store(keys[5],pixels) && automatic is {Removed:>0} && File.Exists(PathOf(1)) && File.Exists(PathOf(2)),
            "Automatic cleanup ignored the bounded policy");
        var old=first.Location;
        var moved=Path.Combine(output,"NewStore");
        Directory.CreateDirectory(moved);
        first.Relocate(moved,null);
        var fresh=other.Scan();
        Require(!fresh.Automatic && fresh.Occupied==0 && fresh.Store!=policy.Store && File.Exists(unknown) &&
            Directory.Exists(old) && File.Exists(partial),"A move carried consent or touched the previous location");
        bool full=false;
        budget.KeepFree=new DriveInfo(Path.GetPathRoot(moved)!).TotalSize;
        try {first.Store(keys[6],pixels);}
        catch (IOException e) when (e.Message.Contains("Insufficient space")) {full=true;}
        Require(full && other.Scan().Occupied==0 && budget.Pending(moved)==0,"Reserve did not protect low free space.");
        return new{size,preview.Active,preview.Pinned,preview.Reclaimable,preview.Other,preview.Occupied,result,
            automatic,revoked=denied,moved=fresh.Store,simulatedFull=full,hitsMs=Pace.Times(elapsed)};
    }
}
