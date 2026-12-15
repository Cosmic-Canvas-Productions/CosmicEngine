using Cosmic;
using System.Diagnostics;
using System.Globalization;
using System.Numerics;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

// Optional large-scene check. Exercise the public project API used by the
// tools. The fixture is independent of Cosmic's own JSON writer.
internal static class DocumentScale
{
    private const int Objects = 262_144, GroupSize = 8, Changes = 1024;
    private static ulong Id(int index) => 9_007_199_254_740_993UL + (ulong)index;
    private static ulong Parent(int index) => index % GroupSize == 0 ? 0 : Id(index / GroupSize * GroupSize);

    private static Matrix4x4 Pose(int i)
    {
        var matrix = Matrix4x4.CreateFromYawPitchRoll(i * .05f, .013f * i, .029f * i);
        matrix.Translation = new(i * .287f, -i * .034f, i * .193f);
        return matrix;
    }

    private static bool Same(Matrix4x4 left, Matrix4x4 right) =>
        MemoryMarshal.AsBytes(new ReadOnlySpan<Matrix4x4>(in left)).SequenceEqual(
            MemoryMarshal.AsBytes(new ReadOnlySpan<Matrix4x4>(in right)));

    internal static void WriteScene(Stream output, int count = Objects, bool bindings = false)
    {
        using var writer = new Utf8JsonWriter(output);
        writer.WriteStartObject();
        writer.WriteNumber("cosmicScene", 1);
        writer.WriteString("lastId", Id(count - 1).ToString(CultureInfo.InvariantCulture));
        writer.WriteStartArray("objects");
        for (int i = 0; i < count; ++i)
        {
            writer.WriteStartObject();
            writer.WriteString("id", Id(i).ToString(CultureInfo.InvariantCulture));
            writer.WriteString("parent", Parent(i).ToString(CultureInfo.InvariantCulture));
            writer.WriteString("name", bindings ? "Observatory mechanism" : "Gear");
            if (bindings)
            {
                writer.WriteStartObject("mesh");
                writer.WriteString("asset", "202");
                writer.WriteStartArray("materials");
                writer.WriteStringValue(i%2 == 0 ? "305" : "306");
                writer.WriteEndArray();
                writer.WriteEndObject();
                writer.WriteStartArray("scripts");
                writer.WriteStringValue("1002");
                writer.WriteEndArray();
            }
            var pose = Pose(i);
            writer.WriteStartArray("local");
            foreach (float value in MemoryMarshal.Cast<Matrix4x4, float>(new ReadOnlySpan<Matrix4x4>(in pose)))
                writer.WriteNumberValue(value);
            writer.WriteEndArray();
            writer.WriteEndObject();
            if ((i + 1) % 1024 == 0) writer.Flush();
        }
        writer.WriteEndArray();
        writer.WriteEndObject();
    }

    private static void Reject(Project project, Action change, string message)
    {
        var state = project.State;
        try { change(); }
        catch (InvalidOperationException failure) when (failure.Message.Contains(message, StringComparison.Ordinal))
        {
            Check(state == project.State, "Rejected command changed the project");
            return;
        }
        throw new InvalidOperationException("Accepted an invalid operation: " + message);
    }

    private static long Peak()
    {
        using var process = Process.GetCurrentProcess();
        return process.PeakWorkingSet64;
    }

    private static void FileLimit(Project project, string prefix)
    {
        const int cap = 64 * 1024 * 1024;
        string almost = prefix + "-near.scene.json";
        string full = prefix + "-full.scene.json";
        string over = prefix + "-over.scene.json";
        try
        {
            // Extra bindings take the file within one line break per
            // object of the limit. The writer may drop whitespace only.
            var mesh = new MeshComponent(1, Enumerable.Repeat(ulong.MaxValue, 460).ToArray());
            for (int i = 0; i < Changes; ++i)
                project.SetComponents(project.State.Revision, Id(i), mesh, null, null);
            project.SaveNew(project.State.Revision, almost);
            long remaining = cap - new FileInfo(almost).Length;
            Check(remaining is >= 0 and < Objects, "Near-limit fixture is outside the expected size range");

            // Each extra quoted 20-digit ID plus comma takes 23 bytes.
            // Shorten the preceding ID if the remainder is less than
            // the minimum four bytes needed by one more material.
            var ids = new List<ulong>(mesh.Materials);
            while (remaining >= 23) { ids.Add(ulong.MaxValue); remaining -= 23; }
            if (remaining is > 0 and < 4)
            {
                ids[^1] = 10_000_000_000_000_000;
                remaining += 3;
            }
            if (remaining > 0)
            {
                ulong value = 1;
                for (int i = 4; i < remaining; ++i) value *= 10;
                ids.Add(value);
            }
            var boundary = new MeshComponent(1, ids.ToArray());
            project.SetComponents(project.State.Revision, Id(0), boundary, null, null);
            project.SaveNew(project.State.Revision, full);
            Check(new FileInfo(full).Length == cap, "Expected exactly 64 MiB");
            using (var loaded = new Project(full))
            {
                Check(loaded.State.Count == Objects && loaded.Find(Id(0)).Mesh!.Materials.SequenceEqual(ids) &&
                      loaded.Find(Id(Changes - 1)).Mesh!.Materials.SequenceEqual(mesh.Materials) &&
                      Same(loaded.At(Objects - 1).World, project.At(Objects - 1).World), "Boundary file changed data");
            }
            // One extra decimal digit, with no remaining whitespace.
            project.SetComponents(project.State.Revision, Id(0), boundary with { Asset = 10 }, null, null);
            Reject(project, () => project.SaveNew(project.State.Revision, over), "JSON exceeds file size limit");
            Check(!File.Exists(over) && project.Find(Id(0)).Mesh!.Asset == 10, "Oversize save leaked");
        }
        finally
        {
            File.Delete(almost);
            File.Delete(full);
            File.Delete(over);
        }
    }

    internal static void Run(string folder)
    {
        string prefix = Path.Combine(folder, "full-" + Guid.NewGuid().ToString("N"));
        string source = prefix + ".scene.json";
        string copy = prefix + "-copy.scene.json";
        var stream = new FileStream(source, FileMode.CreateNew, FileAccess.Write);
        try
        {
            using (stream) WriteScene(stream);
            long start = Stopwatch.GetTimestamp();
            using var project = new Project(source);
            var load = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            long loadPeak = Peak();
            Check(project.State.Count == Objects, "Wrong loaded count");
            Reject(project, () => project.Create(project.State.Revision, "Overflow"), "Scene is full");
            Reject(project, () => project.CreateBatch(project.State.Revision, [new("Overflow")]), "Scene is full");
            Reject(project, () => project.Duplicate(project.State.Revision, Id(0)), "Scene is full");

            var edits = new TransformChange[Changes];
            for (int i = 0; i < Changes; ++i)
            {
                var m = Pose(i * GroupSize);
                m.Translation += new Vector3(.1f, 2.45f, -7.917f);
                edits[i] = new(Id(i * GroupSize), 0, m);
            }
            start = Stopwatch.GetTimestamp();
            project.TransformBatch(project.State.Revision, edits);
            var edit = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            project.Undo(project.State.Revision);
            Check(Same(project.Find(Id(GroupSize)).Local, Pose(GroupSize)), "Undo changed pose");
            project.Redo(project.State.Revision);

            start = Stopwatch.GetTimestamp();
            project.SaveNew(project.State.Revision, copy);
            var save = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            long savePeak = Peak();
            start = Stopwatch.GetTimestamp();
            using var saved = new Project(copy);
            var reopen = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            long bothPeak = Peak();
            Check(saved.State.Count == Objects, "Lost records on disk");
            for (int i = 0; i < Objects; ++i)
            {
                var original = project.At((uint)i);
                var actual = saved.At((uint)i);
                var expected = i % GroupSize == 0 && i < Changes * GroupSize ? edits[i / GroupSize].Local : Pose(i);
                if (original.Id != Id(i) || original.Parent != Parent(i) || !Same(original.Local, expected) ||
                    !Same(original.Local, actual.Local) || !Same(original.World, actual.World) ||
                    actual.Name != "Gear" || actual.Id != Id(i) || actual.Parent != Parent(i))
                    throw new InvalidOperationException($"Mismatch at slot {i}");
            }
            using var input = File.OpenRead(source);
            using var output = File.OpenRead(copy);
            var report = new
            {
                Objects, Changes, LoadMs = load, EditMs = edit, SaveMs = save, ReopenMs = reopen,
                LoadPeakBytes = loadPeak, SavePeakBytes = savePeak, BothPeakBytes = bothPeak,
                InputBytes = input.Length, OutputBytes = output.Length,
                InputHash = Convert.ToHexString(SHA256.HashData(input)),
                OutputHash = Convert.ToHexString(SHA256.HashData(output))
            };
            FileLimit(project, prefix);
            Console.WriteLine(JsonSerializer.Serialize(report));
        }
        finally
        {
            File.Delete(source);
            File.Delete(copy);
        }
    }
}
