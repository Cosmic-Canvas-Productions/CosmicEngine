using Cosmic;
using System.Numerics;
using static Checks.Program;

namespace Checks;

// Drive two authored bodies from an unrelated script. Its own body is
// registered on startup. The authoring hierarchy survives every cycle.
[Script(2824)]
public sealed class Recycler : Behaviour, IPlayReady, IAfterPhysics
{
    internal static int Fault;
    internal static BodyHandle Previous;
    private BodyHandle ball, tile, lift;
    private static readonly Quaternion Q=Quaternion.Identity;
    private static readonly PhysicsRay Ray=new(new(0,2,0),new(0,-4,0));

    public override void OnStart(ScriptContext item)
    {
        var world=item.Physics;
        world.Configure(new PhysicsSettings { Gravity=Vector3.Zero, Workers=2 });
        lift=world.AddBody(BodyDefinition.Kinematic(Collider.Sphere(.25f)) with { Flags=BodyFlags.StartSuspended });
    }

    public void OnReady(ScriptContext item)
    {
        var world=item.Physics;
        Check(world.Available && world.Stats is { Tick:0, Active:0, Bodies:3, Suspended:3, MembershipChanges:0 } &&
            world.TryGetBody(1,out ball) && world.TryGetBody(2,out tile) && world.TryGetBody(4,out var own) &&
            own==lift && world.Pose(ball).Suspended && !world.Raycast(Ray).Hit,
            "Dormant bodies unavailable or present before launch");
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var world=item.Physics;
        switch (item.Time.Tick%4)
        {
            case 1:
                if (Fault==3) world.Resume(Previous);
                world.Resume(ball,Vector3.Zero,Q);
                world.AddImpulse(ball,new(2,0,0));
                world.Resume(tile,new(3,0,0),Q);
                world.Resume(lift,new(-3,0,0),Q);
                if (Fault==1) world.Suspend(ball);
                Check(world.Pose(ball).Suspended && !world.Raycast(Ray).Hit,"Read an uncommitted placement");
                break;
            case 2:
                world.Suspend(ball);
                world.MoveKinematic(lift,new(-3,.125f,0),Q);
                world.Suspend(tile,new(7,0,0),Q);
                if (Fault==2) world.AddImpulse(ball,Vector3.UnitX);
                break;
            case 3:
                world.Resume(ball);
                world.Resume(tile);
                world.Suspend(lift);
                break;
            case 0:
                world.Suspend(tile);
                world.Suspend(ball,new(-7,0,0),Q);
                break;
        }
    }

    public void AfterPhysics(ScriptContext item)
    {
        var world=item.Physics;
        if (Fault==4) world.Suspend(ball);
        var phase=item.Time.Tick%4;
        bool parked=phase is 2 or 0;
        var body=world.Pose(ball);
        var platform=world.Pose(tile);
        var mover=world.Pose(lift);
        Check(world.Stats is { ScratchFallbacks:0, BufferFallbacks:0 } stats && stats.Tick==item.Time.Tick &&
            stats.Suspended==(phase switch { 0=>3, 1=>0, 2=>2, _=>1 }) && stats.MembershipChanges==(parked ? 2 : 3) &&
            world.TryGetBody(1,out var same) && same==ball && body.Suspended==parked &&
            body.LinearVelocity.X==(phase==1 ? 1 : 0) && body.Position.X==(phase==0 ? -7 : 1f/120) &&
            platform.Suspended==parked && !platform.Active && platform.Position.X==(phase==1 ? 3 : 7) &&
            mover.Suspended==(phase is 3 or 0) && world.Raycast(Ray).ObjectId==(parked ? 0ul : 1ul) &&
            world.Contacts.IsEmpty,"Placement, queries or motion changed during recycling");
        Previous=ball;
    }
}

internal static partial class BodyChecks
{
    private static void Recycle(string empty,string root)
    {
        var ball=Ball with { Flags=Ball.Flags|BodyFlags.StartSuspended };
        var tile=BodyDefinition.Static(Collider.Box(new(.5f))) with { Flags=BodyFlags.StartSuspended };
        var path=Path.Combine(root,"Parked.scene.json");
        using (var edit=new Project(empty,typeof(Recycler).Assembly))
        {
            edit.CreateBatch(edit.State.Revision,[
                new("Stored sphere",Local:At(-7,0)) { Body=ball },
                new("Stored support",Local:At(7,0)) { Body=tile },
                new("Support detail",ParentIndex:1,Local:At(.5f,0)),
                new("Controller",Local:At(-3,0),Scripts:[2824])
            ]);
            var before=edit.State.Revision;
            Reject(()=>edit.SetBody(before,1,ball with { LinearVelocity=new(0,1e-26f,0) }),"suspended");
            Reject(()=>edit.SetBody(before,1,ball with { Flags=BodyFlags.StartSuspended,AngularVelocity=Vector3.UnitY }),"suspended");
            edit.SaveNew(before,path);
        }
        using var game=new Project(path,typeof(Recycler).Assembly,true);
        Revision Now()=>game.State.Revision;
        Check(game.Find(1).Body==ball && game.Find(2).Body==tile,"Lost initial state on load");
        ulong original=game.WorldDigest(Now());
        ulong result=0;
        for (int pass=0; pass<3; ++pass)
        {
            Recycler.Fault=0;
            game.Play(Now());
            game.Advance(Now(),1);
            Check(game.Find(2).World.M41==3 && game.Find(3).World.M41==3.5f,"Static child did not follow insertion");
            game.Advance(Now(),1);
            Check(game.Find(3).World.M41==7.5f && game.TryReadBody(Now(),2,out var body) && body.Suspended &&
                game.PhysicsStatus(Now()) is { Suspended:2, MembershipChanges:2 },"Static removal was invisible");
            game.Advance(Now(),2);
            for (int i=0; i<10; ++i) game.Advance(Now(),120);
            ulong digest=game.WorldDigest(Now());
            Check((pass==0 || result==digest) && game.PhysicsStatus(Now()) is { Tick:1204, Suspended:3, Active:0 } &&
                game.ScriptAllocatedBytes==0,"Recycling diverged or allocated during dispatch");
            result=digest;
            game.Stop(Now());
            Check(game.WorldDigest(Now())==original,"A parked pose leaked into the saved scene");
        }
        ulong cursor=0;
        var messages=new DiagnosticEntry[2];
        foreach (var (fault,reason,phase,tick) in new[] {
            (1,"first command",LogPhase.Physics,1ul), (2,"suspended",LogPhase.Physics,2ul),
            (3,"expired",LogPhase.FixedUpdate,1ul), (4,"FixedUpdate",LogPhase.AfterPhysics,1ul) })
        {
            Recycler.Fault=fault;
            game.Play(Now());
            Reject(()=>game.Advance(Now(),4),reason);
            var events=game.ReadDiagnostics(cursor,messages);
            cursor=events.Next;
            Check(!game.State.Playing && game.WorldDigest(Now())==original && events.Count==1 &&
                messages[0] is { ObjectId:4, Script:2824, Failed:true } log && log.Phase==phase && log.Tick==tick,
                $"Recycling failure lost its issuer or rollback {fault}");
        }
        Recycler.Fault=0;
        Recycler.Previous=default;
        Console.WriteLine($"Recycled authored and script bodies for 3612 ticks, {result:x16}, zero callback bytes and four rollback cases");
    }
}
