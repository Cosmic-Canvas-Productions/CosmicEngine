using Cosmic;
using System.Numerics;
using static Checks.Program;

namespace Checks;

// One animated root and a stationary scripted child per slot. The child
// must see inherited changes, even when it never writes a transform.
[Script(2855,PoolSize=129)]
public sealed class GroupRoot : Behaviour,ISpawnListener,IAfterPhysics
{
    [Expose(1)] public ObjectReference Leaf;
    internal static int Fault,Starts,Ends;
    public void OnSpawn(ScriptContext item)
    {
        ++Starts;
        Check(!item.VisibleInHierarchy && item.Visible && !item.VisibleOf(Leaf) &&
              item.Spawns.AgeTicks==0,"Stale activation snapshot");
    }
    public void OnDespawn(ScriptContext item)
    {
        ++Ends;
        Check(!item.Visible && item.VisibleInHierarchy && !item.VisibleOf(Leaf) &&
              item.Spawns.AgeTicks==2,"Stale retirement snapshot");
    }
    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Spawns.AgeTicks==1)
        {
            Check(item.VisibleOf(Leaf) && item.WorldOf(Leaf).M42==item.World.M42+1 &&
                  item.Spawns.TryRetire(item.Spawns.Current),"Bad active child");
        }
        if (!item.Physics.Available) item.Local.M42=(int)item.Spawns.Tag+10;
        else if (Fault==1 && item.Spawns.Tag==128) item.Local.M42+=1;
    }
    public void AfterPhysics(ScriptContext item)
    {
        if (Fault==2 && item.Spawns.Tag==128) item.Local.M42+=1;
    }
}

[Script(2856)]
public sealed class GroupLeaf : Behaviour,ISpawnListener
{
    [Expose(1)] public ObjectReference Root;
    public void OnSpawn(ScriptContext item)
    {
        Check(item.Visible && !item.VisibleInHierarchy && item.Spawns.Current.ObjectId==Root.Id,
              "Child did not reset");
    }
    public void OnDespawn(ScriptContext item)
    {
        Check(!item.Visible && !item.VisibleInHierarchy && item.VisibleOf(Root),"Lost child retirement");
    }
    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Spawns.AgeTicks==0) return;
        float y=item.Physics.Available ? 1 : (int)item.Spawns.Tag+10;
        Check(item.Visible && item.VisibleInHierarchy && item.VisibleOf(Root) &&
              item.World.M42==y+1 && item.WorldOf(Root).M42==y,"A stationary child lost an inherited pose");
        item.Visible=false;
    }
}

[Script(2857)]
public sealed class GroupOwner : Behaviour,IPlayReady,IAfterPhysics
{
    [Expose(1)] public ObjectReference Template;
    public override void OnStart(ScriptContext item)
    {
        if (item.Physics.TryGetAuthoredBody(item.ObjectId,out _))
            item.Physics.Configure(new PhysicsSettings { Gravity=Vector3.Zero,Workers=1 });
    }
    private void Issue(ScriptContext item)
    {
        var pool=item.Spawns;
        for (int i=0;i<129;++i)
            Check(pool.TrySpawn(Template,new(i*2,1,0),Quaternion.Identity,out _,(uint)i),"Missing pool row");
    }
    public void OnReady(ScriptContext item) => Issue(item);
    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Time.Tick%4==0) Issue(item);
        if (GroupRoot.Fault==3) item.Local.M42=7;
    }
    public void AfterPhysics(ScriptContext item)
    {
        if (GroupRoot.Fault==4) item.Local.M42=8;
    }
}

internal static partial class BodyChecks
{
    private static void InheritedPools(string empty)
    {
        foreach (bool bodies in new[]{ false,true })
        {
            using var game=new Project(empty,typeof(GroupRoot).Assembly,true);
            Revision Now()=>game.State.Revision;
            BodyDefinition? item=bodies ? BodyDefinition.Dynamic(Collider.Sphere(.25f)) with
                { Flags=BodyFlags.StartSuspended } : null;
            BodyDefinition? controller=bodies ? BodyDefinition.Static(Collider.Sphere(.25f)) : null;
            game.CreateBatch(Now(),[
                new("Driver",Scripts:[2857],Fields:[ScriptField.Draft(2857,1,1)]){ Body=controller },
                new("Root",Scripts:[2855],Fields:[ScriptField.Draft(2855,1,2)]){ Body=item },
                new("Child",ParentIndex:1,Local:Matrix4x4.CreateTranslation(0,1,0),Scripts:[2856],
                    Fields:[ScriptField.Draft(2856,1,1)])
            ]);
            ulong authored=game.WorldDigest(Now());
            game.SetProfile(Now(),0,ProfileMode.Phases);
            GroupRoot.Fault=GroupRoot.Starts=GroupRoot.Ends=0;
            game.Play(Now());
            game.Advance(Now(),1024);
            var events=new TickSample[1024];
            Check(game.ReadRecentProfile(events).Count==1024 && !events[0].Sparse &&
                  events.AsSpan(1).ToArray().All(t=>t.Sparse && t.Callbacks.ManagedBytes==0) &&
                  GroupRoot.Starts==129*256 && GroupRoot.Ends==GroupRoot.Starts &&
                  game.ScriptAllocatedBytes==0 && !game.Find(259).VisibleInHierarchy,
                  "Incomplete sparse pool cycle or callback allocation");
            game.Stop(Now());
            if (!bodies) continue;
            for (int fault=1;fault<=4;++fault)
            {
                GroupRoot.Fault=fault;
                game.Play(Now());
                Reject(()=>game.Advance(Now(),1),"Only physics can move");
                Check(!game.State.Playing && game.WorldDigest(Now())==authored,"Lost a body ownership guard");
            }
            GroupRoot.Fault=0;
        }
        Console.WriteLine("Verified 66048 inherited lifetimes with and without bodies, 4 illegal root writes and no measured callback allocations");
    }
}
