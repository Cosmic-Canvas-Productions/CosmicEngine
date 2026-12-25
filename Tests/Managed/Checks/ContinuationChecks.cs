using Cosmic;
using System.Numerics;
using static Checks.Program;

namespace Checks;

[Script(8361)]
public sealed class Sortie : Behaviour,ISaveState,IPlayReady,IAfterPhysics
{
    [Expose(1)] public ObjectReference Shell;
    [Expose(2)] public ObjectReference Scout;
    private BodyHandle vehicle;
    private SpawnHandle shell,scout;
    private BodyContinuation motion;
    private SpawnContinuation shot,ship;
    private int ammo=72;
    private bool loaded;
    public uint StateVersion=>1;

    public void ReadState(ref StateReader reader,uint version,ulong savedTick)
    {
        if (version!=1) throw new InvalidDataException("Unknown battle state");
        motion=BodyContinuation.Read(ref reader);
        shot=SpawnContinuation.Read(ref reader);
        ship=SpawnContinuation.Read(ref reader);
        ammo=reader.ReadInt32();
        if (ammo<0 || shot.NextAgeTicks!=savedTick || ship.NextAgeTicks!=savedTick)
            throw new InvalidDataException("Invalid actor age or inventory");
        loaded=true;
    }

    public void WriteState(StateWriter writer)
    {
        motion.Write(writer);
        shot.Write(writer);
        ship.Write(writer);
        writer.Write(ammo);
    }

    public override void OnStart(ScriptContext item)
    {
        Check(item.Physics.TryGetAuthoredBody(item.ObjectId,out var definition) && definition.Motion==BodyMotion.Dynamic,
            "Authored drive motion is unavailable during OnStart");
        if (loaded) item.RestoreBody(motion);
    }

    public void OnReady(ScriptContext item)
    {
        var book=item.Spawns;
        Check(item.Physics.TryGetBody(item.ObjectId,out vehicle),"No vehicle");
        Check(item.Physics.RegisteredMotion(vehicle)==BodyMotion.Dynamic && item.Physics.IsDriven(vehicle)==motion.Driven,
            "Registered drive state was lost before OnReady");
        if (loaded)
        {
            Check(!book.TryResume(Scout,shot,out _) && book.TryResume(Shell,shot,out shell) &&
                book.TryResume(Scout,ship,out scout),"Changed template or lost actor");
        }
        else
        {
            Check(book.TrySpawn(Shell,new(5,1,0),Quaternion.Identity,out shell,8) &&
                book.TrySpawn(Scout,new(-7,1,0),Quaternion.Identity,out scout,9),"Launch failed");
            --ammo;
        }
        Sample(item);
    }

    private void Sample(ScriptContext item)
    {
        motion=item.Physics.CaptureBody(vehicle);
        Check(item.Spawns.TryCapture(shell,out shot) && item.Spawns.TryCapture(scout,out ship) &&
            !item.Spawns.TryCapture(default,out _),"Missing live actors or accepted a stale handle");
    }
    public override void FixedUpdate(ScriptContext item)
    {
        if (item.GameTick%7==0) --ammo;
        if (item.GameTick is >=4 and <=12)
            item.Physics.DriveKinematic(vehicle,new(0,0,.125f*item.GameTick),Quaternion.Identity);
        if (item.GameTick==13)
        {
            Check(item.Physics.IsDriven(vehicle),"Driving stopped before release");
            item.Physics.ReleaseDynamic(vehicle);
        }
    }
    public void AfterPhysics(ScriptContext item)=>Sample(item);
}

[Script(8362,PoolSize=2)]
public sealed class Shell : Behaviour,ISpawnListener
{
    public void OnSpawn(ScriptContext item)
    {
        Check(item.Spawns.StartPosition==new Vector3(5,1,0) && item.Spawns.Tag==8,"Projectile origin changed");
        if (item.Spawns.IsResuming) return;
        Check(item.Physics.TryGetBody(item.ObjectId,out var body),"Projectile body missing");
        item.Physics.SetLinearVelocity(body,Vector3.UnitX*4);
        item.Physics.SetAngularVelocity(body,Vector3.UnitZ*.25f);
    }
    public override void FixedUpdate(ScriptContext item)
    {
        Check(item.Spawns.AgeTicks+1==item.GameTick,"Projectile lifetime restarted");
        Check(item.Physics.TryGetBody(item.ObjectId,out var body),"Missing live projectile");
        if (item.GameTick is >=4 and <=12)
            item.Physics.DriveKinematic(body,new(5,1,-.125f*item.GameTick),Quaternion.Identity);
        if (item.GameTick==13) item.Physics.ReleaseDynamic(body);
    }
    public void OnDespawn(ScriptContext item) { }
}

[Script(8363,PoolSize=1)]
public sealed class Scout : Behaviour
{
    public override void FixedUpdate(ScriptContext item)
    {
        Check(item.Spawns.AgeTicks+1==item.GameTick && item.Spawns.Tag==9,"Scout lifetime restarted");
        item.Local.M42+=.125f;
    }
}

internal static class ContinuationChecks
{
    internal static void Run(string root,string empty)
    {
        var id=Guid.NewGuid();
        using var game=new Project(id,empty,typeof(Sortie).Assembly,true);
        Revision Now()=>game.State.Revision;
        var body=BodyDefinition.Dynamic(Collider.Sphere(.25f)) with
            { LinearDamping=0,AngularDamping=0,GravityFactor=0,Flags=BodyFlags.NeverSleep };
        game.CreateBatch(Now(),[
            new("Vehicle",Scripts:[8361],Fields:[ScriptField.Draft(8361,1,1),ScriptField.Draft(8361,2,2)])
                { Body=body with { LinearVelocity=Vector3.UnitX*2 } },
            new("Shell",Scripts:[8362]){Body=body with { Flags=body.Flags|BodyFlags.StartSuspended }},
            new("Scout",Scripts:[8363])
        ]);
        const int ticks=32;
        var snapshots=new SaveSnapshot[ticks+1];
        game.Play(Now());
        snapshots[0]=game.CaptureState(Now());
        for (int i=1;i<=ticks;++i)
        {
            game.Advance(Now(),1);
            snapshots[i]=game.CaptureState(Now());
            var state=Read(snapshots[i]);
            bool driven=i is >=4 and <=12;
            Check(state.Motion.Driven==driven && state.Shot.Driven==driven,"Incorrect driven state");
            if (i==13)
                Check(state.Motion.LinearVelocity.Z>0 && state.Shot.LinearVelocity.Z<0,"Release lost inherited velocity");
        }
        Check(game.ScriptAllocatedBytes==0,"A continuation sample allocated inside gameplay");
        var expected=Read(snapshots[ticks]);
        game.Stop(Now());
        var slot=new GameSaveSlot(root,id,57);
        var revision=default(SaveRevision);
        for (int split=0;split<ticks;++split)
        {
            revision=slot.Commit(revision,snapshots[split]).Revision;
            game.Play(Now(),slot.Read().Snapshot!);
            Check(snapshots[split].ExportArchive().SequenceEqual(game.CaptureState(Now()).ExportArchive()),
                "A save at startup lost a pending continuation");
            game.Advance(Now(),(uint)(ticks-split));
            var actual=Read(game.CaptureState(Now()));
            Check(actual.Motion==expected.Motion && actual.Scout==expected.Scout && actual.Ammo==expected.Ammo &&
                actual.Shot.Position==expected.Shot.Position && actual.Shot.LinearVelocity==expected.Shot.LinearVelocity &&
                actual.Shot.AngularVelocity==expected.Shot.AngularVelocity &&
                MathF.Abs(Quaternion.Dot(actual.Shot.Rotation,expected.Shot.Rotation))>.99999f &&
                game.TryReadSpawn(Now(),2,out var live,out _) && live.AgeTicks==ticks-1 &&
                game.ScriptAllocatedBytes==0,"Vehicle, projectile, scout, lifetime or inventory diverged at "+split);
            game.Stop(Now());
        }
        var corrupted=snapshots[ticks][0].Payload.ToArray();
        corrupted[0]=9;
        var candidate=new SaveBuilder(id,ticks,1);
        candidate.Add(new(8361,1),1,w=>w.WriteBytes(corrupted));
        bool rejected=false;
        try { game.Play(Now(),candidate.Finish()); }
        catch (Exception error) when (error.Message.Contains("continuation")) { rejected=true; }
        Check(rejected && !game.State.Playing && slot.Read().Revision==revision,"Invalid body continuation reached play");
        Console.WriteLine("Combat continuation matched 32 save boundaries, queued actors, poses, velocities, inventory and ages.");
    }

    private static (BodyContinuation Motion,SpawnContinuation Shot,SpawnContinuation Scout,int Ammo) Read(SaveSnapshot snapshot)
    {
        var reader=snapshot[0].Open();
        var result=(BodyContinuation.Read(ref reader),SpawnContinuation.Read(ref reader),
            SpawnContinuation.Read(ref reader),reader.ReadInt32());
        reader.RequireEnd();
        return result;
    }
}
