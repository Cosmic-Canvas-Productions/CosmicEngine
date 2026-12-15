using Cosmic;
using System.Numerics;
using System.Runtime.InteropServices;
using static Checks.Program;

namespace Checks;

[Script(2801)]
public sealed class Drop : Behaviour, IPlayReady, IAfterPhysics
{
    internal static uint Workers;
    internal static BodyHandle Stale;
    internal static int Starts, Stops;
    private BodyHandle ball, platform;

    [Observe(1)] public int Landings;
    [Observe(2)] public int Enters;
    [Observe(3)] public int Exits;
    [Observe(4)] public int LastStep;

    public override void OnStart(ScriptContext item)
    {
        Check(!item.Physics.Available,"Body visible during registration");
        item.Physics.Configure(new PhysicsSettings { Workers=Workers });
        ball = item.Physics.AddBody(BodyDefinition.Dynamic(Collider.Sphere(0.5f),2) with
        {
            Flags=BodyFlags.Continuous | BodyFlags.LockRotation, LinearDamping=0
        });
        Check(!item.Physics.Available && item.Time.Tick==0,"Early solver start");
        ++Starts;
    }

    public void OnReady(ScriptContext item)
    {
        var world = item.Physics;
        Check(world.Available && world.Stats is { Tick:0, Bodies:4 } &&
              world.TryGetBody(5,out platform) && platform.ObjectId==5 && !world.TryGetBody(3,out _),"Missing registration");
        var pose = world.Pose(ball);
        Check(pose.ObjectId==1 && pose.Position.Y==2 && pose.Active &&
              world.Contacts.IsEmpty && item.Local.Translation==pose.Position,"Initial physics pose");
        if (Stale.ObjectId!=0)
        {
            try { world.Pose(Stale); throw new Exception("Stale body crossed worlds"); }
            catch (InvalidOperationException) { }
        }
        Stale = ball;
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var world = item.Physics;
        var tick = item.Time.Tick;
        Check(world.Stats.Tick+1==tick && tick==(ulong)LastStep+1 &&
              item.World.Translation==world.Pose(ball).Position,"Wrong fixed-step ordering");
        if (tick%600==0)
        {
            Check(!world.Pose(ball).Active,"Body did not sleep");
            world.AddImpulse(ball,new(0,8,0));
            Check(!world.Pose(ball).Active,"Impulse changed the current tick during dispatch");
        }
        float travel = (int)(tick%240);
        if (travel>120) travel = 240-travel;
        world.MoveKinematic(platform,new(2+travel/240,1,0),Quaternion.Identity);
    }

    public void AfterPhysics(ScriptContext item)
    {
        var world = item.Physics;
        var stats = world.Stats;
        var pose = world.Pose(ball);
        var tick = item.Time.Tick;
        Check(stats.Tick==tick && stats is { ScratchFallbacks:0, BufferFallbacks:0 } &&
              stats.ContactEvents==world.Contacts.Length,"Wrong post-physics frame");
        Check(item.Local.Translation==pose.Position && pose.Position.Y>0.45f &&
              pose.Position.Y<=2.001f,"Post-physics pose or penetration");
        if (tick==1)
            Check(MathF.Abs(pose.Position.Y-(2-9.81f/14400))<1e-6f && item.World.M42==2,"Analytic gravity");
        if (tick%600==0)
            Check(pose.LinearVelocity.Y>3.9f && pose.LinearVelocity.Y<4,"Impulse or gravity");
        float travel = (int)(tick%240);
        if (travel>120) travel = 240-travel;
        Check(MathF.Abs(world.Pose(platform).Position.X-(2+travel/240))<0.0001f,"Kinematic target");
        foreach (ref readonly var contact in world.Contacts)
        {
            Check(contact.First==1 && (contact.Second==2 || contact.Second==4),"Unknown contact pair");
            if (contact.Sensor)
            {
                Check(contact.Second==4,"Wrong sensor");
                if (contact.Transition==ContactTransition.Added) ++Enters;
                else ++Exits;
            }
            else if (contact.Transition==ContactTransition.Added)
            {
                Check(contact.Second==2 && contact.Normal.Y < -0.98f,"Floor orientation");
                ++Landings;
                item.Log($"Landing {Landings} at tick {tick}");
            }
        }

        // Deliberately leave the first P/Invoke and observation of every
        // new event type inside the measured portion of the session.
        if (tick>=17)
        {
            Span<PhysicsRay> rays = stackalloc PhysicsRay[3];
            Span<PhysicsHit> hits = stackalloc PhysicsHit[3];
            var origin = new Vector3(0,5,0);
            var extent = new Vector3(0,-10,0);
            rays[0] = new(origin,extent);
            rays[1] = new(origin,extent,ignore:1);
            rays[2] = new(origin,extent,ignore:1,includeSensors:true);
            world.Raycast(rays,hits);
            Check(hits[0].ObjectId==1 && !hits[0].Sensor && MathF.Abs(hits[0].Point.Y-pose.Position.Y-0.5f)<0.0001f &&
                  hits[1].ObjectId==2 && MathF.Abs(hits[1].Point.Y)<0.0001f &&
                  hits[2].ObjectId==4 && hits[2].Sensor && world.Raycast(rays[0]).Point==hits[0].Point,
                  "Single ray or batch query");
        }
        LastStep = (int)tick;
    }

    public override void OnStop() => ++Stops;
}

[Script(2802)]
public sealed class Fixture : Behaviour
{
    public override void OnStart(ScriptContext item)
    {
        var definition = item.ObjectId switch
        {
            2 => BodyDefinition.Static(Collider.Box(new(4,1,4))),
            4 => BodyDefinition.Static(Collider.Box(new(1,0.02f,1))) with { Flags=BodyFlags.Sensor },
            5 => BodyDefinition.Kinematic(Collider.Capsule(0.1f,0.4f)),
            _ => throw new InvalidOperationException("Unknown test object")
        };
        item.Physics.AddBody(definition);
    }
}

[Script(2803)]
public sealed class FailBody : Behaviour, IPlayReady, IAfterPhysics
{
    internal static int Case;
    internal static bool Closed;
    private BodyHandle handle;
    public override void OnStart(ScriptContext item)
    {
        Closed = false;
        if (Case==1) item.Physics.Configure(new PhysicsSettings { MaxCommands=1 });
        if (Case==2) item.Physics.Configure(new PhysicsSettings { Substeps=0 });
        if (Case==3) item.Physics.Configure(new PhysicsSettings { Gravity=new(float.NaN,0,0) });
        if (Case==4)
        {
            item.Physics.Configure(new PhysicsSettings());
            item.Physics.Configure(new PhysicsSettings());
        }
        if (Case==5) item.Physics.Raycast(default);
        handle = item.Physics.AddBody(BodyDefinition.Dynamic(Collider.Sphere(Case==6 ? 0 : 0.5f)));
        if (Case==7) item.Physics.AddBody(BodyDefinition.Static(Collider.Box(Vector3.One)));
    }
    public void OnReady(ScriptContext item)
    {
        if (Case==8) item.Local.M41 += 2;
        if (Case==9) item.Physics.AddForce(handle,Vector3.One);
        if (Case==10) item.Physics.AddBody(BodyDefinition.Static(Collider.Box(Vector3.One)));
    }
    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Time.Tick!=3) return;
        var physics = item.Physics;
        physics.AddForce(handle,Vector3.UnitX);
        switch (Case)
        {
            case 1: physics.AddForce(handle,Vector3.UnitX); break;
            case 11: item.Local.M41 = 2; break;
            case 12: physics.AddImpulse(default,Vector3.UnitY); break;
            case 13: physics.AddForce(handle,new(float.NaN,0,1)); break;
            case 14: physics.MoveKinematic(handle,default,Quaternion.Identity); break;
            case 15: physics.Raycast(new PhysicsRay(Vector3.One,Vector3.Zero)); break;
            case 16: physics.SetLinearVelocity(handle,new(1001,0,0)); break;
            case 21:
                Check(physics.TryGetBody(5,out var platform),"Missing target platform");
                physics.MoveKinematic(platform,new(50,0,0),Quaternion.Identity);
                break;
        }
    }
    public void AfterPhysics(ScriptContext item)
    {
        if (item.Time.Tick!=3) return;
        if (Case==17) item.Local = Matrix4x4.Identity;
        if (Case==18) item.Physics.AddForce(handle,Vector3.UnitX);
        if (Case==19) throw new InvalidOperationException("after collision");
        if (Case==20) item.Physics.Pose(Drop.Stale);
    }
    public override void OnStop() => Closed = true;
}

[Script(2804)]
public sealed class FreeFlight : Behaviour, IAfterPhysics
{
    private BodyHandle handle;
    public override void OnStart(ScriptContext item)
    {
        item.Physics.Configure(new PhysicsSettings { Gravity=Vector3.Zero, Workers=2 });
        handle = item.Physics.AddBody(BodyDefinition.Dynamic(Collider.Box(new(0.5f))) with
        {
            LinearDamping=0, AngularDamping=0, Flags=BodyFlags.NeverSleep
        });
    }
    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Time.Tick==1)
        {
            item.Physics.SetLinearVelocity(handle,new(3,0,0));
            item.Physics.SetAngularVelocity(handle,new(0,0.5f,0));
            item.Physics.AddAngularImpulse(handle,new(0,0.25f,0));
        }
        if (item.Time.Tick==120)
        {
            item.Physics.AddTorque(handle,new(0,1,0));
            item.Physics.AddForce(handle,new(120,0,0));
        }
    }
    public void AfterPhysics(ScriptContext item)
    {
        var pose = item.Physics.Pose(handle);
        float speed = item.Time.Tick < 120 ? 3 : 4;
        float spin = item.Time.Tick < 120 ? 2 : 2.05f;
        Check(MathF.Abs(pose.LinearVelocity.X-speed)<0.0001f && MathF.Abs(pose.AngularVelocity.Y-spin)<0.0001f,
              "Force, torque or inertia");
    }
}

internal static class PhysicsChecks
{
    private static Matrix4x4 At(float x, float y, float z=0) => Matrix4x4.CreateTranslation(x,y,z);

    private static void Dynamics(string empty, string path)
    {
        using var game = new Project(empty,typeof(Drop).Assembly,true);
        game.CreateBatch(game.State.Revision,[
            new("Ball", Local:At(0,2), Scripts:[2801]),
            new("Floor", Local:At(0,-1), Scripts:[2802]),
            new("Marker", ParentIndex:0, Local:At(0.25f,0)),
            new("Sensor", Local:At(0,1.2f), Scripts:[2802]),
            new("Moving platform", Local:At(2,1), Scripts:[2802])
        ]);
        game.SaveNew(game.State.Revision,path);
        var edit = game.WorldDigest(game.State.Revision);
        ulong expected = 0, cursor = 0;
        var logs = new DiagnosticEntry[32];
        long spent = 0;
        foreach (var workers in new uint[] {1,2,4,1})
        {
            Drop.Workers = workers;
            game.Play(game.State.Revision);
            game.Advance(game.State.Revision,1);
            long cold = game.ScriptAllocatedBytes;
            var ball = game.Find(1);
            var child = game.Find(3);
            Check(ball.World.M42 < 2 && ball.Local==ball.World && child.World.M42==ball.World.M42 &&
                  child.World.M41==0.25f,"A visual child missed the first tick");
            game.Advance(game.State.Revision,598);
            Check(MathF.Abs(game.Find(1).World.M42-0.5f)<0.035f,"Body missed the floor");
            var settled = game.ScriptAllocatedBytes;
            game.Advance(game.State.Revision,1);
            Check(game.Find(1).World.M42>0.5f,"Body did not wake");
            game.Advance(game.State.Revision,16200);
            var current = game.State.Revision;
            var digest = game.WorldDigest(current);
            if (expected==0) expected = digest;
            Check(digest==expected && current.Tick==16800,"Worker count changed world state");
            var values = game.Observe(current,1,2801);
            Console.WriteLine($"Contacts {string.Join(',',values.Select(v=>v.Integer))} bytes={game.ScriptAllocatedBytes}");
            Check(values.Length==4 && values[0].Integer==28 && values[1].Integer==28 &&
                  values[2].Integer==28 && values[3].Integer==16800,"Bad landing, trigger or tick counts");
            var page = game.ReadDiagnostics(cursor,logs);
            Check(page.Count==28 && !page.More && page.Missed==0,"Lost post-physics log");
            cursor = page.Next;
            for (int i=0; i<page.Count; ++i)
                Check(logs[i] is { Phase:LogPhase.AfterPhysics, ObjectId:1, Script:2801 } &&
                      logs[i].Message.StartsWith($"Landing {i+1} at tick ",StringComparison.Ordinal),"Incorrect collision source");
            long bytes = game.ScriptAllocatedBytes;
            spent += bytes;
            game.Stop(current);
            var restored = game.State;
            Check(restored is { Playing:false, Revision.Tick:0 } && game.WorldDigest(restored.Revision)==edit &&
                  game.Find(1).World.M42==2 && Drop.Stops==Drop.Starts,"Stop did not restore the authored level");
            Console.WriteLine($"Physics workers={workers} tick={current.Tick} poses={digest:x16} cold={cold} through599={settled} bytes={bytes}");
        }
        Check(spent==0,"Allocation inside managed physics callbacks");
    }

    private static void Rejects(string empty)
    {
        using var game = new Project(empty,typeof(FailBody).Assembly,true);
        game.CreateBatch(game.State.Revision,[
            new("Fault",Local:At(0,4),Scripts:[2803]),new("Anchor"),new("Spacer"),new("Spacer B"),
            new("Platform",Local:At(2,1),Scripts:[2802])]);
        var logs = new DiagnosticEntry[4];
        ulong cursor = 0;
        void Expect(int test, LogPhase stage, string message, Matrix4x4 transform, ulong parent=0)
        {
            FailBody.Case = test;
            var original = game.Find(1);
            if (original.Local!=transform || original.Parent!=parent)
                game.Transform(game.State.Revision,1,parent,transform);
            var edit = game.WorldDigest(game.State.Revision);
            FailBody.Closed = false;
            try
            {
                game.Play(game.State.Revision);
                game.Advance(game.State.Revision,5);
                throw new Exception($"Missing physics failure {test}");
            }
            catch (InvalidOperationException failure)
            {
                Check(failure.Message.Contains(message,StringComparison.OrdinalIgnoreCase),
                      $"Wrong physics failure {test}. {failure.Message}");
            }
            var restored = game.State;
            var page = game.ReadDiagnostics(cursor,logs);
            cursor = page.Next;
            Check(page.Count==1 && logs[0].Phase==stage && logs[0].Failed &&
                  (test is 2 or 3 ? logs[0] is { ObjectId:0, Script:0 } : logs[0] is { ObjectId:1, Script:2803 }) &&
                  logs[0].Tick==(test==1 || test>=11 ? 3ul : 0ul),$"Incorrect failure metadata {test}");
            Check(!restored.Playing && game.WorldDigest(restored.Revision)==edit &&
                  (FailBody.Closed || stage==LogPhase.Start),$"Rollback failed for {test}");
        }
        var normal = At(0,4);
        Expect(0,LogPhase.Physics,"scene root",normal,2);
        Expect(0,LogPhase.Physics,"rigid pose",Matrix4x4.CreateScale(1.5f)*normal);
        Expect(1,LogPhase.FixedUpdate,"command buffer",normal);
        Expect(2,LogPhase.Physics,"substep",normal);
        Expect(3,LogPhase.Physics,"gravity",normal);
        Expect(4,LogPhase.Start,"only once",normal);
        Expect(5,LogPhase.Start,"OnReady",normal);
        Expect(6,LogPhase.Physics,"radius",normal);
        Expect(7,LogPhase.Start,"one physics body",normal);
        Expect(8,LogPhase.Physics,"Only physics",normal);
        Expect(9,LogPhase.Ready,"only in FixedUpdate",normal);
        Expect(10,LogPhase.Ready,"only in OnStart",normal);
        Expect(11,LogPhase.Physics,"Only physics",normal);
        Expect(12,LogPhase.FixedUpdate,"expired",normal);
        Expect(13,LogPhase.FixedUpdate,"Invalid force",normal);
        Expect(14,LogPhase.FixedUpdate,"kinematic body",normal);
        Expect(15,LogPhase.FixedUpdate,"ray segment",normal);
        Expect(16,LogPhase.FixedUpdate,"velocity",normal);
        Expect(17,LogPhase.Physics,"Only physics",normal);
        Expect(18,LogPhase.AfterPhysics,"only in FixedUpdate",normal);
        Expect(19,LogPhase.AfterPhysics,"after collision",normal);
        Expect(20,LogPhase.AfterPhysics,"expired",normal);
        Expect(21,LogPhase.Physics,"Object 5. Kinematic target",normal);
        FailBody.Case = 0;
        game.Play(game.State.Revision);
        game.Advance(game.State.Revision,10);
        game.Stop(game.State.Revision);
        Console.WriteLine("All 23 failures rolled back. The native command failure identified both issuer and target. The next play succeeded.");
    }

    private static ulong Concurrent(string empty)
    {
        using var project = new Project(empty,typeof(FreeFlight).Assembly,true);
        project.CreateBatch(project.State.Revision,[new("Cube",Scripts:[2804])]);
        ulong hash = 0;
        for (int i=0; i<8; ++i)
        {
            project.Play(project.State.Revision);
            project.Advance(project.State.Revision,240);
            var current = project.State.Revision;
            var digest = project.WorldDigest(current);
            Check(project.ScriptAllocatedBytes==0 && MathF.Abs(project.Find(1).World.M41-7.0083333f)<0.0001f,
                  "Free flight or allocation");
            if (i==0) hash = digest;
            Check(hash==digest,"Free flight changed between plays");
            project.Stop(current);
        }
        return hash;
    }

    internal static async Task Run(string directory)
    {
        var root = Directory.CreateDirectory(Path.Combine(directory,"Physics-"+Guid.NewGuid().ToString("N"))).FullName;
        var empty = Path.Combine(root,"Empty.scene.json");
        File.WriteAllText(empty,"{\"cosmicScene\":1,\"lastId\":\"0\",\"objects\":[]}");
        Check(Marshal.SizeOf<BodyPose>()==64 && Marshal.SizeOf<Contact>()==48 && Marshal.SizeOf<PhysicsHit>()==40 &&
              Marshal.SizeOf<PhysicsRay>()==40,"Physics value ABI");
        Dynamics(empty,Path.Combine(root,"Game.scene.json"));
        Rejects(empty);
        var sessions = await Task.WhenAll(Enumerable.Range(0,6).Select(_ => Task.Run(() => Concurrent(empty))));
        Check(sessions.Distinct().Count()==1,"Simultaneous physics sessions diverged");
        Console.WriteLine($"Verified 6 simultaneous projects, 8 plays each, 11520 free flight ticks. World={sessions[0]:x16}");
    }
}
