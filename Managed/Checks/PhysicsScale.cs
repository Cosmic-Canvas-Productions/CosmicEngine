using Cosmic;
using System.Diagnostics;
using System.Globalization;
using System.Numerics;
using System.Runtime.InteropServices;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

// Reproduce Engine/Physics/TestWorld.hpp and Probe.cpp from ordinary C#
// components. Additional visual children exercise native scene publication.
[Script(2810)]
public sealed class ScaleController : Behaviour, IPlayReady, IAfterPhysics
{
    [Expose(1)] public int Count;
    [Expose(2)] public int Workers;
    [Expose(3)] public int Mode;
    [Expose(4)] public bool Trace;
    [Observe(5)] public int Low;
    [Observe(6)] public int High;
    [Observe(7)] public int Active;
    [Observe(8)] public int Events;
    [Observe(9)] public int Peak;
    private ulong digest = 14695981039346656037ul;

    internal sealed class Setup { internal int Mode; }

    public override void OnStart(ScriptContext item)
    {
        item.Shared<Setup>().Mode = Mode;
        item.Physics.Configure(new PhysicsSettings
        {
            Workers=(uint)Workers, Gravity=Mode>=3 ? Vector3.Zero : new(0,0,-9.81f),
            MaxCommands=Mode>=3 ? 2*Count : Count,
            MaxPairs=(uint)Math.Max(4096,Count*8), MaxConstraints=(uint)Math.Max(2048,Count*4),
            MaxContactEvents=(uint)Math.Max(1024,Count*4), ScratchBytes=(uint)((4<<20)+Count*2560)
        });
    }

    // Pool studies use one script and ordinary saved components. Body
    // IDs and the order of every command match the native probe.
    private int first, live;
    private BodyHandle[] reserve = [];

    public void OnReady(ScriptContext item)
    {
        if (Mode<3) return;
        reserve = new BodyHandle[Count];
        var world = item.Physics;
        Check(world.Stats.Suspended==Count && world.Stats.Active==0,"Invalid parked count");
        for (int i=0; i<Count; ++i)
            Check(world.TryGetBody(((ulong)i+1)*0x100000001ul,out reserve[i]) &&
                  world.Pose(reserve[i]).Suspended,"Missing parked slot");
    }

    public override void FixedUpdate(ScriptContext item)
    {
        if (Mode<3) return;
        var world = item.Physics;
        for (int j=0; j<live; ++j)
        {
            int i = (first+j)%Count;
            world.Suspend(reserve[i],new(i%64*2-63,i/64*2-63,-4),Quaternion.Identity);
        }
        ulong n = item.Time.Tick-1;
        first = Mode==4 ? (int)(n*32%(uint)Count) : 0;
        live = Mode==4 ? 32 : Mode is 3 or 5 && n%2==0 ? Count : 0;
        for (int j=0; j<live; ++j)
        {
            int i = (first+j)%Count;
            world.Resume(reserve[i],new(i%64*2-63,i/64*2-63,2),Quaternion.Identity);
            if (Mode!=5 || (i+1)%3!=0) world.AddImpulse(reserve[i],Vector3.UnitX);
        }
    }

    private void Fold(ReadOnlySpan<byte> values)
    {
        ulong h = digest;
        foreach (byte value in values) h = unchecked((h^value)*1099511628211ul);
        digest = h;
    }

    public void AfterPhysics(ScriptContext item)
    {
        var world = item.Physics;
        var stats = world.Stats;
        Check(stats.Bodies==Count+1 && stats.Tick==item.Time.Tick && stats.ScratchFallbacks==0 &&
              stats.BufferFallbacks==0,"Invalid physics workload or spill");
        Active = (int)stats.Active;
        Events = (int)stats.ContactEvents;
        Peak = (int)stats.ScratchPeak;
        if (Mode>=3) Check(stats.Suspended==Count-live && stats.ContactEvents==0,"Pool membership changed");
        if (!Trace) return;
        // The native probe registers the floor first. Scripts start in
        // ascending object ID order, so its slot is last in this world.
        ReadOnlySpan<BodyPose> poses = world.Poses;
        Check(poses.Length==Count+1 && poses[^1].ObjectId==ulong.MaxValue,"Body order changed");
        Fold(MemoryMarshal.AsBytes(poses[^1..]));
        Fold(MemoryMarshal.AsBytes(poses[..^1]));
        Fold(MemoryMarshal.AsBytes(world.Contacts));
        Low = unchecked((int)digest);
        High = unchecked((int)(digest>>32));
    }
}

[Script(2811)]
public sealed class ScaleBody : Behaviour
{
    private BodyHandle body;
    private bool rolling;

    public override void OnStart(ScriptContext item)
    {
        if (item.ObjectId==ulong.MaxValue)
        {
            item.Physics.AddBody(BodyDefinition.Static(Collider.Box(new(2048,2048,1))));
            return;
        }
        int mode = item.Shared<ScaleController.Setup>().Mode;
        rolling = mode==0;
        var shape = mode==1 ? Collider.Box(new(0.4f)) : Collider.Sphere(0.4f);
        body = item.Physics.AddBody(BodyDefinition.Dynamic(shape) with
        {
            Flags=mode==2 ? BodyFlags.None : BodyFlags.NeverSleep,
            LinearDamping=0, AngularDamping=0,
            LinearVelocity=rolling ? new(0.75f,0,0) : default,
            AngularVelocity=rolling ? new(0,1.875f,0) : default
        });
    }

    public override void FixedUpdate(ScriptContext item)
    {
        if (rolling && item.Time.Tick%120==0)
            item.Physics.AddImpulse(body,new(item.Time.Tick%240==0 ? 1.5f : -1.5f,0,0));
    }
}

internal static class PhysicsScale
{
    private static void WriteScene(Stream stream, int count, int mode, int children)
    {
        using var writer = new Utf8JsonWriter(stream);
        static string Number(ulong id) => id.ToString(CultureInfo.InvariantCulture);
        void Row(ulong id, ulong parent, Vector3 at, string? script)
        {
            writer.WriteStartObject();
            writer.WriteString("id",Number(id));
            writer.WriteString("parent",Number(parent));
            writer.WriteString("name",script==null ? "Mesh" : "Body");
            writer.WriteStartArray("local");
            var pose = Matrix4x4.CreateTranslation(at);
            foreach (float f in MemoryMarshal.Cast<Matrix4x4,float>(new ReadOnlySpan<Matrix4x4>(in pose)))
                writer.WriteNumberValue(f);
            writer.WriteEndArray();
            if (mode>=3 && script=="2811")
            {
                bool floor=id==ulong.MaxValue;
                bool solid=floor || mode==5 && id/0x100000001ul%3==0;
                writer.WriteStartObject("body");
                writer.WriteString("motion",solid ? "static" : "dynamic");
                writer.WriteStartObject("collider");
                writer.WriteString("type",solid ? "box" : "sphere");
                if (solid)
                {
                    writer.WriteStartArray("halfExtents");
                    writer.WriteNumberValue(floor ? 2048 : .4f);
                    writer.WriteNumberValue(floor ? 2048 : .4f);
                    writer.WriteNumberValue(floor ? 1 : .4f);
                    writer.WriteEndArray();
                }
                else writer.WriteNumber("radius",.4f);
                writer.WriteEndObject();
                if (!floor) writer.WriteBoolean("startSuspended",true);
                if (!solid)
                {
                    writer.WriteBoolean("neverSleep",true);
                    writer.WriteNumber("linearDamping",0);
                    writer.WriteNumber("angularDamping",0);
                }
                writer.WriteEndObject();
            }
            else if (script!=null)
            {
                writer.WriteStartArray("scripts");
                writer.WriteStringValue(script);
                writer.WriteEndArray();
            }
            writer.WriteEndObject();
        }
        writer.WriteStartObject();
        writer.WriteNumber("cosmicScene",mode>=3 ? 3 : 1);
        writer.WriteString("lastId",Number(ulong.MaxValue));
        writer.WriteStartArray("objects");
        Row(1,0,Vector3.Zero,"2810");
        Row(ulong.MaxValue,0,new(0,0,-1),"2811");
        for (int i=0; i<count; ++i)
        {
            int lane = mode==1 ? i/4 : i;
            float z = mode>=3 ? -4 : mode==1 ? 0.41f+i%4*0.84f : 0.7f+i%5*0.01f;
            ulong id = ((ulong)i+1)*0x100000001ul;
            Row(id,0,new(lane%64*2-63,lane/64*2-63,z),"2811");
            for (int c=1; c<=children; ++c) Row(id+(uint)c,id,new(c,0,0),null);
        }
        writer.WriteEndArray();
        writer.WriteEndObject();
        writer.Flush();
    }

    private const int Warm = 180;

    internal static void Run(string mode, int count, int workers, int ticks, int children, string path)
    {
        int layout = mode switch
        {
            "rolling"=>0, "stack"=>1, "rest"=>2,
            "burst"=>3, "rotate"=>4, "tiles"=>5, "dormant"=>6, _=>-1
        };
        if (count is <1 or >65535 || (layout==4 && count<64) || workers is <1 or >16 || ticks is <1 or >100000 ||
            children is <0 or >63 || count*(children+1)>262142 || layout<0)
            throw new ArgumentException("Expected rolling, stack, rest, burst, rotate, tiles or dormant and supported workload sizes");
        var directory = Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(path))!).FullName;
        string source = Path.Combine(directory,"Bodies-"+Guid.NewGuid().ToString("N")+".scene.json");
        using var output = new FileStream(path,FileMode.CreateNew,FileAccess.Write);
        var input = new FileStream(source,FileMode.CreateNew,FileAccess.Write);
        try
        {
            using (input) WriteScene(input,count,layout,children);
            long start = Stopwatch.GetTimestamp();
            using var game = new Project(source,typeof(ScaleBody).Assembly,measureAllocations:true,workerLimit:4);
            double openMs = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            var authored = game.WorldDigest(game.State.Revision);
            int steps = Warm+ticks;
            var digests = new string[steps];
            var active = new int[steps];
            var events = new int[steps];
            var times = new double[ticks];
            void Start(bool trace)
            {
                game.SetScriptFields(game.State.Revision,1,2810,
                    [new(2810,1,count),new(2810,2,workers),new(2810,3,layout),new(2810,4,trace)]);
                game.Play(game.State.Revision);
            }
            // Timed pass first, including a completely cold first play.
            start = Stopwatch.GetTimestamp();
            Start(false);
            double playMs = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            game.Advance(game.State.Revision,Warm);
            var cold = game.ScriptAllocatedBytes;
            int[] gc = [GC.CollectionCount(0),GC.CollectionCount(1),GC.CollectionCount(2)];
            long allocated = GC.GetAllocatedBytesForCurrentThread();
            for (int n=0; n<ticks; ++n)
            {
                start = Stopwatch.GetTimestamp();
                game.Advance(game.State.Revision,1);
                times[n] = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            }
            allocated = GC.GetAllocatedBytesForCurrentThread()-allocated;
            long callbacks = game.ScriptAllocatedBytes-cold;
            for (int i=0; i<gc.Length; ++i) gc[i] = GC.CollectionCount(i)-gc[i];
            var result = game.State;
            Check(result.Revision.Tick==(uint)steps && result.Count==2+count*(children+1),"Workload was incomplete");
            var world = game.WorldDigest(result.Revision);
            var measurement = game.Observe(result.Revision,1,2810);
            int expected = layout switch
            {
                2 or 6=>0, 3=>steps%2==0 ? 0 : count, 4=>32, 5=>steps%2==0 ? 0 : count-count/3, _=>count
            };
            Check(measurement[2].Integer==expected,"Unexpected number of awake bodies");
            Check(cold==0 && callbacks==0 && allocated==0,$"Managed allocations. Cold {cold}, callbacks {callbacks}, thread {allocated}");
            for (int i=0; i<count; ++i)
            {
                ulong id = ((ulong)i+1)*0x100000001ul;
                var pose = game.Find(id).World;
                if (layout<3) Check(pose.M43 is >0.25f and <4,"Body left the floor");
                else
                {
                    bool parked=layout switch
                    {
                        4=>(i+count-(steps-1)*32%count)%count>=32, 6=>true, _=>steps%2==0
                    };
                    Check(game.TryReadBody(result.Revision,id,out var current) && current.Suspended==parked &&
                        current.Position==pose.Translation && pose.M43==(parked ? -4 : 2),"Stale pooled transform");
                }
                if (children==0) continue;
                var point = Vector3.Transform(new Vector3(children,0,0),pose);
                Check(Vector3.Distance(game.Find(id+(uint)children).World.Translation,point)<0.0001f,"Child missed an update");
            }
            game.Stop(result.Revision);
            Check(game.WorldDigest(game.State.Revision)==authored,"Bodies changed authored poses");

            // The second pass folds every pose and contact from tick one.
            // Reflection, hash generation and the per-tick reads are untimed.
            Start(true);
            for (int i=0; i<steps; ++i)
            {
                game.Advance(game.State.Revision,1);
                var fields = game.Observe(game.State.Revision,1,2810);
                ulong hash = (uint)fields[0].Integer | ((ulong)(uint)fields[1].Integer<<32);
                digests[i] = hash.ToString("x",CultureInfo.InvariantCulture);
                active[i] = fields[2].Integer;
                events[i] = fields[3].Integer;
            }
            Check(game.ScriptAllocatedBytes==0 && game.WorldDigest(game.State.Revision)==world,
                  "Tracing changed the simulation or allocated during a callback");
            game.Stop(game.State.Revision);
            var sorted = times.Order().ToArray();
            int late = times.Count(t=>t>1000.0/120);
            Console.WriteLine(FormattableString.Invariant(
                $"Physics {mode} bodies={count} children={children} workers={workers} digest={digests[^1]} world={world:x16} median={sorted[ticks/2]:F4}ms p99={sorted[(ticks*99-1)/100]:F4}ms max={sorted[^1]:F4}ms late={late}/{ticks} allocations={allocated}"));
            JsonSerializer.Serialize(output,new
            {
                mode,count,workers,children,ticks,warm=Warm,openMs,playMs,cold,allocated,callbacks,gc,late,
                scratch=measurement[4].Integer,world=world.ToString("x16"),times,digests,active,events
            });
        }
        finally { File.Delete(source); }
    }
}
