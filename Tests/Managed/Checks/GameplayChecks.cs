using Cosmic;
using System.Numerics;
using static Checks.Program;

namespace Checks;

[Script(2910)]
public sealed class GameplayOwner : Behaviour,IPlayReady
{
    internal static SceneHandle Old;
    internal static int Fault;
    internal static CameraSettings Authored=>new() {
        NearClip=.002f,FarClip=3500,Output=CameraOutput.Primary,Priority=25,Width=.5f
    };
    internal static CameraSettings Inset=>new() {
        NearClip=0,FarClip=800,OrthographicHeight=120,AspectRatio=1,Output=CameraOutput.Overlay,
        X=.75f,Y=.75f,Width=.25f,Height=.25f,Priority=100
    };
    private SceneHandle hand,tool;
    public void OnReady(ScriptContext item)
    {
        var scene=item.Scene;
        int found=0;
        foreach (var target in scene.Query(SceneParts.Mesh|SceneParts.Visible))
        {
            ++found;
            Check(target.NameUtf8.SequenceEqual("Tool"u8) && target.SourceId==3 && target.Mesh==42 &&
                target.Materials.SequenceEqual([11UL,12UL]) && target.Scripts.SequenceEqual([2911UL]),"Bad runtime scene query");
            Check(target.TryGetComponent<InventoryTool>(out var component) &&
                ReferenceEquals(component,target.ComponentAt(0)) && !target.TryGetComponent<GameplayOwner>(out _),
                "Wrong component lookup");
            component!.Held=true;
            tool=target.Handle;
        }
        Check(found==1 && !scene.TryGet(Old,out _) && !scene.TryGet(99UL,out _),"Stale or missing gameplay lookup");
        Old=tool;
        hand=scene.Get(2).Handle;
        Check(scene.TryGet(4UL,out var plain) && plain.Light is { Range:4 } &&
            scene.Get(5).CameraFov==1 && scene.Get(5).Camera==Authored && !plain.TryGetComponent<Behaviour>(out _),"Plain object lookup failed");
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var scene=item.Scene;
        var target=scene.Get(tool);
        switch (item.Time.Tick)
        {
            case 1:
                var hit=item.Physics.Raycast(new(Vector3.Zero,new(0,0,-5)));
                Check(hit.Hit && scene.TryGet(hit.ObjectId,out var surface) && surface.Id==7 &&
                    surface.TryGetBody(out var body) && body.ObjectId==7,"Physics hit failed to resolve an arbitrary scene item");
                target.Reparent(hand);
                scene.Get(hand).SetLocal(Matrix4x4.CreateTranslation(3,0,0));
                target.SetMaterial(0,20);
                target.SetMaterial(1,21);
                scene.Get(4).SetLight(new(new(.5f,.5f,.5f),5,.1f,new(.1f,.2f,true)));
                scene.Get(5).SetCamera(.7f,Inset);
                Check(scene.Get(5).Camera==Authored,"Camera staging changed the phase snapshot");
                scene.Get(6).SetVisible(false);
                Check(target.ParentId==0 && target.Materials[0]==11,"Scene sample changed during the phase");
                break;
            case 2:
                Check(target.ParentId==2 && target.Local.M41==7 && target.World.M41==10 &&
                    target.Materials.SequenceEqual([20UL,21UL]),"Incorrect keep-world or material commit");
                Check(scene.Get(5).Camera==Inset,"Staged camera profile did not reach gameplay");
                scene.Get(5).SetCamera(.9f);
                scene.Get(hand).SetLocal(Matrix4x4.CreateTranslation(4,0,0));
                target.SetMesh(45,[15UL]);
                target.SetMaterial(0,16);
                scene.Get(6).SetVisible(true);
                break;
            case 3:
                Check(target.World.M41==11 && target.Mesh==45 && target.Materials.SequenceEqual([16UL]),
                    "Runtime mesh binding or parent did not update");
                Check(scene.Get(5).Camera==Inset && scene.Get(5).CameraFov==.9f,"A FOV edit reset the camera profile");
                target.Detach();
                scene.Get(hand).SetLocal(Matrix4x4.CreateTranslation(6,0,0));
                break;
            case 4:
                Check(target.ParentId==0 && target.World.M41==11,"Dropped tool moved with its prior parent");
                scene.Get(4).ClearLight();
                scene.Get(6).SetWorld(Matrix4x4.CreateTranslation(8,0,0));
                if (Fault==1)
                {
                    scene.Get(6).Reparent(tool,false);
                    target.Reparent(scene.Get(6).Handle,false);
                }
                if (Fault==2) throw new InvalidOperationException("Discard staged visual and pose");
                break;
        }
    }
}

[Script(2911)]
public sealed class InventoryTool : Behaviour
{
    public bool Held;
    public override void FixedUpdate(ScriptContext item)=>Check(Held,"Runtime component mutation was not observed");
}

internal static partial class GameplayChecks
{
    private static readonly Guid Id=Guid.Parse("af2833c8-9d35-4f4a-a38f-2989a6266011");
    private static Project Open(string path)=>new(Id,path,typeof(GameplayOwner).Assembly,true);

    internal static void Run(string directory)
    {
        var root=Directory.CreateDirectory(Path.Combine(directory,"Gameplay-"+Guid.NewGuid().ToString("N"))).FullName;
        var empty=Path.Combine(root,"Empty.json");
        File.WriteAllText(empty,"{\"cosmicScene\":1,\"lastId\":\"0\",\"objects\":[]}");
        Check(Scene(empty,false)==Scene(empty,true),"Batch and live player paths diverged");
        SparseGameplay(empty);
        Population(empty,root);
        Settings(empty,root);
        PrefabUpdates(empty);
        MovablePrefab(empty);
        Console.WriteLine("Gameplay scene transactions, pooled batches, component continuations, level identity and prefab updates passed");
    }

    private static ulong Scene(string empty,bool live)
    {
        using var game=Open(empty);
        Revision Now()=>game.State.Revision;
        void Step(uint ticks)
        {
            if (!live) { game.Advance(Now(),ticks); return; }
            for (int i=0;i<ticks;++i)
                Check(game.AdvanceLive(Now(),1) is { Ticks:1,Waiting:false },"The player held a valid gameplay tick");
        }
        game.CreateBatch(Now(),[
            new("Controller",Scripts:[2910]),new("Hand"),
            new("Tool",Local:Matrix4x4.CreateTranslation(10,0,0),Mesh:new(42,[11,12]),Scripts:[2911]),
            new("Lamp",Light:new(Vector3.One,4,.1f)),new("Camera",Camera:new(1){Settings=GameplayOwner.Authored}),new("Plain"),
            new("Hit",Local:Matrix4x4.CreateTranslation(0,0,-2)) { Body=BodyDefinition.Static(Collider.Sphere(.25f)) }]);
        var digest=game.WorldDigest(Now());
        ulong committed=0;
        for (int fault=0;fault<=(live ? 0 : 2);++fault)
        {
            GameplayOwner.Fault=fault;
            game.Play(Now());
            Step(1);
            Check(game.Find(3).Parent==2 && game.Find(3).Mesh!.Materials.SequenceEqual([20UL,21UL]) &&
                game.Find(4).Light is { Range:5 } && game.Find(4).LightProfile is { Moving:true } &&
                game.Find(5).Camera is {VerticalFovRadians:.7f} camera && camera.Settings==GameplayOwner.Inset &&
                !game.Find(6).Visible,"Gameplay visuals did not publish");
            Step(2);
            Check(game.Find(3).Parent==0 && game.Find(6).Visible,"Drop or visibility update failed");
            bool failed=false;
            try { Step(1); }
            catch (InvalidOperationException) when (fault>0) { failed=true; }
            Check(failed==(fault!=0),"Invalid gameplay transaction accepted");
            if (game.State.Playing)
            {
                Check((game.Find(4).Light==null)==(fault==0) && game.Find(6).World.M41==(fault==0 ? 8 : 0),
                    "A failed edit published a partial result");
                if (fault==0) committed=game.WorldDigest(Now());
                game.Stop(Now());
            }
            Check(game.WorldDigest(Now())==digest && game.Find(3).Mesh!.Asset==42 &&
                game.Find(4).Light is { Range:4 } && game.Find(5).Camera is {VerticalFovRadians:1} restored && restored.Settings==GameplayOwner.Authored &&
                game.Find(6).Visible,"Gameplay edits escaped into authored data");
        }
        GameplayOwner.Fault=0;
        return committed;
    }
}
