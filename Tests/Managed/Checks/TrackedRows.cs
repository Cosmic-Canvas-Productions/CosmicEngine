using Cosmic;
using System.Numerics;
using static Checks.Program;

namespace Checks;

// One script on a visual child consumes three references. The owner,
// target body, passive grandchild and idle root use different row paths.
[Script(2825)]
public sealed class RowReader : Behaviour, IPlayReady, IAfterPhysics
{
    [Expose(1)] public ObjectReference Target;
    [Expose(2)] public ObjectReference Leaf;
    [Expose(3)] public ObjectReference Other;
    private BodyHandle body;
    private float oldX, localX=2;

    public void OnReady(ScriptContext item)
    {
        Check(item.Physics.TryGetBody(Target.Id,out body) && item.Physics.Pose(body).Suspended,
              "Tracked row failed to bind to a body");
        Verify(item);
    }

    private void Verify(ScriptContext item)
    {
        Check(item.WorldOf(Target).M41==oldX && item.WorldOf(Leaf).M41==oldX+localX+3 &&
              item.WorldOf(Other).M41==-91 && item.World.M41==oldX+localX && item.Local.M41==localX,
              "An unchanged or referenced row returned a stale or uncommitted value");
    }

    public override void FixedUpdate(ScriptContext item)
    {
        Verify(item);
        var phase=item.Time.Tick%8;
        if (phase==1) item.Physics.Resume(body,new Vector3(12,0,0),Quaternion.Identity);
        if (phase==5) item.Physics.Suspend(body,new Vector3(-17,0,0),Quaternion.Identity);
    }

    public void AfterPhysics(ScriptContext item)
    {
        Verify(item);
        ulong phase=item.Time.Tick%8;
        oldX=phase is >=1 and <=4 ? 12 : -17;
        Check(item.Physics.Pose(body).Position.X==oldX,"The new pose should be visible through Physics");
        localX=item.Time.Tick%3==0 ? 6 : 2;
        item.Local.M41=localX;
    }
}

internal static partial class BodyChecks
{
    private static void TrackedReads(string empty)
    {
        var tile=BodyDefinition.Static(Collider.Box(new(.25f))) with { Flags=BodyFlags.StartSuspended };
        foreach (int count in new[] {63,64,65,66,126,127,128,129,130})
        {
            using var scene=new Project(empty,typeof(RowReader).Assembly,true);
            Revision Now()=>scene.State.Revision;
            var rows=new NewObject[count+2];
            int target=count-1;
            for (int i=0; i<count; ++i)
                rows[i]=new("Stored",Local:At(i==target ? 0 : -91,0)) { Body=tile };
            rows[count]=new("Reader",ParentIndex:target,Local:At(2,0),Scripts:[2825],
                Fields:[ScriptField.Draft(2825,1,target),ScriptField.Draft(2825,2,count+1),ScriptField.Draft(2825,3,0)]);
            rows[count+1]=new("Detail",ParentIndex:count,Local:At(3,0));
            scene.CreateBatch(Now(),rows);
            var mode=count%2==0 ? ProfileMode.Scripts : ProfileMode.Phases;
            scene.SetProfile(Now(),0,mode);
            var samples=new TickSample[48];
            ulong before=scene.WorldDigest(Now());
            scene.Play(Now());
            for (int i=1; i<=48; ++i)
            {
                scene.Advance(Now(),1);
                int parent=i%8 is >=1 and <=4 ? 12 : -17;
                int visual=parent+(i%3==0 ? 6 : 2);
                Check(scene.Find((ulong)count).World.M41==parent && scene.Find((ulong)count+1).World.M41==visual &&
                    scene.Find((ulong)count+2).World.M41==visual+3 && scene.Find(1).World.M41==-91,
                    "Tracking lost a changed row or its child");
            }
            Check(scene.ScriptAllocatedBytes==0,"Reading tracked rows allocated");
            var result=scene.ReadProfile(0,samples);
            Check(result.Count==48 && !result.More,"Missing profiled physics sample");
            foreach (ref readonly var tick in samples.AsSpan())
            {
                var callback=tick.Callbacks;
                bool move=tick.Tick%8 is 1 or 5;
                bool placed=tick.Tick%8 is >=1 and <=4;
                Check(tick.Mode==mode && callback.Measured && callback.Simulated &&
                      callback.Bodies==count && callback.Suspended==(placed ? count-1 : count) &&
                      callback.Commands==(move ? 1u : 0u) && callback.MembershipChanges==callback.Commands &&
                      callback.ManagedBytes==0 &&
                      (mode==ProfileMode.Phases ? callback.SlowObject==0 :
                       callback.SlowObject==(ulong)count+1 && callback.SlowScript==2825 &&
                       callback.SlowPhase is LogPhase.FixedUpdate or LogPhase.AfterPhysics),
                      "Profile lost a suspended body transition or script identity");
            }
            scene.Stop(Now());
            Check(scene.WorldDigest(Now())==before,"Tracking changed the authored scene");
        }
        Console.WriteLine("C# tracked rows and WorldOf agreed on root, child and leaf across 432 ticks");
    }
}
