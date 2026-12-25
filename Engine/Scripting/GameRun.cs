using System.Diagnostics;
using System.Numerics;

namespace Cosmic;

/// <summary>
/// Wall time for a level request, including work hidden by prefetching.
/// Lead is request to entry. BeforeWorker includes request setup, retirement
/// of the previous level if necessary, and scheduling. Worker includes all
/// loading and preparation up to the worker's final timestamp. Owner is the
/// remaining time between entry and observation, including task publication
/// and host polling. It can include time spent presenting the previous view.
/// None of these measurements are used to make simulation decisions.
/// </summary>
public readonly record struct LevelTiming(double LeadMilliseconds,double BeforeWorkerMilliseconds,
    double WorkerMilliseconds,double OwnerMilliseconds,bool WorkerRan)
{
    public double PreparationMilliseconds=>BeforeWorkerMilliseconds+WorkerMilliseconds;
    public double UncoveredMilliseconds=>Math.Max(0,PreparationMilliseconds-LeadMilliseconds);
}

/// <summary>One committed or rejected level crossing, measured on the host.</summary>
public readonly record struct LevelVisit(uint Id,ulong RunTick,LevelResult Result,LevelSolver Solver,
    LevelUsage Usage,double WaitMilliseconds,double ActivationMilliseconds)
{
    /// <summary>Time on the saved game clock. RunTick starts at zero on restore.</summary>
    public ulong GameTick { get; init; }=RunTick;
    public LevelTiming Timing { get; init; }
}

/// <summary>
/// Total entry attempts since play or replacement began and how many of the
/// newest ones were copied. The first copied entry has ordinal Total-Count+1.
/// </summary>
public readonly record struct LevelWindow(ulong Total,int Count);

/// <summary>Committed prefix of a real-time update. Waiting holds the next input sample.</summary>
public readonly record struct LiveSteps(Revision Revision,uint Ticks,bool Waiting);

public sealed partial class Project
{
    private LevelLibrary? library;
    private uint editLevel;
    internal LevelLibrary? RegisteredLevels { get { lock (gate) return library; } }

    // One edit document remains live for the duration of a play session.
    // Zero denotes the start scene. Other IDs are selected explicitly by
    // opening a registered source in the trusted project workspace.
    internal uint EditLevel { get { lock (gate) return editLevel; } }

    internal void PublishLevels(Revision revision,LevelLibrary? previous,LevelLibrary? next,Action publish)
    {
        lock (ScriptGate)
        {
            var state=State;
            if (state.Playing || state.Revision!=revision || !ReferenceEquals(previous,library) ||
                (editLevel!=0 && next?.Contains(editLevel)!=true))
                throw new InvalidOperationException("The level list or edit revision changed");
            publish();
            library=next;
        }
    }
    private GameRun? journey;
    private LevelBudget levelBudget=LevelBudget.Default;

    /// <summary>Registered destinations in Game.levels.json. The initial scene is always ID zero.</summary>
    public IReadOnlyList<GameLevel> GameLevels => RegisteredLevels?.Levels ?? (IReadOnlyList<GameLevel>)Array.Empty<GameLevel>();

    /// <summary>Check a direct registered travel edge without starting a load.</summary>
    public bool CanTravel(uint from,uint to) => from!=LevelLibrary.External && RegisteredLevels?.Allows(from,to)==true;

    /// <summary>Override one incoming world's resource limits before play.</summary>
    public void SetLevelBudget(Revision expected,LevelBudget budget)
    {
        ArgumentNullException.ThrowIfNull(budget);
        lock (ScriptGate)
        {
            var state=State;
            if (state.Playing || state.Revision!=expected)
                throw new InvalidOperationException("Set level limits at the current edit revision");
            ValidateBudget(budget);
            levelBudget=budget;
        }
    }

    /// <summary>Maximum recent visits in a registered play session, including failures.</summary>
    public const int LevelHistory=32;

    public LevelVisit? LastLevelVisit { get { lock (gate) return journey?.Last; } }
    public string? LastLevelError { get { lock (gate) return journey?.Error; } }

    /// <summary>
    /// Copy the most recent attempts in chronological order. Zero capacity
    /// reads the total. Entries are local diagnostics and are never saved
    /// or hashed. Restart, restore and manual scene replacement start fresh.
    /// </summary>
    public LevelWindow ReadRecentLevelVisits(Span<LevelVisit> destination)
    {
        if (destination.Length>LevelHistory) throw new ArgumentOutOfRangeException(nameof(destination));
        lock (gate) return journey?.Recent(destination) ?? default;
    }

    /// <summary>An interactive host may stop once this tick is settled.</summary>
    public bool ExitRequested { get { lock (gate) return dispatcher.Window.ExitRequested; } }

    // A return to the document we started from must reproduce its unsaved
    // edits even when Studio started play in a secondary level. All other
    // destinations use registered files. Avoid the copy for ordinary games.
    private void BeginRun(Revision expected)
    {
        var state=State;
        if (state.Playing || state.Revision!=expected)
            throw new InvalidOperationException("Starting a game requires its current edit revision");
        dispatcher.Window=new();
        var restore=dispatcher.RestoreOnStart;
        var position=LevelPosition.Read(restore);
        if (library==null)
        {
            if (position!=null) throw new InvalidDataException("This save needs a registered game level");
            return;
        }
        // Older saves predate the level list and belong to the home scene.
        // Never reinterpret one as a secondary document with matching IDs.
        var first=position?.Begin(library,restore!.Options) ?? new LevelActions(library,restore==null ? editLevel : 0,0);
        Native.Check(Native.cosmic_require_game_view(owner,expected));
        using var buffer=new MemoryStream();
        WriteAuthored(expected,buffer);
        if (buffer.Length>MaximumSceneBytes) throw new InvalidDataException("Starting document exceeds the level limit");
        journey=new GameRun(this,library,editLevel,first,buffer.GetBuffer().AsMemory(0,(int)buffer.Length));
        if (editLevel==first.Current) dispatcher.UseLevels(first);
    }

    private void EndRun()
    {
        if (journey is not { } run) return;
        journey=null;
        dispatcher.UseLevels(null);
        run.Finish();
    }

    // The clock owner calls with zero ticks while EnteringLevel is set.
    // A caller can keep drawing and pump input without consuming the next
    // sample or blocking on worker I/O. Activation stays on the owner.
    /// <summary>
    /// Advance up to the supplied number of ticks. If a level is still
    /// loading, return the committed prefix. While waiting, poll with
    /// zero ticks. Resume with fresh elapsed time once the wait ends.
    /// Advance and replay are synchronous and always finish an entry.
    /// </summary>
    public LiveSteps AdvanceLive(Revision expected,uint ticks,TickInput input=default)
    {
        if (ticks>65536) throw new ArgumentOutOfRangeException(nameof(ticks));
        lock (ScriptGate)
        {
            if (ticks==0 || journey is { Waiting:true })
            {
                if (State is not { Playing:true } state || state.Revision!=expected)
                    throw new InvalidOperationException("Stale scene revision");
                return journey is { Waiting:true } pending ?
                    new(pending.Resolve(expected,false),0,pending.Waiting) : new(expected,0,false);
            }
            dispatcher.Actions.Validate(input);
            if (journey is not { } run)
            {
                ApplyInput(expected,ticks,input);
                return new(expected with { Tick=checked(expected.Tick+ticks) },ticks,false);
            }
            ulong start=checked(run.Controls.Origin+expected.Tick);
            var current=AdvanceRun(expected,ticks,input,live:true);
            uint committed=checked((uint)(run.Controls.Origin+current.Tick-start));
            return new(current,committed,run.Waiting);
        }
    }

    // Before closing a recording at the entry tick, settle the transition
    // without advancing past the final input. A normal Stop may cancel it.
    internal Revision FinishRecordedLevel(Revision expected)
    {
        lock (ScriptGate) return SettleLevelLocked(expected);
    }

    private Revision SettleLevelLocked(Revision expected)
    {
        if (State is not { Playing:true } state || state.Revision!=expected)
            throw new InvalidOperationException("Stale scene revision");
        return journey is { Waiting:true } run ? run.Resolve(expected,true) : expected;
    }

    // Inputs and recording offsets count total committed ticks. Each native
    // world receives local ticks starting at one. Ordinary single-scene
    // applications retain their entire native batch path.
    internal Revision AdvancePlayer(Revision expected,TickInput input)
    {
        lock (ScriptGate)
        {
            dispatcher.Actions.Validate(input);
            return AdvanceRun(expected,1,input);
        }
    }

    private Revision AdvanceRun(Revision expected,uint ticks,TickInput input,
                                ReadOnlySpan<TickInput> recorded=default,bool live=false)
    {
        if (ticks is 0 or >65536) throw new ArgumentOutOfRangeException(nameof(ticks));
        var state=State;
        if (state.Revision!=expected || !state.Playing)
            throw new InvalidOperationException("Stale scene revision");
        var run=journey!;
        try
        {
            if (run.Waiting) expected=run.Resolve(expected,true);
            for (int i=0;i<ticks;++i)
            {
                TickInput data=recorded.IsEmpty ? input : recorded[i];
                ApplyInput(expected,1,data);
                expected=expected with { Tick=expected.Tick+1 };
                if (run.Controls.Intent!=LevelIntent.None)
                {
                    expected=run.Boundary(expected,live);
                    if (run.Waiting) break;
                }
                if (i==0 && ticks>1 && recorded.IsEmpty) input=input.Continue();
            }
            return expected;
        }
        catch
        {
            if (!State.Playing) EndRun();
            throw;
        }
    }

    // One incoming world and one outgoing disposal. A successor waits on
    // the worker for the previous disposal before allocating large tables.
    // No worker holds the project gate or calls a user script.
    private sealed class GameRun(Project project,LevelLibrary levels,uint document,LevelActions first,
        ReadOnlyMemory<byte> initialScene)
    {
        internal LevelActions Controls { get; private set; }=first;
        // One allocation per registered run. Store values only, so the trace
        // cannot pin a previous scene, solver, script assembly or exception.
        private readonly LevelVisit[] visits=new LevelVisit[LevelHistory];
        private ulong totalVisits;
        internal LevelVisit? Last=>totalVisits==0 ? null : visits[(int)((totalVisits-1)%LevelHistory)];

        internal LevelWindow Recent(Span<LevelVisit> destination)
        {
            int count=(int)Math.Min(totalVisits,(ulong)destination.Length);
            int start=(int)((totalVisits-(ulong)count)%LevelHistory);
            int firstPart=Math.Min(count,LevelHistory-start);
            visits.AsSpan(start,firstPart).CopyTo(destination);
            visits.AsSpan(0,count-firstPart).CopyTo(destination[firstPart..]);
            return new(totalVisits,count);
        }

        internal string? Error { get; private set; }
        // At most one read or retirement can own the large working set.
        // If a script repeatedly cancels while an earlier job winds down,
        // only its latest unopened request may wait. No chain of tasks or
        // old levels accumulates and no game code runs under this gate.
        internal sealed class Transfer(uint id,LevelRequest? request)
        {
            internal uint Id { get; set; }=id;
            internal LevelRequest? Work { get; }=request;
            internal CancellationTokenSource Cancel { get; }=new();
            internal Task<PreparedLevel>? Ready { get; set; }
            // The owner sets Requested before submission. The worker writes
            // Started and Finished before its task completes. Resolve reads
            // them only after observing completion, including faulted loads.
            internal long Requested,Started,Finished;
            internal bool Ran;
            internal LevelTiming Measure(long entry,long observed)
            {
                static double Ms(long a,long b)=>(b-a)*(1000.0/Stopwatch.Frequency);
                long first=Ran ? Started : Finished;
                return new(Ms(Requested,entry),Ms(Requested,first),Ms(first,Finished),
                    Ms(Math.Max(Finished,entry),observed),Ran);
            }
        }
        private readonly object scheduling=new();
        private Transfer? queued;
        // An unopened descriptor is independent of the destination. Only
        // the owner touches the spare. Drop it on any change of generation.
        private Transfer? spare;
        private bool draining;
        private Task releasing=Task.CompletedTask;
        private Transfer? pending;
        // Keep the existing identity for games started at zero. Otherwise
        // a recording from an alternate level cannot masquerade as home.
        private ulong route=first.Current==0 ? 0 : Mix(Mix(0,0x5354415254ul),first.Current);
        private long enteredAt;
        internal bool Waiting { get; private set; }
        internal uint? EnteringLevel=>Waiting ? pending?.Id : null;

        internal LevelActions External() => new(levels,LevelLibrary.External,0);

        internal void Replace(LevelActions next,Revision revision)
        {
            Withdraw();
            DropSpare();
            route=0;
            Controls=next;
            totalVisits=0;
            Error=null;
            BeginPreparation(revision);
        }

        internal static async Task<PreparedLevel> Read(LevelRequest request,LevelLibrary library,
            ReadOnlyMemory<byte> initial,uint entryId,uint id,CancellationToken cancel,Transfer? trace=null)
        {
            if (trace!=null)
            {
                trace.Ran=true;
                trace.Started=Stopwatch.GetTimestamp();
            }
            try
            {
                cancel.ThrowIfCancellationRequested();
                if (id==entryId) return request.Prepare(initial.Span,cancel);
                string? pinned=id==0 ? null : library.Get(id).Sha256;
                string file=library.FileName(id);
                LevelLibrary.Regular(Path.GetDirectoryName(file)!,true);
                LevelLibrary.Regular(file);
                return await request.Read(file,pinned,cancel).ConfigureAwait(false);
            }
            catch { request.Close(); throw; }
            finally { if (trace!=null) trace.Finished=Stopwatch.GetTimestamp(); }
        }

        private void Launch(Transfer job)
        {
            var request=job.Work!;
            // Capture detached inputs only. In particular the worker must
            // not look up the current dispatcher or revision on Project.
            var index=levels;
            var initial=initialScene;
            uint entryId=document;
            try { job.Ready=Task.Run(()=>Read(request,index,initial,entryId,job.Id,job.Cancel.Token,job)); }
            catch (Exception error)
            {
                request.Close();
                job.Finished=Stopwatch.GetTimestamp();
                job.Ready=Task.FromException<PreparedLevel>(error);
            }
        }

        private Transfer Start(Revision stamp,uint id,long requested)
        {
            Transfer job;
            try
            {
                if (spare!=null)
                {
                    job=spare;
                    spare=null;
                    job.Id=id;
                }
                else job=new(id,project.BeginLevelLocked(stamp,project.levelBudget,default,registered:true));
            }
            catch (Exception error) when (Recoverable(error))
            {
                // Even an immediate preflight failure is reported only at
                // the requested entry boundary, never on a worker-dependent tick.
                return new(id,null) { Requested=requested,Finished=Stopwatch.GetTimestamp(),
                    Ready=Task.FromException<PreparedLevel>(error) };
            }
            // A withdrawn job may have kept its unopened request. Only
            // this new destination's lifetime belongs in the receipt.
            job.Requested=requested;
            lock (scheduling)
            {
                if (draining) queued=job;
                else Launch(job);
            }
            return job;
        }

        private async Task Drain(Task work)
        {
            try { await work.ConfigureAwait(false); }
            finally
            {
                lock (scheduling)
                {
                    draining=false;
                    if (queued is { } next)
                    {
                        queued=null;
                        Launch(next);
                    }
                }
            }
        }

        private void Release(Task work)
        {
            if (work.IsCompletedSuccessfully) { releasing=Task.CompletedTask; return; }
            lock (scheduling) draining=true;
            releasing=Drain(work);
        }

        private static bool Recoverable(Exception error) =>
            error is InvalidOperationException or ArgumentException or IOException or
                UnauthorizedAccessException or InvalidDataException or OperationCanceledException;

        private static async Task Discard(Transfer job)
        {
            try
            {
                var target=await job.Ready!.ConfigureAwait(false);
                await target.DisposeAsync().ConfigureAwait(false);
            }
            catch (Exception error) when (Recoverable(error)) { }
            finally { job.Cancel.Dispose(); }
        }

        private void Withdraw()
        {
            Waiting=false;
            if (pending==null) return;
            var job=pending;
            pending=null;
            if (job.Work==null)
            {
                _=job.Ready!.Exception;
                job.Cancel.Dispose();
                return;
            }
            lock (scheduling)
            {
                if (queued==job)
                {
                    queued=null;
                    // No task has seen the request, its token or the ID.
                    // All three can be reused within this generation.
                    spare=job;
                    return;
                }
            }
            job.Cancel.Cancel();
            Release(Discard(job));
        }

        private void DropSpare()
        {
            if (spare==null) return;
            spare.Work!.Close();
            spare.Cancel.Dispose();
            spare=null;
        }

        internal void Finish()
        {
            Withdraw();
            DropSpare();
            releasing.GetAwaiter().GetResult();
        }

        internal void BeginPreparation(Revision stamp,PreparedLevel? restored=null)
        {
            // A restore can issue a prefetch from OnStart, before the
            // caller has unwound. The prepared handle still owns the
            // previous model pages and upload. Drain it through the same
            // gate as a normal crossing before admitting another reader.
            if (restored!=null) Release(restored.DisposeAsync().AsTask());
            if (Controls.Intent!=LevelIntent.None) _=Boundary(stamp);
        }

        internal Revision Boundary(Revision stamp,bool live=false)
        {
            uint id=Controls.Pending.GetValueOrDefault();
            var intent=Controls.Consume();
            if (intent is LevelIntent.Prepare or LevelIntent.Enter && pending!=null && pending.Id!=id)
                Withdraw();
            switch (intent)
            {
                case LevelIntent.None: return stamp;
                case LevelIntent.Cancel:
                    Withdraw();
                    return stamp;
                case LevelIntent.Prepare:
                    pending??=Start(stamp,id,Stopwatch.GetTimestamp());
                    return stamp;
            }
            enteredAt=Stopwatch.GetTimestamp();
            pending??=Start(stamp,id,enteredAt);
            if (pending.Id!=id) throw new InvalidOperationException("The level request changed during preparation");
            Waiting=true;
            return Resolve(stamp,!live);
        }

        internal Revision Resolve(Revision stamp,bool wait)
        {
            var job=pending ?? throw new InvalidOperationException("Missing level request");
            // Reading IsCompleted on the previous release publishes any
            // queued request it started. No activation happens on a worker.
            if (!wait && ((job.Work!=null && !releasing.IsCompleted) || job.Ready is not { IsCompleted:true }))
                return stamp;
            uint id=job.Id;
            pending=null;
            Waiting=false;
            ulong total=checked(Controls.Origin+stamp.Tick);
            ulong gameTick=project.dispatcher.GameTime(stamp.Tick);
            long start=enteredAt,ready=0;
            PreparedLevel? level=null;
            LevelActivation result=default;
            LevelResult outcome;
            string? detail=null;
            try
            {
                if (job.Work!=null) releasing.GetAwaiter().GetResult();
                level=job.Ready!.GetAwaiter().GetResult();
                ready=Stopwatch.GetTimestamp();
                var next=new LevelActions(levels,id,total);
                result=project.ActivateLevelLocked(stamp,level,next);
                Controls=next;
                stamp=result.Revision;
                outcome=result.PreviousCleanup==null ? LevelResult.Entered : LevelResult.CleanupFailed;
            }
            catch (Exception error) when (Recoverable(error))
            {
                outcome=level==null ? LevelResult.LoadFailed : LevelResult.StartupFailed;
                detail=error.Message;
            }
            finally
            {
                job.Cancel.Dispose();
                if (level!=null) Release(level.DisposeAsync().AsTask());
            }

            long end=Stopwatch.GetTimestamp();
            if (level==null) ready=end;
            Controls.Result=outcome;
            Controls.LastTarget=id;
            Error=detail ?? result.PreviousCleanup?.Message;
            visits[(int)(totalVisits%LevelHistory)]=new(id,total,outcome,result.Solver,level?.Usage ?? default,
                Stopwatch.GetElapsedTime(start,ready).TotalMilliseconds,Stopwatch.GetElapsedTime(ready,end).TotalMilliseconds)
            {
                GameTick=gameTick,
                Timing=job.Measure(start,ready)
            };
            ++totalVisits;
            // Bind replays to the ordered route and rejection outcomes, even
            // if two levels happen to have identical final world matrices.
            route=Mix(Mix(Mix(route,id),total),(ulong)outcome);
            project.dispatcher.ConfirmEntry(stamp.Tick);
            BeginPreparation(stamp);
            return stamp;
        }

        private static ulong Mix(ulong value,ulong word) => unchecked((value^word)*1099511628211);
        internal ulong Digest(ulong world) => Last.HasValue || route!=0 ? Mix(Mix(world,0x4c4556454cul),route) : world;
    }
}
