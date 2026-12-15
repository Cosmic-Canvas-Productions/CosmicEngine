using Cosmic;
using System.Diagnostics;
using System.Numerics;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

// One continuously running play world. Keep validation, I/O and data
// reduction outside the timed loop so an outlier is never filtered out.
internal static partial class Scale
{
    internal static void Soak(string folder, uint workers, int ticks)
    {
        if (workers is not (1 or 4)) throw new ArgumentOutOfRangeException(nameof(workers));
        if (ticks is < 240 or > 432000) throw new ArgumentOutOfRangeException(nameof(ticks));
        string report = Path.Combine(folder, $"ticks-{workers}.json");
        if (File.Exists(report)) throw new IOException("Choose a fresh output directory");
        string path = Path.Combine(folder, $"shuffled-{Guid.NewGuid():N}.json");
        var output = new FileStream(path, FileMode.CreateNew, FileAccess.Write);
        try
        {
            using (output) WriteScene(output, 1, true, Layout.Shuffled, Groups);
            using var game = new Project(path, typeof(Orbit.Turntable).Assembly, true, workers);
            var authored = PoseHash(game, Matrix4x4.Identity);
            // Exercise the same managed driver and script batch in a separate
            // play session. Retain its complete cold trace and counters too.
            game.Play(game.State.Revision);
            var startup = TimeTicks(game, 512);
            Check(game.State.Revision.Tick == 512, "Lost a startup tick");
            game.Stop(game.State.Revision);
            Check(!game.State.Playing, "Startup session did not stop");
            game.Play(game.State.Revision);
            game.Advance(game.State.Revision, Warmup);

            var measured = TimeTicks(game, ticks);
            var state = game.State;
            Check(state.Playing && state.Revision.Tick == (ulong)(Warmup + ticks), "Lost a fixed tick");
            double turns = state.Revision.Tick / 480.0 + measured.Displacement / 240.0;
            var played = PoseHash(game, Matrix4x4.CreateRotationY((float)(turns * Math.Tau)));
            game.Stop(state.Revision);
            Check(!game.State.Playing && PoseHash(game, Matrix4x4.Identity) == authored, "Play changed the edit world");
            using (var file = new FileStream(report, FileMode.CreateNew, FileAccess.Write))
                JsonSerializer.Serialize(file, new
                {
                    Workers = workers, Layout = Layout.Shuffled.ToString(), Scripts = Groups, Transforms = state.Count,
                    FirstTick = Warmup + 1, LastTick = state.Revision.Tick, Frequency = Stopwatch.Frequency,
                    measured.Total, measured.Elapsed, measured.ThreadBytes, measured.CallbackBytes,
                    measured.Gen0, measured.Gen1, measured.Gen2, Authored = authored, Played = played,
                    Startup = startup
                });
            Check(measured.ThreadBytes == 0 && measured.CallbackBytes == 0, "Managed allocation during continuous simulation");
            Console.WriteLine($"{ticks} measured ticks, {state.Count} poses checked in play and after stop, {workers} workers");
        }
        finally { File.Delete(path); }
    }

    private readonly record struct Trial(long Total, long[] Elapsed, int Displacement,
        long ThreadBytes, long CallbackBytes, int Gen0, int Gen1, int Gen2);

    // Keep serialization, verification and their initial runtime setup
    // out of the method that runs the continuous tick loop.
    private static Trial TimeTicks(Project game, int ticks)
    {
        var elapsed = new long[ticks];
        Array.Fill(elapsed, -1L);
        int displacement = 0;
        long callbacks = game.ScriptAllocatedBytes;
        int gen0 = GC.CollectionCount(0), gen1 = GC.CollectionCount(1), gen2 = GC.CollectionCount(2);
        long allocated = GC.GetAllocatedBytesForCurrentThread();
        long start = Stopwatch.GetTimestamp();
        for (int i = 0; i < ticks; ++i)
        {
            // Three holds in sequence. Reconstruct the expected angle
            // from the integer sum, independently of script state.
            int axis = i / 97 % 3 - 1;
            displacement += axis;
            long before = Stopwatch.GetTimestamp();
            game.Advance(game.State.Revision, 1, new Vector2(axis, 0));
            elapsed[i] = Stopwatch.GetTimestamp() - before;
        }
        long total = Stopwatch.GetTimestamp() - start;
        allocated = GC.GetAllocatedBytesForCurrentThread() - allocated;
        gen0 = GC.CollectionCount(0) - gen0;
        gen1 = GC.CollectionCount(1) - gen1;
        gen2 = GC.CollectionCount(2) - gen2;
        callbacks = game.ScriptAllocatedBytes - callbacks;
        return new(total, elapsed, displacement, allocated, callbacks, gen0, gen1, gen2);
    }

    private static string PoseHash(Project game, Matrix4x4 rotation)
    {
        Check(game.State.Count == Groups * Nodes + 1, "Wrong scene size");
        using var digest = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        Span<Matrix4x4> matrices = stackalloc Matrix4x4[2];
        for (int i = 0; i < Groups * Nodes; ++i)
        {
            int part = i % Nodes;
            var row = game.Find((ulong)i + 1);
            var local = part == 0 ? rotation : Matrix4x4.CreateTranslation(part, 0, 0);
            var world = part == 0 ? rotation : local * rotation;
            Check(row.Parent == (part == 0 ? 0UL : (ulong)(i - part + 1)) &&
                  (part == 0 ? row.Scripts is [1001] : row.Scripts.Length == 0) &&
                  row.Local == local && row.World == world, "Incorrect script, parent or pose");
            matrices[0] = row.Local;
            matrices[1] = row.World;
            digest.AppendData(MemoryMarshal.AsBytes(matrices));
        }
        var camera = game.Find(Groups * Nodes + 1);
        Check(camera.Camera != null && camera.Local == Matrix4x4.Identity && camera.World == Matrix4x4.Identity,
              "Stationary camera changed");
        matrices[0] = camera.Local;
        matrices[1] = camera.World;
        digest.AppendData(MemoryMarshal.AsBytes(matrices));
        return Convert.ToHexString(digest.GetHashAndReset());
    }
}
