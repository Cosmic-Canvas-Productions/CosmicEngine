using Cosmic;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

// A rendered game with registered levels drives the same project as
// Studio, MCP and headless replay. The project owns all script and solver
// lifetimes. Native rendering borrows its current scene between steps.
internal static unsafe partial class Program
{
    private enum RunPhase : uint { Start, Step, Stop, InspectNext, Poll }

    private sealed partial class PlayerDriver(Project game,bool diagnostics,bool interactive,bool recording)
    {
        internal Exception? Failure { get; private set; }
        internal SoundCapture? Capture { get; init; }
        internal SoundDelivery? Delivery { get; private set; }
        internal InputReplay.Recorder? Recorder {get;init;}
        internal InputReplay? Playback {get;init;}
        internal InputReplay? TraceResult {get;private set;}
        private int nextCheck,played;

        private void Observe()
        {
            Recorder?.Observe(game);
            if (Playback is {} replay && nextCheck<replay.Checks.Length && replay.Checks[nextCheck].Tick==played)
            {
                InputReplay.Compare(replay.Checks[nextCheck],game.ReadReplayCheck(played));
                nextCheck++;
            }
        }

        private Revision stamp;
        internal ulong Generation=>stamp.Generation;
        internal TickInput PendingInput;
        internal void ApplyInputRequests(GameInputRouter router)=>game.ApplyInputRequests(router);
        private ulong last;
        private readonly bool hasLevels=game.GameLevels.Count!=0;

        private void ReportVisit()
        {
            if (!diagnostics || game.LastLevelVisit is not { } visit || visit.RunTick==last) return;
            last=visit.RunTick;
            Console.WriteLine(FormattableString.Invariant(
                $"Game level id={visit.Id} tick={last} result={visit.Result} solver={visit.Solver} waitMs={visit.WaitMilliseconds:F3} activateMs={visit.ActivationMilliseconds:F3}"));
            var timing=visit.Timing;
            Console.WriteLine(FormattableString.Invariant(
                $"Level loading tick={last} gameTick={visit.GameTick} leadMs={timing.LeadMilliseconds:F6} beforeWorkerMs={timing.BeforeWorkerMilliseconds:F6} workerMs={timing.WorkerMilliseconds:F6} uncoveredMs={timing.UncoveredMilliseconds:F6} ownerMs={timing.OwnerMilliseconds:F6} workerRan={timing.WorkerRan}"));
            if (game.LastLevelError is string detail) Console.Error.WriteLine(detail);
        }

        [UnmanagedCallersOnly(CallConvs=[typeof(CallConvCdecl)])]
        internal static int Drive(nint context,RunPhase phase,CompactTick* input,ulong* digest)
        {
            PlayerDriver? driver=null;
            try
            {
                driver=GCHandle.FromIntPtr(context).Target as PlayerDriver;
                if (driver==null || digest==null || (input!=null)!=(phase==RunPhase.Step)) return 1;
                return driver.Invoke(phase,input,digest);
            }
            catch (Exception error)
            {
                // A failed step and a later shutdown can both throw.
                if (driver!=null) driver.Failure??=error;
                return 1;
            }
        }

        private int Invoke(RunPhase phase,CompactTick* input,ulong* digest)
        {
            switch (phase)
            {
                case RunPhase.Start:
                    var start=game.PlayerBindings.Scripts;
                    var restore=start.RestoreOnStart;
                    try { game.PlayWithProgress(game.State.Revision,restore,start.RequestsOnStart); }
                    catch (Exception problem) when (restore!=null)
                    {
                        throw new InvalidOperationException(problem.Message+
                            " Restore failed. Use --no-checkpoints to play without saving or select a new --checkpoint-profile NAME.",problem);
                    }
                    if (game.Restoration is { } report)
                    {
                        Console.WriteLine($"Restored {report.RecordsRead} records, migrated {report.ChangedRecords}, "+
                            $"initialized {report.NewComponents} components and {report.NewValues} game values.");
                        if (report.SoundInitialized) Console.WriteLine("Started a fresh mixer at the saved game tick.");
                        if (report.CancelledPrefetch is { } skipped) Console.WriteLine($"Cancelled obsolete prefetch of level {skipped}.");
                    }
                    stamp=game.State.Revision;
                    Observe();
                    break;
                case RunPhase.Step:
                case RunPhase.Poll:
                    if (input!=null && (Playback!=null || Recorder!=null))
                    {
                        Recorder?.Add(PendingInput);
                        ++played;
                    }
                    if (interactive || !hasLevels)
                    {
                        var batch=game.AdvanceLive(stamp,input==null ? 0u : 1u,input==null ? default : PendingInput);
                        if (input!=null && batch.Ticks!=1) throw new InvalidOperationException("Input consumed during a level hold");
                        stamp=batch.Revision;
                        if (batch.Waiting) return 2;
                    }
                    else if (input!=null) stamp=game.AdvancePlayer(stamp,PendingInput);
                    else return 1;
                    Observe();
                    if (input!=null) Capture?.Append(game,stamp);
                    if (hasLevels) ReportVisit();
                    if (interactive && Playback==null && game.ExitRequested) return 3;
                    break;
                case RunPhase.Stop:
                    if (game.State is { Playing:true } state)
                    {
                        try
                        {
                            stamp=state.Revision;
                            Delivery=game.SoundOutput;
                            if (state.EnteringLevel.HasValue &&
                                (recording || Playback!=null || game.PlayerBindings.Scripts.NeedsSettledLevel))
                            {
                                stamp=game.FinishRecordedLevel(stamp);
                                ReportVisit();
                            }
                            if (Failure==null)
                            {
                                Observe();
                                if (Recorder!=null) TraceResult=Recorder.Finish(game);
                            }
                            *digest=game.WorldDigest(stamp);
                        }
                        finally { game.Stop(game.State.Revision); }
                    }
                    break;
                default: return 1;
            }
            return 0;
        }
    }
}
