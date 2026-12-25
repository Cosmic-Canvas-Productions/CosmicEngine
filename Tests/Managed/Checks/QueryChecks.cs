using Cosmic;
using System.Numerics;
using System.Runtime.InteropServices;
using static Checks.Program;

namespace Checks;

[Script(2836)]
public sealed class QueryController : Behaviour, IPlayReady, IAfterPhysics
{
    [Expose(1)] public int Fault;
    private BodyHandle blocker;
    internal static readonly ShapeQuery Down=new(Collider.Sphere(.25f),new(0,5,0),new(0,-8,0));
    internal static readonly ShapeQuery Sensors=new(Collider.Sphere(.25f),new(0,5,0),new(0,-8,0),
                                                    includeSensors:true);

    public override void OnStart(ScriptContext item)
    {
        if (Fault==1) item.Physics.QueryShape(Down);
    }

    public void OnReady(ScriptContext item)
    {
        var world=item.Physics;
        Check(world.TryGetBody(3,out blocker) && world.Pose(blocker).Suspended,"Missing query blocker");
        Verify(world,false);
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var world=item.Physics;
        bool enter=(item.Time.Tick&1)!=0;
        if (enter) world.Resume(blocker);
        else world.Suspend(blocker);
        // Membership changes take effect after FixedUpdate, never halfway
        // through a callback or between two reads of the same step.
        Verify(world,!enter);
        if (Fault==2) world.QueryShape(new(Collider.Capsule(-1,.5f),Vector3.Zero));
    }

    public void AfterPhysics(ScriptContext item)
    {
        Verify(item.Physics,(item.Time.Tick&1)!=0);
        if (Fault==3) item.Physics.QueryAll(default,[]);
    }

    private static void Verify(PhysicsContext world, bool present)
    {
        var capsule=new ShapeQuery(Collider.Capsule(.25f,.75f),new(0,5,0),new(0,-8,0),ignore:3);
        var zone=new ShapeQuery(Collider.Box(new(.25f,.2f,.25f)),new(0,2,0),mask:128,includeSensors:true);
        Span<ShapeQuery> requests=stackalloc ShapeQuery[4] { Down, Sensors, capsule, zone };
        Span<ShapeHit> hits=stackalloc ShapeHit[4];
        world.QueryShapes(requests,hits);
        Check(hits[0].ObjectId==(present ? 3ul : 1ul) && hits[0].Normal.Y>.999f && !hits[0].Sensor &&
              hits[1].ObjectId==(present ? 3ul : 2ul) && hits[1].Sensor==!present &&
              hits[2].ObjectId==1 && Math.Abs(hits[2].Fraction-.5f)<.0001f &&
              hits[3] is { ObjectId:2, Sensor:true, Fraction:0, Depth:>0 },"Incorrect shape batch");
        Check(world.QueryShape(Sensors).ObjectId==hits[1].ObjectId,"Unexpected first hit");
        var page=world.QueryAll(Sensors,hits[..2]);
        Check(page.Count==2 && page.Truncated==present && page.Total==(present ? 3 : 2) &&
              hits[0].ObjectId==(present ? 3ul : 2ul) && hits[1].ObjectId==(present ? 2ul : 1ul) &&
              hits[2].ObjectId==1 && hits[3].ObjectId==2,"Lost closest hits or trailing values");
    }
}

internal static partial class BodyChecks
{
    private static void ShapeQueries(string empty)
    {
        Check(Marshal.SizeOf<ShapeQuery>()==72 && Marshal.SizeOf<ShapeHit>()==48,"Shape query ABI");
        using var game=new Project(empty,typeof(QueryController).Assembly,true);
        Revision Now()=>game.State.Revision;
        var q=QueryController.Sensors;
        Reject(()=>game.QueryShape(Now(),q),"play");
        game.Play(Now());
        Reject(()=>game.QueryShape(Now(),q),"physics");
        game.Stop(Now());
        game.CreateBatch(Now(),[
            new("Floor",Local:At(0,-.5f)) { Body=BodyDefinition.Static(Collider.Box(new(4,.5f,4))) },
            new("Sensor",Local:At(0,2)) { Body=BodyDefinition.Static(Collider.Box(new(1,.125f,1))) with
                { Flags=BodyFlags.Sensor,Layer=7 } },
            new("Blocker",Local:At(0,3.5f)) { Body=BodyDefinition.Static(Collider.Sphere(.25f)) with
                { Flags=BodyFlags.StartSuspended } },
            new("Query controller",Scripts:[2836])
        ]);
        ulong authored=game.WorldDigest(Now());
        game.Play(Now());
        var ready=Now();
        var hits=new ShapeHit[4];
        Check(game.QueryShape(ready,q) is { ObjectId:2, Sensor:true } &&
              game.QueryAll(ready,q,[]) is { Count:0, Total:2, Truncated:true },"Initial host query");
        game.QueryShapes(ready,[QueryController.Down,q],hits);
        Check(hits[0].ObjectId==1 && hits[1].ObjectId==2,"Host batch");
        game.Advance(ready,1);
        Reject(()=>game.QueryAll(ready,q,hits),"revision");
        var at=Now();
        Check(game.QueryAll(at,q,hits) is { Count:3, Total:3, Truncated:false } &&
              hits[0].ObjectId==3 && hits[1].ObjectId==2 && hits[2].ObjectId==1,"Host prefix");
        var rays=new PhysicsHit[1];
        game.Raycast(at,[new(new(0,5,0),new(0,-8,0),ignore:3)],rays);
        Check(rays[0].ObjectId==1 && rays[0].Normal.Y>.999f,"Host raycast");
        Reject(()=>game.Raycast(ready,[],[]),"revision");
        Reject(()=>game.QueryShapes(at,[q],[]),"one hit");
        Reject(()=>game.QueryShapes(at,[q,default],hits),"shape");
        Reject(()=>game.QueryShape(at,new(Collider.Sphere(.5f),Vector3.Zero,rotation:default(Quaternion))),"rotation");
        Check(!game.QueryShape(at,new(Collider.Box(new(1)),Vector3.Zero,mask:256)).Hit,
              "An unassigned high collision layer matched low layers");
        Reject(()=>game.QueryShape(at,new(Collider.Capsule(1,.5f),new(float.NaN))),"position");
        Check(hits[0].ObjectId==3 && hits[1].ObjectId==2 && hits[2].ObjectId==1 && Now()==at,
              "Rejected query damaged results or revision");
        for (int i=0; i<10; ++i) game.Advance(Now(),120);
        Check(game.ScriptAllocatedBytes==0 && game.PhysicsStatus(Now()) is { Tick:1201, Suspended:0 },
              $"Incorrect callback state or allocation of {game.ScriptAllocatedBytes} bytes");
        game.Stop(Now());
        Check(game.WorldDigest(Now())==authored,"Queries changed authored poses");
        ulong cursor=0;
        var logs=new DiagnosticEntry[2];
        foreach (var (fault,reason,phase) in new[] {
            (1,"OnReady",LogPhase.Start),(2,"capsule",LogPhase.FixedUpdate),(3,"shape",LogPhase.AfterPhysics) })
        {
            game.SetScriptFields(Now(),4,2836,[new(2836,1,fault)]);
            if (fault==1) Reject(()=>game.Play(Now()),reason);
            else
            {
                game.Play(Now());
                Reject(()=>game.Advance(Now(),4),reason);
            }
            var page=game.ReadDiagnostics(cursor,logs);
            cursor=page.Next;
            Check(!game.State.Playing && page.Count==1 && logs[0] is { ObjectId:4, Script:2836, Failed:true } &&
                  logs[0].Phase==phase && game.WorldDigest(Now())==authored,"Failed query lost issuer or cleanup");
        }
        game.SetScriptFields(Now(),4,2836,[]);
        game.Play(Now());
        game.Advance(Now(),1);
        game.Stop(Now());
        Console.WriteLine("Shape queries agreed in host and callbacks for 1201 steps, zero callback bytes and three rollbacks");
    }
}
