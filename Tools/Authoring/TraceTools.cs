using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.Buffers;
using System.ComponentModel;
using System.Globalization;
using System.Runtime.InteropServices;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Cosmic.Tools;

internal sealed record TraceCounter(string Kind, string Unit, string Count, ulong Last, string Failures);
internal sealed record TraceEvent(string Sequence, uint Thread, string Kind, string Unit, ulong AtNs,
    ulong DurationNs, ulong Value, string Frame, string Tick, string World, string Submission, bool Failed,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] string? Label = null);
internal sealed record EngineTrace(int Schema, string Session, string Version, bool Enabled, string Next,
    string Latest, string Missed, int Retained, int Capacity, TraceCounter[] Counters, TraceEvent[] Events);
internal sealed record TrackedMemory(ulong Bytes, ulong PeakBytes, ulong Blocks, ulong Allocations, ulong Failures);
internal sealed record CommandScratch(ulong LiveBytes, ulong PeakBytes, ulong ReservedBytes, ulong LimitBytes,
    ulong Requests, ulong Allocations, ulong Failures);
internal sealed record StreamingMemory(ulong ActiveBytes, ulong PeakBytes, ulong LimitBytes);
internal sealed record DeviceMemory(string Submission, string World, ulong AgeNs, ulong ActiveBytes,
    ulong ReservedBytes, ulong? LimitBytes, ulong? DriverLocalBytes, ulong? DriverBudgetBytes, ulong FrameLeases);
internal sealed record MemoryReport(string World, ulong Objects, TrackedMemory Runtime, CommandScratch Scratch,
    ulong HistoryBytes, ulong HistoryLimitBytes, ulong TraceBytes, ulong AssetPayloadBytes,
    StreamingMemory? Streaming, DeviceMemory? Gpu);
internal sealed record EngineTracePage(Snapshot State, string Version, string Next, string Tail, bool More,
    EngineTrace Capture, MemoryReport Memory);

internal sealed partial class SceneTools
{
    [StructLayout(LayoutKind.Sequential)]
    private readonly record struct NativeUsage(
        ulong World, ulong Objects, ulong Tracked, ulong TrackedPeak, ulong Blocks, ulong Allocations, ulong Failures,
        ulong Scratch, ulong ScratchPeak, ulong ScratchReserved, ulong ScratchLimit, ulong ScratchRequests,
        ulong ScratchAllocations, ulong ScratchFailures, ulong History, ulong HistoryLimit, ulong Trace,
        ulong AssetPayload, ulong StreamActive, ulong StreamPeak, ulong StreamLimit,
        ulong GpuSubmission, ulong GpuWorld, ulong GpuAgeNs, ulong GpuActive, ulong GpuReserved, ulong GpuLimit,
        ulong GpuLocal, ulong GpuBudget, ulong GpuReportsBudget, ulong FrameLeases)
    {
        internal MemoryReport Snapshot()=>new(World.ToString(CultureInfo.InvariantCulture),Objects,
            new(Tracked,TrackedPeak,Blocks,Allocations,Failures),
            new(Scratch,ScratchPeak,ScratchReserved,ScratchLimit,ScratchRequests,ScratchAllocations,ScratchFailures),
            History,HistoryLimit,Trace,AssetPayload,
            StreamLimit==0 ? null : new(StreamActive,StreamPeak,StreamLimit),
            GpuSubmission==0 ? null : new(GpuSubmission.ToString(CultureInfo.InvariantCulture),
                GpuWorld.ToString(CultureInfo.InvariantCulture),GpuAgeNs,GpuActive,GpuReserved,
                GpuLimit==0 ? null : GpuLimit,GpuReportsBudget==0 ? null : GpuLocal,
                GpuReportsBudget==0 ? null : GpuBudget,FrameLeases));
    }

    [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]
    [LibraryImport("CosmicNative")]
    private static partial int cosmic_read_memory(RuntimeHandle owner, uint size, out NativeUsage output);

    // Keep host diagnostics out of the public script contract. The native
    // side holds the owner gate only long enough to copy a bounded page.
    [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]
    [LibraryImport("CosmicNative")]
    private static unsafe partial int cosmic_read_telemetry(RuntimeHandle owner, ulong session, ulong after,
        uint limit, byte* output, uint capacity, out uint written);

    [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]
    [LibraryImport("CosmicNative")]
    private static partial int cosmic_set_telemetry(RuntimeHandle owner, ulong session, ulong version,
        uint enabled, uint clear);

    private (ulong Recorder, ulong Value) ParseTraceToken(string? token, string purpose)
    {
        string prefix=session+".trace.";
        if (token==null || token.Length>prefix.Length+40+purpose.Length ||
            !token.StartsWith(prefix,StringComparison.Ordinal))
            throw new McpException("Supply a current trace token");
        int split=token.IndexOf(purpose,prefix.Length,StringComparison.Ordinal);
        if (split<0) throw new McpException("Wrong trace token");
        ulong recorder=ReadCursor(token[..split],prefix);
        if (recorder==0) throw new McpException("Invalid trace session");
        return (recorder,ReadCursor(token,token[..(split+purpose.Length)]));
    }

    private unsafe EngineTracePage ReadEngineTracePage(ulong recorder, ulong after, int limit)
    {
        if (limit is <0 or >64) throw new McpException("Trace limit must be 0 to 64");
        // Maximum 64 events with a 63-byte escaped label and bounded counters.
        const int capacity=65536;
        byte[] buffer=ArrayPool<byte>.Shared.Rent(capacity);
        try
        {
            var (written,memory)=project.WithSceneHandle(handle=>
            {
                fixed (byte* bytes=buffer)
                {
                    Native.Check(cosmic_read_telemetry(handle,recorder,after,(uint)limit,bytes,capacity,out uint size));
                    Native.Check(cosmic_read_memory(handle,(uint)sizeof(NativeUsage),out var usage));
                    return (size,usage);
                }
            });
            var data=JsonSerializer.Deserialize<EngineTrace>(buffer.AsSpan(0,checked((int)written)),JsonSerializerOptions.Web);
            if (data?.Schema!=1) throw new InvalidOperationException("Unsupported trace schema");
            string prefix=session+".trace."+data.Session;
            return new(Describe(project.State),prefix+".mode."+data.Version,prefix+".seq."+data.Next,
                prefix+".seq."+data.Latest,data.Next!=data.Latest,data,memory.Snapshot());
        }
        finally { ArrayPool<byte>.Shared.Return(buffer,clearArray:true); }
    }

    [McpServerTool(Name="play_trace", ReadOnly=true, OpenWorld=false, UseStructuredContent=true)]
    [Description("Inspect engine counters, memory and up to 64 events without stepping. Limit 0 reads status and memory only. Memory reports scoped runtime allocations, command scratch, undo, trace, assets and the latest GPU submission with sample age. Categories overlap. Null means unavailable or uncapped. Omit cursor for oldest, use next to continue or tail to follow new events. Capture.missed counts skipped events including clears. CPU spans use atNs and durationNs. GPU and memory samples use ns or bytes. IDs are decimal strings, zero when unassociated. Give version to play_set_trace.")]
    public EngineTracePage ReadTrace(string? cursor=null, int limit=32) => Access(() =>
    {
        var (recorder,after)=cursor==null ? (0UL,0UL) : ParseTraceToken(cursor,".seq.");
        return ReadEngineTracePage(recorder,after,limit);
    });

    [McpServerTool(Name="play_set_trace", Destructive=true, OpenWorld=false, UseStructuredContent=true)]
    [Description("Change the shared engine trace with the exact version from play_trace. Stop preserves events. Clear discards the history for all readers. Lifetime counters and play state are unchanged. Independent of play_set_profiling. No files are written.")]
    public EngineTracePage SetTrace(string version, bool enabled, bool clear=false) => Mutate(() =>
    {
        var (recorder,expected)=ParseTraceToken(version,".mode.");
        Native.Check(project.WithSceneHandle(handle=>
            cosmic_set_telemetry(handle,recorder,expected,enabled ? 1u : 0u,clear ? 1u : 0u)));
        return ReadEngineTracePage(recorder,0,0);
    });

    // Keep Studio paging on the same origin and sequence as an MCP client.
    // The right edge is exclusive when moving backward from an existing page.
    internal EngineTracePage TraceWindow(string? version=null, ulong? before=null) => Access(() =>
    {
        var current=ReadEngineTracePage(0,0,0);
        if (version!=null && version!=current.Version) throw new McpException("Trace settings changed. Refresh first.");
        var (recorder,last)=ParseTraceToken(current.Tail,".seq.");
        ulong oldest=last-(ulong)current.Capture.Retained;
        ulong end=before.HasValue ? Math.Clamp(before.Value==0 ? 0UL : before.Value-1,oldest,last) : last;
        int length=(int)Math.Min(end-oldest,64UL);
        return ReadEngineTracePage(recorder,end-(ulong)length,length);
    });

    internal EngineTrace CopyStoppedTrace(string version)
    {
        // Release the scene gate between pages. Reject a clear, replacement
        // or restart during the copy before publishing anything to disk.
        var page=ReadTrace(limit:64);
        var first=page.Capture;
        if (first.Enabled || first.Retained==0 || page.Version!=version)
            throw new InvalidOperationException("Stop recording and refresh before saving.");
        var rows=new TraceEvent[first.Retained];
        int offset=0;
        for (;;)
        {
            if (page.Version!=version || page.Capture.Events.Length==0)
                throw new InvalidOperationException("The trace changed during export.");
            page.Capture.Events.CopyTo(rows,offset);
            offset+=page.Capture.Events.Length;
            if (!page.More) break;
            page=ReadTrace(page.Next,64);
        }
        if (offset!=rows.Length) throw new InvalidOperationException("Incomplete trace.");
        return first with { Next=first.Latest,Events=rows };
    }
}
