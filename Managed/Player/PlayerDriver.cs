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
        private Revision stamp;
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
        internal static int Drive(nint context,RunPhase phase,TickInput* input,ulong* digest)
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

        private int Invoke(RunPhase phase,TickInput* input,ulong* digest)
        {
            switch (phase)
            {
                case RunPhase.Start:
                    var start=game.PlayerBindings.Scripts;
                    game.PlayWithProgress(game.State.Revision,start.RestoreOnStart,start.RequestsOnStart);
                    stamp=game.State.Revision;
                    break;
                case RunPhase.Step:
                case RunPhase.Poll:
                    if (interactive || !hasLevels)
                    {
                        var batch=game.AdvanceLive(stamp,input==null ? 0u : 1u,input==null ? default : *input);
                        if (input!=null && batch.Ticks!=1) throw new InvalidOperationException("Input consumed during a level hold");
                        stamp=batch.Revision;
                        if (batch.Waiting) return 2;
                    }
                    else if (input!=null) stamp=game.AdvancePlayer(stamp,*input);
                    else return 1;
                    if (input!=null) Capture?.Append(game,stamp);
                    if (hasLevels) ReportVisit();
                    break;
                case RunPhase.Stop:
                    if (game.State is { Playing:true } state)
                    {
                        try
                        {
                            stamp=state.Revision;
                            Delivery=game.SoundOutput;
                            if (state.EnteringLevel.HasValue &&
                                (recording || game.PlayerBindings.Scripts.NeedsSettledLevel))
                            {
                                stamp=game.FinishRecordedLevel(stamp);
                                ReportVisit();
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
