using Cosmic;
using System.Diagnostics;
using System.Globalization;
using System.Runtime.CompilerServices;
using System.Runtime.Loader;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

// One project stays open. Each round creates and tears down its own
// scripts and gameplay world. Every tick crosses the real project API.
// Record all timings in memory and write the report after the last stop.
internal static partial class SwitchyardChecks
{
    private readonly record struct RoundStats(long Start, long StartBytes, long Stop, long StopBytes,
        long ThreadBytes, long CallbackBytes, int Gen0, int Gen1, int Gen2, long PrivateBytes, long ManagedBytes);

    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    private static RoundStats Cycle(Project game, ReadOnlySpan<TickInput> input, Span<long> elapsed,
                                    ulong original, ulong solved)
    {
        long first = GC.GetAllocatedBytesForCurrentThread();
        long t = Stopwatch.GetTimestamp();
        game.Play(game.State.Revision);
        long open = Stopwatch.GetTimestamp()-t;
        long cost = GC.GetAllocatedBytesForCurrentThread()-first;
        int g0 = GC.CollectionCount(0), g1 = GC.CollectionCount(1), g2 = GC.CollectionCount(2);
        long before = GC.GetAllocatedBytesForCurrentThread();
        for (int i=0;i<input.Length;++i)
        {
            ref readonly var tick = ref input[i];
            long then = Stopwatch.GetTimestamp();
            game.Advance(game.State.Revision,1,tick.Move,tick.Buttons);
            elapsed[i] = Stopwatch.GetTimestamp()-then;
        }
        long bytes = GC.GetAllocatedBytesForCurrentThread()-before;
        g0 = GC.CollectionCount(0)-g0;
        g1 = GC.CollectionCount(1)-g1;
        g2 = GC.CollectionCount(2)-g2;
        long callbacks = game.ScriptAllocatedBytes;
        var end = game.State.Revision;
        var status = game.Observe(end,1,5101);
        Check(end.Tick==(ulong)input.Length && game.WorldDigest(end)==solved &&
              status[0].Text=="Complete" && status[1].Integer==12 && status[7].Integer==4095,
              "Final poses or delivery ledger changed");
        before = GC.GetAllocatedBytesForCurrentThread();
        t = Stopwatch.GetTimestamp();
        game.Stop(end);
        long stop = Stopwatch.GetTimestamp()-t;
        long stopCost = GC.GetAllocatedBytesForCurrentThread()-before;
        Check(!game.State.Playing && game.WorldDigest(game.State.Revision)==original,
              "Stop retained game state");
        return new(open,cost,stop,stopCost,bytes,callbacks,g0,g1,g2,0,0);
    }

    internal static void Soak(string folder, string script, string playback, int rounds, string output)
    {
        if (rounds is < 1 or > 4096) throw new ArgumentOutOfRangeException(nameof(rounds));
        if (Path.Exists(output)) throw new IOException("Choose a new report filename");
        var scripts = AssemblyLoadContext.Default.LoadFromAssemblyPath(Path.GetFullPath(script));
        using var game = new Project(Path.Combine(folder,"Game.scene.json"),scripts,true,
            libraryFile:Path.Combine(folder,"Game.library.json"));
        var trace = InputReplay.Load(playback,game.Actions);
        Check(trace.Ticks==2160 && trace.Samples.SequenceEqual(Inputs(game.Actions,0)),
              "Use the standard dispatch solution");
        var baseline = game.WorldDigest(game.State.Revision);
        const int warm = 8;
        var samples = new long[(warm+rounds)*trace.Ticks];
        var cycles = new RoundStats[warm+rounds];
        Array.Fill(samples,-1L);
        using var process = Process.GetCurrentProcess();
        for (int i=0; i<cycles.Length; ++i)
        {
            var result = Cycle(game,trace.Samples,samples.AsSpan(i*trace.Ticks,trace.Ticks),baseline,trace.ExpectedWorld);
            if (i==warm-1 || (i>=warm && (i-warm+1)%32==0) || i==cycles.Length-1)
            {
                // Sample after collection, never in the measured interval.
                GC.Collect();
                GC.WaitForPendingFinalizers();
                GC.Collect();
                process.Refresh();
                result = result with { PrivateBytes=process.PrivateMemorySize64,ManagedBytes=GC.GetTotalMemory(false) };
            }
            cycles[i]=result;
        }
        Check(samples.All(ns=>ns>=0),"Missing dispatch timings");
        using (var stream = new FileStream(output,FileMode.CreateNew,FileAccess.Write))
            JsonSerializer.Serialize(stream,new
            {
                Warmup=warm, Rounds=rounds, Ticks=trace.Ticks, Objects=game.State.Count, Frequency=Stopwatch.Frequency,
                Edit=baseline.ToString("x16",CultureInfo.InvariantCulture),
                Solved=trace.ExpectedWorld.ToString("x16",CultureInfo.InvariantCulture), Cycles=cycles, Elapsed=samples
            });
        long calls=cycles.Sum(r=>r.ThreadBytes);
        long callbacks=cycles.Sum(r=>r.CallbackBytes);
        long peak=cycles.Max(r=>r.PrivateBytes);
        Console.WriteLine($"Switchyard {rounds} measured play sessions, {rounds*trace.Ticks} ticks, " +
            $"{calls} caller bytes, {callbacks} callback bytes including warmup, peak sampled private bytes {peak}");
        Check(calls==0 && callbacks==0, "Fixed updates allocated during the soak");
    }
}
