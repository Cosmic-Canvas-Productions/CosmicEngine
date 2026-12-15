using Cosmic;
using System.Diagnostics;
using System.Numerics;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

internal static partial class Scale
{
    private const int Groups = 8192, Nodes = 8, Warmup = 24, Samples = 240;

    private enum Layout { Grouped, OneLateParent, Layers, Reversed, Shuffled, Shared, SharedLate, SinglePivot }
    private sealed record TickTrace(string Layout, int Scripts, uint Workers, int FirstTick, double[] Milliseconds,
                                    int Gen0, int Gen1, int Gen2);

    private static void WriteScene(Stream stream, int stride, bool camera, Layout layout, int moving, string script = "1001")
    {
        using var writer = new Utf8JsonWriter(stream);
        int count = Groups * Nodes + (camera ? 1 : 0);
        writer.WriteStartObject();
        writer.WriteNumber("cosmicScene", 1);
        writer.WriteString("lastId", count.ToString());
        writer.WriteStartArray("objects");
        var order = Enumerable.Range(0, Groups * Nodes).ToArray();
        switch (layout)
        {
            case Layout.OneLateParent: (order[0], order[1]) = (order[1], order[0]); break;
            case Layout.Layers:
                for (int slot = 0; slot < order.Length; ++slot)
                    order[slot] = (slot % Groups) * Nodes + slot / Groups;
                break;
            case Layout.Reversed: Array.Reverse(order); break;
            case Layout.Shuffled: new Random(63027).Shuffle(order); break;
        }
        for (int slot = 0; slot < count; ++slot)
        {
            int i = layout == Layout.Shared ? (slot == 0 ? order.Length : slot - 1)
                                            : slot < order.Length ? order[slot] : slot;
            int part = i % Nodes;
            int parent = part == 0 ? 0 : i - part + 1;
            if (i < order.Length && part == 0)
            {
                if (layout is Layout.Shared or Layout.SharedLate) parent = count;
                if (layout == Layout.SinglePivot && i != 0) parent = 1;
            }
            writer.WriteStartObject();
            writer.WriteString("id", (i + 1).ToString());
            writer.WriteString("parent", parent.ToString());
            writer.WriteString("name", "Part");
            writer.WriteStartArray("local");
            for (int j = 0; j < 16; ++j) writer.WriteNumberValue(j == 12 ? part : j % 5 == 0 ? 1 : 0);
            writer.WriteEndArray();
            if (i == Groups * Nodes)
            {
                writer.WriteStartObject("camera");
                writer.WriteNumber("verticalFovRadians", 1.0);
                writer.WriteEndObject();
            }
            else if (part == 0 && (i / Nodes) % stride == 0 && i / Nodes / stride < moving)
            {
                writer.WriteStartArray("scripts");
                writer.WriteStringValue(script);
                writer.WriteEndArray();
            }
            writer.WriteEndObject();
        }
        writer.WriteEndArray();
        writer.WriteEndObject();
    }

    internal static void Run(string folder)
    {
        RunCase(folder, 1, false);
        // A single stationary camera should not disable parallel work in
        // all the independent animated hierarchies. Also interleave static groups.
        RunCase(folder, 1, true);
        RunCase(folder, 2, true);
    }

    internal static void Study(string folder, bool topology, string? traceFile)
    {
        List<TickTrace>? traces = traceFile == null ? null : [];
        if (topology)
        {
            RunCase(folder, 1, true, Layout.Grouped, Groups, traces);
            RunCase(folder, 1, true, Layout.Shared, Groups, traces);
            RunCase(folder, 1, true, Layout.SharedLate, Groups, traces);
            RunCase(folder, 1, true, Layout.SinglePivot, 1, traces);
            RunCase(folder, 1, true, Layout.Shuffled, Groups, traces);
        }
        else
        {
            foreach (var layout in new[] { Layout.Grouped, Layout.OneLateParent, Layout.Layers, Layout.Reversed, Layout.Shuffled })
                RunCase(folder, 1, true, layout, Groups, traces);
            RunCase(folder, 2, true, Layout.Grouped, Groups, traces);
            RunCase(folder, 2, true, Layout.Grouped, Groups / 2 - 1, traces);
        }
        // Keep file I/O and JSON initialization outside every timed region.
        if (traceFile != null)
        {
            using var output = new FileStream(traceFile, FileMode.CreateNew, FileAccess.Write);
            JsonSerializer.Serialize(output, traces);
        }
    }

    private static void RunCase(string folder, int stride, bool camera, Layout layout = Layout.Grouped,
                                int limit = Groups, List<TickTrace>? traces = null)
    {
        int moving = Math.Min(limit, Groups / stride);
        Console.WriteLine($"Layout {layout}, {moving} moving groups, camera {camera}");
        string file = Path.Combine(folder, "scale-" + Guid.NewGuid().ToString("N") + ".json");
        var stream = new FileStream(file, FileMode.CreateNew, FileAccess.Write);
        try
        {
            using (stream) WriteScene(stream, stride, camera, layout, moving);
            Measure(file, 1, stride, camera, moving, layout, traces);
            Measure(file, 4, stride, camera, moving, layout, traces);
        }
        finally { File.Delete(file); }
    }

    private static void Measure(string file, uint workers, int stride, bool camera, int moving, Layout layout,
                                List<TickTrace>? traces)
    {
        long start = Stopwatch.GetTimestamp();
        using var game = new Project(file, typeof(Orbit.Turntable).Assembly, true, workers);
        double load = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
        game.Play(game.State.Revision);
        game.Advance(game.State.Revision, Warmup);
        long callbacks = game.ScriptAllocatedBytes;
        var elapsed = new double[Samples];
        int gen0 = GC.CollectionCount(0), gen1 = GC.CollectionCount(1), gen2 = GC.CollectionCount(2);
        long managed = GC.GetAllocatedBytesForCurrentThread();
        for (int i = 0; i < Samples; ++i)
        {
            long before = Stopwatch.GetTimestamp();
            game.Advance(game.State.Revision, 1);
            elapsed[i] = Stopwatch.GetElapsedTime(before).TotalMilliseconds;
        }
        managed = GC.GetAllocatedBytesForCurrentThread() - managed;
        // These counters describe the entire measurement window, never an
        // individual tick. No counter reads are added to the hot loop.
        if (traces != null)
        {
            gen0 = GC.CollectionCount(0) - gen0;
            gen1 = GC.CollectionCount(1) - gen1;
            gen2 = GC.CollectionCount(2) - gen2;
            traces.Add(new(layout.ToString(), moving, workers, Warmup + 1, (double[])elapsed.Clone(), gen0, gen1, gen2));
        }
        callbacks = game.ScriptAllocatedBytes - callbacks;
        Check(game.State.Revision.Tick == Samples + Warmup && callbacks == 0 && managed == 0, "Incorrect scaled dispatch or allocation");
        var expected = Vector3.Transform(new Vector3(7, 0, 0), Matrix4x4.CreateRotationY((float)((Samples + Warmup) * Math.PI / 240)));
        for (int group = 0; group < Groups; ++group)
            Check(Vector3.Distance(game.Find((ulong)((group + 1) * Nodes)).World.Translation,
                  layout == Layout.SinglePivot || (group % stride == 0 && group / stride < moving)
                    ? expected : new Vector3(7, 0, 0)) < .00001f,
                  "Scaled hierarchy did not follow its managed component");
        if (camera) Check(game.Find(Groups * Nodes + 1).World == Matrix4x4.Identity, "Stationary camera moved");
        game.Stop(game.State.Revision);
        Array.Sort(elapsed);
        Console.WriteLine($"Scale: {moving} scripts, {game.State.Count} transforms, up to {workers} workers, {Samples} ticks, load {load:F2} ms, " +
                          $"median {elapsed[119]:F4} ms, p95 {elapsed[227]:F4} ms, p99 {elapsed[237]:F4} ms, " +
                          $"max {elapsed[^1]:F4} ms, {callbacks} managed callback bytes, {managed} total thread bytes");
    }
}
