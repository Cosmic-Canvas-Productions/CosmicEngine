using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.Security.Cryptography;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

internal static class PreviewChecks
{
    internal static async Task Run(string path, string folder, string host, string creationExample)
    {
        string catalog = Path.Combine(folder, "Preview-source.assets.json");
        var scratch = Directory.CreateDirectory(Path.Combine(folder, "PreviewTemp"));
        File.Copy(Path.Combine(Path.GetDirectoryName(path)!, "Orbit.assets.json"), catalog, false);
        using var cancel = new CancellationTokenSource(TimeSpan.FromMinutes(4));
        var token = cancel.Token;
        await using var client = await McpClient.CreateAsync(new StdioClientTransport(new()
        {
            Name = "CosmicPreview", Command = "dotnet", StandardErrorLines = Console.Error.WriteLine,
            EnvironmentVariables = new Dictionary<string, string?> { ["TEMP"] = scratch.FullName, ["TMP"] = scratch.FullName },
            Arguments = [Path.GetFullPath(host), "--stdio", "--preview", "--preview-cache",
                         Path.GetFullPath(Path.Combine(folder, "Cache")), "--scene", Path.GetFullPath(path),
                         "--catalog", Path.GetFullPath(catalog), "--scripts", typeof(Orbit.Turntable).Assembly.Location]
        }), cancellationToken: token);
        var tools = await client.ListToolsAsync(cancellationToken: token);
        McpChecks.Inventory(tools.Select(tool => tool.Name), scripts: true, catalog: true, preview: true);
        async Task<CallToolResult> Send(string name, string? revision = null, int? ticks = null)
        {
            var args = new Dictionary<string, object?>();
            if (revision != null) args.Add("revision", revision);
            if (ticks != null) args.Add("ticks", ticks.Value);
            return await client.CallToolAsync(name, args, cancellationToken: token);
        }
        async Task<string> Stamp(string name = "scene_status", string? revision = null, int? ticks = null)
        {
            var result = await Send(name, revision, ticks);
            Check(result.IsError != true, $"Preview command failed: {name}");
            return result.StructuredContent!.Value.GetProperty("revision").GetString()!;
        }
        async Task<string> Render(string revision, string tick, string label, bool reused = false)
        {
            var result = await Send("scene_preview", revision);
            if (result.IsError == true) throw new Exception(string.Join(" ", result.Content.OfType<TextContentBlock>().Select(t => t.Text)));
            var info = JsonSerializer.Deserialize<JsonElement>(result.Content.OfType<TextContentBlock>().Single().Text);
            var image = result.Content.OfType<ImageContentBlock>().Single();
            Check(result.Meta?["cosmic/previewCacheHit"]?.GetValue<bool>() == reused, "Unexpected preview reuse " + label);
            Check(image.MimeType == "image/png" && info.GetProperty("revision").GetString() == revision &&
                  info.GetProperty("tick").GetString() == tick && await Stamp() == revision,
                  "Preview changed the scene, advanced play or lost its revision");
            Check(!scratch.EnumerateDirectories("Cosmic-*").Any(), "Preview left a staging directory");
            var bytes = image.DecodedData.ToArray();
            string filename = Path.Combine(folder, $"Preview-{label}.png");
            using (var stream = new FileStream(filename, FileMode.CreateNew, FileAccess.Write)) stream.Write(bytes);
            return Convert.ToHexString(SHA256.HashData(bytes));
        }

        string edit = await Stamp();
        // Keep the loaded catalog intact even when the file on disk breaks.
        File.WriteAllText(catalog, "{");
        Check((await Send("scene_reload_assets", edit)).IsError == true && await Stamp() == edit,
              "Malformed replacement was accepted");
        string initial = await Render(edit, "0", "Edit");
        string playing = await Stamp("play_begin", edit);
        Check((await Send("scene_preview", edit)).IsError == true, "Stale preview accepted");
        string stepped = await Stamp("play_step", playing, 60);
        string moving = await Render(stepped, "60", "Play");
        string restored = await Stamp("play_end", stepped);
        string repeated = await Render(restored, "0", "Restored", true);
        Check(initial != moving && initial == repeated, "Clock movement or edit-state restoration was lost");
        var setting = await client.CallToolAsync("scene_set_script_fields", new Dictionary<string, object?>
        {
            ["revision"] = restored, ["id"] = "1", ["script"] = "1001",
            ["values"] = new[] { new { field = 1, number = -1.5 } }
        }, cancellationToken: token);
        Check(setting.IsError != true, "Orbit refused to reverse the drive");
        string reverse = setting.StructuredContent!.Value.GetProperty("revision").GetString()!;
        Check(await Render(reverse, "0", "Rate", true) == initial, "Setting rate moved the edit pose");
        string backward = await Stamp("play_step", await Stamp("play_begin", reverse), 60);
        string retrograde = await Render(backward, "60", "Reverse");
        Check(retrograde != initial && retrograde != moving, "The rate field had no visible effect");
        string resetRate = await Stamp("scene_undo", await Stamp("play_end", backward));
        string forward = await Stamp("play_step", await Stamp("play_begin", resetRate), 60);
        Check(await Render(forward, "60", "RateUndo", true) == moving, "Undo failed to restore the drive");
        restored = await Stamp("play_end", forward);
        var group = await client.CallToolAsync("scene_create_batch", new Dictionary<string, object?>
        {
            ["revision"] = restored,
            ["objects"] = JsonSerializer.Deserialize<JsonElement>(File.ReadAllText(creationExample))
        }, cancellationToken: token);
        Check(group.IsError != true && group.StructuredContent != null, "Starter creation example failed");
        var state = group.StructuredContent!.Value.GetProperty("state");
        Check(state.GetProperty("objectCount").GetInt32() == 141, "Expected two meshes and a pivot");
        string created = state.GetProperty("revision").GetString()!;
        string extra = await Render(created, "0", "Group");
        string animated = await Stamp("play_begin", created);
        string tick60 = await Stamp("play_step", animated, 60);
        string displaced = await Render(tick60, "60", "GroupPlay");
        string stopped = await Stamp("play_end", tick60);
        string undone = await Stamp("scene_undo", stopped);
        string original = await Render(undone, "0", "GroupUndo");
        string redone = await Stamp("scene_redo", undone);
        string again = await Render(redone, "0", "GroupRedo", true);
        Check(extra != initial && displaced != moving && displaced != extra && original == initial && again == extra,
              "Grouped render, play, undo or redo lost the expected image");
        Console.WriteLine($"Preview PNGs matched after play and undo. Redo restored the extra moon. Edit={initial} group={extra}");
    }
}
