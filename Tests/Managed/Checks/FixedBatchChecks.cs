using Cosmic;
using System.Diagnostics;
using System.Numerics;
using static Checks.Program;

namespace Checks;

[Script(2981)]
public sealed class RowGroup : Behaviour,IFixedBatch
{
    internal static long Groups,Members;
    internal static ulong Fail;
    internal static int Fault;
    private ulong id,visited;

    public override void OnStart(ScriptContext item) => id=item.ObjectId;

    public void FixedUpdateBatch(FixedBatch batch)
    {
        Check(batch.Count>0 && ReferenceEquals(this,batch.Component<RowGroup>(0)),"Wrong batch leader");
        ++Groups;
        Members+=batch.Count;
        for (int i=0;i<batch.Count;++i)
        {
            var entry=batch.Component<RowGroup>(i);
            var view=batch.Context(i);
            ulong tick=batch.Time.Tick;
            Check(batch.ObjectId(i)==entry.id && view.ObjectId==entry.id && view.GameTick==batch.GameTick &&
                  view.Time==batch.Time && view.Time.GetHashCode()==batch.Time.GetHashCode() &&
                  view.World==batch.World(i) && ++entry.visited==tick,
                  "Wrong component, time or owner");
            Check(view.Local.M41==tick-1 && view.World.M41==tick-1,"Stale start-of-tick pose");
            batch.Local(i).M41+=1;
            Check(view.Local.M41==tick && batch.World(i).M41==tick-1,"Staged write became visible too early");
            if (entry.id!=Fail) continue;
            if (Fault==1) throw new InvalidOperationException("Member failed");
            if (Fault==2) _=batch.Context(batch.Count);
            if (Fault==3) _=batch.Component<RowGroup>(-1);
            if (Fault==4) batch.Local(i).M41=float.NaN;
        }
    }
}

public abstract class ScalarBase : Behaviour
{
    public override void FixedUpdate(ScriptContext item)
    {
        Check(item.Local.M41==item.Time.Tick,"Ordinary component ran out of order");
        item.Local.M42=item.Local.M41;
    }
}

[Script(2982)] public sealed class ScalarTail : ScalarBase { }

[Script(2983)]
public sealed class PassiveRow : Behaviour
{
    internal static int Starts,Stops;
    public override void OnStart(ScriptContext item) { ++Starts; item.Local.M43=3; }
    public override void OnStop() => ++Stops;
    public new void FixedUpdate(ScriptContext item) => throw new Exception("Hidden method invoked");
}

[Script(2984)]
public sealed class PoolBatchDriver : Behaviour,IPlayReady
{
    [Expose(1)] public ObjectReference Root;
    internal const int Capacity=129;
    private readonly SpawnHandle[] handles=new SpawnHandle[Capacity];
    public void OnReady(ScriptContext item)
    {
        for (int i=0;i<handles.Length;++i)
            Check(item.Spawns.TrySpawn(Root,new(i,0,0),Quaternion.Identity,out handles[i]),"Pool full");
    }
    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Time.Tick!=1) return;
        for (int i=0;i<handles.Length;i+=2)
            Check(item.Spawns.TryRetire(handles[i]),"Active pool member missed");
    }
}

[Script(2985,PoolSize=PoolBatchDriver.Capacity)]
public sealed class PooledRows : Behaviour,IFixedBatch
{
    internal static readonly int[] Counts=new int[4];
    private ulong last;
    void IFixedBatch.FixedUpdateBatch(FixedBatch batch)
    {
        ulong tick=batch.Time.Tick;
        for (int i=0;i<batch.Count;++i)
        {
            var item=batch.Component<PooledRows>(i);
            Check(item.last+1==tick,"Missing or duplicate active batch member");
            item.last=tick;
            ++Counts[tick];
        }
    }
}

internal static class FixedBatchChecks
{
    private static void Passive(string empty)
    {
        using var game=new Project(empty,typeof(RowGroup).Assembly,true);
        Revision Now()=>game.State.Revision;
        const int count=4096, ticks=4096;
        var block=Enumerable.Range(0,1024).Select(_=>new NewObject("Data",Scripts:[2983])).ToArray();
        for (int i=0;i<count;i+=block.Length) game.CreateBatch(Now(),block);
        ulong before=game.WorldDigest(Now());
        PassiveRow.Starts=PassiveRow.Stops=0;
        game.Play(Now());
        long start=Stopwatch.GetTimestamp();
        game.Advance(Now(),ticks);
        var elapsed=Stopwatch.GetElapsedTime(start);
        Check(game.Find(count).Local.M43==3 && Now().Tick==ticks,"Idle clock or startup lost");
        var sample=new TickSample[1];
        foreach (var mode in new[]{ProfileMode.Phases,ProfileMode.Scripts})
        {
            game.SetProfile(Now(),game.ReadProfile(0,[]).Version,mode,true);
            game.Advance(Now(),1);
            Check(game.ReadRecentProfile(sample).Count==1 && sample[0].Tick==Now().Tick &&
                  sample[0].Bindings==count && sample[0].Callbacks.Measured &&
                  sample[0].Callbacks.ManagedBytes==0,"Idle profiler skipped");
        }
        game.Stop(Now());
        Check(PassiveRow.Starts==count && PassiveRow.Stops==count && game.WorldDigest(Now())==before,
              "Idle lifetime changed");
        Console.WriteLine($"{ticks} idle ticks with {count} passive scripts took {elapsed.TotalMilliseconds:F3} ms");
    }

    private static void Mixed(string empty)
    {
        using var game=new Project(empty,typeof(RowGroup).Assembly,true);
        Revision Now()=>game.State.Revision;
        const int count=513,ticks=256;
        var objects=new NewObject[count];
        for (int i=0;i<count;++i)
            objects[i]=new("Batch",Scripts:i switch {128=>[2981,2982],256=>[2981,2983],_=>[2981]});
        game.CreateBatch(Now(),objects);
        ulong before=game.WorldDigest(Now());
        using var source=new MemoryStream();
        game.WriteAuthored(Now(),source);
        ulong? after=null;
        foreach (var mode in new[]{ProfileMode.Off,ProfileMode.Phases,ProfileMode.Scripts})
        {
            RowGroup.Members=RowGroup.Groups=0;
            game.SetProfile(Now(),game.ReadProfile(0,[]).Version,mode,true);
            game.Play(Now());
            game.Advance(Now(),1);
            var first=game.ScriptAllocatedBytes;
            game.Advance(Now(),ticks-1);
            var final=game.WorldDigest(Now());
            Check((after??=final)==final && RowGroup.Groups==3*ticks && RowGroup.Members==count*ticks &&
                  game.Find(129).Local.M42==ticks && game.Find(257).Local.M43==3 &&
                  game.Find(count).Local.M41==ticks && game.ScriptAllocatedBytes==0,
                  $"Mixed {mode} batches, groups {RowGroup.Groups}, rows {RowGroup.Members}, allocated {game.ScriptAllocatedBytes} bytes ({first} on first)");
            game.Stop(Now());
            Check(game.WorldDigest(Now())==before,"Fixed batch modified edit state");
        }
        game.Play(Now());
        using (var incoming=game.PrepareLevel(Now(),source.ToArray()))
        {
            game.ActivateLevel(Now(),incoming);
            game.Advance(Now(),ticks);
            Check(game.WorldDigest(Now())==after && game.ScriptAllocatedBytes==0,"Detached batch divergence");
        }
        game.Stop(Now());
        RowGroup.Fail=400;
        for (int error=1;error<=4;++error)
        {
            RowGroup.Fault=error;
            ulong cursor=game.ReadDiagnostics(0,[]).Latest;
            game.Play(Now());
            try { game.Advance(Now(),1); throw new Exception("Faulty batch accepted"); }
            catch (InvalidOperationException) {}
            var entries=new DiagnosticEntry[4];
            Check(!game.State.Playing && game.WorldDigest(Now())==before &&
                  game.ReadDiagnostics(cursor,entries).Count>=1 && entries[0].Failed &&
                  (error==4 ? entries[0].Phase==LogPhase.Commit :
                      entries[0] is { Phase:LogPhase.FixedUpdate,ObjectId:400,Script:2981 }),
                  $"Batch failure {error} lost rollback or owner");
        }
        RowGroup.Fail=0;
        game.Play(Now());
        game.Advance(Now(),ticks);
        Check(game.WorldDigest(Now())==after,"Failed batch poisoned restart");
        game.Stop(Now());
    }

    private static void Pools(string empty)
    {
        using var game=new Project(empty,typeof(RowGroup).Assembly,true);
        Revision Now()=>game.State.Revision;
        game.CreateBatch(Now(),[new("Driver",Scripts:[2984],Fields:[ScriptField.Draft(2984,1,1)]),
                                new("Template",Scripts:[2985])]);
        foreach (var mode in new[]{ProfileMode.Off,ProfileMode.Phases,ProfileMode.Scripts})
        {
            Array.Clear(PooledRows.Counts);
            game.SetProfile(Now(),game.ReadProfile(0,[]).Version,mode,true);
            game.Play(Now());
            game.Advance(Now(),3);
            Check(PooledRows.Counts is [0,129,64,64] && game.ScriptAllocatedBytes==0,
                  "Pooled batch crossed inactive members or allocated");
            game.Stop(Now());
        }
    }

    internal static void Run(string empty)
    {
        Passive(empty);
        Mixed(empty);
        Pools(empty);
        SceneJobChecks.Run(empty);
        Console.WriteLine("Fixed batches kept order, masks, profiles, dormant gaps, level activation and failure recovery");
    }
}
