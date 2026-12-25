using Cosmic;
using System.Numerics;
using static Checks.Program;

namespace Checks;

[Script(2912)]
public sealed class Encounter : Behaviour,IPlayReady,ISaveState
{
    internal static ObjectReference OldTemplate;
    internal static SceneHandle OldTarget;
    internal static SpawnHandle OldSpawn;
    private readonly SpawnSnapshot saved=new(2048,512);
    private readonly SpawnHandle[] handles=new SpawnHandle[4];
    private readonly SpawnRequest[] requests=new SpawnRequest[4];
    private bool resumed;
    private SceneHandle child;

    public uint StateVersion=>1;
    public void WriteState(StateWriter writer)=>saved.Write(writer);
    public void ReadState(ref StateReader reader,uint version,ulong savedTick)=>saved.Read(ref reader);

    public void OnReady(ScriptContext item)
    {
        var book=item.Spawns;
        Span<SpawnStats> pools=stackalloc SpawnStats[2];
        var page=book.ReadTemplates(pools);
        Check(page.Count==2 && page.Total==2 && pools[0]==new SpawnStats(2,1,0,0,0) &&
            pools[1]==new SpawnStats(4,2,0,0,0),"Per-template capacity mismatch");
        Check(!book.TryGetTemplate(3,out _) && !book.TryGetStats(OldTemplate,out _) &&
            book.Status(OldSpawn)==SpawnStatus.Invalid && !item.Scene.TryGet(OldTarget,out _) &&
            !item.Scene.TryGet(2UL,out _) && !item.Scene.TryGet(3UL,out _),"Stale or dormant lifetime leaked into query");
        Check(book.TryGetTemplate(2,out var first),"Missing first template");
        Check(book.TryGetTemplate(4,out var second),"Missing second template");
        OldTemplate=second;
        if (saved.HasValue)
        {
            resumed=true;
            Check(book.TryResume(saved,out handles[0]) && handles[0].ObjectId==4,
                "Failed to resume a copied lifetime into another slot");
            return;
        }
        requests[0]=new(first,Vector3.Zero,Quaternion.Identity,11);
        requests[1]=new(second,Vector3.UnitX,Quaternion.Identity,22);
        requests[2]=new(second,Vector3.UnitY,Quaternion.Identity,33);
        requests[3]=requests[0];
        Check(book.SpawnBatch(requests,handles)==new SpawnResult(SpawnFailure.Exhausted,3) &&
            handles[0]==default && book.TryGetStats(first,out var stats) && stats.Available==1,
            "Exhaustion queued part of a batch");
        requests[3]=new(second,Vector3.Zero,default);
        Check(book.SpawnBatch(requests,handles)==new SpawnResult(SpawnFailure.InvalidPose,3),
            "Invalid batch pose did not identify request");
        Check(book.SpawnBatch(requests.AsSpan(0,3),handles).Succeeded &&
            handles[0].ObjectId==2 && handles[1].ObjectId==4 && handles[2].ObjectId==7,
            "Reservation order changed");
        OldSpawn=handles[2];
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var scene=item.Scene;
        var book=item.Spawns;
        if (resumed)
        {
            Check(scene.TryGet(handles[0],out var moved) && moved.Id==4 &&
                moved.TryGetComponent<Enemy>(out var actor) && actor.Health==33 &&
                scene.Get(5).TryGetComponent<EnemyGear>(out var gear) && gear.Charge==34,
                "Activation state failed to follow the authored members");
            return;
        }
        switch (item.Time.Tick)
        {
            case 1:
                var plain=scene.Get(3);
                child=plain.Handle;
                OldTarget=scene.Get(7).Handle;
                Check(scene.Get(8).SourceId==5 && scene.Get(7).SourceId==4,"Wrong authored source ID");
                plain.SetMaterial(0,79);
                plain.SetLocal(Matrix4x4.CreateTranslation(9,0,0));
                plain.SetVisible(false);
                handles[3]=handles[2];
                Check(book.RetireBatch(handles.AsSpan(2))==new SpawnResult(SpawnFailure.Duplicate,1) &&
                    book.Status(handles[2])==SpawnStatus.Active,"Duplicate retirement was partially applied");
                Check(book.TryCapture(handles[2],saved) && saved.Root.TemplateId==4 && saved.Tick==1 &&
                    saved.Root.Tag==33 && saved.Root.NextAgeTicks==1,"Missing activation snapshot");
                Check(book.RetireBatch(handles.AsSpan(0,2)).Succeeded,"Retire batch failed");
                break;
            case 2:
                Check(!scene.TryGet(child,out _) && !scene.TryGet(handles[0],out _) &&
                    book.SpawnBatch(requests.AsSpan(0,1),handles).Succeeded,"Expired actor remained active");
                break;
            case 3:
                var fresh=scene.Get(3);
                Check(!scene.TryGet(child,out _) && child.Activation!=fresh.Handle.Activation &&
                    fresh.Local.M41==0 && fresh.Materials[0]==77 && fresh.Visible,
                    "Unscripted child retained stale state on reuse");
                break;
        }
    }
}

[Script(2913,PoolSize=2,PoolSizeField=17,ControlsTransform=true)]
public sealed class Enemy : AnimatedBehaviour,ISpawnState
{
    [Expose(17)] public int Reservation;
    public uint Health;
    public override void OnStart(ScriptContext item)=>
        Check(Reservation==(item.ObjectId==2 ? 1 : 2),"Authored and bound reservations disagree");
    public void OnSpawn(ScriptContext item)
    {
        if (item.Spawns.HasRestoredState)
        {
            Check(item.Spawns.IsResuming && item.Spawns.AgeTicks==1 && Health==33 &&
                item.Animation.Current.To.Tick==34,"Animated lifetime did not resume from the saved clock");
            return;
        }
        Check(item.Animation.Current.Stopped,"New activation inherited its previous animation");
        Health=item.Spawns.Tag;
        item.Animation.Play(0,startTick:Health);
    }
    public void OnDespawn(ScriptContext item)=>Health=0;
    protected override void WriteState(StateWriter writer)=>writer.Write(Health);
    protected override void ReadState(ref StateReader reader,uint version,ulong savedTick)=>Health=reader.ReadUInt32();
}

[Script(2914)]
public sealed class EnemyGear : Behaviour,ISpawnState
{
    public uint Charge;
    public uint StateVersion=>1;
    public void OnSpawn(ScriptContext item)
    {
        if (!item.Spawns.HasRestoredState) Charge=item.Spawns.Tag+1;
    }
    public void OnDespawn(ScriptContext item)=>Charge=0;
    public void WriteState(StateWriter writer)=>writer.Write(Charge);
    public void ReadState(ref StateReader reader,uint version,ulong savedTick)=>Charge=reader.ReadUInt32();
}

internal static partial class GameplayChecks
{
    private static void Population(string empty,string root)
    {
        using var game=Open(empty);
        Revision Now()=>game.State.Revision;
        game.CreateBatch(Now(),[
            new("Director",Scripts:[2912]),
            new("Small",Scripts:[2913],Fields:[new(2913,17,1)]),
            new("Child",ParentIndex:1,Mesh:new(70,[77])),
            new("Large",Scripts:[2913]),new("Gear",ParentIndex:3,Scripts:[2914]),
            new("View",Camera:new(1))]);
        string level=Path.Combine(root,"Encounter.json");
        var pooledOnly=game.InspectCheckpointCapacity(Now());
        game.SetScripts(Now(),6,[2914]);
        game.SaveNew(Now(),level);
        var before=game.InspectCheckpointCapacity(Now());
        Check(before.Records==pooledOnly.Records+1,
            "An ordinary owner of the same pooled state type must get its own checkpoint record");
        bool rejected=false;
        try { game.SetScriptFields(Now(),2,2913,[new(2913,17,0)]); }
        catch (ArgumentException) { rejected=true; }
        Check(rejected && game.ScriptTypes.Single(t=>t.Id==2913) is { PoolSizeField:17,SavesWithSpawn:true },
            "Invalid reservation or component schema");
        game.Play(Now());
        Check(game.State.Count==8 && game.InspectCheckpointCapacity(Now()).Records==before.Records,
            "Activation records changed the top-level save directory");
        game.Advance(Now(),1);
        var image=game.CaptureState(Now());
        Check(game.Find(3).Mesh!.Materials[0]==79 && !game.Find(3).Visible && image.Count==before.Records,
            "Spawned visual or persistent owner missing");
        game.Advance(Now(),2);
        using var next=game.PrepareLevel(Now(),File.ReadAllBytes(level));
        var activated=game.ActivateLevel(Now(),next);
        Check(activated.PreviousCleanup==null && game.State.Count==8,"Level transition lost reserved population");
        game.Advance(Now(),3);
        game.Stop(Now());
        using var restore=Open(level);
        restore.Play(restore.State.Revision,image);
        restore.Advance(restore.State.Revision,1);
        restore.Stop(restore.State.Revision);
        var damaged=new SpawnSnapshot(64);
        var reader=new StateReader([5,0,0,0,1,2]);
        try { damaged.Read(ref reader); throw new Exception("Truncated activation was accepted"); }
        catch (InvalidDataException) { Check(reader.Remaining==6 && !damaged.HasValue,"Partial snapshot was published"); }
    }
}
