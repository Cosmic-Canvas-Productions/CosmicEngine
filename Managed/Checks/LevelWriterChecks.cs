using Cosmic;
using static Checks.Program;

namespace Checks;

internal static partial class LevelChecks
{
    internal static void Writers(string directory)
    {
        var files=CreateCrossing(directory);
        var snapshots=Boundaries(files);
        using var game=new Project(files.Id,files.Scene,Scripts,true);
        Revision Now()=>game.State.Revision;
        GameSaveSlot Slot(uint index)=>new(files.Root,files.Id,index);
        void WaitFor(CheckpointPhase phase)
        {
            Check(SpinWait.SpinUntil(()=>game.Checkpoint.Phase!=CheckpointPhase.Writing,TimeSpan.FromSeconds(30)),
                "Timeout waiting for checkpoint write");
            Check(game.Checkpoint.Phase==phase,$"Expected {phase}, got {game.Checkpoint}. {game.CheckpointError}");
        }
        void Verify(GameSaveSlot slot,int tick)
        {
            WaitFor(CheckpointPhase.Saved);
            Check(game.Checkpoint.SavedTick==(ulong)tick,"Unexpected saved tick "+game.Checkpoint);
            CompareBoundary(snapshots[tick],slot.Read().Snapshot!);
        }
        var automatic=Slot(0);
        game.PlayWithCheckpoints(Now(),automatic);
        int[] locations=[5,13,22,27];
        for (int tick=1;tick<=27;++tick)
        {
            game.Advance(Now(),1);
            Verify(automatic,tick);
            Check(game.Checkpoint.RequestTick==(ulong)tick && game.ScriptAllocatedBytes==0,
                $"Unrequested checkpoint or callback bytes {game.ScriptAllocatedBytes} at {tick}");
            if (!locations.Contains(tick)) continue;
            uint level=game.State.LevelId!.Value;
            Reject<InvalidOperationException>(()=>game.PrepareLevel(Now(),"{}"u8),"unregistered");
            game.Stop(Now());
            Verify(automatic,tick);
            int homes=CrossingCounter.Starts[0];
            game.PlayWithCheckpoints(Now(),automatic);
            Check(game.State.LevelId==level && game.RestoredTick==(ulong)tick &&
                game.Checkpoint is { Phase:CheckpointPhase.Ready, SavedTick: not null } &&
                CrossingCounter.Starts[0]==homes+(level==0 ? 1 : 0),"Wrong direct start");
            CompareBoundary(snapshots[tick],game.CaptureState(Now()));
        }
        game.Stop(Now());
        Check(automatic.Read().Revision.Latest==27 && CrossingCounter.Requests==27,
            "The same checkpoint was submitted twice");

        // A live crossing may span many rendered frames. Reject manual
        // snapshots until the destination or original world wins. A normal
        // Stop still has to publish a checkpoint accepted at that boundary.
        CrossingCounter.RequestAt=5;
        var pending=Slot(1);
        game.PlayWithCheckpoints(Now(),pending);
        WithBlockedWorker(()=>
        {
            var batch=game.AdvanceLive(Now(),16);
            Check(batch.Ticks==5 && batch.Waiting && game.State.EnteringLevel==1 &&
                game.Checkpoint is { Phase:CheckpointPhase.Requested,RequestTick:5 } &&
                pending.Read().Snapshot==null,"An unsettled checkpoint was published");
            Reject<InvalidOperationException>(()=>game.CaptureState(Now()),"Finish entering");
            Reject<InvalidOperationException>(()=>game.Stop(Now() with { Tick=4 }),"Stale");
            for (int i=0;i<8192;++i)
                Check(game.AdvanceLive(Now(),0).Waiting,"An unavailable level claimed to be ready");
        });
        game.Stop(Now());
        Verify(pending,5);

        var arrived=Slot(2);
        game.PlayWithCheckpoints(Now(),arrived);
        WithBlockedWorker(()=>Check(game.AdvanceLive(Now(),9).Waiting,"Live game skipped the entry hold"));
        Check(SpinWait.SpinUntil(()=>!game.AdvanceLive(Now(),0).Waiting,TimeSpan.FromSeconds(30)),
            "Timeout finishing the live entry");
        Verify(arrived,5);
        game.Stop(Now());

        // The rejected candidate has a different number of script records.
        // A request made in that tick still uses the original dispatcher.
        var failed=Slot(3);
        game.PlayWithCheckpoints(Now(),failed);
        CrossingCounter.RejectStart=true;
        try { game.Advance(Now(),5); }
        finally { CrossingCounter.RejectStart=false; }
        WaitFor(CheckpointPhase.Saved);
        Check(game.LastLevelVisit?.Result==LevelResult.StartupFailed && game.State.LevelId==0,
            "The rejected world became active");
        var original=game.CaptureState(Now());
        CompareBoundary(original,failed.Read().Snapshot!);
        game.Stop(Now());
        game.PlayWithCheckpoints(Now(),failed);
        CompareBoundary(original,game.CaptureState(Now()));
        Check(game.RestoredTick==5 && game.State.LevelId==0,"Rejected transition lost the surviving level");
        game.Stop(Now());

        // Only a script's accepted request can replace the existing slot.
        // A second process can invalidate the disk revision during a load.
        var stale=Slot(4);
        game.PlayWithCheckpoints(Now(),stale);
        var other=stale.Commit(stale.Read().Revision,snapshots[2]);
        game.Advance(Now(),5);
        WaitFor(CheckpointPhase.Failed);
        Check(game.Checkpoint.Failure==SaveFailure.Stale && game.State.LevelId==1,"Lost a competing writer");
        int accepted=CrossingCounter.Requests;
        CrossingCounter.RequestAt=0;
        game.Advance(Now(),22);
        Check(game.Checkpoint.Failure==SaveFailure.Stale && CrossingCounter.Requests==accepted &&
            stale.Read().Revision==other.Revision,"A later generation overrode a stale writer");
        game.Stop(Now());

        // Ready buffers are reused within a generation. Retain the old
        // worker independently when a destination binds a new row count.
        int total=0;
        for (uint run=0;run<16;++run)
        {
            var busy=Slot(10+run);
            CrossingCounter.Requests=0;
            game.PlayWithCheckpoints(Now(),busy);
            game.Advance(Now(),27);
            game.Stop(Now());
            Verify(busy,checked((int)CrossingCounter.LastAccepted));
            Check(busy.Read().Revision.Latest==(ulong)CrossingCounter.Requests &&
                CrossingCounter.Requests is >=1 and <=27,"Unbounded or lost checkpoint request");
            total+=CrossingCounter.Requests;
        }
        Console.WriteLine($"Level checkpoint writers passed 27 saved boundaries, four direct resumes, " +
            $"8,192 live holds, deferred stop, rejected startup, stale slot and {total} writes across 16 bursts.");
    }
}
