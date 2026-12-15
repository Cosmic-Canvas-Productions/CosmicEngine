using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.Diagnostics;
using System.Globalization;
using System.Security.Cryptography;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

// Exercise the extracted starter in one long-lived process. Only the test
// report may be written. The server has neither save nor preview enabled.
internal static class McpStress
{
    internal static async Task Run(string directory, int cycles, string report)
    {
        if (cycles is < 1 or > 100_000) throw new ArgumentOutOfRangeException(nameof(cycles));
        var root = Path.GetFullPath(directory);
        var game = Path.Combine(root, "Game");
        var scene = Path.Combine(game, "Observatory.scene.json");
        var hash = SHA256.HashData(File.ReadAllBytes(scene));
        var example = JsonSerializer.Deserialize<JsonElement>(File.ReadAllText(Path.Combine(root, "AddMoon.json")));
        var start = new ProcessStartInfo("dotnet")
        {
            WorkingDirectory = root, UseShellExecute = false, CreateNoWindow = true,
            RedirectStandardInput = true, RedirectStandardOutput = true,
            ArgumentList =
            {
                Path.Combine(root, "bin", "Cosmic.Tools", "release", "Cosmic.Tools.dll"),
                "--stdio", "--scene", scene, "--catalog", Path.Combine(game, "Orbit.assets.json"),
                "--scripts", Path.Combine(game, "bin", "Release", "net10.0", "Game.dll")
            }
        };
        using var output = new StreamWriter(new FileStream(report, FileMode.CreateNew, FileAccess.Write));
        using var server = Process.Start(start) ?? throw new InvalidOperationException("Failed to start the tool host");
        using var timeout = new CancellationTokenSource(TimeSpan.FromMinutes(10));
        try
        {
            var transport = new StreamClientTransport(server.StandardInput.BaseStream, server.StandardOutput.BaseStream);
            await using var client = await McpClient.CreateAsync(transport, cancellationToken: timeout.Token);
            await Exercise(client, server, cycles, example, output, timeout.Token);
        }
        finally
        {
            server.StandardInput.Close();
            if (!server.WaitForExit(10_000))
            {
                server.Kill();
                server.WaitForExit();
            }
        }
        Check(server.ExitCode == 0, "MCP server did not shut down cleanly");
        Check(SHA256.HashData(File.ReadAllBytes(scene)).SequenceEqual(hash), "The source scene changed");
    }

    private static async Task Exercise(McpClient client, Process server, int cycles, JsonElement example,
                                       StreamWriter output, CancellationToken token)
    {
        int calls = 0;
        Task<CallToolResult> Send(string tool, Dictionary<string, object?> args)
        {
            ++calls;
            return client.CallToolAsync(tool, args, cancellationToken: token).AsTask();
        }
        async Task<JsonElement> Call(string tool, Dictionary<string, object?> args)
        {
            var result = await Send(tool, args);
            if (result.IsError == true || result.StructuredContent == null)
                throw new InvalidOperationException($"Unexpected response to {tool}");
            return result.StructuredContent.Value;
        }
        static string Stamp(JsonElement state) => state.GetProperty("revision").GetString()!;
        static int Count(JsonElement state) => state.GetProperty("objectCount").GetInt32();

        var tools = await client.ListToolsAsync(cancellationToken: token);
        McpChecks.Inventory(tools.Select(tool => tool.Name), scripts: true, catalog: true);
        var state = await Call("scene_status", new());
        Check(Count(state) == 138 && !state.GetProperty("playing").GetBoolean(), "Expected the original starter scene");
        ulong previous = 0;
        var watch = Stopwatch.StartNew();
        output.WriteLine("Cycles,Calls,Stale,ElapsedMs,PrivateBytes,WorkingSetBytes,Handles");
        for (int i = 1; i <= cycles; ++i)
        {
            bool grouped = i % 2 == 0;
            string id, inspected;
            if (grouped)
            {
                var created = await Call("scene_create_batch", new() { ["revision"] = Stamp(state), ["objects"] = example });
                state = created.GetProperty("state");
                var ids = created.GetProperty("ids");
                id = ids[2].GetString()!;
                inspected = ids[0].GetString()!;
                Check(state.GetProperty("selection").GetString() == inspected &&
                      ulong.Parse(inspected, CultureInfo.InvariantCulture) > previous,
                      "Grouped creation lost selection or reused a child");
            }
            else
            {
                state = await Call("scene_create", new() { ["revision"] = Stamp(state), ["name"] = $"Check {i}" });
                id = inspected = state.GetProperty("selection").GetString()!;
            }
            var current = ulong.Parse(id, CultureInfo.InvariantCulture);
            Check(current > previous && Count(state) == (grouped ? 141 : 139), "Missing object or reused ID");
            previous = current;

            // Both callers observed the same revision. Exactly one mutation
            // may win, regardless of arrival or reply order.
            var revision = Stamp(state);
            Task<CallToolResult> Place(int x) => Send("scene_position", new()
                { ["revision"] = revision, ["id"] = id, ["x"] = x, ["y"] = 1, ["z"] = 0 });
            var responses = await Task.WhenAll(Place(1), Place(2));
            int winner = responses[0].IsError == true ? 1 : 0;
            var stale = responses[1-winner];
            Check(responses[winner].IsError != true && stale.IsError == true &&
                  stale.Content.OfType<TextContentBlock>().Any(t => t.Text?.Contains("Stale scene revision") == true),
                  "Concurrent edits did not produce one accepted and one stale request");
            state = responses[winner].StructuredContent!.Value;
            state = await Call("scene_scripts", new()
                { ["revision"] = Stamp(state), ["id"] = id, ["scripts"] = new[] { "1002" } });
            state = await Call("play_begin", new() { ["revision"] = Stamp(state) });
            state = await Call("play_step", new() { ["revision"] = Stamp(state), ["ticks"] = 60 });
            Check(state.GetProperty("tick").GetString() == "60", "Wrong play tick");

            async Task CheckPose(float height)
            {
                var page = await Call("scene_get", new() { ["id"] = inspected });
                var obj = page.GetProperty("objects")[0];
                var pose = obj.GetProperty("world");
                bool bound = grouped
                    ? obj.GetProperty("parent").GetString() == id &&
                      obj.GetProperty("components").GetProperty("mesh").GetProperty("materials")[0].GetString() == "304"
                    : obj.GetProperty("scripts")[0].GetString() == "1002";
                Check(Stamp(page.GetProperty("state")) == Stamp(state) && obj.GetProperty("id").GetString() == inspected &&
                      bound && Count(state) == (grouped ? 141 : 139) &&
                      pose[12].GetSingle() == winner+1 && pose[13].GetSingle() == height, "Unexpected script pose");
            }
            await CheckPose(1.25f);
            state = await Call("play_end", new() { ["revision"] = Stamp(state) });
            await CheckPose(1f);
            state = await Call("scene_delete", new() { ["revision"] = Stamp(state), ["id"] = id });
            Check(Count(state) == 138, "Delete failed");
            state = await Call("scene_undo", new() { ["revision"] = Stamp(state) });
            await CheckPose(1f);
            state = await Call("scene_redo", new() { ["revision"] = Stamp(state) });
            Check(Count(state) == 138 && state.GetProperty("selection").GetString() == "0",
                  "Redo failed to restore the baseline");

            if (i % 64 == 0 || i == cycles)
            {
                state = await Call("scene_reload_assets", new() { ["revision"] = Stamp(state) });
                Check(state.GetProperty("assetCount").GetInt32() == 16, "Lost catalog");
                server.Refresh();
                output.WriteLine(FormattableString.Invariant(
                    $"{i},{calls},{i},{watch.Elapsed.TotalMilliseconds:F3},{server.PrivateMemorySize64},{server.WorkingSet64},{server.HandleCount}"));
                output.Flush();
            }
        }
        Console.WriteLine($"{cycles} cycles, {cycles/2} hierarchies, {calls} calls, {cycles} stale edits, {cycles*60} fixed ticks, 138 final objects");
    }
}
