using Cosmic;
using System.Diagnostics;
using System.Globalization;
using System.Numerics;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

// One moving parent per group, six animated descendants and one stationary
// target. The five layouts produce identical transforms at every tick.
[Script(2102)]
public sealed class ScaleMarker : Behaviour
{
    [Expose(1)] public float Gain = .5f;
    [Expose(2)] public Vector3 Axis = new(1, .5f, 0);
    [Expose(3)] public ObjectReference Target;

    public override void FixedUpdate(ScriptContext item)
    {
        float distance = Target.IsSet ? item.WorldOf(Target).M43 : 2;
        float phase = (int)(item.Time.Tick & 255) - 128;
        var motion = Axis * (distance * Gain * phase);
        item.Local.M41 = motion.X;
        item.Local.M42 = motion.Y;
    }
}

internal static partial class FieldScale
{
    private enum Layout { Defaults, Values, Shared, Distinct, Peers }
    private const int Groups = 8192, Nodes = 8, Warmup = 48;
    // Match MeasureFields.ps1 for even counts as well as odd counts.
    private static double Median(double[] sorted) =>
        (sorted[(sorted.Length - 1) / 2] + sorted[sorted.Length / 2]) * .5;
    private sealed record Result(string Layout, int Workers, double OpenMs, double StartMs, long StartBytes,
                                 long CallbackBytes, long ThreadBytes, int[] Collections, double[] TickMs);

    private static void WriteScene(Stream stream, Layout layout)
    {
        using var writer = new Utf8JsonWriter(stream);
        static string Id(int i) => i.ToString(CultureInfo.InvariantCulture);
        void BeginField(int id, string type)
        {
            writer.WriteStartObject();
            writer.WriteString("script", "2102");
            writer.WriteNumber("id", id);
            writer.WriteString("type", type);
        }
        writer.WriteStartObject();
        writer.WriteNumber("cosmicScene", layout == Layout.Defaults ? 1 : 2);
        writer.WriteString("lastId", Id(Nodes * Groups));
        writer.WriteStartArray("objects");
        for (int group = 0; group < Groups; ++group)
        for (int slot = 0; slot < Nodes; ++slot)
        {
            int root = group * Nodes + 1;
            bool child = slot is > 0 and < Nodes - 1;
            writer.WriteStartObject();
            writer.WriteString("id", Id(root + slot));
            writer.WriteString("parent", Id(child ? root : 0));
            writer.WriteString("name", "Piece");
            writer.WriteStartArray("local");
            for (int j = 0; j < 16; ++j)
                writer.WriteNumberValue(j == 12 && child ? slot : j == 14 && !child ? 2 : j % 5 == 0 ? 1 : 0);
            writer.WriteEndArray();
            if (slot == 0)
            {
                writer.WriteStartArray("scripts");
                writer.WriteStringValue("2102");
                writer.WriteEndArray();
                if (layout != Layout.Defaults)
                {
                    writer.WriteStartArray("scriptFields");
                    BeginField(1, "float");
                    writer.WriteNumber("value", .5f);
                    writer.WriteEndObject();
                    BeginField(2, "vector3");
                    writer.WriteStartArray("value");
                    writer.WriteNumberValue(1);
                    writer.WriteNumberValue(.5f);
                    writer.WriteNumberValue(0);
                    writer.WriteEndArray();
                    writer.WriteEndObject();
                    if (layout != Layout.Values)
                    {
                        BeginField(3, "object");
                        int target = layout switch
                        {
                            Layout.Shared => Groups * Nodes,
                            Layout.Distinct => root + Nodes - 1,
                            Layout.Peers => (root + Nodes - 1) % (Groups * Nodes) + 1,
                            _ => throw new InvalidOperationException()
                        };
                        writer.WriteString("value", Id(target));
                        writer.WriteEndObject();
                    }
                    writer.WriteEndArray();
                }
            }
            writer.WriteEndObject();
        }
        writer.WriteEndArray();
        writer.WriteEndObject();
    }

    private static Result Measure(string path, Layout layout, int workers, int samples, ProfileMode profile)
    {
        long start = Stopwatch.GetTimestamp();
        using var game = new Project(path, typeof(ScaleMarker).Assembly, true, (uint)workers);
        double open = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
        if (profile != ProfileMode.Off) game.SetProfile(game.State.Revision,0,profile);
        long bytes = GC.GetAllocatedBytesForCurrentThread();
        start = Stopwatch.GetTimestamp();
        game.Play(game.State.Revision);
        double play = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
        bytes = GC.GetAllocatedBytesForCurrentThread() - bytes;
        game.Advance(game.State.Revision, Warmup);
        var ticks = new double[samples];
        long callbacks = game.ScriptAllocatedBytes;
        if (callbacks != 0)
            throw new InvalidOperationException($"{layout} with {workers} workers allocated {callbacks} callback bytes during {Warmup} warmup ticks");
        int[] collections = [GC.CollectionCount(0), GC.CollectionCount(1), GC.CollectionCount(2)];
        long thread = GC.GetAllocatedBytesForCurrentThread();
        for (int i = 0; i < samples; ++i)
        {
            start = Stopwatch.GetTimestamp();
            game.Advance(game.State.Revision, 1);
            ticks[i] = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
        }
        thread = GC.GetAllocatedBytesForCurrentThread() - thread;
        callbacks = game.ScriptAllocatedBytes - callbacks;
        for (int i = 0; i < collections.Length; ++i) collections[i] = GC.CollectionCount(i) - collections[i];
        ulong actual=game.State.Revision.Tick;
        if (actual!=(ulong)(Warmup+samples) || callbacks!=0 || thread!=0)
            throw new InvalidOperationException($"{layout} with {workers} workers reached tick {actual} of {Warmup+samples}, " +
                $"allocated {callbacks} callback bytes and {thread} thread bytes, collections {string.Join(",",collections)}");
        float x = ((Warmup + samples) & 255) - 128;
        for (int group = 0; group < Groups; ++group)
        {
            ulong anchor = (ulong)(group + 1) * Nodes;
            Check(game.Find(anchor - 1).World.Translation == new Vector3(x + 6, x * .5f, 2) &&
                  game.Find(anchor).World.Translation == new Vector3(0, 0, 2), "Wrong linked pose or changed static target");
        }
        if (profile != ProfileMode.Off)
        {
            ulong count = (ulong)(Warmup + samples);
            ulong after = count > Project.ProfileHistory ? count - Project.ProfileHistory : 0;
            var page = new TickSample[Project.MaxProfilePage];
            ulong prepare = 0, dispatch = 0, commit = 0, longest = 0;
            while (after < count)
            {
                var chunk = game.ReadProfile(after,page);
                Check(chunk.Count > 0 && chunk.Missed == 0 && chunk.Latest == count, "Missing tick records");
                for (int i = 0; i < chunk.Count; ++i)
                {
                    ref readonly var tick = ref page[i];
                    ref readonly var m = ref tick.Callbacks;
                    Check(tick.Tick == ++after && tick.Mode == profile && tick.FailedStage == TickStage.Complete &&
                          tick.Bindings == Groups && tick.Changes == Groups && m.Measured && !m.Simulated &&
                          m.ManagedBytes == 0 && m.HeapObject == 0 &&
                          (profile == ProfileMode.Phases ? m.SlowObject == 0 :
                           m.SlowPhase == LogPhase.FixedUpdate && m.SlowObject > 0 &&
                           (m.SlowObject-1)%Nodes == 0 && m.SlowScript == 2102),
                          "Mismatched timing sample");
                    prepare += tick.PrepareNs;
                    dispatch += tick.DispatchNs;
                    commit += tick.CommitNs;
                    longest = Math.Max(longest,m.SlowNs);
                }
            }
            Console.WriteLine($"Profile {profile} prepare={prepare} dispatch={dispatch} commit={commit} longest={longest}");
        }
        game.Stop(game.State.Revision);
        Check(game.Find(7).World.Translation == new Vector3(6,0,2), "Play changed authored data");
        var sorted = ticks.Order().ToArray();
        double P(int percentile) => sorted[(sorted.Length * percentile - 1) / 100];
        Console.WriteLine(FormattableString.Invariant(
            $"{layout,-9} {workers} workers, open {open:F2} ms, play {play:F2} ms {bytes} B, tick median {Median(sorted):F4} ms, p99 {P(99):F4} ms, max {sorted[^1]:F4} ms, over 120 Hz {ticks.Count(t => t > 1000.0/120)}/{ticks.Length}, callbacks {callbacks} B, thread {thread} B"));
        return new(layout.ToString(), workers, open, play, bytes, callbacks, thread, collections, ticks);
    }

    internal static void Run(string output, int samples, bool reverse, ProfileMode profile = ProfileMode.Off)
    {
        if (samples is < 1 or > 100000) throw new ArgumentOutOfRangeException(nameof(samples));
        string directory = Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(output))!).FullName;
        using var results = new FileStream(output, FileMode.CreateNew, FileAccess.Write);
        List<Result> rows = [];
        Console.WriteLine($"{Groups} scripts, {Nodes * Groups} transforms, {Warmup} warm-up ticks per run");
        var layouts = Enum.GetValues<Layout>();
        int[] limits = [1, 4];
        if (reverse) { Array.Reverse(layouts); Array.Reverse(limits); }
        foreach (var layout in layouts)
        {
            string path = Path.Combine(directory, "links-" + Guid.NewGuid().ToString("N") + ".json");
            var file = new FileStream(path, FileMode.CreateNew, FileAccess.Write);
            try
            {
                using (file) WriteScene(file, layout);
                foreach (int workers in limits) rows.Add(Measure(path, layout, workers, samples, profile));
            }
            finally { File.Delete(path); }
        }
        JsonSerializer.Serialize(results, rows);
    }
}

