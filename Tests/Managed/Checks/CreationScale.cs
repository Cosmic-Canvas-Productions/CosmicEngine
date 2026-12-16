using Cosmic;
using System.Diagnostics;
using System.Numerics;
using System.Security.Cryptography;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

// Compare equivalent authored data using the public C# API. Setup and
// validation (including byte-for-byte save comparison) are outside timing.
internal static class CreationScale
{
    private readonly record struct Sample(double TimeMs, long ThreadBytes, double UndoMs, double RedoMs);

    private static Sample Measure(string scene, string target, int count, NewObject[] additions, bool batch)
    {
        using var project = new Project(scene);
        ulong first = project.At((uint)count-1).Id+1;
        Check(project.State.Count == count && first > (1UL << 53), "Unexpected starting scene");
        var poses = new TransformChange[additions.Length];
        for (int i = 0; i < additions.Length; ++i)
            poses[i] = new(first+(uint)i, i == 0 ? 0 : first, additions[i].Local!.Value);

        long startBytes = GC.GetAllocatedBytesForCurrentThread();
        long start = Stopwatch.GetTimestamp();
        if (batch)
        {
            ulong created = project.CreateBatch(project.State.Revision, additions);
            Check(created == first, "Invalid creation ID");
        }
        else
        {
            for (int i = 0; i < additions.Length; ++i)
            {
                var item = additions[i];
                project.Create(project.State.Revision, item.Name, poses[i].Parent);
                var state = project.State;
                project.SetComponents(state.Revision, state.Selection, item.Mesh, item.Camera, item.Light);
                project.SetScripts(project.State.Revision, state.Selection, item.Scripts);
            }
            project.TransformBatch(project.State.Revision, poses);
            project.Select(project.State.Revision, first);
        }
        double elapsed = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
        long allocated = GC.GetAllocatedBytesForCurrentThread()-startBytes;
        double undo = 0, redo = 0;
        if (batch)
        {
            start = Stopwatch.GetTimestamp();
            project.Undo(project.State.Revision);
            undo = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            Check(project.State.Count == count && !project.State.CanUndo && project.State.CanRedo, "Partial undo");
            start = Stopwatch.GetTimestamp();
            project.Redo(project.State.Revision);
            redo = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
        }
        Check(project.State.Count == count+additions.Length && project.State.Selection == first, "Creation mismatch");
        for (int i = 0; i < additions.Length; ++i)
        {
            var item = project.Find(first+(ulong)i);
            var expected = additions[i];
            Check(item.Name == expected.Name && item.Parent == poses[i].Parent && item.Local == poses[i].Local &&
                  item.World == (i == 0 ? poses[0].Local : poses[i].Local*poses[0].Local) &&
                  item.Mesh?.Asset == 202 && item.Mesh.Materials.Single() == expected.Mesh!.Materials.Single() &&
                  item.Scripts.SequenceEqual(expected.Scripts!), "Wrong object, pose, binding or script order");
        }
        project.SaveNew(project.State.Revision, target);
        return new(elapsed, allocated, undo, redo);
    }

    private static void Pair(string root, int count, int size, int run)
    {
        string prefix = Path.Combine(root, Guid.NewGuid().ToString("N"));
        string scene = prefix + ".json", one = prefix + "-one.json", group = prefix + "-group.json";
        var stream = new FileStream(scene, FileMode.CreateNew, FileAccess.Write);
        try
        {
            using (stream) DocumentScale.WriteScene(stream, count, bindings: true);
            var additions = new NewObject[size];
            for (int i = 0; i < size; ++i)
                additions[i] = new($"Part Ω {i}", ParentIndex: i == 0 ? null : 0,
                    Local: Matrix4x4.CreateTranslation(i+.25f, 1, -2),
                    Mesh: new(202, [i%2 == 0 ? 305UL : 306UL]), Scripts: [1002]);
            Sample Single() => Measure(scene, one, count, additions, false);
            Sample Batch() => Measure(scene, group, count, additions, true);
            bool groupFirst = (run & 1) == 0;
            var a = groupFirst ? Batch() : Single();
            var b = groupFirst ? Single() : Batch();
            var single = groupFirst ? b : a;
            var batch = groupFirst ? a : b;
            using var left = File.OpenRead(one);
            using var right = File.OpenRead(group);
            byte[] hash = SHA256.HashData(left);
            Check(hash.SequenceEqual(SHA256.HashData(right)), "Creation commands produced different saved content");
            if (run != 0)
                Console.WriteLine(JsonSerializer.Serialize(new
                {
                    Run = run, Count = count, Additions = size, GroupFirst = groupFirst,
                    SingleMs = single.TimeMs, BatchMs = batch.TimeMs, batch.UndoMs, batch.RedoMs,
                    SingleBytes = single.ThreadBytes, BatchBytes = batch.ThreadBytes, SHA256 = Convert.ToHexString(hash)
                }));
        }
        finally
        {
            File.Delete(scene);
            File.Delete(one);
            File.Delete(group);
        }
    }

    internal static void Run(string root, int run)
    {
        if (run < 1) throw new ArgumentOutOfRangeException(nameof(run));
        Pair(root, 64, 32, 0);
        Pair(root, 1024, 32, run);
        Pair(root, 8192, 256, run);
        Pair(root, 8192, 1024, run);
        Pair(root, 65536, 1024, run);
    }
}
