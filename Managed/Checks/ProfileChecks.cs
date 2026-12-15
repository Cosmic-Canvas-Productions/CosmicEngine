using Cosmic;
using System.Diagnostics;
using static Checks.Program;

namespace Checks;

[Script(2831)]
public sealed class TimingProbe : Behaviour
{
    [Expose(1)] public int Scenario;
    public override void FixedUpdate(ScriptContext item)
    {
        if (Scenario == 2) throw new InvalidOperationException("Failed timed handler");
        if (Scenario == 3) { item.Local.M41 = float.NaN; return; }
        if (Scenario == 1 && item.Time.Tick == 3)
        {
            long start = Stopwatch.GetTimestamp();
            GC.KeepAlive(new byte[3072]);
            while (Stopwatch.GetElapsedTime(start).TotalMilliseconds < 10) Thread.SpinWait(32);
        }
        item.Local.M41 = item.Time.Tick;
    }
}

internal static class ProfileChecks
{
    private static void Reject(Action operation)
    {
        try { operation(); }
        catch (Exception ex) when (ex is InvalidOperationException or ArgumentException) { return; }
        throw new Exception("Invalid profile request succeeded");
    }

    internal static void Run(string empty)
    {
        using var game = new Project(empty,typeof(TimingProbe).Assembly,true);
        Revision Now() => game.State.Revision;
        ProfilePage Status() => game.ReadProfile(0,[]);
        void Mode(ProfileMode mode, bool clear = false) => game.SetProfile(Now(),Status().Version,mode,clear);
        var page = new TickSample[Project.MaxProfilePage];
        var first = Status();
        Check(first.Version == 0 && first.Mode == ProfileMode.Off && !first.More, "Capture enabled by default");
        game.CreateBatch(Now(),[new("Probe",Scripts:[2831])]);
        Reject(() => game.SetProfile(Now(),0,(ProfileMode)99));
        Reject(() => game.ReadProfile(1,[]));
        Reject(() => game.ReadProfile(0,new TickSample[Project.MaxProfilePage+1]));
        game.Play(Now());
        game.Advance(Now(),10);
        Check(Status().Latest == 0,"Disabled profiler collected samples");
        var before = game.State;
        Mode(ProfileMode.Phases);
        Mode(ProfileMode.Phases);
        Check(before == game.State && Status().Version == 1,"Mode changed scene state or repeated setting");
        Reject(() => game.SetProfile(Now(),0,ProfileMode.Off,true));
        game.Advance(Now(),Project.ProfileHistory+3);
        Reject(() => game.SetProfile(before.Revision,1,ProfileMode.Off));
        first = game.ReadProfile(0,page);
        Check(first.Count == page.Length && first.Missed == 3 && first.More &&
              first.Latest == Project.ProfileHistory+3 && first.Next == 3u+(ulong)page.Length,
              "Overwritten profile page cursor");
        var current = first;
        ulong next = 4;
        ulong elapsed = 0;
        for (;;)
        {
            for (int i = 0; i < current.Count; ++i)
            {
                ref readonly var tick = ref page[i];
                Check(tick.Tick == next+10 && tick.Sequence == next && tick.Generation == before.Revision.Generation &&
                      tick.Mode == ProfileMode.Phases && tick.FailedStage == TickStage.Complete &&
                      tick.Bindings == 1 && tick.Rows == 1 && tick.Changes == 1 && !tick.Sparse &&
                      tick.Callbacks.Measured && !tick.Callbacks.Simulated && tick.Callbacks.ManagedBytes == 0 &&
                      tick.Callbacks.SlowObject == 0 && tick.CheckpointNs == 0 && tick.Callbacks.AfterNs == 0,
                      "Incomplete fixed tick sample");
                elapsed += tick.TotalNs;
                ++next;
            }
            if (!current.More) break;
            current = game.ReadProfile(current.Next,page);
            Check(current.Missed == 0, "A second profile page skipped ticks");
        }
        Check(next == first.Latest+1 && elapsed > 0 && game.ReadProfile(0,page).Next == first.Next,
              "Another reader consumed the samples");
        var window = new TickSample[Project.ProfileHistory];
        Reject(() => game.ReadRecentProfile(new TickSample[Project.ProfileHistory+1]));
        Reject(() => TickStatistics.Calculate(new TickSample[Project.ProfileHistory+1]));
        var recent = game.ReadRecentProfile(window);
        var summary = TickStatistics.Calculate(window);
        Check(recent.Count == Project.ProfileHistory && recent.Status.Latest == first.Latest &&
              window[0].Sequence == 4 && window[^1].Sequence == first.Latest &&
              summary.Count == window.Length && summary.Failed == 0 && summary.ManagedBytes == 0 &&
              summary.MedianNs <= summary.P95Ns && summary.P95Ns <= summary.P99Ns &&
              summary.Worst.TotalNs == window.Max(t=>t.TotalNs) &&
              summary.OverBudget == window.Count(t=>t.OverBudget), "Wrong recent window or statistics");
        TickFileChecks.Verify(empty,window,"wrapped");
        long historyBytes = GC.GetAllocatedBytesForCurrentThread();
        for (int i = 0; i < 16; ++i)
        {
            var partial = game.ReadRecentProfile(window.AsSpan(0,259));
            var stats = TickStatistics.Calculate(window.AsSpan(0,partial.Count));
            Check(partial.Count == 259 && window[258].Sequence == first.Latest &&
                  stats.Count == 259 && window[0].Sequence == first.Latest-258,"Wrong profile tail");
        }
        Check(historyBytes == GC.GetAllocatedBytesForCurrentThread(),"Recent profile access allocated");
        Mode(ProfileMode.Scripts);
        game.Advance(Now(),1);
        long bytes = GC.GetAllocatedBytesForCurrentThread();
        var stamp = Now();
        for (int i = 0; i < 2048; ++i)
        {
            game.Advance(stamp,1);
            stamp = stamp with { Tick = stamp.Tick+1 };
            var read = game.ReadProfile(first.Latest+(ulong)i+1,page);
            Check(read.Count == 1 && !read.More && read.Missed == 0 && page[0].Tick == stamp.Tick &&
                  page[0].Callbacks.SlowObject == 1 && page[0].Callbacks.SlowScript == 2831 &&
                  page[0].Callbacks.SlowPhase == LogPhase.FixedUpdate && page[0].Callbacks.HeapObject == 0,
                  "Script attribution or cursor mismatch");
        }
        Check(bytes == GC.GetAllocatedBytesForCurrentThread() && game.ScriptAllocatedBytes == 0,
              "Sampling or reading fixed tick data allocated on the managed thread");
        ulong world = game.WorldDigest(stamp);
        Mode(ProfileMode.Off);
        game.Stop(stamp);
        var history = Status();
        Check(history.Latest == first.Latest+2049 && history.More,"Stop dropped the profile");
        game.Play(Now());
        game.Advance(Now(),(uint)stamp.Tick);
        Check(game.WorldDigest(Now()) == world && Status().Latest == history.Latest,
              "Profiling affected gameplay or collected disabled ticks");
        game.Stop(Now());
        Mode(ProfileMode.Scripts,true);
        Check(Status().Missed == history.Latest && !Status().More,"Clear reused a sequence");
        game.PatchScriptFields(Now(),1,2831,[new(2831,1,1)]);
        game.Play(Now());
        game.Advance(Now(),4);
        game.Stop(Now());
        ulong last = history.Latest;
        current = game.ReadProfile(last,page);
        ref readonly var hot = ref page[2];
        Check(current.Count == 4 && hot.Tick == 3 && hot.OverBudget &&
              hot.Callbacks.HeapObject == 1 && hot.Callbacks.HeapScript == 2831 &&
              hot.Callbacks.HeapPhase == LogPhase.FixedUpdate && hot.Callbacks.HeapBytes >= 3072 &&
              hot.Callbacks.ManagedBytes >= hot.Callbacks.HeapBytes && hot.Callbacks.SlowNs > 8_333_333 &&
              hot.DispatchNs >= hot.Callbacks.SlowNs && page[3].Callbacks.HeapObject == 0,
              "Profiler missed an isolated slow and allocating script");
        last = current.Next;
        foreach (int kind in new[] {2,3})
        {
            game.PatchScriptFields(Now(),1,2831,[new(2831,1,kind)]);
            game.Play(Now());
            Reject(() => game.Advance(Now(),1));
            current = game.ReadProfile(last,page);
            Check(!game.State.Playing && current.Count == 1 && page[0].Tick == 1 &&
                  page[0].FailedStage == (kind == 2 ? TickStage.Dispatch : TickStage.Commit) &&
                  page[0].Callbacks.SlowObject == 1, "Failed tick lost its partial sample");
            last = current.Next;
        }
        var tail = game.ReadRecentProfile(window);
        Check(tail.Count == 6 && TickStatistics.Calculate(window.AsSpan(0,tail.Count)).Failed == 2,
              "Window ignored failed ticks");
        TickFileChecks.Verify(empty,window.AsSpan(0,tail.Count),"failures");
        Mode(ProfileMode.Off,true);
        Check(Status().Missed == last && !Status().More, "Profile clear lost the monotonic cursor");
        Console.WriteLine("Profile modes, 2,048 wrapped samples, typed failures, allocation attribution and unprofiled replay matched");
    }
}
