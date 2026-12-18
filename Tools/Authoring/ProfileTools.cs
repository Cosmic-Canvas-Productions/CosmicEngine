using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.Buffers;
using System.ComponentModel;
using System.Text.Json;

namespace Cosmic.Tools;

internal sealed record CaptureSettings(Snapshot State, string Mode, string Version,
                                        string Latest, int Retained, int Capacity);
internal sealed record CallbackCost(string Id, string Script, string Phase, ulong Nanoseconds);
internal sealed record AllocationCost(string Id, string Script, string Phase, ulong Bytes);
internal sealed record SolverActivity(uint Bodies, uint Active, uint Suspended, uint Commands,
                                       uint ContactEvents, uint MembershipChanges, uint ScratchPeak);
internal sealed record DispatchCost(ulong FixedNs, ulong PhysicsNs, ulong AfterNs, ulong ManagedBytes,
                                    CallbackCost? Slowest, AllocationCost? Largest, SolverActivity? Solver);
internal sealed record TickCost(string Sequence, string Generation, string Tick, string Mode, string FailedStage,
                                ulong TotalNs, bool OverBudget, ulong PrepareNs, ulong DispatchNs, ulong CommitNs,
                                ulong CheckpointNs, uint Bindings, uint Rows, uint Changes, bool Sparse,
                                DispatchCost? Managed);
internal sealed record TimingHistory(CaptureSettings Capture, string Next, string Missed, bool More, TickCost[] Records);
internal sealed record TimingReport(CaptureSettings Capture, int Count, int OverBudget, int Failed,
                                     double MeanNs, ulong MedianNs, ulong P95Ns, ulong P99Ns, ulong ManagedBytes,
                                     TickCost? Worst);

internal sealed partial class SceneTools
{
    internal static ProfileMode ProfileChoice(string mode) => mode switch
    {
        "off" => ProfileMode.Off, "phases" => ProfileMode.Phases, "scripts" => ProfileMode.Scripts,
        _ => throw new ArgumentException("Expected off, phases or scripts")
    };

    private static string Label(ProfileMode mode) => mode switch
    {
        ProfileMode.Off => "off", ProfileMode.Phases => "phases", ProfileMode.Scripts => "scripts",
        _ => throw new InvalidOperationException("Unknown profile mode")
    };

    private static TickCost DescribeTick(in TickSample t)
    {
        ref readonly var m = ref t.Callbacks;
        DispatchCost? managed = m.Measured ? new(m.FixedNs,m.PhysicsNs,m.AfterNs,m.ManagedBytes,
            m.SlowPhase == LogPhase.None ? null :
                new(Number(m.SlowObject),Number(m.SlowScript),m.SlowPhase.ToString(),m.SlowNs),
            m.HeapPhase == LogPhase.None ? null :
                new(Number(m.HeapObject),Number(m.HeapScript),m.HeapPhase.ToString(),m.HeapBytes),
            !m.Simulated ? null : new(m.Bodies,m.Active,m.Suspended,m.Commands,m.ContactEvents,
                                       m.MembershipChanges,m.ScratchPeak)) : null;
        return new(Number(t.Sequence),Number(t.Generation),Number(t.Tick),Label(t.Mode),t.FailedStage.ToString(),
                   t.TotalNs,t.OverBudget,t.PrepareNs,t.DispatchNs,t.CommitNs,t.CheckpointNs,
                   t.Bindings,t.Rows,t.Changes,t.Sparse,managed);
    }

    private CaptureSettings DescribeCapture(ProfilePage page) =>
        new(Describe(project.State),Label(page.Mode),session+".profile."+Number(page.Version),
            session+".timing."+Number(page.Latest),checked((int)(page.Latest-page.Next)),Project.ProfileHistory);

    [McpServerTool(Name = "play_timing_summary", ReadOnly = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("Inspect fixed tick profiling settings and costs for the latest 1 to 2048 recorded attempts, including failed ticks and earlier plays. Omit limit to include every retained sample. Capture starts off. Use capture.version with play_set_profiling. Times are nanoseconds. Managed phases are inside dispatch. OverBudget counts samples above 1/120 s. Managed bytes cover the dispatch thread. Does not advance play.")]
    public TimingReport TimingSummary(int limit = Project.ProfileHistory) => Access(() =>
    {
        if (limit is < 1 or > Project.ProfileHistory) throw new McpException("Limit must be 1 to 2048");
        var data = ArrayPool<TickSample>.Shared.Rent(limit);
        try
        {
            var window = project.ReadRecentProfile(data.AsSpan(0,limit));
            return Summarize(window.Status,data.AsSpan(0,window.Count));
        }
        finally { ArrayPool<TickSample>.Shared.Return(data,clearArray:true); }
    });

    private TimingReport Summarize(ProfilePage status,Span<TickSample> samples)
    {
        var stats=TickStatistics.Calculate(samples);
        return new TimingReport(DescribeCapture(status),stats.Count,stats.OverBudget,stats.Failed,
            stats.MeanNs,stats.MedianNs,stats.P95Ns,stats.P99Ns,stats.ManagedBytes,
            stats.Count==0 ? null : DescribeTick(stats.Worst));
    }

    // Sample exactly the requested interval using a single native history snapshot.
    // Recording can overlap existing history, a concurrent clear or another Play.
    internal (TimingReport Report,long Missed,TickCost[] Rows) CaptureWindow(string cursor,bool includeRows) =>
        Access(() =>
        {
            ulong after=ReadCursor(cursor,session+".timing.");
            var data=ArrayPool<TickSample>.Shared.Rent(Project.ProfileHistory);
            try
            {
                var window=project.ReadRecentProfile(data.AsSpan(0,Project.ProfileHistory));
                ulong end=window.Status.Latest;
                int count=after>=end ? 0 : (int)Math.Min(end-after,(ulong)window.Count);
                long missed=after>=end ? 0 : checked((long)(end-after-(ulong)count));
                var retained=data.AsSpan(window.Count-count,count);
                TickCost[] rows=includeRows ? new TickCost[count] : [];
                for (int i=0;i<rows.Length;i++) rows[i]=DescribeTick(retained[i]);
                return (Summarize(window.Status,retained),missed,rows);
            }
            finally { ArrayPool<TickSample>.Shared.Return(data,clearArray:true); }
        });

    [McpServerTool(Name = "play_timings", ReadOnly = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("Read 1 to 32 recorded fixed tick attempts in sequence order. Omit cursor for the earliest retained records. Pass next unchanged to continue or capture.latest to read only future samples. Missed counts evicted or cleared samples. Records may span plays and modes. The four native durations sum to totalNs. Managed costs are included in dispatchNs. A failed stage may be partial.")]
    public TimingHistory Timings(string? cursor = null, int limit = 16) => Access(() =>
    {
        if (limit is < 1 or > 32) throw new McpException("Limit must be 1 to 32");
        string prefix = session+".timing.";
        ulong after = 0;
        if (cursor != null) after = ReadCursor(cursor,prefix);
        Span<TickSample> data = stackalloc TickSample[limit];
        var page = project.ReadProfile(after,data);
        var records = new TickCost[page.Count];
        for (int i = 0; i < records.Length; ++i) records[i] = DescribeTick(data[i]);
        var capture = DescribeCapture(project.ReadProfile(0,[]));
        return new TimingHistory(capture,prefix+Number(page.Next),Number(page.Missed),page.More,records);
    });

    // A settings version, independent of the advancing tick, makes mode
    // changes possible during real-time play. A stale UI and another client
    // cannot silently change each other's settings.
    [McpServerTool(Name = "play_set_profiling", Destructive = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("Set this session's fixed tick profiler. Supply capture.version from play_timing_summary and mode off, phases or scripts. Scripts adds clock and allocation reads around each callback to identify the slowest and largest allocator. Clear discards the timing history for all readers. Off preserves recorded data by default. Leaves scene state, undo and the play clock alone.")]
    public CaptureSettings SetProfiling(string version, string mode, bool clear = false) => Mutate(() =>
    {
        var expected = ReadCursor(version,session+".profile.");
        project.SetProfile(project.State.Revision,expected,ProfileChoice(mode),clear);
        return DescribeCapture(project.ReadProfile(0,[]));
    });

    internal CaptureSettings ConfigureProfile(ProfilePage displayed, ProfileMode mode, bool clear) =>
        SetProfiling(session+".profile."+Number(displayed.Version),Label(mode),clear);

    internal void WriteProfile(TextWriter stream,string? csv)
    {
        var summary=TimingSummary();
        stream.WriteLine("Cosmic profile " + JsonSerializer.Serialize(summary,JsonSerializerOptions.Web));
        if (csv==null || summary.Count==0) return;
        var samples=new TickSample[summary.Count];
        if (project.ReadRecentProfile(samples).Count!=samples.Length)
            throw new InvalidOperationException("The profile changed during export");
        new TickCapture(samples.AsSpan()).SaveNew(csv);
    }
}
