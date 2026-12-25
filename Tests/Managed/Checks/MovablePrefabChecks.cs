using Cosmic;
using System.Numerics;
using static Checks.Program;

namespace Checks;

[Script(2918,PoolSize=1)]
public sealed class CameraRig : Behaviour,ISpawnListener
{
    public void OnSpawn(ScriptContext item) { }
    public void OnDespawn(ScriptContext item) { }
}

[Script(2919)]
public sealed class CameraDirector : Behaviour,IPlayReady,IAfterPhysics
{
    private ObjectReference selected;
    private BodyHandle old;
    private SpawnHandle handle;

    public void OnReady(ScriptContext item)
    {
        Span<SpawnStats> pools=stackalloc SpawnStats[2];
        var book=item.Spawns;
        Check(book.ReadTemplates(pools).Total==2 && item.Physics.Stats.Suspended==2,
            "Dormant bodies joined the simulation");
        Check(book.TryGetTemplate(pools[1].TemplateId,out selected) &&
            !item.Physics.TryGetBody(selected.Id,out _) &&
            book.TrySpawn(selected,Vector3.Zero,Quaternion.Identity,out handle),"Runtime prefab selection failed");
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var scene=item.Scene;
        if (item.Time.Tick==2)
        {
            Check(!scene.TryGet(handle,out _) && !item.Physics.TryGetBody(handle.ObjectId,out _) &&
                item.Spawns.TrySpawn(selected,Vector3.Zero,Quaternion.Identity,out handle),
                "Dormant instance became externally accessible");
            return;
        }
        Check(scene.TryGet(handle,out var active),"Missing active camera rig");
        Check(active.TryGetBody(out var body) && body.Activation==handle.Serial &&
            active.CameraFov==1,"Camera or body survived the previous lifetime");
        if (item.Time.Tick==1)
        {
            active.SetCamera(.8f);
            old=body;
            Check(item.Spawns.TryRetire(handle),"Could not retire a rig");
        }
        else
        {
            bool expired=false;
            try { item.Physics.Pose(old); }
            catch (InvalidOperationException) { expired=true; }
            Check(expired && body.ObjectId==old.ObjectId && body.Activation!=old.Activation,
                "A previous body handle controlled the next actor");
        }
    }

    public void AfterPhysics(ScriptContext item)
    {
        if (item.Time.Tick==2) return;
        Check(item.Physics.TryGetBody(handle.ObjectId,out var body) &&
            item.Physics.Pose(body).LinearVelocity.X==1 && item.Physics.Pose(body).AngularVelocity.Y==1,
            "A launch lost its authored initial velocities");
    }
}

internal static partial class GameplayChecks
{
    private static void MovablePrefab(string empty)
    {
        using var source=Open(empty);
        var body=BodyDefinition.Dynamic(Collider.Sphere(.25f)) with {
            LinearVelocity=Vector3.UnitX,AngularVelocity=Vector3.UnitY,GravityFactor=0,
            LinearDamping=0,AngularDamping=0 };
        source.CreateBatch(source.State.Revision,[new("Camera rig",Scripts:[2918],Camera:new(1)) { Body=body }]);
        using var prefab=source.CapturePrefab(source.State.Revision,1,"Mobile rig");
        using var game=Open(empty);
        Revision Now()=>game.State.Revision;
        game.CreateBatch(Now(),[new("Director",Scripts:[2919]),new("Default view",Camera:new(1))]);
        var roots=game.InstantiateBatch(Now(),prefab,[new(Name:"Left"),new(Name:"Right")]);
        game.Play(Now());
        // The inspector returns pose values for the same registrations that
        // CameraDirector cannot resolve as gameplay handles while dormant.
        void CheckPose(uint index,bool suspended)
        {
            ulong id=roots.RootAt(index);
            Check(game.TryReadBody(Now(),id,out var pose) && pose.ObjectId==id && pose.Suspended==suspended &&
                game.TryReadBodyDefinition(Now(),id,out var definition) && definition.Motion==BodyMotion.Dynamic,
                "The inspector lost a suspended or reactivated body");
        }
        CheckPose(0,true);
        CheckPose(1,true);
        game.Advance(Now(),1);
        CheckPose(0,true);
        CheckPose(1,false);
        Check(game.Find(roots.RootAt(1)).Camera!.VerticalFovRadians==.8f &&
            game.Find(roots.RootAt(0)).Camera!.VerticalFovRadians==1,"Camera override escaped its instance");
        game.Advance(Now(),1);
        CheckPose(1,true);
        game.Advance(Now(),1);
        CheckPose(1,false);
        game.Stop(Now());
        Check(game.Find(roots.RootAt(1)).Camera!.VerticalFovRadians==1,"Camera override escaped Play");
    }
}
