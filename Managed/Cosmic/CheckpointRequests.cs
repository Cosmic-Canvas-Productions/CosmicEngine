namespace Cosmic;

// Disabled unless the host explicitly grants the running game one slot.
// Saved means the file was published. See the two maintenance flags for
// any outstanding directory sync or cleanup issue.
public enum CheckpointPhase { Disabled, Ready, Requested, Writing, Saved, Failed }

public readonly record struct CheckpointStatus(CheckpointPhase Phase, ulong? SavedTick,
    ulong? RequestTick, SaveFailure? Failure, bool SyncPending, bool CleanupPending);

public sealed unsafe partial class Project
{
    // The host may check the final receipt after Stop or a failed tick.
    // A subsequent play starts with its own status.
    public CheckpointStatus Checkpoint
    {
        get { lock (gate) return dispatcher.RequestStatus; }
    }

    public string? CheckpointError
    {
        get { lock (gate) return dispatcher.RequestError; }
    }

    // Only a trusted host can choose the slot. Never let a script choose
    // a path in the host or enable writes by restoring a plain snapshot.
    public void PlayWithCheckpoints(Revision expected, GameSaveSlot slot, SaveRevision? observed = null,
                                    CancellationToken cancellation = default)
    {
        ArgumentNullException.ThrowIfNull(slot);
        if (GameId == Guid.Empty || slot.GameId != GameId)
            throw new ArgumentException("Checkpoint slot belongs to a different game",nameof(slot));
        _ = ScriptGate; // reject callback reentry before touching the slot
        var initial = slot.Read(cancellation);
        if (observed is { } revision && initial.Revision != revision)
            throw new SaveException(SaveFailure.Stale,"The checkpoint changed before play");
        PlayWithProgress(expected,initial.Snapshot,new CheckpointWriter(slot,initial),cancellation);
    }

    private void StartWithSave(Revision expected,SaveSnapshot? restore,CheckpointWriter? writer,PreparedLevel? level)
    {
        // A rejected play command must not detach the current generation's
        // writer. The dispatcher takes this offer only in its start phase.
        var initial=dispatcher;
        initial.RestoreOnStart = restore;
        initial.RequestsOnStart = writer;
        try { LaunchLocked(expected,level); }
        finally
        {
            initial.RestoreOnStart = null;
            initial.RequestsOnStart = null;
        }
    }
}

// One owner thread at a time, serialized by Project or the player loop.
// The simulation owns the directory and payload up to submission and
// after collection. The worker holds no scripts or dispatcher. A worker
// never schedules its own successor or calls back into managed gameplay.
internal sealed class CheckpointTransfer(GameSaveSlot slot,SaveBuilder image,int records) : IThreadPoolWorkItem
{
    internal SaveBuilder Image=>image;
    internal bool Fits(GameSaveSlot source,int count)=>ReferenceEquals(slot,source) && count==records;
    private SaveRevision expected;
    private SaveReceipt receipt;
    private Exception? problem;
    private ulong tick;
    private readonly object gate=new();
    private int completed;
    internal bool Completed=>Volatile.Read(ref completed)!=0;

    // One consumer on the simulation thread. A job may finish before the
    // submit call returns. All input is ready before queue publication.
    internal void Submit(in SaveRevision previous,ulong gameTick)
    {
        expected=previous;
        tick=gameTick;
        problem=null;
        Volatile.Write(ref completed,0);
        if (!ThreadPool.UnsafeQueueUserWorkItem(this,preferLocal:false))
            throw new InvalidOperationException("Checkpoint worker unavailable");
    }

    void IThreadPoolWorkItem.Execute()
    {
        try { receipt=image.CommitPrivate(slot,in expected,tick); }
        catch (Exception error) { problem=error; }
        lock (gate)
        {
            // This is the last access to the private state before reuse.
            Volatile.Write(ref completed,1);
            Monitor.Pulse(gate);
        }
    }

    // Only Stop can wait. Collection during play always observes a finished
    // handoff, even if the worker has yet to release the monitor.
    internal Exception? Collect(out SaveReceipt result)
    {
        if (!Completed) lock (gate) while (!Completed) Monitor.Wait(gate);
        result=receipt;
        return problem;
    }
}

internal sealed class CheckpointWriter(GameSaveSlot slot, SaveLoad origin)
{
    internal SaveRevision Previous { get; private set; } = origin.Revision;
    internal string? Error { get; private set; }
    internal bool Requested => status.Phase == CheckpointPhase.Requested;
    private CheckpointStatus status = new(CheckpointPhase.Ready,origin.Snapshot?.Tick,null,null,false,false);
    // One disk transfer can outlive its dispatcher. A prepared level with
    // a different number of rows can allocate a new buffer without touching
    // an in-flight image. The channel still admits only one outstanding write.
    private CheckpointTransfer? active;

    internal CheckpointTransfer? Prepare(int records,int payloadHint,CheckpointTransfer? previous)
    {
        if (previous?.Fits(slot,records)==true) return previous;
        // Preserve the usual failure phase for an undersized slot. The
        // simulation can still run until it actually requests a save.
        if (records>slot.Limits.MaxRecords) return null;
        SaveNative.Layout(records,0,out _,out int fixedBytes);
        if (fixedBytes>slot.Limits.MaxBytes) return null;
        int available=slot.Limits.MaxBytes-fixedBytes;
        int estimate=Math.Min(available,Math.Max(payloadHint,Math.Max(128,records*16)));
        var image=new SaveBuilder(slot.GameId,0,records,slot.Limits,estimate);
        return new CheckpointTransfer(slot,image,records);
    }

    internal CheckpointStatus Read()
    {
        if (active?.Completed==true) Collect();
        return status;
    }

    internal bool TryRequest(ulong gameTick)
    {
        // Any number of behaviours can request the same boundary. A busy
        // disk never causes the game to accumulate unbounded saved states.
        if (Requested) return status.RequestTick == gameTick;
        var previous = Read();
        if (active!=null || previous.Failure == SaveFailure.Stale) return false;
        Error = null;
        status = previous with { Phase=CheckpointPhase.Requested, RequestTick=gameTick, Failure=null };
        return true;
    }

    internal void Confirm(Dispatcher owner, ulong gameTick)
    {
        if (!Requested || status.RequestTick != gameTick || active!=null)
            throw new InvalidOperationException("Unexpected checkpoint confirmation");
        try
        {
            // This happens after all callbacks, physics and pose validation.
            // Serializers read the committed game on the simulation thread.
            var worker=owner.RequestBuffer ??
                throw new InvalidOperationException("Save directory exceeds the configured limits");
            worker.Image.BeginPrivate();
            owner.WriteRecords(worker.Image);
            worker.Submit(Previous,gameTick);
            active=worker;
            status = status with { Phase=CheckpointPhase.Writing };
        }
        catch (Exception error) { Fail(error,SaveFailure.Invalid); }
    }

    private void Collect()
    {
        var failure=active!.Collect(out var result);
        active=null;
        if (failure!=null) { Fail(failure,SaveFailure.IO); return; }
        Previous = result.Revision;
        status = status with { Phase=CheckpointPhase.Saved, SavedTick=status.RequestTick,
            SyncPending=result.SyncPending, CleanupPending=result.CleanupPending };
    }

    private void Fail(Exception error, SaveFailure fallback)
    {
        status = status with { Phase=CheckpointPhase.Failed,
            Failure=error is SaveException save ? save.Reason : fallback };
        Error = Native.Journal.Describe(error);
    }

    internal CheckpointStatus Drain()
    {
        if (active!=null) Collect();
        if (Requested)
        {
            // Native validation or a later callback rejected this tick.
            status = status with { Phase=CheckpointPhase.Failed, Failure=SaveFailure.Cancelled };
            Error = "The simulation did not commit the requested tick";
        }
        return status;
    }
}

internal sealed unsafe partial class Dispatcher
{
    internal CheckpointWriter? RequestsOnStart { get; set; }
    internal bool RequestsActive => scope.Writer != null;
    internal CheckpointTransfer? RequestBuffer { get; private set; }
    private bool transferring;
    internal bool NeedsSettledLevel=>CaptureOnStop.HasValue || scope.Writer is { Requested:true };

    // From provisional startup through outgoing shutdown, neither script
    // dispatcher owns final publication. Success transfers the channel and
    // any in-flight work. A rejected candidate cannot drain its predecessor.
    internal void BeginTransfer(Dispatcher previous,bool initial)
    {
        previous.transferring=transferring=true;
        RequestsOnStart=initial ? previous.RequestsOnStart : previous.scope.Writer;
        RequestBuffer=previous.RequestBuffer;
        CaptureOnStop=previous.CaptureOnStop;
    }

    internal void EndTransfer(Dispatcher previous)
    {
        previous.transferring=transferring=false;
        outgoingSound=null;
        RequestsOnStart=null;
    }
    private CheckpointStatus finalStatus;
    private string? finalError;
    internal CheckpointStatus RequestStatus => scope.Writer?.Read() ?? finalStatus;
    internal string? RequestError
    {
        get
        {
            if (scope.Writer is not { } writer) return finalError;
            writer.Read();
            return writer.Error;
        }
    }

    private void ConfirmCommit(Native.Call* call)
    {
        if (generation == 0 || call->Generation != generation || call->Tick == 0 ||
            call->RowCount != 0 || call->BindingCount != 0 || call->FieldCount != 0 || call->BodyCount != 0 ||
            call->Rows != null || call->Bindings != null || call->Fields != null ||
            call->Bodies != null || call->Physics != null || call->Updates != null ||
            (scope.Sounds==null && ui==null && scope.Writer is not { Requested:true }))
            throw new InvalidOperationException("Invalid tick confirmation");
        scope.Sounds?.Commit(GameTime(call->Tick));
        ui?.Commit();
        if (scope.Writer is not { Requested:true } writer) return;
        // A save requested on an entry tick belongs to the settled world.
        // On failed activation this is the surviving outgoing world.
        if (scope.Levels?.Intent!=LevelIntent.Enter)
            writer.Confirm(this,GameTime(call->Tick));
    }

    internal void ConfirmEntry(ulong tick)
    {
        if (scope.Writer is { Requested:true } writer) writer.Confirm(this,GameTime(tick));
    }

    private bool CloseRequests()
    {
        RequestBuffer=null;
        if (transferring)
        {
            scope.Writer=null;
            return false;
        }
        if (scope.Writer is not { } writer) return true;
        bool confirmed = !writer.Requested;
        finalStatus = writer.Drain();
        finalError = writer.Error;
        scope.Writer = null;
        return confirmed;
    }
}
