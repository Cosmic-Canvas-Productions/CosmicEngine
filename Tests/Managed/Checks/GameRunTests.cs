using Cosmic;
using System.Security.Cryptography;
using static Checks.Program;

namespace Checks;

[Script(8045)]
public sealed class Conductor : Behaviour
{
    [Expose(1)] public int Destination;
    [Observe(2)] public int Clock;
    [Observe(3)] public int Result;
    internal static int Starts,Stops;
    internal static bool ThrowTick,Quiet,Burst,Cycle,Branch;
    internal static int Owner;
    internal static long Total;

    public override void OnStart(ScriptContext item)
    {
        ++Starts;
        var levels=item.Levels;
        Check(Environment.CurrentManagedThreadId==Owner && levels.Enabled && levels.Current==Destination &&
            levels.Contains(0) && levels.Contains(4) && !levels.Contains(90) &&
            !levels.TryEnter(0) && item.Time.Tick==0,"Invalid route startup");
        if (Cycle || Branch) return;
        if (Burst && Destination==1)
        {
            Check(item.GameTick==4097,"The retained request entered early");
            return;
        }
        if (Destination==2) throw new InvalidOperationException("Arrival failed");
        if (Destination==0 && item.GameTick==0)
            Check(levels.TryPrepare(1) && levels.Pending==1 && levels.TryPrepare(1) &&
                  !levels.TryPrepare(2),"Preload did not own exactly one slot");
        else if (Destination==1)
            Check(item.GameTick==7 && levels.TryPrepare(2),"First crossing used the wrong clock");
    }

    public override void FixedUpdate(ScriptContext item)
    {
        ++Total;
        var levels=item.Levels;
        Clock=(int)item.GameTick;
        Result=(int)levels.Result;
        item.Local.M41=Clock;
        if (Quiet) return;
        if (Branch)
        {
            if (levels.Current==0)
            {
                Check(!levels.CanEnter(2) && levels.Contains(2) && !levels.TryEnter(2,100) &&
                    !levels.TryReplacePrefetch(2),"A forbidden route displaced an allowed request");
                if (Clock<=64)
                    Check(levels.TryReplacePrefetch((Clock&1)==0 ? 4u : 1u),"Could not redirect a speculative job");
                else
                    Check(levels.Pending==4 && levels.TryEnter(4) && levels.EntryPriority==0 &&
                        !levels.TryEnter(1,0) && levels.TryEnter(1,10) && levels.Pending==1 &&
                        levels.EntryPriority==10 && !levels.TryEnter(4,9) && !levels.TryEnter(4,10) &&
                        !levels.TryReplacePrefetch(4) && !levels.TryCancel(),"Incorrect entry arbitration");
            }
            else Check(levels.Current==1 && levels.CanEnter(0) && !levels.CanEnter(4) &&
                !levels.TryEnter(4,100) && !levels.TryPrepare(4) && levels.EntryPriority==null,
                "A spoke reached a disconnected district");
            return;
        }
        if (Cycle)
        {
            // Alternating the two known-good scenes wraps the telemetry ring.
            Check(levels.TryEnter(levels.Current==0 ? 1u : 0u),"Cycling load refused");
            return;
        }
        if (Burst)
        {
            Check(Clock==4097 ? levels.TryEnter(1) : (Clock&1)==0 ?
                    levels.TryPrepare((Clock&2)==0 ? 1u : 4u) : levels.TryCancel(),
                "A canceled job retained the level slot");
            return;
        }
        switch (Clock)
        {
            case 1:
                Check(levels.Pending==1 && levels.TryCancel() && !levels.TryCancel() &&
                    !levels.TryEnter(4),"Canceled preparation left stale commands");
                break;
            case 2:
                Check(!levels.TryPrepare(90) && !levels.TryEnter(uint.MaxValue) && levels.TryPrepare(1),
                    "A missing level displaced the next destination");
                break;
            case 7:
                Check(levels.Pending==1 && !levels.TryEnter(2) && levels.TryEnter(1) &&
                    !levels.TryEnter(1) && !levels.TryCancel(),"A second command won the same tick");
                if (ThrowTick) throw new InvalidOperationException("Ticket never committed");
                break;
            case 8:
                Check(levels.Current==1 && levels.Result==LevelResult.Entered && levels.LastTarget==1 &&
                    item.Time.Tick==1 && levels.TryEnter(2),"Missing arrival on the next local tick");
                break;
            case 9:
                Check(levels.Current==1 && levels.Result==LevelResult.StartupFailed && levels.LastTarget==2 &&
                    item.Time.Tick==2 && levels.TryEnter(3),"Failed startup replaced a valid scene");
                break;
            case 10:
                Check(levels.Result==LevelResult.LoadFailed && levels.LastTarget==3 &&
                    levels.TryPrepare(4),"Missing level was not reported");
                break;
            case 12:
                Check(levels.TryEnter(4),"Second preparation was lost");
                break;
            case 13:
                Check(levels.Current==4 && levels.Result==LevelResult.Entered && item.Time.Tick==1 &&
                    levels.TryPrepare(0),"Unreachable starting scene");
                break;
            case 17:
                Check(levels.TryEnter(0),"Return request failed");
                break;
            case 18:
                Check(levels.Current==0 && item.Time.Tick==1 && levels.LastTarget==0 &&
                    levels.Result==LevelResult.CleanupFailed,"Retirement failure was lost");
                break;
        }
    }

    public override void OnStop()
    {
        ++Stops;
        Check(Environment.CurrentManagedThreadId==Owner,"Shutdown ran on a loading worker");
        if (Destination==4) throw new InvalidOperationException("Departure failed");
    }
}

internal static partial class LevelChecks
{
    // A worker can finish early, late or during a live poll. The partition
    // must describe the entire wait without counting prefetch lead twice.
    private static void VerifyTimes(LevelVisit visit)
    {
        var t=visit.Timing;
        static bool Duration(double sample)=>sample>=0 && double.IsFinite(sample);
        Check(Duration(t.LeadMilliseconds) && Duration(t.BeforeWorkerMilliseconds) &&
            Duration(t.WorkerMilliseconds) && Duration(t.OwnerMilliseconds) &&
            Duration(visit.WaitMilliseconds) && Duration(visit.ActivationMilliseconds) &&
            (t.WorkerRan || t.WorkerMilliseconds==0) &&
            Math.Abs(visit.WaitMilliseconds-(t.UncoveredMilliseconds+t.OwnerMilliseconds))<=.00011,
            "The crossing clock did not partition the wait");
    }

    private static void Routes(string empty,string root)
    {
        string assets=Directory.CreateDirectory(Path.Combine(root,"Route & Ω")).FullName;
        string folder=Directory.CreateDirectory(Path.Combine(assets,"Levels")).FullName;
        string scene=Path.Combine(assets,"Game.scene.json");
        string manifest=Path.Combine(assets,"Game.levels.json");
        string FileAt(int id)=>Path.Combine(folder,id+".scene.json");
        void Create(int id)
        {
            using var edit=new Project(empty,Scripts);
            edit.CreateBatch(edit.State.Revision,[
                new("Stage "+id,Scripts:[8045],Fields:[new(8045,1,id)]),
                new("Camera",Camera:new(1.05f))
            ]);
            edit.SaveNew(edit.State.Revision,id==0 ? scene : FileAt(id));
        }
        foreach (int id in new[]{0,1,2,4}) Create(id);
        var hash=Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(FileAt(1))));
        string list=$$"""
            {"cosmicLevels":1,"levels":[{"id":1,"name":"First","sha256":"{{hash}}"},
              {"id":2,"name":"Rejected"},{"id":3,"name":"Missing"},{"id":4,"name":"Last"}]}
            """;
        int invalidMaps=0;
        foreach (string invalid in new[]{list.Replace("First","last"),list.Replace("\"id\":2","\"id\":1"),
            list.Replace("\"id\":3","\"id\":0"),list.Replace("\"id\":4","\"id\":4294967295"),
            list.Replace("First"," First"),list.Replace("First","sTart"),list.Replace(hash,"abc"),
            list.Replace("\"id\":1","\"id\":1,\"id\":7"),list.Replace("\"id\":4","\"file\":\"other\",\"id\":4"),
            list.Replace("\"cosmicLevels\":1","\"cosmicLevels\":2"),"null",
            """{"cosmicLevels":1,"levels":[]}""",new string(' ',65537)})
        {
            File.WriteAllText(manifest,invalid);
            ++invalidMaps;
            Reject<InvalidDataException>(()=>{ using var bad=new Project(scene,Scripts); });
        }
        Conductor.Owner=Environment.CurrentManagedThreadId;
        string directed=list.Replace("\"cosmicLevels\":1","""
            "cosmicLevels":2,"routes":[{"from":0,"to":[1,4]},{"from":1,"to":[0]},
                {"from":2,"to":[]},{"from":3,"to":[]},{"from":4,"to":[0]}]
            """);
        foreach (string invalid in new[]{directed.Replace("[1,4]","[1,1]"),directed.Replace("[1,4]","[1,10]"),
            directed.Replace("\"from\":4","\"from\":3"),directed.Replace("\"from\":4","\"from\":7"),
            directed.Replace("\"cosmicLevels\":2","\"cosmicLevels\":1")})
        {
            File.WriteAllText(manifest,invalid);
            ++invalidMaps;
            Reject<InvalidDataException>(()=>{ using var bad=new Project(scene,Scripts); });
        }
        File.WriteAllText(manifest,directed);
        Guid branchGame=Guid.NewGuid();
        SaveSnapshot redirected;
        Conductor.Branch=true;
        try
        {
            using (var directedGame=new Project(branchGame,scene,Scripts,true))
            {
                Revision At()=>directedGame.State.Revision;
                Check(directedGame.CanTravel(0,4) && !directedGame.CanTravel(1,4) &&
                    !directedGame.CanTravel(4,1) && directedGame.CanTravel(1,0),"Wrong direct reachability");
                directedGame.Play(At());
                directedGame.Advance(At(),64);
                redirected=directedGame.CaptureState(At());
                directedGame.Advance(At(),2);
                Check(directedGame.State.LevelId==1 && directedGame.ReadRecentLevelVisits([]).Total==1,
                    "A superseded job became visible");
                directedGame.Stop(At());
            }
            File.WriteAllText(manifest,directed.Replace("[1,4]","[1]"));
            using var cut=new Project(branchGame,scene,Scripts,true);
            Reject<InvalidDataException>(()=>cut.Play(cut.State.Revision,redirected),"reachable");
            cut.Play(cut.State.Revision,redirected.ForRestore(RestoreOptions.Compatible));
            Check(cut.Restoration?.CancelledPrefetch==4 && cut.State.LevelId==0,
                "A removed route left a stale prefetch");
            cut.Stop(cut.State.Revision);
        }
        finally { Conductor.Branch=false; }
        File.WriteAllText(manifest,list);
        Conductor.Starts=Conductor.Stops=0;
        Conductor.Total=0;
        using var game=new Project(Guid.NewGuid(),scene,Scripts,true);
        Revision Now()=>game.State.Revision;
        Check(game.GameLevels.Count==4 && game.GameLevels[0]==new GameLevel(1,"First"),"Missing route index");
        game.Rename(Now(),1,"Unsaved origin");
        game.Select(Now(),1);
        var editState=game.State;
        ulong editDigest=game.WorldDigest(Now());
        void StartRoute()
        {
            // Enter and leave each advance the editor's command sequence.
            // Detached levels must not change its generation or history.
            var stamp=Now();
            editState=editState with { Revision=stamp with { Edit=checked(stamp.Edit+2) } };
            game.Play(stamp);
            Require(0,0,0);
            Check(!game.State.InLevel && game.LastLevelVisit==null,"The route state survived stop");
            Check(game.ReadRecentLevelVisits([])==default,"A new run inherited an old trace");
        }
        void Require(uint id,ulong local,ulong total)
        {
            var state=game.State;
            Check(state.Playing && state.LevelId==id && state.Revision.Tick==local && state.RunTick==total,
                $"Expected route {id} at {local}/{total}, got {state}");
        }
        void StopRoute()
        {
            game.Stop(Now());
            Check(game.State==editState && game.Find(1).Name=="Unsaved origin" && game.WorldDigest(Now())==editDigest,
                $"Expected restored document {editState}, got {game.State}");
        }
        StartRoute();
        Reject<InvalidOperationException>(()=>game.Play(Now()));
        Reject<InvalidOperationException>(()=>game.SetLevelBudget(Now(),new()));
        Check(game.CaptureState(Now()) is { Count:1, LevelId:0, Tick:0 } && game.SaveParticipants==0,
            "A level-only checkpoint lost its location or invented a script participant");
        game.Advance(Now(),6);
        Require(0,6,6);
        var before=Now();
        game.Advance(Now(),1);
        Require(1,0,7);
        Check(game.LastLevelVisit is { Id:1,RunTick:7,Result:LevelResult.Entered } && game.State.InLevel,
            "Missing level receipt");
        VerifyTimes(game.LastLevelVisit!.Value);
        Check(game.LastLevelVisit.Value.Timing is { LeadMilliseconds: >0, WorkerRan:true },
            "Prefetched entry lost its lead time");
        Reject<InvalidOperationException>(()=>game.Advance(before,1));
        Reject<InvalidOperationException>(()=>game.Stop(before));
        var one=Now();
        game.Advance(Now(),1);
        Require(1,1,8);
        Check(Now().Generation==one.Generation && game.LastLevelVisit?.Result==LevelResult.StartupFailed &&
            game.LastLevelError?.Contains("Arrival failed")==true,"Startup rejection was lost");
        VerifyTimes(game.LastLevelVisit!.Value);
        game.Advance(Now(),1);
        Require(1,2,9);
        Check(game.LastLevelVisit?.Result==LevelResult.LoadFailed && Now().Generation==one.Generation,"Missing file changed play");
        VerifyTimes(game.LastLevelVisit!.Value);
        Check(game.LastLevelVisit.Value.Timing is { LeadMilliseconds:0, WorkerRan:true },
            "The missing file was not requested directly");
        game.Advance(Now(),3);
        Require(4,0,12);
        game.Advance(Now(),5);
        Require(0,0,17);
        Check(game.LastLevelVisit?.Result==LevelResult.CleanupFailed &&
            game.LastLevelError?.Contains("Departure failed")==true && game.Find(1).Name=="Unsaved origin",
            "The original edit copy or departure warning was lost");
        VerifyTimes(game.LastLevelVisit!.Value);
        var trace=new LevelVisit[Project.LevelHistory];
        Check(game.ReadRecentLevelVisits(trace)==new LevelWindow(5,5) &&
            trace[0].RunTick==7 && trace[1].Result==LevelResult.StartupFailed &&
            trace[2].Result==LevelResult.LoadFailed && trace[3].Id==4 && trace[4]==game.LastLevelVisit,
            "The trace lost a refusal or included a canceled request");
        Reject<ArgumentOutOfRangeException>(()=>game.ReadRecentLevelVisits(new LevelVisit[Project.LevelHistory+1]));
        game.Advance(Now(),47);
        Require(0,47,64);
        Check(game.Find(1).World.M41==64 && game.Observe(Now(),1,8045)[0].Integer==64,
            "The global gameplay clock restarted");
        ulong final=game.WorldDigest(Now());
        var replay=InputReplay.Capture(game.Actions,new TickInput[64],final);
        StopRoute();

        for (int split=0;split<=64;++split)
        {
            StartRoute();
            if (split==0) Check(game.AdvanceReplay(Now(),replay)==final,"Whole replay diverged");
            else
            {
                game.AdvanceRecorded(Now(),replay,split);
                if (split!=64) game.AdvanceRecorded(Now(),replay,64-split);
            }
            Require(0,47,64);
            Check(game.WorldDigest(Now())==final && game.ScriptAllocatedBytes==0,"Split replay or callback allocation");
            StopRoute();
        }

        // Real-time calls can commit only a prefix of a batch. Polls must
        // never sample new input or advance either clock. Every possible
        // prefix, including a failed visit, must match synchronous replay.
        int holds=0,polls=0;
        for (uint size=1;size<=64;++size)
        {
            StartRoute();
            var stamp=Now();
            Check(game.AdvanceLive(stamp,0)==new LiveSteps(stamp,0,false),"Idle poll moved time");
            Reject<ArgumentOutOfRangeException>(()=>game.AdvanceLive(stamp,65537));
            ulong total=0;
            while (total<64)
            {
                uint count=Math.Min(size,(uint)(64-total));
                var prefix=game.AdvanceLive(stamp,count);
                total+=prefix.Ticks;
                stamp=prefix.Revision;
                var state=game.State;
                Check(state.Revision==stamp && state.RunTick==total && prefix.Ticks<=count &&
                    (prefix.Waiting || prefix.Ticks==count) && prefix.Ticks>0,
                    "The live prefix did not report the committed count");
                if (!prefix.Waiting)
                {
                    Check(!state.EnteringLevel.HasValue,"The host skipped a hold");
                    continue;
                }
                ++holds;
                uint destinationId=total switch {7=>1u,8=>2u,9=>3u,12=>4u,17=>0u,
                    _=>throw new InvalidOperationException("The level wait began on an unrelated tick")};
                Check(state.EnteringLevel==destinationId,"The host reported a different destination");
                long started=System.Diagnostics.Stopwatch.GetTimestamp();
                do
                {
                    ++polls;
                    prefix=game.AdvanceLive(stamp,0);
                    var current=game.State;
                    Check(prefix.Ticks==0 && prefix.Revision==current.Revision && current.RunTick==total,
                        "Polling advanced time");
                    if (!prefix.Waiting) break;
                    Check(current==state,"Loading changed a visible world");
                    if (System.Diagnostics.Stopwatch.GetElapsedTime(started).TotalSeconds>10)
                        throw new TimeoutException("Level worker did not finish");
                    Thread.Yield();
                } while (true);
                stamp=prefix.Revision;
                Check(game.LastLevelVisit?.Id==destinationId && game.LastLevelVisit?.RunTick==total &&
                    game.State.EnteringLevel==null,"The settled prefix lacks a visit receipt");
            }
            Require(0,47,64);
            Check(game.WorldDigest(Now())==final && game.ScriptAllocatedBytes==0,"Live route diverged");
            StopRoute();
            Reject<InvalidOperationException>(()=>game.AdvanceLive(Now(),0));
        }

        // Both routes finish with the same transforms. A run which skipped
        // every transition must still fail the replay identity check.
        Conductor.Quiet=true;
        StartRoute();
        Reject<InvalidOperationException>(()=>game.AdvanceReplay(Now(),replay),"Replay diverged");
        Check(game.Find(1).World.M41==64 && game.WorldDigest(Now())!=final,"The route was missing from the replay hash");
        StopRoute();
        StartRoute();
        game.Advance(Now(),256);
        var stable=Now();
        long bytes=GC.GetAllocatedBytesForCurrentThread();
        game.Advance(stable,65536);
        bytes=GC.GetAllocatedBytesForCurrentThread()-bytes;
        Check(bytes==0 && game.ScriptAllocatedBytes==0,"Steady level support allocated "+bytes);
        StopRoute();
        Conductor.Quiet=false;
        Conductor.ThrowTick=true;
        StartRoute();
        Reject<InvalidOperationException>(()=>game.Advance(Now(),7),"Ticket never committed");
        Check(game.State==editState && game.LastLevelVisit==null,"An aborted step crossed a level boundary");
        Conductor.ThrowTick=false;

        var file=FileAt(1);
        byte[] intact=File.ReadAllBytes(file);
        File.AppendAllText(file," ");
        StartRoute();
        game.Advance(Now(),7);
        Require(0,7,7);
        Check(game.LastLevelVisit?.Result==LevelResult.LoadFailed && game.LastLevelError?.Contains("changed")==true,
            "The pinned copy accepted changed bytes");
        VerifyTimes(game.LastLevelVisit!.Value);
        StopRoute();
        File.WriteAllBytes(file,intact);
        Reject<ArgumentOutOfRangeException>(()=>game.SetLevelBudget(Now(),new() { Objects=0 }));
        game.SetLevelBudget(Now(),new() { Objects=1 });
        StartRoute();
        game.Advance(Now(),7);
        Require(0,7,7);
        Check(game.LastLevelVisit?.Result==LevelResult.LoadFailed,"Oversized scene reached startup");
        VerifyTimes(game.LastLevelVisit!.Value);
        StopRoute();
        game.SetLevelBudget(Now(),new());

        // The player must still be able to draw the previous world when
        // a requested level lacks its camera. A larger light rig remains valid.
        var target=FileAt(4);
        byte[] destination=File.ReadAllBytes(target);
        void InvalidView(string reason)
        {
            StartRoute();
            game.Advance(Now(),12);
            Require(1,5,12);
            Check(game.LastLevelVisit?.Result==LevelResult.LoadFailed && game.LastLevelError?.Contains(reason)==true,
                "Invalid render inputs replaced a playable level");
            VerifyTimes(game.LastLevelVisit!.Value);
            StopRoute();
        }
        File.Copy(empty,target,true);
        InvalidView("camera");
        using (var edit=new Project(empty))
        {
            edit.CreateBatch(edit.State.Revision,[
                new("Camera",Camera:new(1.05f)),
                ..Enumerable.Range(1,65).Select(i=>new NewObject("Lamp "+i,Light:new(new(1,1,1),2,.05f)))
            ]);
            using var output=File.Create(target);
            edit.WriteAuthored(edit.State.Revision,output);
        }
        StartRoute();
        game.Advance(Now(),12);
        Require(4,0,12);
        Check(game.LastLevelVisit?.Result==LevelResult.Entered,"Crossing a light page blocked a valid level");
        VerifyTimes(game.LastLevelVisit!.Value);
        StopRoute();
        File.WriteAllBytes(target,destination);
        for (int i=0;i<32;++i)
        {
            StartRoute();
            game.Advance(Now(),2);
            StopRoute();
        }
        Conductor.Burst=true;
        StartRoute();
        game.Advance(Now(),4096);
        Require(0,4096,4096);
        game.Advance(Now(),1);
        Require(1,0,4097);
        Check(game.LastLevelVisit?.Result==LevelResult.Entered && game.ScriptAllocatedBytes==0,
            "The retained transfer did not survive 2048 withdrawals");
        StopRoute();
        Conductor.Burst=false;
        Conductor.Cycle=true;
        StartRoute();
        const int crossings=2*Project.LevelHistory+9;
        game.Advance(Now(),crossings);
        var latest=game.LastLevelVisit!.Value;
        Check(latest.RunTick==crossings && game.ReadRecentLevelVisits([])==new LevelWindow(crossings,0),
            "Reading just the trace length failed");
        for (int n=1;n<=trace.Length;++n)
        {
            Array.Clear(trace);
            Check(game.ReadRecentLevelVisits(trace.AsSpan(0,n))==new LevelWindow(crossings,n) &&
                trace[n-1]==latest && (n==trace.Length || trace[n]==default),"Incorrect trace length");
            for (int i=0;i<n;++i)
            {
                ulong tick=(ulong)(crossings-n+i+1);
                Check(trace[i].RunTick==tick && trace[i].Id==tick%2 && trace[i].Result==LevelResult.Entered,
                    "Level trace did not wrap in time order");
                VerifyTimes(trace[i]);
            }
        }
        long beginTrace=GC.GetAllocatedBytesForCurrentThread();
        ulong reads=0;
        for (int i=0;i<65536;++i) reads+=game.ReadRecentLevelVisits(trace).Total;
        long traceBytes=GC.GetAllocatedBytesForCurrentThread()-beginTrace;
        Check(reads==crossings*65536UL && traceBytes==0,"Reading an existing level trace allocated");
        StopRoute();
        Check(game.ReadRecentLevelVisits(trace)==default,"A stopped game kept its trace");
        Conductor.Cycle=false;
        Console.WriteLine($"Level timing passed {crossings} visits, {trace.Length} window sizes and 65536 reads at {traceBytes} bytes.");
        game.Undo(Now());
        Check(game.Find(1).Name=="Stage 0","Undo after returning from a scripted route failed");
        game.Redo(Now());
        Check(game.Find(1).Name=="Unsaved origin","Redo after a scripted route failed");
        Console.WriteLine($"Game route passed {invalidMaps} invalid maps, 65 replay splits, 64 live batches, {holds} holds and {polls} polls, {Conductor.Total} script ticks, " +
            $"{Conductor.Starts} starts and {Conductor.Stops} stops, {bytes} steady owner bytes, route={final:x16}");
    }
}
