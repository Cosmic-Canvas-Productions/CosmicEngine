using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.Security.Cryptography;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

// Drive a real game through the same revisioned tools available to an
// author. No game classes are linked into this process.
internal static class MeridianChecks
{
    internal static async Task<string> Agent(string folder, string script, string host, string output, bool preview)
    {
        using var cancel = new CancellationTokenSource(TimeSpan.FromMinutes(6));
        var token = cancel.Token;
        Directory.CreateDirectory(output);
        List<string> args = [Path.GetFullPath(host), "--stdio",
                             "--scene", Path.GetFullPath(Path.Combine(folder, "Game.scene.json")),
                             "--library", Path.GetFullPath(Path.Combine(folder, "Game.library.json")),
                             "--scripts", Path.GetFullPath(script)];
        if (preview) args.AddRange(["--preview", "--preview-cache", Path.GetFullPath(Path.Combine(output, "Cache"))]);
        await using var client = await McpClient.CreateAsync(new StdioClientTransport(new()
        {
            Name = "Meridian", Command = "dotnet", Arguments = args.ToArray(),
            StandardErrorLines = Console.Error.WriteLine
        }), cancellationToken: token);
        async Task<CallToolResult> Send(string name, Dictionary<string, object?>? input = null) =>
            await client.CallToolAsync(name, input, cancellationToken: token);
        async Task<JsonElement> Call(string name, Dictionary<string, object?>? input = null)
        {
            var result = await Send(name, input);
            if (result.IsError == true) throw new Exception(name + " failed. " +
                string.Join(" ", result.Content.OfType<TextContentBlock>().Select(t => t.Text)));
            return result.StructuredContent!.Value;
        }
        static string Stamp(JsonElement state) => state.GetProperty("revision").GetString()!;
        string revision = Stamp(await Call("scene_status"));
        async Task Change(string name, Dictionary<string, object?>? input = null)
        {
            input ??= [];
            input.Add("revision", revision);
            revision = Stamp(await Call(name, input));
        }
        Task Step(int ticks, float x = 0, float y = 0) =>
            Change("play_step", new() { ["ticks"] = ticks, ["horizontal"] = x, ["vertical"] = y });
        async Task<JsonElement> Objects()
        {
            var page = await Call("scene_list", new() { ["limit"] = 128 });
            Check(Stamp(page.GetProperty("state")) == revision, "Mismatched game snapshot");
            return page.GetProperty("objects");
        }
        async Task<string> Image(string label, bool reused = false)
        {
            if (!preview) return string.Empty;
            var elapsed = System.Diagnostics.Stopwatch.StartNew();
            var result = await Send("scene_preview", new() { ["revision"] = revision });
            elapsed.Stop();
            var message = result.Content.OfType<TextContentBlock>().Single().Text;
            if (result.IsError == true) throw new Exception(message);
            Check(result.Meta?["cosmic/previewCacheHit"]?.GetValue<bool>() == reused, "Unexpected Meridian preview reuse");
            Console.WriteLine($"Meridian {label} preview reused={reused} {elapsed.Elapsed.TotalMilliseconds:F2} ms including stdio");
            Check(Stamp(JsonSerializer.Deserialize<JsonElement>(message)) == revision, "Wrong preview revision");
            byte[] png = result.Content.OfType<ImageContentBlock>().Single().DecodedData.ToArray();
            await File.WriteAllBytesAsync(Path.Combine(output, label + ".png"), png, token);
            return Convert.ToHexString(SHA256.HashData(png));
        }

        var edit = await Objects();
        var commands = await client.ListToolsAsync(cancellationToken: token);
        McpChecks.Inventory(commands.Select(t => t.Name), scripts: true, library: true, preview: preview);
        var actions = await Call("play_actions");
        var reset = actions.GetProperty("buttons").EnumerateArray().Single();
        Check(reset.GetProperty("id").GetInt32() == 1 && reset.GetProperty("name").GetString() == "Reset" &&
              reset.GetProperty("controls").Deserialize<string[]>()!.SequenceEqual(["Key.R","Mouse.Middle","Pad.North"]) &&
              actions.GetProperty("movement").GetArrayLength() == 4, "MCP lost Meridian's physical controls");
        var catalog = (await Call("scene_script_types")).GetProperty("scripts");
        Check(catalog.GetArrayLength() == 13 && edit.GetArrayLength() == 22, "Incomplete game or script catalog");
        var star = Find(edit, "Pole star").GetProperty("id").GetString();
        var maps = await Call("scene_asset_sources");
        var stats = maps.GetProperty("library");
        Check(stats.GetProperty("chartsBaked").GetInt32() == 13 &&
              stats.GetProperty("decodedImages").GetInt32() == 5 &&
              stats.GetProperty("warnings").GetInt32() == 0, "Unexpected game import");
        uint brass = maps.GetProperty("files").EnumerateArray().Single(
            f => f.GetProperty("path").GetString() == "Source/Spun.png").GetProperty("index").GetUInt32();
        var metals = (await Call("scene_source_users", new() { ["file"] = brass })).GetProperty("assets");
        Check(metals.GetArrayLength() == 3, "The three metals should share a finish");
        // Exactly one operation using the same edit revision can succeed.
        var race = await Task.WhenAll(Send("scene_reload_assets", new() { ["revision"] = revision }),
            Send("scene_select", new() { ["revision"] = revision, ["id"] = star }));
        Check(race.Count(r => r.IsError == true) == 1, "Stale edit raced through a library reload");
        revision = Stamp(race.Single(r => r.IsError != true).StructuredContent!.Value);
        Check(Stamp(await Call("scene_status")) == revision, "Unexpected revision after the edit race");

        // Detach and restore a real script before play, then drive it
        // through two play generations. A component must never leak its
        // mechanism into the next generation or the edit world.
        await Change("scene_scripts", new() { ["id"] = star, ["scripts"] = Array.Empty<string>() });
        Check(Find(await Objects(), "Pole star").GetProperty("scripts").GetArrayLength() == 0,
              "Did not detach the jewel");
        await Change("scene_scripts", new() { ["id"] = star, ["scripts"] = new[] { "4109" } });
        Check(Digest(await Objects()) == Digest(edit), "Reattaching a script moved the mechanism");
        var before = await Image("Locked");
        if (preview) Check(await Image("Repeat", true) == before, "Repeated preview lost the current image");
        string? solved = null;
        string? original = null;
        float spin = 0;
        for (int pass = 0; pass < 2; ++pass)
        {
            await Change("play_begin");
            Check(Digest(await Objects()) == Digest(edit), "Play inherited a prior drive");
            if (pass == 0)
            {
                await Step(60, 1, 1);
                var half = await Objects();
                Check(Near(half, "Solar dial", 0, 1) && Near(half, "Lunar dial", 0, .5f) &&
                      Near(half, "Key D", 14, .178f) && Near(half, "Key W", 14, .178f) &&
                      Near(half, "Key A", 14, .224f) && Near(half, "Pole star", 14, 0), "Missed turn or key input");
                await Step(60, 0, 1);
                await Step(24);
                Check(Near(await Objects(), "Western leaf", 12, 0), "Shutters opened before the detent seated");
                await Step(96);
                var opened = await Objects();
                Check(Near(opened, "Western leaf", 12, -.57f) && Near(opened, "Eastern leaf", 12, .57f) &&
                      Near(opened, "Pole star", 14, 0), "Jewel collided with the moving shutter");
                await Step(160);
            }
            else
            {
                // Both dials complete a full extra turn before release.
                await Step(420, 1, 1);
                await Step(60, 0, 1);
                await Step(280);
            }
            var unlocked = await Objects();
            Check(Near(unlocked, "Solar dial", 0, 1) && Near(unlocked, "Lunar dial", 0, 1) &&
                  Near(unlocked, "Key W", 14, .224f) && Near(unlocked, "Pole star", 14, .52f),
                  "Failed puzzle solution or stuck key");
            solved ??= Digest(unlocked);
            Check(solved == Digest(unlocked), "Extra turn changed the solved world");
            if (pass == 0)
            {
                spin = Find(unlocked, "Pole star").GetProperty("local")[1].GetSingle();
                original = await Image("Solved");
                if (preview) Check(original != before, "Solved preview stayed locked");
                foreach (var names in new[] { new[] { "reset" }, ["Reset", "Reset"], ["MoveUp"], ["Reset", "Bad"] })
                {
                    var invalid = await Send("play_step", new() { ["revision"] = revision, ["taps"] = names });
                    Check(invalid.IsError == true && Stamp(await Call("scene_status")) == revision &&
                          Digest(await Objects()) == solved, "Invalid action advanced play");
                }
                string stale = revision;
                await Change("play_step", new() { ["ticks"] = 4, ["taps"] = new[] { "Reset" } });
                Check(Digest(await Objects()) == Digest(edit), "Reset did not restore the mechanism");
                var repeat = await Send("play_step", new() { ["revision"] = stale, ["taps"] = new[] { "Reset" } });
                Check(repeat.IsError == true && Stamp(await Call("scene_status")) == revision, "Replayed stale input");
                await Step(60, 1, 1);
                await Step(60, 0, 1);
                await Step(280);
                Check(Digest(await Objects()) == solved, "The second solution after a tap diverged");
            }
            else
            {
                // A hold resets once, then allows a full turn while still held.
                await Change("play_step", new() { ["ticks"] = 61, ["held"] = new[] { "Reset" },
                    ["horizontal"] = 1, ["vertical"] = 1 });
                await Change("play_step", new() { ["ticks"] = 60, ["held"] = new[] { "Reset" }, ["vertical"] = 1 });
                await Step(280);
                Check(Digest(await Objects()) == solved, "A held action triggered multiple resets");
            }
            await Change("play_end");
            Check(Digest(await Objects()) == Digest(edit), "Play wrote back into the authored world");
        }
        // Edit the actual game's behaviour through its published schema.
        // A setting changes the next play. Authored transforms stay intact.
        var query = new Dictionary<string,object?> { ["id"] = star, ["script"] = "4109" };
        var info = await Call("scene_script_fields", query);
        var schema = info.GetProperty("schema");
        Check(schema.GetArrayLength() == 2 && schema[0].GetProperty("name").GetString() == "Height" &&
              schema[1].GetProperty("name").GetString() == "Reverse" &&
              info.GetProperty("values").GetArrayLength() == 0, "Invalid jewel defaults");
        await Change("scene_set_script_fields", new(query)
        {
            ["values"] = new object[] { new { field = 1, number = .98 }, new { field = 2, boolean = true } }
        });
        if (preview) Check(await Image("Settings", true) == before, "Jewel settings moved the edit pose");
        await Change("play_begin");
        await Step(60, 1, 1);
        await Step(60, 0, 1);
        await Step(280);
        var changed = await Objects();
        Check(Digest(changed) != solved && Near(changed,"Pole star",14,.98f) &&
              Math.Abs(spin) > .01f && Near(changed,"Pole star",1,-spin), "The two jewel overrides did not apply");
        if (preview) Check(await Image("Raised") != original, "The altered jewel was not visible");
        await Change("play_end");
        await Change("scene_undo");
        Check((await Call("scene_script_fields",query)).GetProperty("values").GetArrayLength() == 0 &&
              Digest(await Objects()) == Digest(edit), "Undo did not restore the authored jewel");
        if (preview)
        {
            Check(await Image("Stopped", true) == before, "Stop did not restore the authored image");
            await Change("scene_reload_assets");
            Check(await Image("Reloaded") == before, "Fresh player did not reproduce the original view");
        }
        Console.WriteLine($"MCP solved Meridian four times including tap and held resets. Tick 400 world={solved}, authored poses restored.");
        return solved!;
    }

    private static JsonElement Find(JsonElement objects, string name) =>
        objects.EnumerateArray().Single(item => item.GetProperty("name").GetString() == name);
    private static bool Near(JsonElement objects, string name, int coefficient, float target) =>
        Math.Abs(Find(objects, name).GetProperty("local")[coefficient].GetSingle() - target) < .00001f;

    internal static string Digest(JsonElement objects)
    {
        ulong hash = 14695981039346656037;
        foreach (var item in objects.EnumerateArray())
            foreach (var value in item.GetProperty("world").EnumerateArray())
                hash = unchecked((hash ^ BitConverter.SingleToUInt32Bits(value.GetSingle())) * 1099511628211);
        return hash.ToString("x16", System.Globalization.CultureInfo.InvariantCulture);
    }
}

