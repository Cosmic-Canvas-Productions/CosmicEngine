using System.Diagnostics;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Cosmic;

public enum ProfileMode : uint { Off, Phases, Scripts }
public enum TickStage : uint { Complete, Prepare, Dispatch, Commit, Checkpoint }

// Times use wall-clock nanoseconds. These phases are part of DispatchNs.
// Allocations refer only to the thread running the managed dispatcher.
[StructLayout(LayoutKind.Sequential)]
public struct CallbackMetrics
{
    internal ulong fixedNs, physicsNs, afterNs, managedBytes;
    internal ulong slowObject, slowScript, slowNs;
    internal ulong heapObject, heapScript, heapBytes;
    internal LogPhase slowPhase, heapPhase;
    internal uint flags, bodies, active, suspended, commands, events, membership, scratch;

    public readonly bool Measured => (flags & 1) != 0;
    public readonly bool Simulated => (flags & 2) != 0;
    public readonly ulong FixedNs => fixedNs;
    public readonly ulong PhysicsNs => physicsNs;
    public readonly ulong AfterNs => afterNs;
    public readonly ulong ManagedBytes => managedBytes;
    public readonly ulong SlowObject => slowObject;
    public readonly ulong SlowScript => slowScript;
    public readonly ulong SlowNs => slowNs;
    public readonly LogPhase SlowPhase => slowPhase;
    public readonly ulong HeapObject => heapObject;
    public readonly ulong HeapScript => heapScript;
    public readonly ulong HeapBytes => heapBytes;
    public readonly LogPhase HeapPhase => heapPhase;
    public readonly uint Bodies => bodies;
    public readonly uint Active => active;
    public readonly uint Suspended => suspended;
    public readonly uint Commands => commands;
    public readonly uint ContactEvents => events;
    public readonly uint MembershipChanges => membership;
    public readonly uint ScratchPeak => scratch;
}

[StructLayout(LayoutKind.Sequential)]
public readonly struct TickSample
{
    public readonly ulong Sequence, Generation, Tick;
    public readonly ulong PrepareNs, DispatchNs, CommitNs, CheckpointNs;
    public readonly ProfileMode Mode;
    public readonly TickStage FailedStage;
    public readonly uint Bindings, Rows, Changes;
    private readonly uint sparse;
    public readonly CallbackMetrics Callbacks;
    public bool Sparse => sparse != 0;
    public ulong TotalNs => PrepareNs + DispatchNs + CommitNs + CheckpointNs;
    public bool OverBudget => TotalNs > 8_333_333;

    internal TickSample(ulong sequence, ulong generation, ulong tick, ProfileMode mode, TickStage failed,
                        ulong prepare, ulong dispatch, ulong commit, ulong checkpoint, uint bindings,
                        uint rows, uint changes, bool sparse, in CallbackMetrics callbacks)
    {
        Sequence=sequence;
        Generation=generation;
        Tick=tick;
        Mode=mode;
        FailedStage=failed;
        PrepareNs=prepare;
        DispatchNs=dispatch;
        CommitNs=commit;
        CheckpointNs=checkpoint;
        Bindings=bindings;
        Rows=rows;
        Changes=changes;
        this.sparse=sparse ? 1u : 0u;
        Callbacks=callbacks;
    }
}

[StructLayout(LayoutKind.Sequential)]
public readonly struct ProfilePage
{
    public readonly ulong Next, Latest, Missed, Version;
    public readonly uint Count;
    public readonly ProfileMode Mode;
    public bool More => Next < Latest;
}

// A caller can keep a reusable window for a live graph. Count includes
// failed ticks. Missed in Status covers all earlier evictions and clears.
public readonly record struct ProfileWindow(ProfilePage Status, int Count);

public readonly record struct TickStatistics(int Count, int OverBudget, int Failed, double MeanNs,
    ulong MedianNs, ulong P95Ns, ulong P99Ns, ulong ManagedBytes, TickSample Worst)
{
    // Nearest ranks, including the first tick of play and partial failed
    // attempts. Ties for the maximum select the first sample.
    public static TickStatistics Calculate(ReadOnlySpan<TickSample> samples)
    {
        if (samples.IsEmpty) return default;
        if (samples.Length > Project.ProfileHistory) throw new ArgumentOutOfRangeException(nameof(samples));
        Span<ulong> durations = stackalloc ulong[samples.Length];
        int missed = 0, failed = 0, peak = 0;
        ulong bytes = 0;
        double total = 0;
        for (int i = 0; i < samples.Length; ++i)
        {
            ref readonly var tick = ref samples[i];
            durations[i] = tick.TotalNs;
            if (durations[i] > durations[peak]) peak = i;
            if (tick.OverBudget) ++missed;
            if (tick.FailedStage != TickStage.Complete) ++failed;
            bytes = checked(bytes + tick.Callbacks.ManagedBytes);
            total += durations[i];
        }
        durations.Sort();
        int n = samples.Length;
        return new(n,missed,failed,total/n,durations[(n-1)/2],durations[(n*95-1)/100],
                   durations[(n*99-1)/100],bytes,samples[peak]);
    }
}

public sealed unsafe partial class Project
{
    public const int MaxProfilePage = 128;
    public const int ProfileHistory = 2048;

    // Enabling capture allocates the ring once. The Scripts mode adds a
    // pair of clock and allocation reads around each individual callback.
    // Turning it off retains samples. Off plus clear releases the ring.
    public void SetProfile(Revision expected, ulong version, ProfileMode mode, bool clear = false)
    {
        lock (ScriptGate)
        {
            if (mode != ProfileMode.Off) _ = Stopwatch.GetTimestamp();
            Native.Check(Native.cosmic_set_profile(owner,expected,version,mode,clear ? 1u : 0u));
        }
    }

    // Start at zero, then pass the returned Next value. An empty span
    // reads just the cursor, profile mode and settings version.
    public ProfilePage ReadProfile(ulong after, Span<TickSample> destination)
    {
        if (destination.Length > MaxProfilePage)
            throw new ArgumentOutOfRangeException(nameof(destination));
        lock (ScriptGate) return ReadProfileLocked(after,destination);
    }

    private ProfilePage ReadProfileLocked(ulong after, Span<TickSample> destination)
    {
        fixed (TickSample* start = destination)
        {
            Native.Check(Native.cosmic_read_profile(owner,after,start,(uint)destination.Length,out var page));
            return page;
        }
    }

    // Copy up to the latest destination.Length samples in sequence order.
    // Hold one project lock for the entire snapshot so pages cannot race a
    // clear, another tick or a switch to a different scene.
    public ProfileWindow ReadRecentProfile(Span<TickSample> destination)
    {
        if (destination.Length > ProfileHistory)
            throw new ArgumentOutOfRangeException(nameof(destination));
        lock (ScriptGate)
        {
            var status = ReadProfileLocked(0,[]);
            int count = (int)Math.Min((ulong)destination.Length,status.Latest-status.Next);
            ulong after = status.Latest-(ulong)count;
            for (int i = 0; i < count; )
            {
                int size = Math.Min(MaxProfilePage,count-i);
                var chunk = ReadProfileLocked(after,destination.Slice(i,size));
                if (chunk.Count != size || chunk.Missed != 0 || chunk.Latest != status.Latest)
                    throw new InvalidOperationException("Inconsistent profile window");
                i += size;
                after = chunk.Next;
            }
            return new(status,count);
        }
    }
}

internal static unsafe partial class Native
{
    [LibraryImport(Library)]
    internal static partial int cosmic_set_profile(RuntimeHandle project, Revision stamp, ulong version,
                                                   ProfileMode mode, uint clear);
    [LibraryImport(Library)]
    internal static partial int cosmic_read_profile(RuntimeHandle project, ulong after, TickSample* entries,
                                                    uint capacity, out ProfilePage page);
}

internal readonly struct ScriptTimer
{
    private readonly long bytes;
    private readonly long start;

    public ScriptTimer()
    {
        bytes = GC.GetAllocatedBytesForCurrentThread();
        start = Stopwatch.GetTimestamp();
    }

    internal static ulong Elapsed(long start) =>
        (ulong)((Stopwatch.GetTimestamp() - start) * (1_000_000_000d / Stopwatch.Frequency));

    internal void Record(ref CallbackMetrics metrics, ulong id, ulong script, LogPhase phase)
    {
        ulong time = Elapsed(start);
        ulong size = (ulong)(GC.GetAllocatedBytesForCurrentThread() - bytes);
        if (time > metrics.slowNs || metrics.slowPhase == LogPhase.None)
        {
            metrics.slowNs = time;
            metrics.slowObject = id;
            metrics.slowScript = script;
            metrics.slowPhase = phase;
        }
        if (size > metrics.heapBytes)
        {
            metrics.heapBytes = size;
            metrics.heapObject = id;
            metrics.heapScript = script;
            metrics.heapPhase = phase;
        }
    }
}

internal sealed unsafe partial class Dispatcher
{
    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    private void ProfileTick(Native.Call* call)
    {
        if (call->Phase != 1 || call->ProfileMode is not (ProfileMode.Phases or ProfileMode.Scripts))
            throw new InvalidOperationException("Invalid profiling request");
        ref var metrics = ref *call->Metrics;
        metrics.flags = 1;
        var time = new FixedTime(call->Tick, call->Seconds, call->Delta);
        long bytes = GC.GetAllocatedBytesForCurrentThread();
        try
        {
            long start = Stopwatch.GetTimestamp();
            try { InvokeBehaviours(call,time); }
            finally { metrics.fixedNs = ScriptTimer.Elapsed(start); }

            if (scope.Physics is not { } physics)
            {
                if (ui!=null) ProfileUI(call);
                return;
            }
            metrics.commands = physics.Queued;
            start = Stopwatch.GetTimestamp();
            try { physics.Advance(call); }
            finally { metrics.physicsNs = ScriptTimer.Elapsed(start); }
            var frame = physics.Stats;
            metrics.flags |= 2;
            metrics.bodies = frame.Bodies;
            metrics.active = frame.Active;
            metrics.suspended = frame.Suspended;
            metrics.events = frame.ContactEvents;
            metrics.membership = frame.MembershipChanges;
            metrics.scratch = frame.ScratchPeak;

            start = Stopwatch.GetTimestamp();
            try { physics.Notify(call,scope,time); }
            finally { metrics.afterNs = ScriptTimer.Elapsed(start); }
            if (ui!=null) ProfileUI(call);
        }
        finally
        {
            long difference = GC.GetAllocatedBytesForCurrentThread() - bytes;
            metrics.managedBytes = (ulong)difference;
            if (measure) AllocatedBytes += difference;
        }
    }
}
