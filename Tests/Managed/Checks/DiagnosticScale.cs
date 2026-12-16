using Cosmic;
using System.Diagnostics;
using System.Globalization;
using System.Runtime.CompilerServices;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

// One process runs these workloads serially. Vary only the number of log
// calls. Keep the component type, hierarchy and transform work identical.
[Script(2210)]
public sealed class TraceMover : Behaviour
{
    internal static int PerTick;
    private readonly int rate = PerTick;
    public override void FixedUpdate(ScriptContext item)
    {
        item.Local.M41 += 1;
        if ((item.ObjectId-1)/8 < (uint)rate)
            item.Log($"tick={item.Time.Tick} actor={item.ObjectId} x={item.Local.M41:F1}");
    }
}

internal static partial class Scale
{
    private sealed record WriteTrial(int PerTick, ulong Records, long CallbackBytes, long ThreadBytes,
                                     int Collections, double StartMs, double[] TickMs);
    private sealed record ReadTrial(int Limit, int Count, long ThreadBytes, int CallsPerSample, double[] CallUs);

    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    private static ReadTrial MeasureReader(Project project, ulong latest, int limit, int count)
    {
        const int repeats = 512;
        var samples = new double[128];
        Span<DiagnosticEntry> output = stackalloc DiagnosticEntry[limit];
        ulong cursor = latest-(ulong)count;
        _ = project.ReadDiagnostics(cursor,output);
        ulong sum = 0;
        long baseline = GC.GetAllocatedBytesForCurrentThread();
        for (int i=0; i<samples.Length; ++i)
        {
            long start = Stopwatch.GetTimestamp();
            for (int j=0; j<repeats; ++j)
            {
                var page = project.ReadDiagnostics(cursor,output);
                sum += page.Next + page.Count;
                if (page.Count > 0) sum += output[count-1].Sequence;
            }
            samples[i] = Stopwatch.GetElapsedTime(start).TotalMicroseconds/repeats;
        }
        long bytes = GC.GetAllocatedBytesForCurrentThread()-baseline;
        ulong expected = (latest+(uint)count+(count == 0 ? 0 : latest)) * (ulong)samples.Length * repeats;
        Check(sum == expected && bytes == 0, "Incorrect log read or allocated on the reader");
        return new(limit,count,bytes,repeats,samples);
    }

    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    private static WriteTrial MeasureWriter(string scene, int ticks, int rate, List<ReadTrial> readers)
    {
        TraceMover.PerTick = rate;
        using var game = new Project(scene,typeof(TraceMover).Assembly,true);
        long open = Stopwatch.GetTimestamp();
        game.Play(game.State.Revision);
        double start = Stopwatch.GetElapsedTime(open).TotalMilliseconds;
        game.Advance(game.State.Revision,Warmup);
        var samples = new double[ticks];
        long warm = game.ScriptAllocatedBytes;
        int gc = GC.CollectionCount(0);
        long baseline = GC.GetAllocatedBytesForCurrentThread();
        for (int i=0; i<ticks; ++i)
        {
            long before = Stopwatch.GetTimestamp();
            game.Advance(game.State.Revision,1);
            samples[i] = Stopwatch.GetElapsedTime(before).TotalMilliseconds;
        }
        long bytes = GC.GetAllocatedBytesForCurrentThread()-baseline;
        int collections = GC.CollectionCount(0)-gc;
        long managed = game.ScriptAllocatedBytes-warm;
        var state = game.State;
        ulong count = (ulong)(Warmup+ticks) * (uint)rate;
        Check(state.Revision.Tick == (ulong)(Warmup+ticks) && game.ReadDiagnostics(0,[]).Latest == count,
              "Incomplete logging run");
        Console.WriteLine($"{rate} records per tick, {count} total including warmup, {warm} warmup bytes, " +
                          $"{managed} callback bytes, {bytes} thread bytes and {collections} gen 0 collections");
        Check(managed == 0 && bytes == 0, "Allocated during logging");
        for (int i=0; i<Groups; ++i)
            Check(game.Find((ulong)((i+1)*Nodes)).World.M41 == ticks+Warmup+7, "Lost component movement");
        game.Stop(state.Revision);
        Check(game.Find(Groups*Nodes).World.M41 == 7, "Authored scene moved");
        if (rate == Groups)
        {
            Span<DiagnosticEntry> page = stackalloc DiagnosticEntry[32];
            var end = game.ReadDiagnostics(count-32,page);
            Check(end.Next == count && end.Count == 32 && !end.More, "Lost the last page");
            for (int i=0; i<32; ++i)
            {
                int id = (Groups-32+i)*Nodes+1;
                string message = string.Create(CultureInfo.InvariantCulture,
                    $"tick={Warmup+ticks} actor={id} x={Warmup+ticks}.0");
                Check(page[i].ObjectId == (uint)id && page[i].Message == message &&
                      page[i].Sequence == count-31+(uint)i, "Mixed log order or formatting");
            }
            foreach (var (limit,records) in new (int,int)[] { (0,0),(32,0),(1,1),(32,1),(16,16),(32,32) })
                readers.Add(MeasureReader(game,count,limit,records));
        }
        return new(rate,count,managed,bytes,collections,start,samples);
    }

    internal static void Logs(string output, int ticks, bool reverse)
    {
        if (ticks is < 1 or > 100000) throw new ArgumentOutOfRangeException(nameof(ticks));
        string scene = Path.GetFullPath(output)+".scene.json";
        List<WriteTrial> writes = [];
        List<ReadTrial> reads = [];
        int[] rates = [0,1,64,Groups];
        if (reverse) Array.Reverse(rates);
        using (var stream = new FileStream(scene,FileMode.CreateNew,FileAccess.Write))
            WriteScene(stream,1,false,Layout.Grouped,Groups,"2210");
        try
        {
            foreach (int rate in rates) writes.Add(MeasureWriter(scene,ticks,rate,reads));
            using var file = new FileStream(output,FileMode.CreateNew,FileAccess.Write);
            JsonSerializer.Serialize(file,new { Scripts=Groups, Transforms=Nodes*Groups, Warmup, Writes=writes, Reads=reads });
        }
        finally { File.Delete(scene); }
    }
}
