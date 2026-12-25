using Cosmic;
using System.Numerics;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

// One authored dynamic root, one kinematic root without any script
// and one script-owned fixture can live in the same solver.
[Script(2821)]
public sealed class BodyController : Behaviour, IPlayReady, IAfterPhysics
{
    internal static int Test, Ready, Stops;
    private BodyHandle ball, platform;

    public override void OnStart(ScriptContext item)
    {
        Check(item.Physics.TryGetAuthoredBody(item.ObjectId,out var own) && own==BodyChecks.Ball &&
            item.Physics.TryGetAuthoredBody(2,out var lift) && lift==BodyDefinition.Kinematic(Collider.Box(new(.25f))) &&
            !item.Physics.TryGetAuthoredBody(3,out _) && !item.Physics.TryGetAuthoredBody(0,out _) &&
            !item.Physics.TryGetAuthoredBody(ulong.MaxValue,out _),"Inconsistent authored body view in OnStart");
        if (Test==1) item.Physics.AddBody(BodyDefinition.Static(Collider.Sphere(1)));
        if (Test==2) item.Local.M22=0.1f;
        item.Physics.Configure(new PhysicsSettings { Gravity=Vector3.Zero,Workers=2 });
    }

    public void OnReady(ScriptContext item)
    {
        var world=item.Physics;
        Check(world.Stats.Bodies==3 && world.TryGetBody(item.ObjectId,out ball) &&
            world.TryGetBody(2,out platform) && world.TryGetBody(3,out _) && !world.TryGetBody(4,out _),
            "An authored or scripted body is missing at readiness");
        bool guarded=false;
        try { world.TryGetAuthoredBody(item.ObjectId,out _); }
        catch (InvalidOperationException failure) { guarded=failure.Message.Contains("OnStart"); }
        Check(guarded,"Definitions outlived registration");
        ++Ready;
    }

    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Time.Tick==1) item.Physics.AddImpulse(ball,new(2,0,0));
        if (Test==3 && item.Time.Tick==1)
        {
            bool linear=false,angular=false,locked=false;
            Check(item.Physics.TryGetBody(3,out var free),"Missing free rotation test body");
            try { item.Physics.SetLinearVelocity(ball,new(-800,1e-26f,600)); }
            catch (ArgumentOutOfRangeException) { linear=true; }
            try { item.Physics.SetAngularVelocity(ball,new(1e-26f,0,0)); }
            catch (InvalidOperationException failure) when (failure.Message.Contains("locked")) { locked=true; }
            try { item.Physics.SetAngularVelocity(free,new(-.01f,0,200)); }
            catch (ArgumentOutOfRangeException) { angular=true; }
            Check(linear && angular && locked,"A speed error escaped the issuing callback");
        }
        if (Test==3 && item.Time.Tick==3) item.Local.M41+=1;
        item.Physics.MoveKinematic(platform,new(0,0,(float)item.Time.Tick/120),Quaternion.Identity);
    }

    public void AfterPhysics(ScriptContext item)
    {
        var physics=item.Physics;
        Check(physics.Pose(ball).Position==item.Local.Translation &&
              MathF.Abs(physics.Pose(platform).Position.Z-(float)item.Time.Tick/120)<0.0001f,
              "Mixed bodies failed to publish the same tick");
    }

    public override void OnStop() => ++Stops;
}

[Script(2822)]
public sealed class BodyFixture : Behaviour
{
    public override void OnStart(ScriptContext item)
    {
        var shape=Collider.Box(new(2,.25f,2));
        // A locked ball tests command ownership before speed. Use a
        // separate free body for the angular speed boundary.
        item.Physics.AddBody(BodyController.Test==3 ? BodyDefinition.Dynamic(shape) : BodyDefinition.Static(shape));
        Check(!item.Physics.TryGetAuthoredBody(item.ObjectId,out _) &&
            item.Physics.TryGetAuthoredBody(1,out var ball) && ball==BodyChecks.Ball,
            "Registering a script body changed the authored view");
    }
}

internal static partial class BodyChecks
{
    private static Matrix4x4 At(float x,float y,float z=0) => Matrix4x4.CreateTranslation(x,y,z);

    private static void Reject(Action operation,string contains="")
    {
        try { operation(); }
        catch (Exception failure) when (failure is ArgumentException or InvalidOperationException)
        {
            Check(failure.Message.Contains(contains,StringComparison.OrdinalIgnoreCase),
                "Incorrect body diagnostic. "+failure.Message);
            return;
        }
        throw new Exception("Invalid physics operation succeeded");
    }

    internal static readonly BodyDefinition Ball=BodyDefinition.Dynamic(Collider.Sphere(.5f),2) with
    {
        Flags=BodyFlags.Continuous|BodyFlags.LockRotation, Layer=1, Mask=5,
        Friction=.2f, LinearDamping=0, AngularDamping=.25f
    };

    private static string Edit(string root,string empty)
    {
        var path=Path.Combine(root,"Bodies.scene.json");
        using var game=new Project(empty);
        Revision Now() => game.State.Revision;
        var start=Now();
        var box=BodyDefinition.Static(Collider.Box(new(6,.25f,6)));
        var ring=BodyDefinition.Static(Collider.Box(new(1,.05f,1))) with
            { Layer=2, Mask=2, Flags=BodyFlags.Sensor };
        var capsule=BodyDefinition.Kinematic(Collider.Capsule(.25f,.6f));
        var spin=BodyDefinition.Dynamic(Collider.Box(new(.4f,.3f,.2f)),4) with
        {
            Flags=BodyFlags.NeverSleep, Mask=0, Layer=7, LinearVelocity=new(0,0,.7f),
            GravityFactor=0, AngularVelocity=new(.3f,.2f,-1.7f), LinearDamping=0, AngularDamping=0,
            Friction=.7f, Restitution=.35f
        };
        Reject(()=>game.PhysicsStatus(start),"play");
        Reject(()=>game.CreateBatch(start,[new("Valid"),new("Child",ParentIndex:0) { Body=Ball }]),"root");
        Reject(()=>game.CreateBatch(start,[new("Sized",Local:Matrix4x4.CreateScale(2)) { Body=Ball }]),"rigid");
        Check(game.CreateBatch(start,[
            new("Sphere",Local:At(0,5)) { Body=Ball },
            new("Floor",Local:At(0,-.25f)) { Body=box },
            new("Visual",ParentIndex:0,Local:Matrix4x4.CreateScale(.5f)*At(.125f,0)),
            new("Trigger",Local:At(0,2.5f)),
            new("Lift",Local:At(5,2)),
            new("Cube",Local:At(3,3)) { Body=spin }
        ])==1,"Invalid create consumed IDs");
        var before=Now();
        Reject(()=>game.SetBody(start,4,ring),"stale");
        Reject(()=>game.SetBodies(before,[]));
        Reject(()=>game.SetBodies(before,new BodyEdit[1025]));
        Reject(()=>game.SetBodies(before,[new(4,ring),new(4,capsule)]));
        Reject(()=>game.SetBodies(before,[new(4,ring),new(3,capsule)]),"root");
        Reject(()=>game.SetBodies(before,[new(1,null),new(5,spin with { LinearVelocity=new(float.NaN) })]));
        Reject(()=>game.SetBody(before,4,Ball with { Layer=32 }));
        Reject(()=>game.SetBody(before,4,capsule with { LinearVelocity=new(0,-1e-26f,0) }),"dynamic");
        Reject(()=>game.SetBody(before,4,box with { AngularVelocity=new(0,0,float.Epsilon) }),"dynamic");
        Reject(()=>game.SetBody(before,4,Ball with { Flags=BodyFlags.LockRotation,AngularVelocity=new(1e-26f,0,0) }),"locked");
        Reject(()=>game.SetBody(before,4,Ball with { LinearVelocity=new(-800,600,.01f) }),"velocity");
        Reject(()=>game.SetBody(before,4,default(BodyDefinition)));
        Reject(()=>game.Transform(before,1,2,At(0,1)),"root");
        Reject(()=>game.Transform(before,1,0,Matrix4x4.CreateScale(-1)),"rigid");
        Check(game.Find(4).Body==null && game.Find(1).Body==Ball && game.Find(6).Body==spin &&
            Now()==before,"Failed body replacement touched the scene");
        game.SetBodies(before,[new(4,ring),new(5,capsule)]);
        game.Undo(Now());
        Check(!game.Find(4).Body.HasValue && !game.Find(5).Body.HasValue,"Undo removed only one body");
        game.Redo(Now());
        Check(game.At(3).Body==ring && game.At(4).Body==capsule,"Redo lost a collider");
        game.SetComponents(Now(),1,null,new(.7f),null);
        Check(game.Find(1).Body==Ball,"Camera edit replaced a body");
        game.SetBody(Now(),1,null);
        Check(game.Find(1) is { Camera:not null, Body:null },"Removal damaged a camera");
        game.Undo(Now());
        game.Duplicate(Now(),1);
        Check(game.Find(game.State.Selection).Body==Ball && game.State.Count==8,"Subtree duplicate lost body or child");
        game.Undo(Now());
        game.Erase(Now(),1);
        Check(game.State.Count==4,"Deletion left a visual child");
        game.Undo(Now());
        game.SaveNew(Now(),path);
        byte[] scene=File.ReadAllBytes(path);
        Check(JsonSerializer.Deserialize<JsonElement>(scene).GetProperty("cosmicScene").GetInt32()==3,
            "The scene version does not identify authored physics");
        using var candidate=game.PrepareScene(Now(),scene);
        game.CommitScene(candidate);
        Check(game.Find(1).Body==Ball && game.Find(2).Body==box && game.Find(3).Body==null &&
              game.Find(4).Body==ring && game.Find(5).Body==capsule && game.Find(6).Body==spin &&
              !game.State.CanUndo,"The prepared scene changed body data or history");
        return path;
    }

    private static int Simulate(string path)
    {
        using var level=new Project(path,measureAllocations:true);
        Revision Now() => level.State.Revision;
        var original=level.WorldDigest(Now());
        ulong result=0;
        int landing=0;
        Span<BodyPose> poses=stackalloc BodyPose[5];
        Span<Contact> contacts=stackalloc Contact[16];
        for (int pass=0; pass<3; ++pass)
        {
            level.Play(Now());
            var start=Now();
            Check(level.PhysicsStatus(start) is { Tick:0,Bodies:5 } &&
                  level.CopyBodyPoses(start,0,poses[..2])==2 &&
                  level.CopyBodyPoses(start,2,poses[2..])==3 &&
                  level.CopyBodyPoses(start,5,poses)==0 &&
                  poses[0].ObjectId==1 && poses[1].ObjectId==2 && poses[2].ObjectId==4 &&
                  poses[3].ObjectId==5 && poses[4].ObjectId==6 && poses[4].LinearVelocity.Z==.7f &&
                  !level.TryReadBody(start,3,out _),"Incorrect live pose pages");
            Reject(()=>level.CopyBodyPoses(start,6,[]));
            Reject(()=>level.CopyContacts(start,-1,[]));
            Reject(()=>level.SetBody(start,1,null));
            level.Advance(start,1);
            Reject(()=>level.TryReadBody(start,1,out _),"revision");
            Check(level.TryReadBody(Now(),1,out var first) && first.Position.Y<5 &&
                  MathF.Abs(first.LinearVelocity.Y+9.81f/120)<1e-6f &&
                  level.Find(1).Body==Ball && level.Find(3).World.M42==first.Position.Y,
                  "A script-free body or its child missed the first step");
            if (pass==0)
            {
                bool enter=false, leave=false;
                for (int tick=2; tick<=240; ++tick)
                {
                    level.Advance(Now(),1);
                    var current=Now();
                    int count=level.CopyContacts(current,0,contacts);
                    Check(level.PhysicsStatus(current) is { } stats && stats.Tick==(ulong)tick &&
                          stats.ContactEvents==count && stats.ScratchFallbacks==0 && stats.BufferFallbacks==0,
                          "Event count or scratch pressure");
                    foreach (ref readonly var hit in contacts[..count])
                    {
                        if (hit is { First:1,Second:4,Sensor:true })
                        {
                            if (hit.Transition==ContactTransition.Added) enter=true;
                            else leave=true;
                        }
                        if (hit is { First:1,Second:2,Transition:ContactTransition.Added,Sensor:false })
                        {
                            Check(enter && leave && hit.Normal.Y<-.99f,"Mask, contact normal or sensor order");
                            if (landing==0) landing=tick;
                        }
                    }
                }
                Check(landing>70 && landing<160,"No collision between unbound objects");
                using var buffer=new MemoryStream();
                level.WriteAuthored(Now(),buffer);
                Check(File.ReadAllBytes(path).AsSpan().SequenceEqual(buffer.ToArray()),
                      "An in-play snapshot wrote the simulated body back into the authored scene");
                level.Advance(Now(),360);
            }
            else level.Advance(Now(),599);

            Check(level.TryReadBody(Now(),1,out var resting) && !resting.Active &&
                MathF.Abs(resting.Position.Y-.5f)<.035f && level.TryReadBody(Now(),6,out var moving) &&
                MathF.Abs(moving.Position.Z-3.5f)<.0002f && moving.Active &&
                MathF.Abs(moving.Rotation.W)<.99f && level.Find(6).World.Translation==moving.Position,
                "Resting, filtered or rotating authored body");
            var digest=level.WorldDigest(Now());
            if (pass==0) result=digest;
            Check(result==digest && level.ScriptAllocatedBytes==0,"Different chunk sizes diverged or allocated");
            var previous=Now();
            level.Stop(previous);
            Reject(()=>level.PhysicsStatus(previous),"play");
            Check(!level.State.Playing && Restored() && !level.State.CanUndo,
                "A script-free play changed history or authored transforms");
        }
        bool Restored() => level.WorldDigest(Now())==original && level.Find(1).Body==Ball;
        Console.WriteLine($"Authored physics, 3 plays without scripts, landing={landing}, world={result:x16}");
        return landing;
    }

    private static void Mixed(string empty)
    {
        using var game=new Project(empty,typeof(BodyController).Assembly,true);
        Revision Now() => game.State.Revision;
        game.CreateBatch(Now(),[
            new("Controlled",Local:At(2,2),Scripts:[2821]) { Body=Ball },
            new("Lift") { Body=BodyDefinition.Kinematic(Collider.Box(new(.25f))) },
            new("Floor",Local:At(0,-1),Scripts:[2822]),
            new("Child",ParentIndex:0)
        ]);
        var original=game.WorldDigest(Now());
        ulong cursor=0;
        var logs=new DiagnosticEntry[3];
        for (int test=1; test<=3; ++test)
        {
            BodyController.Test=test;
            if (test==3)
            {
                game.Play(Now());
                Reject(()=>game.Advance(Now(),5),"Only physics");
            }
            else Reject(()=>game.Play(Now()),test==1 ? "only one" : "rigid pose");
            var page=game.ReadDiagnostics(cursor,logs);
            cursor=page.Next;
            Check(!game.State.Playing && game.WorldDigest(Now())==original && page.Count==1 &&
                  logs[0] is { ObjectId:1,Failed:true } && (test==1 ?
                  logs[0] is { Script:2821,Phase:LogPhase.Start,Tick:0 } :
                  logs[0].Script==0 && logs[0].Phase==LogPhase.Physics && logs[0].Tick==(test==2 ? 0ul : 3ul)),
                  $"Incorrect body failure source or rollback {test}");
        }
        BodyController.Test=0;
        game.Play(Now());
        game.Advance(Now(),120);
        Check(game.TryReadBody(Now(),3,out var floor) && floor.Position.Y==-1 &&
              game.Find(3).Body==null && MathF.Abs(game.Find(4).World.M41-3)<.00005f &&
              game.Find(1).World==game.Find(4).World && MathF.Abs(game.Find(2).World.M43-1)<.00005f &&
              game.ScriptAllocatedBytes==0,"Mixed authored and scripted dispatch changed transforms or allocated");
        game.Stop(Now());
        Check(BodyController.Ready==2 && BodyController.Stops==3 && game.WorldDigest(Now())==original,
            "Mixed play stop or recovery");
        Console.WriteLine("Shared solver, readiness, kinematic movement, ownership diagnostics and rollback passed");
    }

    private static void GroupVisuals(string empty,string root)
    {
        using var game=new Project(empty);
        Revision Now()=>game.State.Revision;
        var origin=At(-1,4,0);
        var tilt=Matrix4x4.CreateRotationZ(.35f);
        var scaled=Matrix4x4.CreateScale(-.5f,.5f,.5f)*tilt;
        game.CreateBatch(Now(),[
            new("Parent",Local:origin),
            new("Marble",ParentIndex:0,Local:scaled),
            new("Inlay",ParentIndex:1,Local:At(.2f,.14f)),
            new("Decoration",Local:At(-.8f,4.1f)),
            new("Floor",Local:At(-1,-.25f)) { Body=BodyDefinition.Static(Collider.Box(new(4,.25f,4))) }
        ]);
        var previous=Now();
        var original=game.WorldDigest(previous);
        var visual=game.Find(2);
        var decor=game.Find(4);
        Check(game.Find(1).CanHostBody && !visual.CanHostBody && !(visual with { Parent=0 }).CanHostBody &&
            !(decor with { Local=At(100001,0) }).CanHostBody,"Pose compatibility diverged from native body rules");
        Reject(()=>game.Group(previous,[],"Empty"));
        Reject(()=>game.Group(previous,[1],"Bad\0name"));
        Reject(()=>game.Group(previous,[1,3],"Overlap"),"ancestor");
        Reject(()=>game.Group(previous,[2,99],"Missing"));
        Reject(()=>game.Group(previous,[2,2],"Two"));
        Reject(()=>game.Group(previous,[5],"Nested"),"root");
        Reject(()=>game.Group(previous,[2],"Zero",default(Matrix4x4)));
        Reject(()=>game.Group(previous,[2],"Failed",Matrix4x4.CreateScale(2),Ball),"rigid");
        Check(Now()==previous && game.WorldDigest(previous)==original,"Failed group changed scene");
        var pivot=tilt*origin;
        ulong id=game.Group(previous,[2,4],"Rolling assembly",pivot,Ball);
        Reject(()=>game.Group(previous,[1],"Stale"),"stale");
        var grouped=game.Find(id);
        bool Same(Matrix4x4 a,Matrix4x4 b) => Vector3.DistanceSquared(a.Translation,b.Translation)<1e-10f &&
            Vector3.DistanceSquared(Vector3.TransformNormal(Vector3.One,a),Vector3.TransformNormal(Vector3.One,b))<1e-10f;
        Check(id==6 && game.State.Selection==id && game.State.Count==6 && grouped.Body==Ball &&
            grouped.Local==pivot && grouped.Parent==0 && grouped.CanHostBody && game.Find(2).Parent==id &&
            game.Find(4).Parent==id && game.Find(3).Parent==2 && Same(game.Find(2).World,visual.World) &&
            Same(game.Find(4).World,decor.World),"Grouped assembly lost its identity, pivot or original poses");
        var ready=game.WorldDigest(Now());
        game.Undo(Now());
        Check(game.WorldDigest(Now())==original && game.Find(2).Parent==1 && game.Find(4).Parent==0,
            "Undo failed to restore the previous parents");
        game.Redo(Now());
        Check(game.WorldDigest(Now())==ready,"Redo drifted");
        var file=Path.Combine(root,"Assembly.scene.json");
        game.SaveNew(Now(),file);
        using var loaded=new Project(file);
        Check(loaded.Find(id).Body==Ball && loaded.WorldDigest(loaded.State.Revision)==ready,"Saved group drifted");
        game.Play(Now());
        Reject(()=>game.Group(Now(),[1],"Active"),"playing");
        game.Advance(Now(),240);
        Check(game.TryReadBody(Now(),id,out var pose) && pose.Position.Y is >.48f and <.51f &&
            game.Find(2).World.M42 is >.48f and <.51f && game.Find(3).World.M42<1 &&
            game.Find(4).World.M42 is >.58f and <.61f && game.Find(1).World==origin,
            "Grouped visuals did not follow only their assigned physical root");
        game.Stop(Now());
        Check(game.WorldDigest(Now())==ready,"Group was changed by play");
        game.Undo(Now());
        var next=game.Group(Now(),[2],"World axes");
        Check(next==id+1 && game.Find(next).World==origin && game.Find(2).Local==scaled &&
              game.Find(2).World==visual.World,"Default pivot changed the mesh");
        Console.WriteLine("C# assembly, rotated pivot, restored scene, attached visual motion and stop passed");
    }

    internal static async Task Run(string directory,string tools)
    {
        var root=Directory.CreateDirectory(Path.Combine(directory,"Bodies-"+Guid.NewGuid().ToString("N"))).FullName;
        var empty=Path.Combine(root,"Empty.scene.json");
        File.WriteAllText(empty,"{\"cosmicScene\":1,\"lastId\":\"0\",\"objects\":[]}");
        string path=Edit(root,empty);
        int landing=Simulate(path);
        AdvancedBodies(root,empty);
        ContinuationChecks.Run(root,empty);
        Mixed(empty);
        Recycle(empty,root);
        ShapeQueries(empty);
        CapsuleMoves(empty);
        await QueryClient(Path.GetFullPath(tools),empty,root);
        TrackedReads(empty);
        Configure(empty);
        GroupVisuals(empty,root);
        await BoundsChecks(empty,root,Path.GetFullPath(tools));
        await CheckClient(Path.GetFullPath(tools),path,root,landing);
        Console.WriteLine("Verified body authoring at "+root);
    }
}
