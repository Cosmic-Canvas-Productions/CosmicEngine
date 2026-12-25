using Cosmic;
using System.Numerics;
using System.Runtime.InteropServices;
using static Checks.Program;

namespace Checks;

// Drive a real kinematic capsule. Choice and integration are separate.
// Candidate moves leave no state behind, including during callback failures.
[Script(2837)]
public sealed class TestWalker : Behaviour, IPlayReady, IAfterPhysics
{
    [Expose(1)] public int Fault;
    private BodyHandle owner;
    private CapsuleResult desired;
    private readonly CapsuleResult[] flight=new CapsuleResult[40];
    private float vertical;

    internal static CapsuleMove Request(Vector3 centre,Vector3 velocity) =>
        new(centre,velocity,.3f,.5f,ignore:5);

    public void OnReady(ScriptContext item)
    {
        var world=item.Physics;
        Check(world.TryGetBody(item.ObjectId,out owner),"Missing character body");
        var at=world.Pose(owner).Position;
        if (Fault==1) world.TestMove(default);
        var floor=world.TestMove(Request(at,Vector3.Zero));
        Check(floor is { Grounded:true,SurfaceId:1,Ceiling:false },"Starting support");
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var world=item.Physics;
        var at=world.Pose(owner).Position;
        Check(item.Visible==item.VisibleInHierarchy && item.Visible==(item.Time.Tick%2==1),
              "A physics owner lost its last display setting");
        item.Visible=!item.Visible;
        uint step=(uint)((item.Time.Tick-1)%480);
        if (step==5) vertical=2;
        vertical=Math.Max(-18,vertical-18*(float)item.Time.DeltaSeconds);
        var velocity=new Vector3(step<240?3:-3,vertical,0);
        if (Fault==2) world.TestMove(new(at,velocity,.3f,.5f,slopeDegrees:90));
        var request=Request(at,velocity);
        if (step==5)
        {
            var prediction=world.TraceCapsule(request,-18,flight);
            Check(prediction.LandingStep is >20 and <30,"No landing in the frozen preview");
        }
        desired=world.TestMove(request);
        if (step>=5 && step<5+flight.Length)
            Check(Vector3.Distance(desired.Position,flight[step-5].Position)<.00025f,
                  "Frozen preview diverged on a static floor");
        if (desired.Grounded && vertical<0 || desired.Ceiling && vertical>0) vertical=0;
        var alternative=world.TestMove(Request(at,Vector3.Zero));
        Check(world.Pose(owner).Position==at && alternative.SurfaceId!=item.ObjectId,"A prediction moved its owner");
        world.MoveKinematic(owner,desired.Position,Quaternion.Identity);
    }

    public void AfterPhysics(ScriptContext item)
    {
        Check(item.Visible!=item.VisibleInHierarchy,"Physics consumed a display edit before publication");
        item.Visible=item.Time.Tick%2==0;
        var at=item.Physics.Pose(owner).Position;
        if (Fault==3) item.Physics.TestMove(new(at,Vector3.Zero,.3f,.5f,maxHits:4097));
        Check(Vector3.Distance(at,desired.Position)<.0001f,"Kinematic root missed its target");
        if (item.Time.Tick%480==15) Check(at.Y>.87f && !desired.Grounded,"Character did not jump");
    }
}

[Script(2838)]
public sealed class SidewaysWalker : Behaviour
{
    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Time.Tick!=1) return;
        var physics=item.Physics;
        var request=new CapsuleMove(new(.8f,0,0),new(-.08f,24,0),.3f,.5f,
            stepUp:0,up:Vector3.UnitX,includeDynamic:true);
        var hit=physics.TestMove(request);
        Check(hit is { Grounded:true,SurfaceId:1,DynamicBodyId:2,DynamicSupport:false,ClosingSpeed:>23.9f } &&
              hit.DynamicNormal.Y<-.99f && hit.Position.Y<.12f,"Missing lateral crate contact");
        Check(physics.TryGetBody(hit.DynamicBodyId,out var crate),"Cannot resolve dynamic blocker");
        var pose=physics.Pose(crate);
        Check(pose.LinearVelocity==Vector3.Zero && Math.Abs(pose.Position.Y-.65f)<.001f,
              "A speculative query transferred momentum");
        var point=hit.DynamicPoint+.2f*Vector3.UnitZ;
        physics.AddImpulseAt(crate,-2*hit.DynamicNormal,point);
        physics.AddForceAt(crate,-hit.DynamicNormal,point);
    }
}

internal static partial class BodyChecks
{
    private static void DirectionalWalk(string empty)
    {
        using var game=new Project(empty,typeof(SidewaysWalker).Assembly,true);
        Revision Now()=>game.State.Revision;
        game.CreateBatch(Now(),[
            new("Side surface",Local:At(-.25f,0)){Body=BodyDefinition.Static(Collider.Box(new(.25f,16,16)))},
            new("Crate",Local:At(.8f,.65f)){Body=BodyDefinition.Dynamic(Collider.Box(new(.6f,.25f,.5f)))},
            new("Walker",Scripts:[2838])]);
        game.SetScenePhysics(Now(),new PhysicsSettings { Gravity=new(-18,0,0) });
        game.Play(Now());
        var first=new CapsuleMove(new(.8f,-5,0),new(3,0,0),.3f,.5f,up:Vector3.UnitX,includeDynamic:true,maxHits:512);
        var path=new CapsuleResult[60];
        var trace=game.TraceCapsule(Now(),first,new Vector3(-18,0,1),path);
        Check(trace is {PeakStep:>=19 and <=21,LandingStep:>=38 and <=44} &&
              path[^1].Grounded && path[^1].Normal.X>.99f && path[^1].Position.Z>.10f,
              "Directional preview lost vertical support or tangential gravity");
        Reject(()=>game.TraceCapsule(Now(),first,new Vector3(float.NaN,0,1),path),"Gravity");
        Reject(()=>game.TestMove(Now(),new(Vector3.Zero,Vector3.Zero,.3f,.5f,up:Vector3.Zero)),"up");
        game.Advance(Now(),1);
        Check(game.TryReadBody(Now(),2,out var crate) && crate.LinearVelocity.Y>1.99f &&
              crate.AngularVelocity.X<-.01f && game.ScriptAllocatedBytes==0,"Explicit off-centre response failed");
        game.Stop(Now());
    }

    private static void FrozenPath(Project game,CapsuleMove first)
    {
        var stamp=game.State.Revision;
        var marker=game.TestMove(stamp,first);
        var path=new CapsuleResult[CapsuleTrace.Limit+1];
        Array.Fill(path,marker);
        var walk=game.TraceCapsule(stamp,first,-18,path.AsSpan(0,1));
        Check(walk is { Steps:1,PeakStep:0,LandingStep:0 } && path[0].Equals(marker),"First frozen move");
        var leap=TestWalker.Request(first.Position,new(0,3,-.25f));
        var trace=game.TraceCapsule(stamp,leap,-18,path.AsSpan(0,CapsuleTrace.Limit));
        Check(trace is { Steps:240, PeakStep:>=19 and <=21, LandingStep:>=38 and <=44 } &&
              path[0].Equals(game.TestMove(stamp,leap)) && path[trace.PeakStep-1].Position.Y>1.05f &&
              path[trace.LandingStep-1].Grounded && path[239].SurfaceId==1 &&
              path[240].Equals(marker) && game.State.Revision==stamp,"Frozen trajectory or overwrite");
        var saved=MemoryMarshal.AsBytes(path.AsSpan()).ToArray();
        Reject(()=>game.TraceCapsule(stamp,leap,-18,[]),"240");
        Reject(()=>game.TraceCapsule(stamp,leap,-18,path),"240");
        Reject(()=>game.TraceCapsule(stamp,leap,float.NaN,path.AsSpan(0,2)),"Gravity");
        Reject(()=>game.TraceCapsule(stamp,leap,-1001,path.AsSpan(0,2)),"Gravity");
        // Valid for several iterations. The last speed is outside the solver limit.
        var fast=TestWalker.Request(new(30,40,0),new(0,990,0));
        Reject(()=>game.TraceCapsule(stamp,fast,1000,path.AsSpan(0,4)),"velocity");
        Check(MemoryMarshal.AsBytes(path.AsSpan()).SequenceEqual(saved) && game.State.Revision==stamp,
              "Rejected trace published incomplete data");
    }

    private static void CapsuleMoves(string empty)
    {
        DirectionalWalk(empty);
        Check(Marshal.SizeOf<CapsuleMove>()==80 && Marshal.SizeOf<CapsuleResult>()==112,"Character query ABI");
        using var game=new Project(empty,typeof(TestWalker).Assembly,true);
        Revision Now()=>game.State.Revision;
        var position=new Vector3(-1,.8f,0);
        var request=TestWalker.Request(position,new(3,-.08f,0));
        Reject(()=>game.TestMove(Now(),request),"play");
        Reject(()=>game.TraceCapsule(Now(),request,-18,new CapsuleResult[1]),"play");
        game.CreateBatch(Now(),[
            new("Floor",Local:At(0,-.25f)) { Body=BodyDefinition.Static(Collider.Box(new(16,.25f,16))) },
            new("Riser",Local:At(1.5f,.105f)) { Body=BodyDefinition.Static(Collider.Box(new(1,.105f,1))) },
            new("Top",Local:At(3.5f,.21f)) { Body=BodyDefinition.Static(Collider.Box(new(1,.21f,1))) },
            new("Wall",Local:At(5.5f,.85f)) { Body=BodyDefinition.Static(Collider.Box(new(1,.85f,2))) },
            new("Walker",Local:At(-1,.8f),Scripts:[2837]) { Body=BodyDefinition.Kinematic(Collider.Capsule(.3f,.5f)) },
            new("Left wall",Local:At(-3.5f,1)) { Body=BodyDefinition.Static(Collider.Box(new(1,1,1))) }
        ]);
        ulong authored=game.WorldDigest(Now());
        ulong[] hashes=new ulong[12];
        for (int repeat=0;repeat<2;repeat++)
        {
            game.Play(Now());
            var start=Now();
            FrozenPath(game,request);
            var step=game.TestMove(start,request);
            Check(step is { Grounded:true,Support:SurfaceSupport.Floor,SurfaceId:1,Ceiling:false } &&
                Math.Abs(step.Position.X+.975f)<.0001f && step.Normal.Y>.9999f && step.SurfaceVelocity==Vector3.Zero &&
                Now()==start && game.WorldDigest(start)==authored,"Host prediction");
            Reject(()=>game.TestMove(start,new(position,new(float.NaN),.2f,.3f)),"velocity");
            Reject(()=>game.TestMove(start,new(position,Vector3.Zero,.2f,.3f,stepUp:-1)),"height");
            Reject(()=>game.TestMove(start,new(position,Vector3.Zero,.2f,.3f,maxHits:4097)),"4096");
            for (int part=0;part<hashes.Length;part++)
            {
                game.Advance(Now(),240);
                var state=Now();
                Check(game.TryReadBody(state,5,out var pose) && !pose.Suspended &&
                    Vector3.Distance(pose.Position,game.Find(5).World.Translation)<.0001f,"Walker desynchronized");
                if (part==0)
                {
                    Reject(()=>game.TestMove(start,request),"revision");
                    Reject(()=>game.TraceCapsule(start,request,-18,new CapsuleResult[2]),"revision");
                    Check(pose.Position.X>4.1f && Math.Abs(pose.Position.Y-1.22f)<.005f,"Did not climb the steps");
                }
                else if (part%2==1) Check(pose.Position.X<-1 && Math.Abs(pose.Position.Y-.8f)<.005f,"Did not descend");
                var digest=game.WorldDigest(state);
                if (repeat==0) hashes[part]=digest;
                else Check(hashes[part]==digest,"Character replay drift");
            }
            Check(game.ScriptAllocatedBytes==0 && game.PhysicsStatus(Now()) is
                { Tick:2880,BufferFallbacks:0,ScratchFallbacks:0 },"Character allocated or failed to finish");
            game.Stop(Now());
            Check(game.WorldDigest(Now())==authored,"Movement changed the edit world");
        }

        ulong cursor=0;
        var logs=new DiagnosticEntry[3];
        foreach (var (fault,reason,phase) in new[] {
            (1,"capsule",LogPhase.Ready),(2,"slope",LogPhase.FixedUpdate),(3,"4096",LogPhase.AfterPhysics) })
        {
            game.SetScriptFields(Now(),5,2837,[new(2837,1,fault)]);
            if (fault==1) Reject(()=>game.Play(Now()),reason);
            else
            {
                game.Play(Now());
                Reject(()=>game.Advance(Now(),2),reason);
            }
            var page=game.ReadDiagnostics(cursor,logs);
            cursor=page.Next;
            Check(!game.State.Playing && page.Count==1 && logs[0] is { ObjectId:5, Script:2837, Failed:true } &&
                  logs[0].Phase==phase && game.WorldDigest(Now())==authored,"Bad motion lost the issuing component");
        }
        game.SetScriptFields(Now(),5,2837,[]);
        game.Play(Now());
        game.Advance(Now(),1);
        Check(!game.Find(5).VisibleInHierarchy && game.TryReadBody(Now(),5,out var hidden) &&
              !hidden.Suspended && hidden.Position.X>position.X,"Hiding a character changed physics membership");
        game.Stop(Now());
        Console.WriteLine("C# kinematic actor climbed steps and jumped. Frozen previews matched 480 moving poses. Two 2880-tick runs, 12 pose comparisons, zero callback bytes and three rollbacks passed");
    }
}
