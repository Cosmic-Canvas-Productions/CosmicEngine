using Cosmic;
using System.Diagnostics;
using System.Text.Json;
using System.Runtime.CompilerServices;
using static Checks.Program;

namespace Checks;

[Script(2987)]
public sealed class SteadyWalker : Behaviour, IFixedBatch, ISaveState
{
    internal static WeakReference<SteadyWalker>? First;
    private ulong tick;
    private ulong owner;
    public uint StateVersion=>1;
    public override void OnStart(ScriptContext item)
    {
        if (owner!=0) Check(item.ObjectId==owner,"Save attached to the wrong walker");
        owner=item.ObjectId;
        item.Local.M41=tick;
        First??=new(this);
    }

    public void FixedUpdateBatch(FixedBatch batch)
    {
        ulong now=batch.GameTick;
        for (int i=0;i<batch.Count;++i)
        {
            var row=batch.Component<SteadyWalker>(i);
            Check(row.owner==batch.ObjectId(i) && ++row.tick==now && batch.World(i).M41==now-1,
                  "Walker identity, pose or tick discontinuity");
            batch.Local(i).M41=now;
        }
    }

    public void ReadState(ref StateReader input,uint version,ulong savedTick)
    {
        owner=input.ReadUInt64();
        tick=input.ReadUInt64();
        Check(version==1 && owner>0 && tick==savedTick,"Damaged walker checkpoint");
    }

    public void WriteState(StateWriter writer)
    {
        writer.Write(owner);
        writer.Write(tick);
    }
}

// An opt-in extended check. Use a new directory every time. Everything
// except the tiny checkpoint generations and test evidence stays in memory.
internal static class FoundationSoak
{
    private static readonly Guid Game=Guid.Parse("b64c892f-7c19-4440-8aa1-1dc792908458");
    private const int Actors=64, Page=1024, Burst=16*Page;
    private const uint Ticks=65536;
    private const ulong Origin=(1UL<<53)+91;

    private static void Equal(SaveSnapshot a,SaveSnapshot b)
    {
        Check(a.GameId==Game && b.GameId==Game && a.Tick==b.Tick && a.Count==Actors && b.Count==Actors &&
              a.StoredBytes==b.StoredBytes,"Checkpoint header or actor count changed");
        for (int i=0;i<Actors;++i)
        {
            var x=a[i];
            var y=b[i];
            Check(x.Key==y.Key && x.Version==y.Version && x.Payload.SequenceEqual(y.Payload),
                  "Checkpoint component mismatch");
        }
    }

    private static void Dispatch(Project game,uint ticks)
    {
        long before=game.ScriptAllocatedBytes;
        game.Advance(game.State.Revision,ticks);
        Check(game.ScriptAllocatedBytes==before,"Unexpected fixed callback allocations");
    }

    private static byte[] Encode(Project game)
    {
        using var buffer=new MemoryStream();
        game.WriteAuthored(game.State.Revision,buffer);
        return buffer.ToArray();
    }

    private static void Load(Project game,byte[] scene,uint count)
    {
        var before=game.State.Revision;
        using var next=game.PrepareScene(before,scene);
        Check(next.ObjectCount==count,"Changed prepared object count");
        game.CommitScene(next);
        var after=game.State;
        Check(after.Count==count && after.Revision.Generation!=before.Generation &&
              after.Selection==0 && !after.CanUndo && !after.CanRedo && !after.Playing,"Old history escaped a load");
    }

    private static void Invalid(Action operation)
    {
        try { operation(); }
        catch (InvalidOperationException) { return; }
        throw new Exception("Invalid scene command succeeded");
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void Release()
    {
        GC.Collect();
        GC.WaitForPendingFinalizers();
        GC.Collect();
        Check(SteadyWalker.First!=null && !SteadyWalker.First.TryGetTarget(out _),"Play retained a retired script");
        SteadyWalker.First=null;
    }

    private static ulong Continuous(string directory,string path,byte[] walk,int blocks,Action<string,int> sample)
    {
        var slot=new GameSaveSlot(directory,Game,7);
        SaveRevision revision=default;
        SaveSnapshot? halfway=null;
        SaveSnapshot final;
        ulong world,middle=0;
        using (var game=new Project(Game,path,typeof(SteadyWalker).Assembly,true,4))
        {
            Load(game,walk,Actors);
            ulong edit=game.WorldDigest(game.State.Revision);
            game.Play(game.State.Revision);
            for (int i=1;i<=blocks;++i)
            {
                Dispatch(game,Ticks);
                ulong expected=(ulong)i*Ticks;
                Check(game.State.GameTick==expected && game.Find(Origin+Actors).World.M41==expected,
                      "The long run missed an update");
                if (i%4!=0 && i!=blocks/2 && i!=blocks) continue;
                var state=game.CaptureState(game.State.Revision);
                revision=slot.Commit(revision,state).Revision;
                var loaded=slot.Read();
                Check(loaded.Revision==revision && loaded.Snapshot?.Tick==expected,"Stale checkpoint read");
                Equal(state,loaded.Snapshot!);
                if (i==blocks/2)
                {
                    halfway=loaded.Snapshot;
                    middle=game.WorldDigest(game.State.Revision);
                }
                sample("continuous",i);
            }
            world=game.WorldDigest(game.State.Revision);
            final=game.CaptureState(game.State.Revision);
            game.Stop(game.State.Revision);
            Check(game.WorldDigest(game.State.Revision)==edit,"Long run changed the authored scene");
        }
        Release();
        using (var replay=new Project(Game,path,typeof(SteadyWalker).Assembly,true,1))
        {
            Load(replay,walk,Actors);
            replay.Play(replay.State.Revision,halfway!);
            Check(replay.WorldDigest(replay.State.Revision)==middle,"Reopening the save changed the world");
            for (int i=blocks/2;i<blocks;++i) Dispatch(replay,Ticks);
            Check(replay.WorldDigest(replay.State.Revision)==world,"Worker-count replay changed the world");
            Equal(final,replay.CaptureState(replay.State.Revision));
            replay.Stop(replay.State.Revision);
        }
        Release();
        sample("restored",blocks/2);
        return world;
    }

    private static void Churn(string path,byte[] empty,byte[] walk,int blocks,Action<string,int> sample)
    {
        using var game=new Project(Game,path,typeof(SteadyWalker).Assembly,true,4);
        Revision Now()=>game.State.Revision;
        game.Create(Now(),"Root");
        ulong root=game.State.Selection;
        Check(root==Origin+1,"Created root lost its persistent ID");
        var page=Enumerable.Range(0,Page).Select(i=>new NewObject($"Child {i}",root,Scripts:[2987])).ToArray();
        for (int i=0;i<Burst;i+=Page)
            Check(game.CreateBatch(Now(),page)==root+1+(uint)i,"Unstable batch publication order");
        ulong original=game.WorldDigest(Now());
        byte[] dense=Encode(game);
        byte[] invalid=dense[..^5];
        Load(game,empty,0);
        sample("burst",0);
        for (int i=1;i<=blocks;++i)
        {
            Load(game,dense,Burst+1);
            Check(game.WorldDigest(Now())==original && game.Find(root+Burst).Parent==root,"Wrong hierarchy");
            using var old=game.PrepareScene(Now(),walk);
            game.Play(Now());
            Dispatch(game,16);
            Check(game.Find(root+Burst).World.M41==16,"Burst lost the final child");
            game.Stop(Now());
            game.Erase(Now(),root);
            Check(game.State.Count==0 && game.State.CanUndo,"Subtree destruction left objects alive");
            Invalid(()=>game.CommitScene(old));
            game.Undo(Now());
            Check(game.State.Count==Burst+1 && game.WorldDigest(Now())==original,"Undo changed the subtree");
            if (i%8==0 || i==blocks)
            {
                Invalid(()=>game.PrepareScene(Now(),invalid).Dispose());
                Check(game.WorldDigest(Now())==original && game.State.CanRedo,"Damaged scene replaced the edit history");
                sample("burst",i);
            }
            game.Redo(Now());
            Check(game.State.Count==0,"Redo failed to remove subtree");
            Load(game,empty,0);
        }
        Release();

        // Alternate a populated and empty world. Reuse object IDs in each
        // new generation and try a command from the preceding generation.
        for (int i=1;i<=blocks*32;++i)
        {
            var stale=Now();
            Load(game,walk,Actors);
            Invalid(()=>game.Play(stale));
            game.Play(Now());
            Dispatch(game,16);
            game.Stop(Now());
            Load(game,empty,0);
            if (i%256==0 || i==blocks*32) sample("reload",i);
        }
        Release();
    }

    internal static void Run(string directory,int blocks)
    {
        if (blocks is <2 or >128 || blocks%2!=0)
            throw new ArgumentOutOfRangeException(nameof(blocks),"Supply 2 to 128 even work blocks");
        Directory.CreateDirectory(directory);
        string path=Path.Combine(directory,"Start.scene.json");
        var empty=JsonSerializer.SerializeToUtf8Bytes(new {cosmicScene=1,lastId=Origin.ToString(
            System.Globalization.CultureInfo.InvariantCulture),objects=Array.Empty<object>()});
        using (var file=File.Open(path,FileMode.CreateNew,FileAccess.Write)) file.Write(empty);
        using var process=Process.GetCurrentProcess();
        using var output=new StreamWriter(new FileStream(Path.Combine(directory,"Progress.jsonl"),
            FileMode.CreateNew,FileAccess.Write,FileShare.Read)){AutoFlush=true};
        long start=Stopwatch.GetTimestamp();
        var rows=new List<object>();
        void Sample(string phase,int block)
        {
            process.Refresh();
            var point=new {phase,block,elapsedMs=Stopwatch.GetElapsedTime(start).TotalMilliseconds,
                heap=GC.GetTotalMemory(false),privateBytes=process.PrivateMemorySize64,
                workingSet=process.WorkingSet64,peak=process.PeakWorkingSet64,
                handles=process.HandleCount,threads=process.Threads.Count,gen0=GC.CollectionCount(0),
                gen2=GC.CollectionCount(2)};
            rows.Add(point);
            output.WriteLine(JsonSerializer.Serialize(point));
        }
        byte[] walk;
        using (var factory=new Project(Game,path,typeof(SteadyWalker).Assembly,true))
        {
            var actors=Enumerable.Range(0,Actors).Select(i=>new NewObject($"Walker {i}",Scripts:[2987])).ToArray();
            Check(factory.CreateBatch(factory.State.Revision,actors)==Origin+1,"Rounded high ID");
            walk=Encode(factory);
        }
        Sample("start",0);
        ulong world=Continuous(directory,path,walk,blocks,Sample);
        Churn(path,empty,walk,blocks,Sample);
        Sample("complete",blocks);
        using var result=File.Open(Path.Combine(directory,"Report.json"),FileMode.CreateNew,FileAccess.Write);
        JsonSerializer.Serialize(result,new {blocks,world=world.ToString("x16"),actors=Actors,
            continuous=blocks*Ticks,restored=blocks*Ticks/2,children=blocks*Burst,worldPairs=blocks*32,rows});
        Console.WriteLine($"Passed {blocks*Ticks} continuous ticks, {blocks*Ticks/2} restored with one worker, "+
            $"{blocks} bursts of {Burst} children and {blocks*32} populated/empty world pairs. World={world:x16}");
    }
}
