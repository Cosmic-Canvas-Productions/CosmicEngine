using Cosmic;
using System.Diagnostics;
using System.Globalization;
using System.Numerics;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text.Json;

namespace Yard;

internal readonly record struct Plan(uint Mode,uint Variant,int Count);
internal readonly record struct Tick(long Total,Stages Native,long Bytes);

internal static class Program
{
    internal static Plan Current;
    internal static Stages LastTick;
    private static readonly Guid Id=new("98e172d7-ff3d-4c7e-93d8-c233e640877c");
    private static readonly Matrix4x4 Child=new(0,0,-1,0,0,1,0,0,1,0,0,0,-.25f,1.5f,.125f,1);

    private static void Check(bool success,string error)
    {
        if (!success) throw new InvalidOperationException(error);
    }

    private static unsafe Packet[] Reference(uint ticks,ReadOnlySpan<byte> payload)
    {
        var result=new Packet[Current.Count];
        fixed (Packet* packets=result)
        fixed (byte* bytes=payload)
            Check(Native.yard_reference(Current.Mode,(uint)result.Length,ticks,packets,bytes,(uint)payload.Length)==0,
                  "Reference simulation failed");
        return result;
    }

    private static bool Mobile(int i)=>Current.Mode switch
    {
        1=>(i&63)==((17*(i>>6)+33)&63),
        2=>(i&1)==0,
        _=>true
    };

    private static Matrix4x4 Pose(in Packet p)=>Matrix4x4.CreateTranslation(p.X,0,p.Z);

    private static int Scene(string path)
    {
        var rows=Reference(0,[]);
        using var stream=File.Open(path,FileMode.CreateNew);
        using var json=new Utf8JsonWriter(stream);
        json.WriteStartObject();
        json.WriteNumber("cosmicScene",1);
        json.WriteString("lastId",(2*rows.Length+1).ToString(CultureInfo.InvariantCulture));
        json.WriteStartArray("objects");
        int attached=0;
        void Add(int id,int parent,Matrix4x4 local,string? script)
        {
            json.WriteStartObject();
            json.WriteString("id",id.ToString(CultureInfo.InvariantCulture));
            json.WriteString("parent",parent.ToString(CultureInfo.InvariantCulture));
            json.WriteString("name",id==1 ? "Clock" : parent==0 ? "Carrier" : "Load");
            json.WriteStartArray("local");
            foreach (float f in MemoryMarshal.Cast<Matrix4x4,float>(new ReadOnlySpan<Matrix4x4>(in local)))
                json.WriteNumberValue(f);
            json.WriteEndArray();
            if (script!=null)
            {
                json.WriteStartArray("scripts");
                json.WriteStringValue(script);
                json.WriteEndArray();
                ++attached;
            }
            json.WriteEndObject();
            if (json.BytesPending>=1<<20) json.Flush();
        }
        Add(1,0,Matrix4x4.Identity,"8001");
        for (int i=0;i<rows.Length;++i)
        {
            Add(2*i+2,0,Pose(rows[i]),Mobile(i) ? "8002" : null);
            Add(2*i+3,2*i+2,Child,null);
        }
        json.WriteEndArray();
        json.WriteEndObject();
        return attached;
    }

    private static string Validate(Project game,SaveSnapshot saved)
    {
        Check(saved.GameId==Id && saved.Count==1 && saved[0].Key==new SaveKey(8001,1) && saved[0].Version==1,
              "Expected the controller's single save record");
        var rows=Reference(checked((uint)saved.Tick),saved[0].Payload);
        Check(game.State.Count==1+2*rows.Length,"Missing published proxies");
        for (int i=0;i<rows.Length;++i)
        {
            var root=game.At((uint)(2*i+1));
            var child=game.At((uint)(2*i+2));
            var pose=Pose(rows[i]);
            Check(root.Id==(ulong)(2*i+2) && root.Parent==0 && root.World==pose && root.Local==pose &&
                child.Id==root.Id+1 && child.Parent==root.Id && child.Local==Child && child.World==Child*pose &&
                root.VisibleInHierarchy && child.VisibleInHierarchy,"Wrong root or attached load");
        }
        return Convert.ToHexString(SHA256.HashData(saved[0].Payload));
    }

    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    private static void Step(Project project,Span<Tick> samples)
    {
        for (int i=0;i<samples.Length;++i)
        {
            long cost=GC.GetAllocatedBytesForCurrentThread();
            long start=Stopwatch.GetTimestamp();
            project.Advance(project.State.Revision,1);
            long elapsed=Stopwatch.GetTimestamp()-start;
            samples[i]=new(elapsed,LastTick,GC.GetAllocatedBytesForCurrentThread()-cost);
        }
    }

    private static long Stamp()=>Stopwatch.GetTimestamp();
    private static double Ms(long value)=>value*1000.0/Stopwatch.Frequency;

    // Drain the fixed-size profiler between timed chunks. A long study
    // never needs a larger ring inside the engine. A checkpoint midway
    // through the run may split a chunk at any even workload length.
    private static void Measure(Project game, Span<Tick> samples, Span<TickSample> history)
    {
        if (history.IsEmpty)
        {
            Step(game,samples);
            return;
        }
        for (int offset=0;offset<samples.Length;)
        {
            int count=Math.Min(Project.ProfileHistory,samples.Length-offset);
            Step(game,samples.Slice(offset,count));
            Check(game.ReadRecentProfile(history.Slice(offset,count)).Count==count,"Truncated phase trace");
            offset+=count;
        }
    }

    private static object Exercise(Project game,int scripts,int warm,int ticks,bool audit,bool profile)
    {
        ulong edit=game.WorldDigest(game.State.Revision);
        var history=profile ? new TickSample[ticks] : Array.Empty<TickSample>();
        if (profile) game.SetProfile(game.State.Revision,game.ReadProfile(0,[]).Version,ProfileMode.Phases,true);
        var samples=new Tick[warm+ticks];
        var repeat=new Tick[ticks/2];
        long begin=Stamp();
        game.Play(game.State.Revision);
        long open=Stamp()-begin;
        Step(game,samples.AsSpan(0,warm));
        using var process=Process.GetCurrentProcess();
        process.Refresh();
        var resident=process.PrivateMemorySize64;
        long allocated=game.ScriptAllocatedBytes;
        var commits=GC.CollectionCount(0);
        Measure(game,samples.AsSpan(warm,ticks/2),history.AsSpan(0,history.Length/2));
        long firstBytes=game.ScriptAllocatedBytes-allocated;
        int gc=GC.CollectionCount(0)-commits;
        long before=Stamp();
        var checkpoint=game.CaptureState(game.State.Revision);
        long save=Stamp()-before;
        var mid=game.WorldDigest(game.State.Revision);
        allocated=game.ScriptAllocatedBytes;
        commits=GC.CollectionCount(0);
        Measure(game,samples.AsSpan(warm+ticks/2,ticks/2),history.AsSpan(history.Length/2));
        long secondBytes=game.ScriptAllocatedBytes-allocated;
        gc+=GC.CollectionCount(0)-commits;
        if (profile)
        {
            for (int i=0;i<ticks;++i)
            {
                ref readonly var s=ref history[i];
                Check(s.Tick==(ulong)(warm+i+1) && s.FailedStage==TickStage.Complete &&
                      s.Callbacks.ManagedBytes==0 && s.Bindings==scripts,"Incomplete phase trace");
            }
            game.SetProfile(game.State.Revision,game.ReadProfile(0,[]).Version,ProfileMode.Off,true);
        }
        var end=game.WorldDigest(game.State.Revision);
        var expected=game.CaptureState(game.State.Revision);
        long stop=Stamp();
        game.Stop(game.State.Revision);
        stop=Stamp()-stop;
        Check(!game.State.Playing && game.WorldDigest(game.State.Revision)==edit,"Stop changed edit world");
        Check(checkpoint.Tick==(ulong)(warm+ticks/2) && expected.Tick==(ulong)(warm+ticks),"Wrong saved tick");
        var source=Current;
        uint target=source.Variant/3*3+(source.Variant+1)%3;
        Current=source with { Variant=target };
        before=Stamp();
        game.Play(game.State.Revision,checkpoint);
        long restore=Stamp()-before;
        Check(game.WorldDigest(game.State.Revision)==mid && game.RestoredTick==checkpoint.Tick,
              "The other store did not restore the world");
        Step(game,repeat);
        Check(game.WorldDigest(game.State.Revision)==end,"Restore changed the final world");
        var restored=game.CaptureState(game.State.Revision);
        Check(restored.Tick==expected.Tick && restored[0].Payload.SequenceEqual(expected[0].Payload),
              "Restore changed the final game data");
        string result=audit ? Validate(game,restored) : Convert.ToHexString(SHA256.HashData(restored[0].Payload));
        long repeatedBytes=game.ScriptAllocatedBytes;
        game.Stop(game.State.Revision);
        Check(game.WorldDigest(game.State.Revision)==edit,"Stopping the second store changed edit data");
        Current=source;
        long callerBytes=samples.Skip(warm).Sum(r=>r.Bytes);
        Check(callerBytes==0 && firstBytes==0 && secondBytes==0,"Managed allocation on a measured tick");
        Check(samples.All(s=>s.Total>0 && s.Native.Change>=0 && s.Native.Flecs>=0),
            "Missing tick metrics");
        return new
        {
            Source=source,Destination=target,Scripts=scripts,Objects=game.State.Count,Frequency=Stopwatch.Frequency,
            Warmup=warm,Ticks=ticks,Edit=edit.ToString("x16"),Mid=mid.ToString("x16"),End=end.ToString("x16"),
            Payload=result,SaveBytes=checkpoint.StoredBytes,StartMs=Ms(open),StopMs=Ms(stop),
            SaveMs=Ms(save),RestoreMs=Ms(restore),PrivateBytes=resident,CallerBytes=callerBytes,
            CallbackBytes=firstBytes+secondBytes,RepeatCallbackBytes=repeatedBytes,MeasuredCollections=gc,
            Audit=audit,Samples=samples,Repeat=repeat,
            History=history.Select(s=>new {s.Tick,s.PrepareNs,s.DispatchNs,s.CommitNs,s.CheckpointNs,
                s.Bindings,s.Rows,s.Changes,s.Sparse,s.Callbacks.FixedNs}).ToArray()
        };
    }

    public static int Main(string[] args)
    {
        try
        {
            if (args.Length!=7) throw new ArgumentException("MODE STORE COUNT WARMUP TICKS audit|batch|profile FOLDER");
            CultureInfo.CurrentCulture=CultureInfo.InvariantCulture;
            uint kind=uint.Parse(args[0]),variant=uint.Parse(args[1]);
            int count=int.Parse(args[2]),warm=int.Parse(args[3]),ticks=int.Parse(args[4]);
            Check(kind<4 && variant<6 && count>=1024 && count<=65536 && BitOperations.IsPow2(count) &&
                warm>=1 && warm<=256 && ticks>=2 && (ticks&1)==0 && ticks<=4096-warm &&
                args[5] is "audit" or "batch" or "profile" && !Path.Exists(args[6]),"Invalid workload or output");
            Current=new(kind,variant,count);
            string root=Directory.CreateDirectory(args[6]).FullName;
            string file=Path.Combine(root,"Yard.scene.json");
            var scripts=Scene(file);
            using var game=new Project(Id,file,typeof(Program).Assembly,true,variant>=3 ? 4u : 1u);
            var results=Exercise(game,scripts,warm,ticks,args[5]!="batch",args[5]=="profile");
            using var stream=File.Open(Path.Combine(root,"Report.json"),FileMode.CreateNew);
            JsonSerializer.Serialize(stream,results);
            Console.WriteLine($"Passed scenario {kind} with backend {variant}, {scripts} scripts, {ticks} measured ticks.");
            return 0;
        }
        catch (Exception error)
        {
            Console.Error.WriteLine(error);
            return 1;
        }
    }
}
