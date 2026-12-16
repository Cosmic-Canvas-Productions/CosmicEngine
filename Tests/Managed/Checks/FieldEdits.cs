using Cosmic;
using System.Diagnostics;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

internal static partial class FieldScale
{
    private const int Owners = 1024;
    private readonly record struct Mutation(double SubmitMs, long SubmitBytes, double UndoMs, double RedoMs, long HistoryBytes);
    private readonly record struct Residency(int Cycle, long PrivateBytes, long WorkingSet, int Handles);

    private static ScriptFieldEdit[] Selection(float gain)
    {
        var result = new ScriptFieldEdit[Owners];
        for (int i = 0; i < result.Length; ++i)
        {
            // Scatter edits over the entire scene, in reverse slot order.
            ulong id = (ulong)(Owners - 1 - i) * (Groups / Owners) * Nodes + 1;
            result[i] = new(id,2102,[new(2102,1,gain), ScriptField.Reference(2102,3,id + Nodes - 1)]);
        }
        return result;
    }

    private static Mutation Submit(Project game, ScriptFieldEdit[] changes)
    {
        long bytes = GC.GetAllocatedBytesForCurrentThread();
        var start = Stopwatch.GetTimestamp();
        game.SetScriptFieldsBatch(game.State.Revision, changes);
        var submit = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
        bytes = GC.GetAllocatedBytesForCurrentThread() - bytes;
        long before = GC.GetAllocatedBytesForCurrentThread();
        start = Stopwatch.GetTimestamp();
        game.Undo(game.State.Revision);
        var undo = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
        start = Stopwatch.GetTimestamp();
        game.Redo(game.State.Revision);
        var redo = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
        long history = GC.GetAllocatedBytesForCurrentThread() - before;
        return new(submit, bytes, undo, redo, history);
    }

    internal static void Edit(string output, int cycles)
    {
        if (cycles is < 128 or > 100000) throw new ArgumentOutOfRangeException(nameof(cycles));
        var root = Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(output))!).FullName;
        using var report = new FileStream(output, FileMode.CreateNew, FileAccess.Write);
        string file = Path.Combine(root, "scene-" + Guid.NewGuid().ToString("N") + ".json");
        var stream = new FileStream(file, FileMode.CreateNew, FileAccess.Write);
        try
        {
            using (stream) WriteScene(stream, Layout.Distinct);
            using var game = new Project(file, typeof(ScaleMarker).Assembly, true, 4);
            using var process = Process.GetCurrentProcess();
            var first = Selection(.25f);
            var second = Selection(.75f);
            var invalid = Selection(.125f);
            invalid[^1].Fields[1] = ScriptField.Reference(2102,3,ulong.MaxValue);
            // Compare equivalent final transforms. Individual commands
            // create a separate undo record for every object.
            double[] singles = new double[64];
            for (int i = -4; i < singles.Length; ++i)
            {
                var changes = (i & 1) == 0 ? first : second;
                long begin = Stopwatch.GetTimestamp();
                foreach (ref readonly var change in changes.AsSpan())
                    game.SetScriptFields(game.State.Revision, change.ObjectId, change.Script, change.Fields);
                if (i >= 0) singles[i] = Stopwatch.GetElapsedTime(begin).TotalMilliseconds;
            }
            for (int i = 0; i < 32; ++i) Submit(game, (i & 1) == 0 ? first : second);

            var trace = new Mutation[cycles];
            var usage = new List<Residency>();
            int failures = 0;
            for (int i = 0; i < trace.Length; ++i)
            {
                var changes = (i & 1) == 0 ? first : second;
                var before = game.State;
                trace[i] = Submit(game, changes);
                var state = game.State;
                Check(state.Revision.Edit == before.Revision.Edit + 3 && state.Revision.Generation == before.Revision.Generation,
                      "Batch consumed the wrong revision or rebuilt the scene");
                Check(trace[i].HistoryBytes == 0, "Undo or redo allocated on the managed thread");
                if ((i + 1) % 32 != 0 && i != trace.Length-1) continue;
                try { game.SetScriptFieldsBatch(state.Revision, invalid); }
                catch (InvalidOperationException e) when (e.Message.Contains("Missing script object reference")) { ++failures; }
                Check(game.State == state && game.GetScriptFields(changes[0].ObjectId,2102).SequenceEqual(changes[0].Fields),
                      "Invalid selection partially committed");
                process.Refresh();
                usage.Add(new(i + 1,process.PrivateMemorySize64,process.WorkingSet64,process.HandleCount));
            }
            Check(failures == usage.Count, "Wrong number of rejected edits");
            var final = cycles % 2 == 0 ? second : first;
            foreach (var change in final)
                Check(game.GetScriptFields(change.ObjectId,2102).SequenceEqual(change.Fields), "Missing field update");
            game.Play(game.State.Revision);
            for (int tick = 1; tick <= 256; ++tick)
            {
                var previous = game.ScriptAllocatedBytes;
                game.Advance(game.State.Revision, 1);
                var allocated = game.ScriptAllocatedBytes - previous;
                if (allocated != 0) Console.WriteLine($"Tick {tick} allocated {allocated} bytes");
            }
            float position = -256 * final[0].Fields[0].Number;
            foreach (var change in final)
                Check(game.Find(change.ObjectId).World.M41 == position, "Setting lost before play");
            Check(game.ScriptAllocatedBytes == 0, "Play allocated after editing");
            game.Stop(game.State.Revision);
            JsonSerializer.Serialize(report,new { Owners, Cycles = cycles, Singles = singles, Trace = trace, Usage = usage, Failures = failures });
            static double Percentile(IEnumerable<double> values, int n)
            {
                var sorted = values.Order().ToArray();
                return n == 50 ? Median(sorted) : sorted[(sorted.Length*n-1)/100];
            }
            var times = trace.Select(t => t.SubmitMs);
            Console.WriteLine(FormattableString.Invariant(
                $"{Owners} components per edit, {Groups*Nodes} transforms, {cycles} batches, {failures} rejected tails, individual median {Percentile(singles,50):F4} ms, batch median {Percentile(times,50):F4} ms, p99 {Percentile(times,99):F4} ms, max {times.Max():F4} ms"));
            Console.WriteLine(FormattableString.Invariant(
                $"Undo median {Percentile(trace.Select(t => t.UndoMs),50):F4} ms, redo median {Percentile(trace.Select(t => t.RedoMs),50):F4} ms, submit bytes per batch {trace.Average(t => t.SubmitBytes):F1}, managed history bytes total {trace.Sum(t => t.HistoryBytes)}, private peak sampled {usage.Max(u => u.PrivateBytes)/1048576.0:F2} MiB"));
        }
        finally { File.Delete(file); }
    }
}

