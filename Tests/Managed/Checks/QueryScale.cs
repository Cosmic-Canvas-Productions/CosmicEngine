using Cosmic;
using System.Diagnostics;
using System.Globalization;
using System.Numerics;
using System.Runtime.InteropServices;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

// Mirrors CosmicPhysicsProbe --query-scale without borrowing any native
// test inputs. Bind the real authored scene through the public host API.
internal static class QueryScale
{
    private const int Warm=24;
    private static ulong Id(int slot) => ((ulong)slot+1)*0x100000001ul;
    private static Vector3 Position(int slot) => new(3*(slot%64),3*(slot/64),0);

    private static void WriteScene(Stream stream)
    {
        using var writer=new Utf8JsonWriter(stream);
        static string Number(ulong id) => id.ToString(CultureInfo.InvariantCulture);
        writer.WriteStartObject();
        writer.WriteNumber("cosmicScene",3);
        writer.WriteString("lastId",Number(Id(4095)));
        writer.WriteStartArray("objects");
        for (int i=0; i<4096; ++i)
        {
            writer.WriteStartObject();
            writer.WriteString("id",Number(Id(i)));
            writer.WriteString("parent","0");
            writer.WriteString("name","Fixture");
            writer.WriteStartArray("local");
            var pose = Matrix4x4.CreateTranslation(Position(i));
            foreach (float f in MemoryMarshal.Cast<Matrix4x4,float>(new ReadOnlySpan<Matrix4x4>(in pose)))
                writer.WriteNumberValue(f);
            writer.WriteEndArray();
            writer.WriteStartObject("body");
            writer.WriteString("motion","static");
            writer.WriteNumber("layer",i%8);
            if (i%8==4) writer.WriteBoolean("sensor",true);
            writer.WriteStartObject("collider");
            switch (i%3)
            {
                case 0:
                    writer.WriteString("type","box");
                    writer.WriteStartArray("halfExtents");
                    for (int n=0; n<3; ++n) writer.WriteNumberValue(.5f);
                    writer.WriteEndArray();
                    break;
                case 1:
                    writer.WriteString("type","sphere");
                    writer.WriteNumber("radius",.5f);
                    break;
                default:
                    writer.WriteString("type","capsule");
                    writer.WriteNumber("radius",.5f);
                    writer.WriteNumber("halfCylinderLength",.25f);
                    break;
            }
            writer.WriteEndObject();
            writer.WriteEndObject();
            writer.WriteEndObject();
        }
        writer.WriteEndArray();
        writer.WriteEndObject();
    }

    private static void Prepare(Span<ShapeQuery> queries, Span<int> targets, int tick)
    {
        for (int i=0; i<queries.Length; ++i)
        {
            int slot=(i*197+tick*257)%4096;
            if (i%3==2) slot=slot/64*64+slot%57;
            targets[i]=slot;
            var at=Position(slot);
            Vector3 delta=default;
            if (i%3==0) { at.Z=3; delta.Z=-6; }
            if (i%3==1) at.Z=.5f;
            if (i%3==2) { at.X-=1.25f; delta.X=24; }
            var shape=((i/3+tick)%3) switch
            {
                0=>Collider.Box(new(.25f)),
                1=>Collider.Sphere(.25f),
                _=>Collider.Capsule(.25f,.125f)
            };
            queries[i]=new(shape,at,delta,includeSensors:true);
        }
    }

    private static void Submit(Project game, Revision revision, string mode, ReadOnlySpan<ShapeQuery> queries,
                               ReadOnlySpan<int> targets, Span<ShapeHit> hits)
    {
        if (mode=="batch") game.QueryShapes(revision,queries,hits);
        else if (mode=="single")
        {
            for (int i=0; i<queries.Length; ++i) hits[i]=game.QueryShape(revision,in queries[i]);
        }
        else
        {
            Span<ShapeHit> prefix=stackalloc ShapeHit[3];
            for (int i=0; i<queries.Length; ++i)
            {
                var page=game.QueryAll(revision,in queries[i],prefix);
                hits[i]=prefix[0];
                if (i%3!=2) Check(page.Count==1 && !page.Truncated,"Single obstacle count");
                else Check(page is { Count:3, Total:8, Truncated:true } &&
                           prefix[1].ObjectId==Id(targets[i]+1) && prefix[2].ObjectId==Id(targets[i]+2),
                           "Lane prefix or count");
            }
        }
    }

    internal static void Run(int requests, int ticks, string mode, string path)
    {
        if (requests is <1 or >65536 || ticks is <1 or >100000 || mode is not ("batch" or "single" or "prefix"))
            throw new ArgumentException("Expected 1..65536 queries, 1..100000 steps and batch, single or prefix");
        var directory=Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(path))!).FullName;
        string source=Path.Combine(directory,"Lane-"+Guid.NewGuid().ToString("N")+".scene.json");
        using var output=new FileStream(path,FileMode.CreateNew,FileAccess.Write);
        var input=new FileStream(source,FileMode.CreateNew,FileAccess.Write);
        try
        {
            using (input) WriteScene(input);
            using var game=new Project(source);
            var authored=game.WorldDigest(game.State.Revision);
            game.Play(game.State.Revision);
            var revision=game.State.Revision;
            Check(game.PhysicsStatus(revision) is { Bodies:4096, Active:0 },"Incorrect shape world");
            var queries=new ShapeQuery[requests];
            var hits=new ShapeHit[requests];
            var targets=new int[requests];
            var times=new long[Warm+ticks];
            var trace=new ulong[times.Length];
            ulong hash=14695981039346656037ul;
            long allocated=0;
            for (int tick=0; tick<times.Length; ++tick)
            {
                Prepare(queries,targets,tick);
                long before=GC.GetAllocatedBytesForCurrentThread();
                long start=Stopwatch.GetTimestamp();
                Submit(game,revision,mode,queries,targets,hits);
                times[tick]=Stopwatch.GetElapsedTime(start).Ticks*100;
                allocated+=GC.GetAllocatedBytesForCurrentThread()-before;
                for (int i=0; i<requests; ++i)
                {
                    ref readonly var hit=ref hits[i];
                    float fraction=i%3==0 ? 2.25f/6 : i%3==1 ? 0 : .5f/24;
                    Check(hit.ObjectId==Id(targets[i]) && hit.Sensor==(targets[i]%8==4) &&
                          Math.Abs(hit.Fraction-fraction)<.0005f && hit.Depth>=0 &&
                          (i%3==1 ? Math.Abs(hit.Depth-.25f)<.001f : hit.Depth==0),
                          "Shape query target, travel or overlap mismatch");
                }
                foreach (byte value in MemoryMarshal.AsBytes(hits.AsSpan()))
                    hash=unchecked((hash^value)*1099511628211ul);
                trace[tick]=hash;
            }
            Check(allocated==0 && game.State.Revision==revision && game.WorldDigest(revision)==authored,
                  $"Query changed state or allocated {allocated} bytes");
            game.Stop(revision);
            Check(game.WorldDigest(game.State.Revision)==authored,"Query changed edit scene");
            using var writer=new StreamWriter(output);
            writer.WriteLine("Tick,Measured,Nanoseconds,Digest");
            for (int i=0; i<times.Length; ++i)
                writer.WriteLine(FormattableString.Invariant($"{i+1},{(i>=Warm ? 1 : 0)},{times[i]},{trace[i]:x}"));
            Console.WriteLine($"Queries={mode} Count={requests} Steps={times.Length} Bytes={allocated} Digest={hash:x}");
        }
        finally { File.Delete(source); }
    }
}
