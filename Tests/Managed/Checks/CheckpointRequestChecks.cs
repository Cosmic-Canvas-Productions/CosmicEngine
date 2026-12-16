using Cosmic;
using System.Runtime.CompilerServices;
using static Checks.Program;

namespace Checks;

// One script requests a checkpoint. Another one completes the tick,
// including faults that must prevent state capture in the first script.
[Script(2904)]
public sealed class Milestone : Behaviour, ISaveState, IPlayReady, IAfterPhysics
{
    internal enum Scenario { Ordinary, Startup, Handler, Transform, Encode, Stop, Physics, After, InvalidBody, ObserveOnly, Every }
    internal static Scenario Mode;
    internal static int Accepted, Writes, Reads;
    internal static ulong Trigger = 1;
    internal static ulong LastAccepted;
    internal static float Height;
    internal static int SimulationThread;
    private ulong progress;
    private float altitude;
    private Marker marker = null!;
    private BodyHandle body;

    internal static void Reset(Scenario scenario = Scenario.Ordinary, ulong tick = 1)
    {
        Mode = scenario;
        Accepted = Writes = Reads = 0;
        Trigger = tick;
        LastAccepted = 0;
        Height = 0;
        SimulationThread = Environment.CurrentManagedThreadId;
    }

    public uint StateVersion => 1;
    public void ReadState(ref StateReader reader, uint version, ulong savedTick)
    {
        progress = reader.ReadUInt64();
        altitude = reader.ReadSingle();
        Check(progress==savedTick && version==1,"Lost checkpoint clock");
        ++Reads;
    }

    public void WriteState(StateWriter writer)
    {
        ++Writes;
        Check(marker.Committed==progress && SimulationThread==Environment.CurrentManagedThreadId,
            "The host saved before later scripts finished or on the wrong thread");
        writer.Write(progress);
        if (Mode==Scenario.Encode) throw new InvalidDataException("Injected serialization failure");
        writer.Write(altitude);
    }

    public override void OnStart(ScriptContext item)
    {
        marker = item.Shared<Marker>();
        Check(progress==item.GameTick && !item.TryRequestCheckpoint(),"Accepted a checkpoint in OnStart");
        if (Mode==Scenario.Startup) throw new InvalidOperationException("Bad startup");
    }

    public void OnReady(ScriptContext item)
    {
        Check(!item.TryRequestCheckpoint(),"Accepted a checkpoint in OnReady");
        if (Mode is Scenario.Physics or Scenario.After or Scenario.InvalidBody)
            Check(item.Physics.TryGetBody(item.ObjectId,out body),"Missing checkpoint physics body");
    }

    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    public override void FixedUpdate(ScriptContext item)
    {
        progress = item.GameTick;
        if (Mode==Scenario.ObserveOnly)
        {
            Check(item.Checkpoint.Phase is CheckpointPhase.Ready or CheckpointPhase.Disabled,
                "Unexpected automatic writer");
            return;
        }
        if (Mode==Scenario.Physics || (item.Time.Tick!=Trigger && Mode!=Scenario.Every)) return;
        Request(item);
        if (Mode==Scenario.InvalidBody) item.Local.M41 = 4;
    }

    private static void Request(ScriptContext item)
    {
        if (!item.TryRequestCheckpoint()) return;
        Check(item.Checkpoint.Phase==CheckpointPhase.Requested && item.Checkpoint.RequestTick==item.GameTick &&
            item.TryRequestCheckpoint(),"Did not coalesce two requests for the same tick");
        ++Accepted;
        LastAccepted=item.GameTick;
    }

    public void AfterPhysics(ScriptContext item)
    {
        altitude=Height=item.Physics.Pose(body).Position.Y;
        Check(item.Local.M42==altitude,"AfterPhysics pose and saved value disagree");
        if (item.Time.Tick!=Trigger) return;
        if (Mode==Scenario.After) throw new InvalidOperationException("Injected after-physics failure");
        if (Mode==Scenario.Physics) Request(item);
    }

    public override void OnStop()
    {
        if (Mode==Scenario.Stop) throw new InvalidOperationException("Injected cleanup failure");
    }
}

internal sealed class Marker { public ulong Committed; }

[Script(2905)]
public sealed class LevelTail : Behaviour
{
    private Marker marker = null!;
    public override void OnStart(ScriptContext item) => marker=item.Shared<Marker>();
    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Time.Tick==Milestone.Trigger)
        {
            if (Milestone.Mode==Milestone.Scenario.Handler) throw new InvalidOperationException("Late component failure");
            if (Milestone.Mode==Milestone.Scenario.Transform) item.Local.M44 = 0;
        }
        marker.Committed=item.GameTick;
    }
}

internal static class CheckpointRequestChecks
{
    private static readonly Guid Game=Guid.Parse("87b4ecf8-15bf-475d-822c-655960b71cec");

    private static Project Create(string root, bool physics)
    {
        var empty=Path.Combine(root,"Empty.scene.json");
        File.WriteAllText(empty,"""{"cosmicScene":1,"lastId":"0","objects":[]}""");
        var project=new Project(Game,empty,typeof(Milestone).Assembly,true,4);
        project.CreateBatch(project.State.Revision,[
            new NewObject("Score",Scripts:[2904]),
            new NewObject("Tail",Scripts:[2905])
        ]);
        if (physics) project.SetBody(project.State.Revision,1,BodyDefinition.Dynamic(Collider.Sphere(.25f),1));
        return project;
    }

    private static void Reject(Action operation)
    {
        try { operation(); }
        catch (Exception failure) when (failure is InvalidOperationException or ArgumentException) { return; }
        throw new InvalidOperationException("An invalid script checkpoint command was accepted");
    }

    private static void WaitForWrite(Project game,CheckpointPhase expected)
    {
        Check(SpinWait.SpinUntil(()=>game.Checkpoint.Phase!=CheckpointPhase.Writing,TimeSpan.FromSeconds(30)),
            "Checkpoint job stalled");
        Check(game.Checkpoint.Phase==expected,$"Checkpoint phase {game.Checkpoint.Phase} instead of {expected}. {game.CheckpointError}");
    }

    private static SaveLoad Verify(GameSaveSlot slot, ulong expectedTick, ulong version)
    {
        var current=slot.Read();
        Check(current.Revision.Latest==version && !current.Revision.Recovered &&
            current.Snapshot is {Count:1} && current.Snapshot.Tick==expectedTick,"Incorrect checkpoint revision or tick");
        var record=current.Snapshot![0];
        var reader=record.Open();
        Check(record.Key==new SaveKey(2904,1) && reader.ReadUInt64()==expectedTick &&
            reader.ReadSingle()==Milestone.Height,"Incorrect checkpoint payload");
        reader.RequireEnd();
        return current;
    }

    internal static void Run(string directory)
    {
        var root=Directory.CreateDirectory(Path.Combine(directory,"Requests-"+Guid.NewGuid().ToString("N"))).FullName;
        CheckpointReuseChecks.Run(root,Game);
        var slot=new GameSaveSlot(root,Game,31);
        using var game=Create(root,false);
        var original=game.WorldDigest(game.State.Revision);
        Milestone.Reset();
        game.Play(game.State.Revision);
        game.Advance(game.State.Revision,1);
        Check(game.Checkpoint==default && Milestone.Accepted==0,"Ordinary play gave out write permission");
        game.Stop(game.State.Revision);
        Reject(()=>game.PlayWithCheckpoints(game.State.Revision,new(root,Guid.NewGuid(),0)));
        try
        {
            game.PlayWithCheckpoints(game.State.Revision,slot,cancellation:new(true));
            throw new Exception("Cancellation started play");
        }
        catch (OperationCanceledException) { }

        Milestone.Reset(Milestone.Scenario.ObserveOnly);
        game.PlayWithCheckpoints(game.State.Revision,slot);
        Reject(()=>
        {
            using var refused=game.PrepareLevel(game.State.Revision,
                """{"cosmicScene":1,"lastId":"0","objects":[]}"""u8);
        });
        game.Advance(game.State.Revision,65536);
        Check(game.ScriptAllocatedBytes==0 && Milestone.Writes==0 && game.Checkpoint.Phase==CheckpointPhase.Ready,
            "An idle checkpoint writer allocated or serialized");
        game.Stop(game.State.Revision);
        Check(slot.Read()==default,"An idle session published state");

        Milestone.Reset(tick:3);
        game.SetProfile(game.State.Revision,0,ProfileMode.Phases);
        game.PlayWithCheckpoints(game.State.Revision,slot,new SaveRevision());
        Reject(()=>game.PlayWithCheckpoints(game.State.Revision,new(root,Game,32)));
        game.Advance(game.State.Revision,7);
        game.Stop(game.State.Revision);
        Check(game.Checkpoint is {Phase:CheckpointPhase.Saved,SavedTick:3,RequestTick:3,Failure:null} &&
            Milestone.Accepted==1 && Milestone.Writes==1 && game.CheckpointError==null &&
            new GameSaveSlot(root,Game,32).Read()==default,"Wrong first checkpoint");
        var samples = new TickSample[7];
        var timing = game.ReadProfile(0,samples);
        Check(timing.Count==7 && samples.All(t => t.FailedStage==TickStage.Complete &&
              (t.Tick==3 ? t.CheckpointNs>0 : t.CheckpointNs==0)),
              "Checkpoint timing appeared outside the committed tick");
        game.SetProfile(game.State.Revision,timing.Version,ProfileMode.Off,true);
        var first=Verify(slot,3,1);
        try
        {
            game.PlayWithCheckpoints(game.State.Revision,slot,new SaveRevision());
            throw new Exception("A stale reviewed slot started play");
        }
        catch (SaveException stale) when (stale.Reason==SaveFailure.Stale) { }

        Milestone.Reset();
        game.Play(game.State.Revision,first.Snapshot!);
        game.Advance(game.State.Revision,1);
        game.Stop(game.State.Revision);
        Check(game.Checkpoint==default && Milestone.Accepted==0 && Milestone.Writes==0,
            "Restoring without a slot enabled future writes");
        foreach (var mode in new[] { Milestone.Scenario.Startup, Milestone.Scenario.Handler, Milestone.Scenario.Transform })
        {
            Milestone.Reset(mode);
            if (mode==Milestone.Scenario.Startup) Reject(()=>game.PlayWithCheckpoints(game.State.Revision,slot));
            else
            {
                game.PlayWithCheckpoints(game.State.Revision,slot,first.Revision);
                Reject(()=>game.Advance(game.State.Revision,1));
                Check(Milestone.Accepted==1 && game.Checkpoint is {Failure:SaveFailure.Cancelled,SavedTick:3},
                    "A failed batch was confirmed");
            }
            Check(!game.State.Playing && Milestone.Writes==0 && game.WorldDigest(game.State.Revision)==original,
                "Failed play serialized a checkpoint or lost the scene");
            Verify(slot,3,1);
        }

        // Serialization errors are visible without faulting the simulation.
        // On the next tick the same slot can still accept a valid save.
        Milestone.Reset(Milestone.Scenario.Encode);
        game.PlayWithCheckpoints(game.State.Revision,slot);
        game.Advance(game.State.Revision,1);
        Check(game.State.Playing && game.Checkpoint is { Failure:SaveFailure.Invalid, RequestTick:4, SavedTick:3 } &&
            game.CheckpointError?.Contains("Injected serialization failure")==true,"Lost serialization failure");
        Verify(slot,3,1);
        Milestone.Mode=Milestone.Scenario.Ordinary;
        Milestone.Trigger=2;
        game.Advance(game.State.Revision,1);
        WaitForWrite(game,CheckpointPhase.Saved);
        Check(Milestone.Reads==1 && Milestone.Writes==2 && game.CheckpointError==null,"Retry changed the session");
        game.Stop(game.State.Revision);
        var second=Verify(slot,5,2);

        // A foreground operator published a new revision after this game
        // started. Even a repeated automatic request cannot replace it.
        Milestone.Reset();
        game.PlayWithCheckpoints(game.State.Revision,slot,second.Revision);
        slot.Commit(second.Revision,first.Snapshot!);
        game.Advance(game.State.Revision,1);
        WaitForWrite(game,CheckpointPhase.Failed);
        Milestone.Trigger=2;
        game.Advance(game.State.Revision,1);
        Check(game.Checkpoint.Failure==SaveFailure.Stale && Milestone.Accepted==1 && Milestone.Writes==1,
            "A stale writer was allowed to overwrite another author");
        game.Stop(game.State.Revision);
        Verify(slot,3,3);

        if (OperatingSystem.IsWindows())
        {
            Milestone.Reset();
            game.PlayWithCheckpoints(game.State.Revision,slot);
            string lease=Path.Combine(root,Game.ToString("N"),"slot-31","slot.lock");
            using (var held=new FileStream(lease,FileMode.Open,FileAccess.ReadWrite,FileShare.None))
            {
                game.Advance(game.State.Revision,1);
                WaitForWrite(game,CheckpointPhase.Failed);
                Check(game.Checkpoint.Failure==SaveFailure.Busy,"A busy file became a successful checkpoint");
            }
            game.Stop(game.State.Revision);
            Verify(slot,3,3);
        }

        // No queued snapshots. Every accepted request corresponds to
        // exactly one published generation, including the final tick.
        Milestone.Reset(Milestone.Scenario.Every);
        game.PlayWithCheckpoints(game.State.Revision,slot);
        game.Advance(game.State.Revision,128);
        game.Stop(game.State.Revision);
        int accepted=Milestone.Accepted;
        Check(accepted is >=1 and <=128 && Milestone.Writes==accepted &&
            game.Checkpoint.SavedTick==Milestone.LastAccepted,"Unexpected number of queued snapshots");
        var prior=Verify(slot,Milestone.LastAccepted,3+(ulong)accepted);
        Milestone.Reset(Milestone.Scenario.Stop);
        game.PlayWithCheckpoints(game.State.Revision,slot);
        game.Advance(game.State.Revision,1);
        Reject(()=>game.Stop(game.State.Revision));
        Check(!game.State.Playing && game.Checkpoint.Phase==CheckpointPhase.Saved,
            "Cleanup lost an earlier committed checkpoint");
        Verify(slot,prior.Snapshot!.Tick+1,prior.Revision.Latest+1);
        using var blank=new Project(Game,Path.Combine(root,"Empty.scene.json"),typeof(Milestone).Assembly);
        Reject(()=>blank.PlayWithCheckpoints(blank.State.Revision,new(root,Game,33)));
        Check(!blank.State.Playing,"Session without participants retained a writer");
        Console.WriteLine($"Script requests passed. Idle 65536 ticks allocated 0 callback bytes. {accepted} of 128 requests accepted, all persisted.");
    }

    internal static void Physics(string directory)
    {
        var root=Directory.CreateDirectory(Path.Combine(directory,"Physics request "+Guid.NewGuid().ToString("N"))).FullName;
        var slot=new GameSaveSlot(root,Game,33);
        using var game=Create(root,true);
        game.SetProfile(game.State.Revision,0,ProfileMode.Scripts);
        foreach (var mode in new[] { Milestone.Scenario.InvalidBody, Milestone.Scenario.After })
        {
            Milestone.Reset(mode);
            game.PlayWithCheckpoints(game.State.Revision,slot);
            Reject(()=>game.Advance(game.State.Revision,1));
            Check(!game.State.Playing && Milestone.Accepted==1 && game.Checkpoint.Failure==SaveFailure.Cancelled &&
                slot.Read()==default && Milestone.Writes==0,"Failed physics published state");
        }
        Milestone.Reset(Milestone.Scenario.Physics,60);
        game.PlayWithCheckpoints(game.State.Revision,slot);
        game.Advance(game.State.Revision,60);
        float y=game.Find(1).World.M42;
        Check(Milestone.Height==y && y<-.5f,"Committed body did not match AfterPhysics");
        game.Stop(game.State.Revision);
        var samples = new TickSample[62];
        Check(game.ReadProfile(0,samples).Count==62 && samples[0].FailedStage==TickStage.Dispatch &&
              samples[1].FailedStage==TickStage.Dispatch && samples[0].CheckpointNs==0 &&
              samples[1].CheckpointNs==0 && samples[61].FailedStage==TickStage.Complete &&
              samples[61].Tick==60 && samples[61].Callbacks.Simulated && samples[61].CheckpointNs>0,
              "Rejected or accepted physics checkpoint reported in the wrong stage");
        Verify(slot,60,1);
        Console.WriteLine($"AfterPhysics saved the committed sphere at tick 60, Y={y}. Rejected body and later callback failures preserved an empty slot.");
    }
}
