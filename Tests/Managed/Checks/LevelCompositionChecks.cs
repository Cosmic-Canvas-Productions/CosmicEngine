using Cosmic;
using System.Numerics;
using static Checks.Program;

namespace Checks;

[Script(8360)]
public sealed class DistrictKeeper : Behaviour,ISaveState
{
    [Expose(1)] public ObjectReference Flag;
    private int steps;
    public uint StateVersion=>1;
    public void ReadState(ref StateReader reader,uint version,ulong savedTick)
    {
        Check(version==1,"Unknown district state");
        steps=reader.ReadInt32();
    }
    public void WriteState(StateWriter writer)=>writer.Write(steps);
    public override void FixedUpdate(ScriptContext item)
    {
        var marker=item.WorldOf(Flag).Translation;
        Check(marker==item.World.Translation+Vector3.UnitZ,"A reference crossed district boundaries");
        steps+=item.ObjectId==1 ? 1 : 3;
    }
}

internal static partial class LevelChecks
{
    private static void Composition(string empty,string root)
    {
        using var edit=new Project(empty,Scripts,true);
        Revision Edit()=>edit.State.Revision;
        edit.CreateBatch(Edit(),[
            new("Keeper",Scripts:[8360],Fields:[ScriptField.Draft(8360,1,1)]),
            new("Flag",ParentIndex:0,Local:Matrix4x4.CreateTranslation(Vector3.UnitZ)),
            new("Camera",Camera:new(1.05f)),
            new("Ball") { Body=BodyDefinition.Dynamic(Collider.Sphere(.25f)) with
                { LinearVelocity=Vector3.UnitX,AngularVelocity=Vector3.UnitY } }
        ]);
        byte[] Capture()
        {
            using var stream=new MemoryStream();
            edit.WriteAuthored(Edit(),stream);
            return stream.ToArray();
        }
        byte[] source=Capture();
        var placement=Matrix4x4.CreateRotationZ(MathF.PI/2)*Matrix4x4.CreateTranslation(12,0,0);
        var east=new LevelLayer(source,100,placement);
        Check(east.ObjectId(0)==0 && east.ObjectId(1)==101,"Layer ID translation");
        var districts=new LevelLayer[] { new(source),east };
        byte[] together=Project.ComposeLevel(districts);
        Reject<ArgumentException>(()=>Project.ComposeLevel([]));
        Reject<InvalidOperationException>(()=>Project.ComposeLevel([new(source),new(source,2)]),"overlap");
        byte[] reserved="""{"cosmicScene":1,"lastId":"105","objects":[]}"""u8.ToArray();
        Reject<InvalidOperationException>(()=>Project.ComposeLevel([new(reserved),east]),"overlap");
        Reject<InvalidOperationException>(()=>Project.ComposeLevel([new(source,ulong.MaxValue)]),"overflow");
        Reject<InvalidOperationException>(()=>Project.ComposeLevel([new(source,0,Matrix4x4.CreateScale(2))]));
        Reject<InvalidOperationException>(()=>Project.ComposeLevel([new(source),new("bad"u8.ToArray(),200)]));
        Reject<OperationCanceledException>(()=>Project.ComposeLevel(districts,new(true)));
        Check(Capture().AsSpan().SequenceEqual(source),"Layer composition modified the source");
        edit.SetScenePhysics(Edit(),new PhysicsSettings { Gravity=Vector3.Zero });
        var foreign=east with { Scene=Capture() };
        Reject<InvalidOperationException>(()=>Project.ComposeLevel([new(source),foreign]),"physics");
        var cameras=Project.ComposeLevel([new(source),foreign with
            { Options=LevelLayerOptions.IncludeCameras | LevelLayerOptions.UseHostSettings }]);
        using (var candidate=edit.PrepareScene(Edit(),cameras)) edit.CommitScene(candidate);
        Check(edit.Find(103).Camera!=null && edit.GetScenePhysics(Edit())==null,"Host override lost settings or camera");
        var path=Path.Combine(root,"Hub.scene.json");
        File.WriteAllBytes(path,together);
        using var game=new Project(Guid.NewGuid(),path,Scripts,true);
        Revision Now()=>game.State.Revision;
        Check(game.Find(102).Parent==101 && game.Find(102).World.Translation==new Vector3(12,0,1) &&
            game.Find(103).Camera==null && game.Find(3).Camera!=null && game.Find(104).Body is { } ball &&
            Vector3.Distance(ball.LinearVelocity,Vector3.UnitY)<.00001f &&
            Vector3.Distance(ball.AngularVelocity,-Vector3.UnitX)<.00001f,"Layer transforms, bodies or cameras");
        SaveSnapshot Verify(int n)
        {
            var state=game.CaptureState(Now());
            Check(state.Count==2 && state.TryGet(new(8360,1),out var west) && west.Open().ReadInt32()==n &&
                state.TryGet(new(8360,101),out var eastState) && eastState.Open().ReadInt32()==3*n,
                "Simultaneous districts did not save independently");
            return state;
        }
        game.Play(Now());
        game.Advance(Now(),15);
        var snapshot=Verify(15);
        game.Stop(Now());
        game.Play(Now(),snapshot);
        game.Advance(Now(),9);
        Verify(24);
        game.Stop(Now());
        game.Play(Now());
        Reject<InvalidOperationException>(()=>game.PrepareLayeredLevel(Now(),[new(source),new(source)]),"overlap");
        game.Advance(Now(),1);
        Verify(1);
        using var next=game.PrepareLayeredLevel(Now(),[new(source),east with { IdOffset=200 }]);
        game.ActivateLevel(Now(),next);
        game.Advance(Now(),5);
        Check(game.Find(202).Parent==201 && game.Find(202).World.M41==12,"Stale district in prepared world");
        game.Stop(Now());
        Console.WriteLine("Concurrent districts passed simulation, placement, references, save, restore and live handoff.");
    }
}
