using Cosmic;
using System.Diagnostics;
using System.Numerics;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

internal static partial class FieldScale
{
    // Same 1,024 edits, same initial overrides, same final history. Measure
    // both the best case for replacement (all fields in caller memory) and
    // the cost of obtaining those fields from the authoritative document.
    private enum Strategy { Cached, Read, Patch }
    private readonly record struct Sample(int Pass, int Slot, Strategy Method, double SubmitMs,
                                          double UndoMs, double RedoMs, long SubmitBytes, long HistoryBytes);

    private static Sample MeasurePatch(Project game, int pass, int slot, Strategy method, ScriptFieldEdit[] full,
                                       ScriptFieldEdit[] merged, ScriptFieldPatch[] patches)
    {
        var before = game.State.Revision;
        long bytes = GC.GetAllocatedBytesForCurrentThread();
        long start = Stopwatch.GetTimestamp();
        switch (method)
        {
            case Strategy.Cached:
                game.SetScriptFieldsBatch(before,full);
                break;
            case Strategy.Read:
                for (int i = 0; i < full.Length; ++i)
                {
                    ref readonly var row = ref full[i];
                    var fields = game.GetScriptFields(row.ObjectId, row.Script);
                    fields[0] = row.Fields[0];
                    merged[i] = new(row.ObjectId,row.Script,fields);
                }
                game.SetScriptFieldsBatch(before,merged);
                break;
            case Strategy.Patch:
                game.PatchScriptFieldsBatch(before,patches);
                break;
        }
        double submit = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
        bytes = GC.GetAllocatedBytesForCurrentThread() - bytes;
        var after = game.State.Revision;
        Check(after.Generation == before.Generation && after.Edit == before.Edit + 1, "Patch revision mismatch");
        long history = GC.GetAllocatedBytesForCurrentThread();
        start = Stopwatch.GetTimestamp();
        game.Undo(after);
        double undo = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
        start = Stopwatch.GetTimestamp();
        game.Redo(game.State.Revision);
        double redo = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
        history = GC.GetAllocatedBytesForCurrentThread() - history;
        Check(history == 0, "Undo or redo allocated after a patch");
        // Verify all targets during warmup and at the end. Rotate another
        // four per trial to keep the untimed checks bounded.
        for (int i = 0; i < 4; ++i)
        {
            ref readonly var row = ref full[(pass*4+i) & (Owners-1)];
            Check(game.GetScriptFields(row.ObjectId,row.Script).SequenceEqual(row.Fields), "Overrides changed");
        }
        return new(pass,slot,method,submit,undo,redo,bytes,history);
    }

    internal static void Patch(string directory, int cycles)
    {
        if (cycles is < 24 or > 4096 || cycles % 6 != 0) throw new ArgumentOutOfRangeException(nameof(cycles));
        var root = Directory.CreateDirectory(directory).FullName;
        string path = Path.Combine(root,"Patch.scene.json");
        using (var stream = new FileStream(path,FileMode.CreateNew,FileAccess.Write)) WriteScene(stream,Layout.Distinct);
        using var game = new Project(path,typeof(ScaleMarker).Assembly,true,4);
        var full = Selection(.75f);
        var patches = new ScriptFieldPatch[Owners];
        var merged = new ScriptFieldEdit[Owners];
        for (int i = 0; i < Owners; ++i)
        {
            ref var row = ref full[i];
            row = row with { Fields = [row.Fields[0],new(2102,2,new Vector3(1,.5f,0)),row.Fields[1]] };
            patches[i] = new(row.ObjectId,row.Script,[row.Fields[0]]);
        }
        int[][] order = [[0,1,2],[2,1,0],[1,2,0],[0,2,1],[2,0,1],[1,0,2]];
        var trace = new Sample[cycles*3];
        for (int pass = -24; pass < cycles; ++pass)
        {
            for (int slot = 0; slot < 3; ++slot)
            {
                var method = (Strategy)order[(pass+24)%6][slot];
                var row = MeasurePatch(game,pass,slot,method,full,merged,patches);
                if (pass >= 0) trace[pass*3+slot] = row;
                if (pass == -1 || pass == cycles-1)
                    foreach (var target in full)
                        Check(game.GetScriptFields(target.ObjectId,target.Script).SequenceEqual(target.Fields),
                              "A patch changed the axis, reference or scalar");
                game.Undo(game.State.Revision);
                Check(!game.State.CanUndo && game.GetScriptFields(full[0].ObjectId,2102)[0].Number == .5f,
                      "Field history leaked across trials");
            }
        }
        game.PatchScriptFieldsBatch(game.State.Revision,patches);
        game.Play(game.State.Revision);
        game.Advance(game.State.Revision,256);
        foreach (var target in full)
            Check(game.Find(target.ObjectId).World.M41 == -192f, "Authored reference lost before play");
        Check(game.ScriptAllocatedBytes == 0, "Play allocated after patching");
        game.Stop(game.State.Revision);
        using var report = new FileStream(Path.Combine(root,"Timings.json"), FileMode.CreateNew,FileAccess.Write);
        JsonSerializer.Serialize(report,new { Objects=Groups*Nodes, Owners, Cycles=cycles,
                                             Methods=Enum.GetNames<Strategy>(), Trace=trace });
        foreach (var group in trace.GroupBy(s=>s.Method))
        {
            double[] times = group.Select(r=>r.SubmitMs).Order().ToArray();
            long sum = group.Sum(r=>r.SubmitBytes);
            Console.WriteLine(FormattableString.Invariant(
                $"{group.Key} x {times.Length}, median {Median(times):F4} ms, p99 {times[(times.Length*99-1)/100]:F4} ms, mean {sum/(double)times.Length:F1} managed bytes"));
        }
    }
}
