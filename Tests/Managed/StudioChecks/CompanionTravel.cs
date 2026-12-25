using System.IO;
using System.Numerics;

namespace Cosmic.StudioChecks;

[GameState(23)]
public struct CourierBaggage : ISaveState
{
    public int Coins;
    public SpawnContinuation Hawk;
    public readonly uint StateVersion=>1;
    public readonly void WriteState(StateWriter writer)
    {
        writer.Write(Coins);
        Hawk.Write(writer);
    }
    public void ReadState(ref StateReader reader,uint version,ulong tick)
    {
        Coins=reader.ReadInt32();
        Hawk=SpawnContinuation.Read(ref reader);
        if (version!=1 || Coins<0 || Hawk.Tag!=34 || Hawk.NextAgeTicks!=tick)
            throw new InvalidDataException("Invalid courier inventory");
    }
}

[Script(880)]
public sealed class Courier : Behaviour,IPlayReady,IAfterPhysics
{
    [Expose(1)] public ObjectReference Companion;
    private SpawnHandle handle;

    public void OnReady(ScriptContext item)
    {
        ref var bag=ref item.GameState<CourierBaggage>();
        if (bag.Hawk.TemplateId==0)
        {
            if (!item.Spawns.TrySpawn(Companion,new(0,5,0),Quaternion.Identity,out handle,34))
                throw new InvalidOperationException("Cannot launch the companion");
        }
        else
        {
            // Different districts use different local template IDs. The
            // exposed reference explicitly selects this level's counterpart.
            var flight=bag.Hawk with { TemplateId=Companion.Id };
            if (!item.Spawns.TryResume(Companion,flight,out handle))
                throw new InvalidOperationException("Cannot transfer the companion");
        }
        Sample(item);
        if (item.Levels.Current==3)
        {
            bag.Coins=0;
            throw new InvalidOperationException("District closed");
        }
    }

    private void Sample(ScriptContext item)
    {
        ref var bag=ref item.GameState<CourierBaggage>();
        if (!item.Spawns.TryCapture(handle,out bag.Hawk) || bag.Hawk.TemplateId!=Companion.Id ||
            bag.Hawk.Tag!=34 || bag.Hawk.NextAgeTicks!=item.GameTick ||
            item.GameTick>0 && bag.Hawk.LinearVelocity.Z!=3)
            throw new InvalidOperationException("Lost the companion's flight");
    }

    public override void FixedUpdate(ScriptContext item)
    {
        ref var bag=ref item.GameState<CourierBaggage>();
        var levels=item.Levels;
        bag.Coins+=checked((int)levels.Current+1);
        bool accepted=item.GameTick switch
        {
            4=>levels.TryPrepare(2),
            5=>levels.TryEnter(2) && levels.TryEnter(1,10) && !levels.TryEnter(3,5),
            9=>levels.TryEnter(3),
            10=>levels.Result==LevelResult.StartupFailed && bag.Coins==15 && levels.TryEnter(2),
            15=>levels.TryEnter(0),
            _=>true
        };
        if (!accepted) throw new InvalidOperationException("Bad transfer decision or provisional inventory");
    }
    public void AfterPhysics(ScriptContext item)=>Sample(item);
}

[Script(881,PoolSize=2)]
public sealed class Hawk : Behaviour,ISpawnListener
{
    public void OnSpawn(ScriptContext item)
    {
        if (item.Spawns.IsResuming) return;
        if (!item.Physics.TryGetBody(item.ObjectId,out var body)) throw new InvalidOperationException("No body");
        item.Physics.SetLinearVelocity(body,Vector3.UnitZ*3);
    }
    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Spawns.AgeTicks+1!=item.GameTick || item.Spawns.Tag!=34)
            throw new InvalidOperationException("The flight restarted");
    }
    public void OnDespawn(ScriptContext item) { }
}

internal static partial class Checks
{
    private static void CompanionTravel(string root)
    {
        Require(!Path.Exists(root),"Choose a fresh travel check location");
        string levels=Directory.CreateDirectory(Path.Combine(root,"Levels")).FullName;
        string seed=Path.Combine(root,"Seed.scene.json");
        string home=Path.Combine(root,"Game.scene.json");
        File.WriteAllText(seed,"""{"cosmicScene":1,"lastId":"0","objects":[]}""");
        var scripts=typeof(Courier).Assembly;
        var body=BodyDefinition.Dynamic(Collider.Sphere(.25f)) with
            { LinearDamping=0,AngularDamping=0,GravityFactor=0,Flags=BodyFlags.StartSuspended };
        for (int id=0;id<4;++id)
        {
            using var edit=new Project(seed,scripts);
            Revision Here()=>edit.State.Revision;
            for (int i=0;i<id;++i) edit.CreateBatch(Here(),[new("Local "+i)]);
            edit.CreateBatch(Here(),[
                new("Courier",Scripts:[880],Fields:[ScriptField.Draft(880,1,1)]),
                new("Companion",Scripts:[881]) { Body=body },
                new("Camera",Camera:new(1.05f))
            ]);
            edit.SaveNew(Here(),id==0 ? home : Path.Combine(levels,id+".scene.json"));
        }
        File.WriteAllText(Path.Combine(root,"Game.levels.json"),"""
            {"cosmicLevels":1,"levels":[{"id":1,"name":"East"},{"id":2,"name":"West"},{"id":3,"name":"North"}]}
            """);
        var idGame=Guid.NewGuid();
        using var game=new Project(idGame,home,scripts,true);
        Revision Now()=>game.State.Revision;
        const int ticks=20;
        var snapshots=new SaveSnapshot[ticks+1];
        game.Play(Now());
        for (int i=0;i<=ticks;++i)
        {
            if (i!=0) game.Advance(Now(),1);
            uint level=i switch { <5=>0, <10=>1, <15=>2, _=>0 };
            var bag=game.ReadGameState<CourierBaggage>(Now());
            Require(game.State.LevelId==level && bag.Hawk.TemplateId==level+2 &&
                bag.Coins==i+Math.Clamp(i-5,0,5)+2*Math.Clamp(i-10,0,5) &&
                bag.Hawk.NextAgeTicks==(ulong)i,"The companion or inventory diverged at "+i);
            snapshots[i]=game.CaptureState(Now());
        }
        game.Stop(Now());
        var expected=snapshots[ticks].ExportArchive();
        for (int split=0;split<ticks;++split)
        {
            var checkpoint=SaveSnapshot.ImportArchive(idGame,snapshots[split].ExportArchive());
            game.Play(Now(),checkpoint);
            game.Advance(Now(),(uint)(ticks-split));
            Require(expected.SequenceEqual(game.CaptureState(Now()).ExportArchive()),
                "Companion transfer after a checkpoint diverged at "+split);
            game.Stop(Now());
        }
        Console.WriteLine("A flying companion with inventory passed 20 travel splits, competing entries and rollback.");
    }
}
