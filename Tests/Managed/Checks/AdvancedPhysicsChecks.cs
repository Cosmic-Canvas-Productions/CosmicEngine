using Cosmic;
using System.Numerics;
using static Checks.Program;

namespace Checks;

internal static partial class BodyChecks
{
    private static void BudgetFailures(string empty)
    {
        using var game=new Project(empty);
        Revision Now()=>game.State.Revision;
        var tile=BodyDefinition.Static(Collider.Box(new(2,.25f,1)));
        var gate=BodyDefinition.Static(Collider.Box(new(2,2,2))) with { Flags=BodyFlags.Sensor };
        var body=BodyDefinition.Dynamic(Collider.Sphere(.2f));
        game.CreateBatch(Now(),[
            new("Left",Local:At(-1.9f,-.25f)){Body=tile},
            new("Right",Local:At(1.9f,-.25f)){Body=tile},
            new("Gate",Local:At(0,1)){Body=gate},
            new("A",Local:At(-1,1)){Body=body},
            new("B",Local:At(1,1)){Body=body}]);
        game.SetScenePhysics(Now(),new PhysicsSettings { MaxContactEvents=1 });
        var authored=game.WorldDigest(Now());
        game.Play(Now());
        var ready=Now();
        try
        {
            game.TestMove(ready,new(new(0,.8f,0),Vector3.Zero,.30f,.50f,maxHits:1));
            throw new Exception("A truncated character prediction escaped");
        }
        catch (PhysicsCapacityException e)
        {
            Check(e.Budget is { Exhausted:PhysicsBudget.CharacterHits,Tick:0,Capacity:1,Required:2,Terminal:false },
                  "Incorrect contact query pressure");
        }
        Check(ready==Now() && game.TestMove(ready,new(new(0,.8f,0),Vector3.Zero,.3f,.5f)).Grounded,
              "A failed prediction invalidated its world");
        Reject(()=>game.Advance(ready,1),"maxEvents");
        Check(!game.State.Playing && game.WorldDigest(Now())==authored,"A partial physics frame escaped");
        var logs=new DiagnosticEntry[4];
        var page=game.ReadDiagnostics(0,logs);
        Check(page.Count==1 && logs[0] is { Phase:LogPhase.Physics,Tick:1,Failed:true } &&
              logs[0].Message.Contains("Capacity 1, needed at least 2") && logs[0].Message.Contains("World stopped"),
              "Contact exhaustion lost the limit, tick or remedy");
        game.SetScenePhysics(Now(),new PhysicsSettings { MaxContactEvents=2 });
        game.Play(Now());
        game.Advance(Now(),1);
        Check(game.PhysicsStatus(Now())!.Value.ContactEvents==2,"A corrected budget did not recover");
        game.Stop(Now());
    }

    private static void AdvancedBodies(string directory,string empty)
    {
        BudgetFailures(empty);
        var path=Path.Combine(directory,"Collision.scene.json");
        using var game=new Project(empty);
        Revision Now()=>game.State.Revision;
        Vector3[] vertices=[new(-6,0,-3),new(0,0,-3),new(0,0,3),new(-6,0,3),
            new(1,0,-3),new(7,0,-3),new(7,0,3),new(1,0,3)];
        uint[] triangles=[0,2,1,0,3,2,4,6,5,4,7,6];
        var floor=BodyDefinition.Static(Collider.TriangleMesh(vertices,triangles));
        vertices[0]=new(float.NaN);
        triangles[0]=99;
        var hull=BodyDefinition.Dynamic(Collider.ConvexHull([
            new(-.4f,0,-.4f),new(.4f,0,-.4f),new(.4f,0,.4f),new(-.4f,0,.4f),new(0,.6f,0)]));
        var hinge=BodyJoint.Hinge(-Vector3.UnitX,Vector3.UnitY,-.25f,.75f,.01f,other:1);
        var door=BodyDefinition.Dynamic(Collider.Box(new(1,1,.1f))).WithJoints(hinge) with
        {
            AngularVelocity=3*Vector3.UnitY,LinearVelocity=-3*Vector3.UnitZ,LinearDamping=0,AngularDamping=0
        };
        var wheel=Collider.Sphere(.3f);
        var axle=Collider.Compound(new ColliderPart(wheel,new(0,0,-.7f)),new ColliderPart(wheel,new(0,0,.7f)));
        var vehicle=BodyDefinition.Dynamic(Collider.Compound(
            new ColliderPart(Collider.Box(new(1,.25f,.7f)),new(0,.5f,0)),
            new ColliderPart(axle,-Vector3.UnitX),new ColliderPart(axle,Vector3.UnitX)),1400);
        Check(vehicle.Shape.Parts.Length==5,"Nested rigid compound was not flattened");
        game.CreateBatch(Now(),[
            new("Floor with gap"){Body=floor},
            new("Scaled cockpit",Local:Matrix4x4.CreateScale(2)*At(-3,1)),
            new("Door",Local:At(1,3,6)),
            new("Hull",Local:At(3,1)){Body=hull}
        ]);
        game.SetBody(Now(),3,door);
        var root=game.Group(Now(),[2],"Vehicle",At(-3,1),vehicle);
        Check(game.Find(2).Parent==root && game.Find(root).Body==vehicle && game.Find(1).Body==floor &&
              game.Find(3).Body==door && game.Find(4).Body==hull,"A borrowed shape view was retained or changed");
        var before=Now();
        Reject(()=>game.SetBody(before,4,hull with { Shape=floor.Shape }),"static");
        Reject(()=>game.SetBody(before,3,door.WithJoints(hinge with { Other=3 })),"joint");
        Reject(()=>game.SetBody(before,1,null),"joint");
        Reject(()=>game.SetBodies(before,[new(3,null),new(4,hull with { Shape=Collider.ConvexHull(
            [Vector3.Zero,Vector3.UnitX,Vector3.UnitZ,new(1,0,1)]) })]),"hull");
        Check(Now()==before && game.Find(3).Body==door,"Invalid geometry partially edited the document");
        game.SetBodies(Now(),[new(3,door.WithJoints()),new(1,null)]);
        game.Undo(Now());
        game.Duplicate(Now(),root);
        Check(game.Find(game.State.Selection).Body==vehicle,"Duplication lost local part transforms");
        game.Undo(Now());
        game.SaveNew(Now(),path);
        using var loaded=new Project(path);
        Revision Live()=>loaded.State.Revision;
        Check(loaded.Find(1).Body==floor && loaded.Find(3).Body==door && loaded.Find(root).Body==vehicle,
            "Reload changed immutable geometry or joint data");
        loaded.Play(Live());
        Check(loaded.TryReadBodyDefinition(Live(),root,out var observed) && observed==vehicle &&
              loaded.TryReadBodyDefinition(Live(),3,out var panelBody) && panelBody==door,
              "Play inspection lost the registered shape or hinge");
        Span<PhysicsHit> hits=stackalloc PhysicsHit[3];
        loaded.Raycast(Live(),[new(new(.5f,5,0),new(0,-10,0)),new(new(6,5,0),new(0,-10,0)),
            new(new(-4.2f,5,.7f),new(0,-10,0))],hits);
        Check(!hits[0].Hit && hits[1].ObjectId==1 && hits[2].ObjectId==root,
            "The collision mesh filled its gap or a per-part wheel was lost");
        loaded.Advance(Live(),240);
        Check(loaded.TryReadBody(Live(),root,out var car) && MathF.Abs(car.Position.Y-.3f)<.015f &&
              loaded.TryReadBody(Live(),4,out var cargo) && MathF.Abs(cargo.Position.Y)<.02f &&
              loaded.TryReadBody(Live(),3,out var panel) && MathF.Abs(panel.Position.Y-3)<.03f &&
              MathF.Abs(2*MathF.Atan2(panel.Rotation.Y,panel.Rotation.W))<.8f,
              "Managed geometry pose or joint limits disagree with the solver");
        loaded.Stop(Live());
        Console.WriteLine("Compound, hull, mesh and joint survived edits, branch copies, scene storage, rays and physics.");
    }
}
