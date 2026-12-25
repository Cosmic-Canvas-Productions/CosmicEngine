using Cosmic;
using System.Numerics;
using static Checks.Program;

namespace Checks;

// One observable owner and a reusable scripted prop with a child.
// Its arbitrary values and persistent IDs intentionally repeat across
// worlds. A generation and a scope must still identify only one play.
[Script(8040)]
public sealed class Traveller : Behaviour, IPlayReady
{
    [Expose(1)] public int Port;
    [Expose(2)] public ObjectReference Flag;
    [Observe(3)] public int Steps;
    [Observe(4)] public Vector3 Arrival;

    internal static readonly List<int> Events=[];
    internal static Action? DuringStart;
    internal static int Constructors, OwnerThread;
    internal static SpawnHandle Previous;
    internal static ObjectReference OldFlag;
    internal static WeakReference? Last;
    private SpawnHandle current;

    public Traveller()
    {
        ++Constructors;
        Check(OwnerThread==Environment.CurrentManagedThreadId,"Behaviour created by the level worker");
    }

    public override void OnStart(ScriptContext item)
    {
        Events.Add(Port);
        Last=new(this);
        Check(item.Time.Tick==0 && Port!=0 && Steps==0,"Stale behaviour");
        item.Log("Entered port");
        Arrival=new(Port,8,-2);
        item.Local.M41=Port*100;
        DuringStart?.Invoke();
    }

    public void OnReady(ScriptContext item)
    {
        Check(Flag.IsSet && !item.VisibleOf(Flag) &&
              item.Spawns.Status(Previous)==SpawnStatus.Invalid &&
              !item.Spawns.TryGetStats(OldFlag,out _) &&
              item.Spawns.TrySpawn(Flag,Arrival,Quaternion.Identity,out current,(uint)Port),
              "A previous lifetime remained valid or a prepared pool was unusable");
        if (Port==3) throw new InvalidOperationException("port refused arrival");
        Previous=current;
        OldFlag=Flag;
    }

    public override void FixedUpdate(ScriptContext item)
    {
        ++Steps;
        if (Port==4 && Steps==5) throw new InvalidOperationException("port update rejected");
        Check(item.Time.Tick==(ulong)Steps && item.Spawns.Status(current)==SpawnStatus.Active &&
              item.World.M41==Port*100+Steps-1,"Wrong level, tick, world or live handle");
        item.Local.M41+=1;
    }

    public override void OnStop()
    {
        Events.Add(-Port);
        if (Port==2) throw new InvalidOperationException("port cleanup failed");
    }

    internal static void Clear()
    {
        Previous=default;
        OldFlag=default;
        Last=null;
        DuringStart=null;
        Events.Clear();
        Constructors=0;
    }
}

[Script(8041,PoolSize=3)]
public sealed class SignalFlag : Behaviour, ISpawnListener
{
    [Observe(1)] public int Uses;
    public void OnSpawn(ScriptContext item)
    {
        ++Uses;
        Check(Uses==1 && item.Spawns.Tag!=0 && item.Spawns.AgeTicks==0,"Leaked flag lifetime");
    }
    public void OnDespawn(ScriptContext item) { }
}

internal static partial class LevelChecks
{
    private static readonly System.Reflection.Assembly Scripts=typeof(Traveller).Assembly;

    private static string Make(string empty,string root,int port,int extra=0)
    {
        using var edit=new Project(empty,Scripts);
        BodyDefinition? body=port is 2 or 3 or 6
            ? BodyDefinition.Dynamic(Collider.Sphere(.25f)) with { Flags=BodyFlags.StartSuspended } : null;
        edit.CreateBatch(edit.State.Revision,[
            new("Port "+port,Scripts:[8040],Fields:[new(8040,1,port),ScriptField.Draft(8040,2,1)]),
            new("Flag",Scripts:[8041]) { Body=body },
            new("Thread",ParentIndex:1),
            new("Camera",Camera:new(1.05f))
        ]);
        if (extra!=0)
        {
            var group=new NewObject[1024];
            for (int i=0;i<group.Length;++i) group[i]=new("Quay",Parent:1);
            for (int i=0;i<extra;++i) edit.CreateBatch(edit.State.Revision,group);
        }
        string path=Path.Combine(root,$"Port {port} Ω.scene.json");
        edit.SaveNew(edit.State.Revision,path);
        return path;
    }

    private static void Reject<T>(Action action,string reason="") where T:Exception
    {
        try { action(); }
        catch (T error) when (error.Message.Contains(reason,StringComparison.OrdinalIgnoreCase)) { return; }
        throw new Exception($"Expected {typeof(T).Name} {reason}");
    }

    private static async Task RejectAsync<T>(Func<Task<PreparedLevel>> action) where T:Exception
    {
        try { using var unexpected=await action(); }
        catch (T) { return; }
        throw new Exception($"Expected {typeof(T).Name} from a level worker");
    }

    private static LevelActivation Activate(Project game,PreparedLevel level)
    {
        Traveller.OwnerThread=Environment.CurrentManagedThreadId;
        return game.ActivateLevel(game.State.Revision,level);
    }

    private static void Start(Project game)
    {
        Traveller.OwnerThread=Environment.CurrentManagedThreadId;
        game.Play(game.State.Revision);
    }

    private static void Inspect(Project game,int port,int steps)
    {
        var state=game.State;
        var now=state.Revision;
        var observed=new ScriptField[2];
        Check(state.Playing && now.Tick==(ulong)steps && game.Find(1).World.M41==100*port+steps &&
              game.ReadObservations(now,8040,[1],observed)==2 &&
              observed[0].Integer==steps && observed[1].Vector==new Vector3(port,8,-2),"Wrong level state");
        Check(game.TryReadSpawn(now,3,out var item,out var pool) && item.RootId==2 && item.Tag==(uint)port &&
              item.Status==(steps==0 ? SpawnStatus.Queued : SpawnStatus.Active) &&
              pool.Capacity==3 && pool.Available==2 && item.AgeTicks==(ulong)Math.Max(0,steps-1) &&
              game.Observe(now,2,8041)[0].Integer==(steps==0?0:1),"Incorrect live actor");
        Check(game.ScriptAllocatedBytes==0,"Allocation inside a level callback");
    }

    private static async Task Handoff(string[] path)
    {
        Traveller.Clear();
        using var game=new Project(path[1],Scripts,true);
        Revision Now()=>game.State.Revision;
        game.Rename(Now(),1,"Home");
        game.Select(Now(),2);
        game.SetProfile(Now(),game.ReadProfile(0,[]).Version,ProfileMode.Scripts,true);
        var edit=game.State;
        ulong editing=game.WorldDigest(Now());
        byte[] Capture()
        {
            using var file=new MemoryStream();
            game.WriteAuthored(Now(),file);
            return file.ToArray();
        }
        byte[] original=Capture(),second=File.ReadAllBytes(path[2]);
        Reject<InvalidOperationException>(()=>game.PrepareLevel(Now(),second));
        Start(game);
        var before=Now();
        var retired=Traveller.Last!;
        Inspect(game,1,0);
        await using var orphan=game.PrepareLevel(before,second);
        await using var stale=game.PrepareLevel(before,second);
        var use=orphan.Usage;
        var exact=new LevelBudget {
            InputBytes=second.Length,Objects=use.Objects,ParserBytes=use.ParserPeak,GraphBytes=use.GraphPeak,
            DocumentBytes=use.DocumentBytes,ReserveBytes=use.ReserveBytes,ScriptBytes=use.ScriptPeak,SharedAssetBytes=0
        };
        Check(use.Authored==4 && use.Objects==8 && use.Bodies==3 && use.Instances==3 &&
              use.GraphPeak>=use.GraphBytes && use.InputBytes==(ulong)second.Length && use.IndexBytes>0,
              "Incorrect level budget report");
        Reject<InvalidDataException>(()=>game.PrepareLevel(before,second,exact with { InputBytes=second.Length-1 }));
        Reject<ArgumentOutOfRangeException>(()=>game.PrepareLevel(before,second,exact with { Objects=262145 }));
        foreach (var cap in new[] {exact with { Objects=7 },exact with { ParserBytes=use.ParserPeak-1 },
            exact with { GraphBytes=use.GraphPeak-1 },exact with { DocumentBytes=use.DocumentBytes-1 },
            exact with { ReserveBytes=use.ReserveBytes-1 },exact with { ScriptBytes=use.ScriptPeak-1 }})
            Reject<InvalidOperationException>(()=>game.PrepareLevel(before,second,cap));
        Reject<OperationCanceledException>(()=>game.PrepareLevel(before,second,cancellation:new(true)));
        Reject<InvalidOperationException>(()=>game.PrepareLevel(before,"{}"u8));
        await RejectAsync<FileNotFoundException>(()=>game.PrepareLevelAsync(before,path[2]+".missing"));
        await RejectAsync<InvalidDataException>(()=>game.PrepareLevelAsync(before,path[2],exact with { InputBytes=3 }));
        await RejectAsync<OperationCanceledException>(()=>game.PrepareLevelAsync(before,path[2],cancellation:new(true)));
        using (var peer=new Project(path[1],Scripts,true))
        {
            Start(peer);
            Reject<InvalidOperationException>(()=>Activate(peer,orphan),"stale");
            Inspect(peer,1,0);
        }
        var arrival=game.PrepareLevelAsync(before,path[2],exact);
        var wrong=game.PrepareLevelAsync(before,path[3]);
        game.Advance(before,10);
        await using var good=await arrival;
        await using var bad=await wrong;
        Check(good.HasPreparedPhysics && bad.HasPreparedPhysics && Traveller.Constructors==2 && good.Origin==before && good.Usage==use && game.State.Playing,
              "The loader executed scripts or the reported limits changed");
        Inspect(game,1,10);
        Reject<InvalidOperationException>(()=>game.ActivateLevel(before,good),"stale");
        var prior=game.State;
        ulong running=game.WorldDigest(Now());
        Reject<InvalidOperationException>(()=>Activate(game,bad),"port refused");
        Reject<InvalidOperationException>(()=>Activate(game,bad),"already used");
        Check(prior==game.State && game.WorldDigest(Now())==running &&
              Traveller.Events.SequenceEqual([1,1,-1,3,-3]),"Failed start changed the running game");
        game.Advance(Now(),6);
        Inspect(game,1,16);
        bool recursive=false;
        Traveller.DuringStart=()=>
        {
            Reject<InvalidOperationException>(()=>game.Stop(prior.Revision),"recursive");
            recursive=true;
        };
        LevelActivation live;
        try { live=Activate(game,good); }
        finally { Traveller.DuringStart=null; }
        Check(recursive && live.Solver==LevelSolver.Prepared && live.Revision==Now() && live.PreviousCleanup==null &&
              live.Revision.Generation!=before.Generation && Traveller.Events.SequenceEqual([1,1,-1,3,-3,2,-1]),
              "Shutdown ran before startup or was lost");
        await good.DisposeAsync();
        Inspect(game,2,0);
        Check(game.Find(1).Name=="Port 2" && game.State.Count==8 && !game.State.CanUndo &&
              Capture().AsSpan().SequenceEqual(original),"A running level replaced the editor document");
        Reject<InvalidOperationException>(()=>Activate(game,stale),"stale");
        Reject<InvalidOperationException>(()=>game.Advance(prior.Revision,1),"stale");
        var third=game.PrepareLevelAsync(Now(),path[5]);
        game.Advance(Now(),32);
        Inspect(game,2,32);
        await using var next=await third;
        var result=Activate(game,next);
        Check(result.Solver==LevelSolver.None && result.Revision==Now() && result.PreviousCleanup?.Message.Contains("port cleanup failed")==true &&
              Traveller.Events.TakeLast(2).SequenceEqual([5,-2]),"Lost the retiring script error");
        await next.DisposeAsync();
        game.Advance(Now(),64);
        Inspect(game,5,64);
        Check(game.State.Count==8+8*1024,"Missing expanded objects");
        var records=new TickSample[128];
        Check(game.ReadRecentProfile(records).Count==112 && records[0].Generation==before.Generation &&
              records[15].Tick==16 && records[16].Generation==live.Revision.Generation &&
              records[16].Tick==1 && records[48].Generation==result.Revision.Generation &&
              records[48].Tick==1 && records[111].Tick==64,"Lost level profiler history");
        var entries=new DiagnosticEntry[Project.MaxDiagnosticPage];
        var page=game.ReadDiagnostics(0,entries);
        Check(page.Count>=6 && entries.Take((int)page.Count).Any(x=>x.Generation==live.Revision.Generation &&
              x.Phase==LogPhase.Stop && x.Failed),"Missing retirement diagnostic");
        game.Stop(Now());
        Check(!game.State.Playing && game.State.CanUndo && game.State.Selection==edit.Selection &&
              game.WorldDigest(Now())==editing && Capture().AsSpan().SequenceEqual(original),
              "Stop did not restore the authored world");
        game.Undo(Now());
        Check(game.Find(1).Name=="Port 1","Lost undo history");
        Start(game);
        Reject<InvalidOperationException>(()=>Activate(game,stale),"stale");
        using var rejectedTick=game.PrepareLevel(Now(),File.ReadAllBytes(path[4]));
        Activate(game,rejectedTick);
        Reject<InvalidOperationException>(()=>game.Advance(Now(),6),"port update rejected");
        Check(!game.State.Playing && game.State.CanRedo && game.Find(1).Name=="Port 1",
              "A failed level tick left a partial play session");
        game.Redo(Now());
        Check(game.Find(1).Name=="Home" && game.WorldDigest(Now())==editing,"Lost redo after aborted play");
        // Even live prepared handles must not keep a retiring behaviour alive.
        GC.Collect();
        GC.WaitForPendingFinalizers();
        GC.Collect();
        Check(!retired.IsAlive,"A prepared world retained a previous behaviour");
        Console.WriteLine($"Level budget {use.InputBytes} file bytes, {use.ParserPeak} parser, {use.DocumentBytes} document, "+
                          $"{use.GraphPeak} graph, {use.ReserveBytes} actors, {use.IndexBytes} index, {use.ScriptPeak} tables");
    }

    private static async Task Races(string empty,string[] path)
    {
        Traveller.Clear();
        int transitions=0,cancelled=0,superseded=0,advances=0;
        using (var game=new Project(path[1],Scripts,true))
        {
            Start(game);
            for (int round=0;round<12;++round)
            {
                var origin=game.State.Revision;
                var jobs=Enumerable.Range(0,4)
                    .Select(i=>game.PrepareLevelAsync(origin,path[i==0 ? round%2==0?6:1 : 5])).ToArray();
                var generation=origin.Generation;
                for (int i=0;i<32;++i)
                {
                    game.Advance(game.State.Revision,1);
                    ++advances;
                }
                var loads=await Task.WhenAll(jobs);
                try
                {
                    var current=Activate(game,loads[0]);
                    Check(current.PreviousCleanup==null && current.Revision.Generation!=generation,
                          "No new generation after concurrent preparation");
                    ++transitions;
                    for (int i=1;i<loads.Length;++i)
                    {
                        Reject<InvalidOperationException>(()=>Activate(game,loads[i]),"stale");
                        ++superseded;
                    }
                    game.Advance(current.Revision,64);
                    advances+=64;
                    Inspect(game,round%2==0?6:1,64);
                    GC.Collect();
                }
                finally
                {
                    await Task.WhenAll(loads.Select(l=>l.DisposeAsync().AsTask()));
                }
            }

            // Cancellation can arrive before open, while reading, during
            // native preparation or after a worker already succeeded.
            for (int i=0;i<24;++i)
            {
                using var token=new CancellationTokenSource();
                var request=game.PrepareLevelAsync(game.State.Revision,path[5],cancellation:token.Token);
                if ((i&1)==0) token.Cancel();
                else token.CancelAfter(1);
                try { await using var release=await request; }
                catch (OperationCanceledException error) when (error.CancellationToken==token.Token) { ++cancelled; }
                game.Advance(game.State.Revision,1);
                ++advances;
            }
            Check(Traveller.Constructors==13 && cancelled>0,"A cancelled load ran game code");
            Inspect(game,1,88);

            var previous=game.State.Revision;
            var incoming=game.PrepareLevelAsync(previous,path[5]);
            game.Stop(previous);
            Start(game);
            await using var finished=await incoming;
            Reject<InvalidOperationException>(()=>Activate(game,finished),"stale");
            var gone=game.PrepareLevelAsync(game.State.Revision,path[6]);
            game.Dispose();
            await using var independent=await gone;
            Check(independent.Usage.Bodies==3 && !CanReuse(independent),"A load followed a closed owner");
        }

        // A data-only runtime can switch empty scenes, but cannot take
        // over another project's callback context or unresolved scripts.
        using (var game=new Project(empty))
        {
            Start(game);
            var expected=game.State.Revision;
            var one=await game.PrepareLevelAsync(expected,empty);
            var two=await game.PrepareLevelAsync(expected,empty);
            await RejectAsync<InvalidOperationException>(()=>game.PrepareLevelAsync(expected,path[1]));
            using var barrier=new Barrier(2);
            async Task<int> Attempt(PreparedLevel candidate)
            {
                await using (candidate)
                {
                    return await Task.Run(()=>
                    {
                        Check(barrier.SignalAndWait(TimeSpan.FromSeconds(10)),"Activation rendezvous timed out");
                        try { game.ActivateLevel(expected,candidate); return 1; }
                        catch (InvalidOperationException error) when (error.Message.Contains("Stale")) { return 0; }
                    });
                }
            }
            var decisions=await Task.WhenAll(Attempt(one),Attempt(two));
            Check(decisions.Sum()==1 && game.State.Playing && game.State.Count==0,"Multiple activations won");
            var unused=await game.PrepareLevelAsync(game.State.Revision,empty);
            await unused.DisposeAsync();
            Reject<InvalidOperationException>(()=>game.ActivateLevel(game.State.Revision,unused),"discarded");
            game.Advance(game.State.Revision,32);
        }

        Console.WriteLine($"{transitions} switches, {advances} live updates, {superseded} superseded loads, "+
                          $"{cancelled} cancellations and two concurrent activation attempts");
        bool CanReuse(PreparedLevel level)
        {
            using var another=new Project(empty);
            Start(another);
            try { Activate(another,level); return true; }
            catch (InvalidOperationException error) when (error.Message.Contains("Stale")) { return false; }
        }
    }

    internal static async Task Run(string directory)
    {
        string root=Directory.CreateDirectory(Path.Combine(directory,"Levels-"+Guid.NewGuid().ToString("N"))).FullName;
        string empty=Path.Combine(root,"Empty.scene.json");
        File.WriteAllText(empty,"""{"cosmicScene":1,"lastId":"0","objects":[]}""");
        string[] ports=[empty,..Enumerable.Range(1,6).Select(i=>Make(empty,root,i,i==5?8:0))];
        try
        {
            await Handoff(ports);
            await Races(empty,ports);
            await SolverHandoff(empty,root);
            await Construction(empty,root);
            Composition(empty,root);
            Routes(empty,root);
        }
        finally { Traveller.Clear(); }
        Console.WriteLine("Level startup, retirement, failed ticks, profiler, log, physics, pooling and edit recovery passed");
    }
}
