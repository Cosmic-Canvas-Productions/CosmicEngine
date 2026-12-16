using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.Diagnostics;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

// One real stdio server with its own disposable project. Exercise repeated
// imports while undo records reference an imported mesh, then replay the
// complete game in the accepted revision. No window, save or preview tools.
internal static class ImportSoak
{
    internal static async Task Run(string assets, string script, string tools, int cycles, string directory)
    {
        if (cycles is < 4 or > 100_000) throw new ArgumentOutOfRangeException(nameof(cycles));
        var root = Path.Combine(Path.GetFullPath(directory), "ImportSession-" + Guid.NewGuid().ToString("N"));
        var source = Path.Combine(root, "Source");
        Directory.CreateDirectory(source);
        foreach (var name in new[] { "Game.scene.json", "Game.library.json" })
            File.Copy(Path.Combine(assets, name), Path.Combine(root, name));
        foreach (var name in new[] { "Meridian.gltf", "Meridian.bin", "Celadon.png", "Ripple.png",
                                     "Spun.png", "Stars.png", "Walnut.png" })
            File.Copy(Path.Combine(assets, "Source", name), Path.Combine(source, name));
        Console.WriteLine("Exercising a private copy in " + root);
        var start = new ProcessStartInfo("dotnet")
        {
            WorkingDirectory = root, UseShellExecute = false, CreateNoWindow = true,
            RedirectStandardInput = true, RedirectStandardOutput = true,
            ArgumentList =
            {
                Path.GetFullPath(tools), "--stdio", "--scene", "Game.scene.json",
                "--library", "Game.library.json", "--scripts", Path.GetFullPath(script)
            }
        };
        using var output = new StreamWriter(new FileStream(Path.Combine(root, "Server.csv"),
                                                            FileMode.CreateNew, FileAccess.Write));
        await McpSoak.WithServer(start, TimeSpan.FromMinutes(5 + cycles / 150.0),
            (client,server,token) => Exercise(client,server,cycles,source,output,token));
    }

    private static async Task Exercise(McpClient client, Process server, int cycles, string source,
                                       StreamWriter output, CancellationToken token)
    {
        int calls = 0, changed = 0, rejected = 0;
        Task<CallToolResult> Send(string tool, Dictionary<string, object?> args)
        {
            ++calls;
            return client.CallToolAsync(tool, args, cancellationToken: token).AsTask();
        }
        async Task<JsonElement> Call(string tool, Dictionary<string, object?>? args = null)
        {
            var result = await Send(tool, args ?? new());
            if (result.IsError == true || result.StructuredContent == null)
                throw new InvalidOperationException($"Unexpected response to {tool} on call {calls}");
            return result.StructuredContent.Value;
        }

        string revision = (await Call("scene_status")).GetProperty("revision").GetString()!;
        void Accept(JsonElement state, int expected)
        {
            Check(state.GetProperty("objectCount").GetInt32() == expected, "Unexpected object count");
            revision = state.GetProperty("revision").GetString()!;
        }
        async Task Change(string tool, int count = 22, Dictionary<string, object?>? args = null)
        {
            args ??= [];
            args.Add("revision", revision);
            Accept(await Call(tool, args), count);
        }
        async Task<string> World()
        {
            var page = await Call("scene_list", new() { ["limit"] = 128 });
            Check(page.GetProperty("state").GetProperty("revision").GetString() == revision, "Lost session state");
            return MeridianChecks.Digest(page.GetProperty("objects"));
        }
        async Task<JsonElement> Library() => (await Call("scene_asset_sources")).GetProperty("library");
        string initial = (await Library()).GetProperty("digest").GetString()!;
        string? alternate = null;
        string world = await World();
        var texture = Path.Combine(source, "Walnut.png");
        byte[] first = await File.ReadAllBytesAsync(texture, token);
        byte[] second = await File.ReadAllBytesAsync(Path.Combine(source, "Stars.png"), token);
        bool applied = false;
        ulong lastId = 0;
        output.WriteLine("Cycle,Calls,Changed,Rejected,ReloadMs,ElapsedMs,PrivateBytes,WorkingSetBytes,PeakWorkingSet,Handles");
        var clock = Stopwatch.StartNew();
        for (int i = 1; i <= cycles; ++i)
        {
            var group = await Call("scene_create_batch", new() { ["revision"] = revision, ["objects"] = new object[]
            {
                new { name = "Temporary pivot" }, new { name = "Case", importedMesh = "1", parentIndex = 0 }
            }});
            Accept(group.GetProperty("state"), 24);
            string parent = group.GetProperty("ids")[0].GetString()!;
            ulong id = ulong.Parse(parent, System.Globalization.CultureInfo.InvariantCulture);
            Check(id > lastId, "A removed object ID was reused");
            lastId = id;
            await Change("scene_undo");
            if (i % 4 == 0)
            {
                await File.WriteAllBytesAsync(texture, new byte[] { 137, 80, 78 }, token);
                Check((await Send("scene_reload_assets", new() { ["revision"] = revision })).IsError == true &&
                      (await Call("scene_status")).GetProperty("revision").GetString() == revision &&
                      (await Library()).GetProperty("digest").GetString() == (applied ? alternate : initial),
                      "A failed import changed the accepted library");
                ++rejected;
            }
            bool next = i < cycles && i / 2 % 2 != 0;
            if (next != applied || i % 4 == 0) await File.WriteAllBytesAsync(texture, next ? second : first, token);
            var begin = Stopwatch.GetTimestamp();
            var requests = await Task.WhenAll(Send("scene_reload_assets", new() { ["revision"] = revision }),
                                              Send("scene_reload_assets", new() { ["revision"] = revision }));
            double ms = Stopwatch.GetElapsedTime(begin).TotalMilliseconds;
            Check(requests.Count(r => r.IsError == true) == 1, "Overlapping reloads advanced the same revision twice");
            Accept(requests.Single(r => r.IsError != true).StructuredContent!.Value, 22);
            var stats = await Library();
            var digest = stats.GetProperty("digest").GetString()!;
            if (next) alternate ??= digest;
            bool edit = next != applied;
            Check(digest == (next ? alternate : initial) && (next ? digest != initial : digest == initial) &&
                  stats.GetProperty("chartsBaked").GetInt32() == 0 && stats.GetProperty("reusedMeshes").GetInt32() == 13 &&
                  stats.GetProperty("reusedMaterials").GetInt32() == (edit ? 15 : 16) &&
                  stats.GetProperty("decodedImages").GetInt32() == (edit ? 1 : 0), "Incorrect incremental import");
            if (edit) ++changed;
            applied = next;
            await Change("play_begin");
            await Change("play_step", args: new() { ["ticks"] = 60, ["horizontal"] = 1, ["vertical"] = 1 });
            await Change("play_step", args: new() { ["ticks"] = 60, ["vertical"] = 1 });
            await Change("play_step", args: new() { ["ticks"] = 280 });
            Check(await World() == "3270c5628df2935d", "Unexpected solution at tick 400");
            await Change("play_end");
            Check(await World() == world, "A play session leaked into the authored scene");
            await Change("scene_redo", 24);
            await Change("scene_delete", args: new() { ["id"] = parent });
            server.Refresh();
            output.WriteLine(FormattableString.Invariant(
                $"{i},{calls},{changed},{rejected},{ms:F3},{clock.Elapsed.TotalMilliseconds:F3},{server.PrivateMemorySize64},{server.WorkingSet64},{server.PeakWorkingSet64},{server.HandleCount}"));
            if (i % 16 == 0) output.Flush();
        }
        Check(await World() == world && !applied, "Did not restore the authored inputs");
        Console.WriteLine($"{cycles} accepted and {cycles} conflicting reloads, {changed} texture changes, {rejected} corrupt inputs, {400L*cycles} ticks, {calls} calls");
    }
}

