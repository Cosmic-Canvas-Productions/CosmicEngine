using Cosmic;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

internal static class McpChecks
{
    // Keep an independent contract for the capabilities of a server.
    // A total alone cannot identify a missing command or an unintentionally
    // enabled edit, and different flags can produce the same total.
    internal static void Inventory(IEnumerable<string> names, bool scripts = false, bool catalog = false,
                                   bool library = false, bool preview = false, bool copies = false, bool replay = false,
                                   bool observations = false, bool diagnostics = false, bool reload = false,
                                   bool checkpoints = false, bool write = false,
                                   bool gameState = false, bool levels = false, bool ui = false)
    {
        HashSet<string> expected = new(StringComparer.Ordinal)
        {
            "scene_set_bodies", "play_pools", "play_physics", "play_raycast", "play_query_shapes", "play_test_moves", "play_trace_capsule",
            "scene_physics_settings", "scene_set_physics_settings",
            "scene_environment", "scene_set_environment", "scene_set_light_profile",
            "scene_status", "scene_list", "scene_get", "scene_script_types", "scene_script_fields", "scene_review_scripts",
            "scene_asset_users", "scene_bounds", "scene_create", "scene_create_batch", "scene_group", "scene_duplicate", "scene_components",
            "scene_select", "scene_position", "scene_reparent", "scene_transform_batch", "scene_scripts", "scene_rename",
            "scene_delete", "scene_undo", "scene_redo", "play_begin", "play_step", "play_end"
        };
        if (catalog || library) expected.UnionWith(["scene_assets", "scene_reload_assets"]);
        if (library) expected.UnionWith(["scene_asset_sources", "scene_import_warnings",
                                         "scene_source_users", "scene_asset_details"]);
        if (scripts) expected.UnionWith(["scene_set_script_fields", "scene_set_script_fields_batch",
                                        "scene_patch_script_fields", "play_actions"]);
        if (preview) expected.Add("scene_preview");
        if (observations) expected.UnionWith(["play_observe", "play_observe_batch"]);
        // A reloadable server advertises the tool before a UI script is loaded.
        // A fixed assembly must actually define an IGameUI component.
        if (reload || ui) expected.Add("play_ui");
        if (diagnostics) expected.UnionWith(["play_logs", "play_timings", "play_timing_summary", "play_set_profiling",
                                            "play_trace", "play_set_trace"]);
        if (reload) expected.UnionWith(["scene_script_status","scene_reload_scripts","play_game_state"]);
        if (replay) expected.UnionWith(["play_inputs", "play_replay"]);
        if (copies) expected.UnionWith(["scene_save_copy", "play_load_level"]);
        if (checkpoints) expected.UnionWith(["checkpoint_status","checkpoint_restore"]);
        if (write) expected.Add("checkpoint_save");
        if (gameState) expected.Add("play_game_state");
        if (levels) expected.Add("play_levels");
        foreach (var name in names)
            Check(expected.Remove(name), $"Unexpected or duplicate MCP tool {name}");
        Check(expected.Count == 0, $"Missing MCP tools {string.Join(", ", expected.Order(StringComparer.Ordinal))}");
    }

    // Test the generated client configuration as written. In particular,
    // don't substitute a host DLL or a script from the source checkout.
    internal static async Task Starter(string path, bool created = false, string? rebuild = null)
    {
        var server = JsonSerializer.Deserialize<JsonElement>(File.ReadAllText(path))
            .GetProperty("mcpServers").GetProperty("cosmic");
        using var cancel = new CancellationTokenSource(TimeSpan.FromSeconds(rebuild == null ? 45 : 120));
        var token = cancel.Token;
        var args = server.GetProperty("args").EnumerateArray().Select(arg => arg.GetString()!).ToArray();
        await using var client = await McpClient.CreateAsync(new StdioClientTransport(new()
        {
            Name = "CosmicStarter", Command = server.GetProperty("command").GetString()!,
            Arguments = args, StandardErrorLines = Console.Error.WriteLine
        }), cancellationToken: token);
        bool scripts = args.Contains("--scripts");
        bool library = args.Contains("--library");
        bool preview = args.Contains("--preview"), copies = args.Contains("--save-directory");
        int cache = Array.IndexOf(args, "--preview-cache");
        Check(preview ? cache >= 0 && cache + 1 < args.Length && Path.IsPathFullyQualified(args[cache + 1]) :
                        cache == -1, "Incorrect preview cache configuration");
        int objectCount = created ? 18 : library ? 22 : 138;
        int componentCount = created ? 1 : library ? 13 : 3;
        var tools = await client.ListToolsAsync(cancellationToken: token);
        int replay = Array.IndexOf(args, "--replay");
        bool reload = args.Contains("--reload-scripts");
        bool diagnostics = args.Contains("--diagnostics");
        Check(rebuild == null || (reload && diagnostics),"New game is missing replacement or diagnostics");
        Inventory(tools.Select(tool => tool.Name), scripts, catalog: !library, library, preview, copies, replay >= 0,
                  observations: (created && scripts) || reload, diagnostics:diagnostics, reload:reload);
        async Task<JsonElement> Call(string name, Dictionary<string, object?>? arguments = null)
        {
            var result = await client.CallToolAsync(name, arguments, cancellationToken: token);
            Check(result.IsError != true && result.StructuredContent != null, $"Starter failed at {name}");
            return result.StructuredContent!.Value;
        }
        var state = await Call("scene_status");
        var types = (await Call("scene_script_types")).GetProperty("scripts");
        if (replay >= 0)
        {
            Check(scripts && library && !created && replay + 1 < args.Length &&
                  Path.IsPathFullyQualified(args[replay + 1]), "Missing packaged recording or script");
            var page = await Call("play_inputs", new() { ["offset"] = 400, ["limit"] = 1 });
            var step = page.GetProperty("steps").EnumerateArray().Single();
            Check(page.GetProperty("ticks").GetInt32() == 804 &&
                  page.GetProperty("expectedWorld").GetString() == "3270c5628df2935d" &&
                  page.GetProperty("next").GetInt32() == 404 && step.GetProperty("ticks").GetInt32() == 4 &&
                  step.GetProperty("taps").EnumerateArray().Single().GetString() == "Reset" &&
                  step.GetProperty("held").GetArrayLength() == 0 &&
                  (await Call("scene_status")).GetProperty("revision").GetString() ==
                      state.GetProperty("revision").GetString(), "The packaged Reset recording changed in transit");
            async Task<float> Height() => (await Call("scene_get",new() { ["id"] = "13" }))
                .GetProperty("objects")[0].GetProperty("local")[14].GetSingle();
            var start = await Call("play_begin",new() { ["revision"] = state.GetProperty("revision") });
            var first = await Call("play_replay",new() { ["revision"] = start.GetProperty("revision"), ["ticks"] = 400 });
            Check(first.GetProperty("remaining").GetInt32() == 404 && Math.Abs(await Height()-.52f) < .00001f,
                  "The jewel did not rise on the first solve");
            var reset = await Call("play_replay",new()
                { ["revision"] = first.GetProperty("state").GetProperty("revision"), ["ticks"] = 1 });
            Check(reset.GetProperty("remaining").GetInt32() == 403 && await Height() == 0,
                  "The jewel did not reset on tick 401");
            var finish = await Call("play_replay",new()
                { ["revision"] = reset.GetProperty("state").GetProperty("revision") });
            Check(finish.GetProperty("remaining").GetInt32() == 0 && finish.GetProperty("matched").GetBoolean() &&
                  finish.GetProperty("world").GetString() == "3270c5628df2935d" && Math.Abs(await Height()-.52f) < .00001f,
                  "The jewel did not rise again on the final solve");
            state = await Call("play_end",new() { ["revision"] = finish.GetProperty("state").GetProperty("revision") });
            Check(await Height() == 0, "Recording persisted a play pose in the authored game");
            Console.WriteLine("Starter replay verified the jewel at ticks 400, 401 and 804 and returned to edit");
        }
        if (scripts && library && !created)
        {
            var actions = await Call("play_actions");
            var button = actions.GetProperty("buttons").EnumerateArray().Single();
            bool alternate = args.Contains("--bindings");
            Check(button.GetProperty("name").GetString() == "Reset" &&
                  button.GetProperty("controls")[0].GetString() == (alternate ? "Key.Space" : "Key.R") &&
                  actions.GetProperty("movement")[0].GetProperty("controls")[0].GetString() ==
                      (alternate ? "Key.J" : "Key.A"), "The generated configuration lost the game controls");
        }
        Check(state.GetProperty("objectCount").GetInt32() == objectCount &&
              state.GetProperty("assetCount").GetInt32() == (library ? 29 : 16) &&
              types.GetArrayLength() == (scripts ? componentCount : 0), "Unexpected starter project");
        var group = await Call("scene_create_batch", new()
        {
            ["revision"] = state.GetProperty("revision"),
            ["objects"] = new object[] { new { name = "Moon", parentIndex = 1 }, new { name = "Pivot", parent = "1" } }
        });
        var ids = group.GetProperty("ids");
        var moon = await Call("scene_get", new() { ["id"] = ids[0] });
        Check(moon.GetProperty("objects")[0].GetProperty("parent").GetString() == ids[1].GetString(),
              "Starter misresolved the forward parent");
        state = await Call("scene_undo", new() { ["revision"] = group.GetProperty("state").GetProperty("revision") });
        Check(state.GetProperty("objectCount").GetInt32() == objectCount, "Starter undo left extra objects");
        if (created)
        {
            Check(library && copies && scripts, "Missing authoring capabilities");
            var item = (await Call("scene_list")).GetProperty("objects").EnumerateArray().Single(
                o => o.GetProperty("name").GetString() == "Solar dial");
            var id = item.GetProperty("id");
            state = await Call("scene_scripts", new() { ["revision"] = state.GetProperty("revision"),
                ["id"] = id, ["scripts"] = new[] { "1" } });
            var schema = await Call("scene_script_fields", new() { ["id"] = id, ["script"] = "1" });
            var field = schema.GetProperty("schema")[0];
            Check(field.GetProperty("name").GetString() == "Speed" && field.GetProperty("field").GetUInt32() == 1 &&
                  schema.GetProperty("values").GetArrayLength() == 0, "New project lacks the Speed setting");
            state = await Call("scene_set_script_fields", new() { ["revision"] = state.GetProperty("revision"),
                ["id"] = id, ["script"] = "1", ["values"] = new[] { new { field = 1, number = .75 } } });
            var save = await Call("scene_save_copy", new() { ["revision"] = state.GetProperty("revision") });
            var play = await Call("play_begin", new() { ["revision"] = state.GetProperty("revision") });
            var turned = await Call("play_step", new() { ["revision"] = play.GetProperty("revision"),
                                    ["ticks"] = 120, ["horizontal"] = 1, ["vertical"] = -.5 });
            var moved = (await Call("scene_get", new() { ["id"] = id })).GetProperty("objects")[0].GetProperty("local");
            var rest = item.GetProperty("local");
            Check(Math.Abs(moved[12].GetSingle() - rest[12].GetSingle() - .75) < .00001 &&
                  Math.Abs(moved[13].GetSingle() - rest[13].GetSingle() + .375) < .00001,
                  "The new script did not respond to input");
            var button = (await Call("play_actions")).GetProperty("buttons").EnumerateArray().Single();
            Check(button.GetProperty("name").GetString() == "Sprint", "Missing starter action");
            var sprint = await Call("play_step", new() { ["revision"] = turned.GetProperty("revision"),
                                    ["ticks"] = 60, ["horizontal"] = 1, ["held"] = new[] { "Sprint" } });
            async Task Watch(JsonElement snapshot, bool expected, double x)
            {
                var readings = await Call("play_observe", new() { ["revision"] = snapshot.GetProperty("revision"),
                    ["id"] = id, ["script"] = "1" });
                var data = readings.GetProperty("fields");
                Check(data.GetArrayLength()==2 && data[0].GetProperty("name").GetString()=="Sprinting" &&
                      data[0].GetProperty("value").GetProperty("boolean").GetBoolean()==expected &&
                      data[1].GetProperty("name").GetString()=="Position" &&
                      Math.Abs(data[1].GetProperty("value").GetProperty("vector")[0].GetSingle()-x)<.00004,
                      "Live movement disagreed with the observed input");
            }
            await Watch(sprint,true,rest[12].GetSingle()+1.5);
            string? changed = null;
            if (rebuild != null)
            {
                var previous = await Call("scene_script_status");
                string assembly = args[Array.IndexOf(args,"--scripts")+1];
                Check(Path.GetFullPath(Path.Combine(rebuild,"bin","Release","net10.0","Game.dll")) ==
                      Path.GetFullPath(assembly),"Wrong live build directory");
                var build = new System.Diagnostics.ProcessStartInfo("dotnet")
                {
                    WorkingDirectory=Path.GetFullPath(rebuild), UseShellExecute=false, CreateNoWindow=true,
                    ArgumentList = { "build","Game.csproj","--source",".","-c","Release","-m:1",
                                     "--disable-build-servers","-p:UseSharedCompilation=false" }
                };
                using var process = System.Diagnostics.Process.Start(build)!;
                await process.WaitForExitAsync(token);
                Check(process.ExitCode==0,"Could not rebuild a playing game");
                var candidate = await Call("scene_script_status");
                changed = candidate.GetProperty("onDisk").GetString();
                var digest = Convert.ToHexStringLower(System.Security.Cryptography.SHA256.HashData(File.ReadAllBytes(assembly)));
                Check(changed == digest && changed != candidate.GetProperty("active").GetString() &&
                      candidate.GetProperty("active").GetString() == previous.GetProperty("active").GetString(),
                      "Rebuild should leave play untouched until explicitly applied");
                await Watch(sprint,true,rest[12].GetSingle()+1.5);
            }
            var release = await Call("play_step", new() { ["revision"] = sprint.GetProperty("revision"),
                                    ["ticks"] = 60, ["horizontal"] = 1 });
            var result = (await Call("scene_get",new() { ["id"] = id })).GetProperty("objects")[0].GetProperty("local");
            Check(Math.Abs(result[12].GetSingle() - rest[12].GetSingle() - 1.875) < .00004, "Sprint stayed active after release");
            await Watch(release,false,result[12].GetSingle());
            state = await Call("play_end", new() { ["revision"] = release.GetProperty("revision") });
            if (changed != null)
            {
                var replacement = await Call("scene_reload_scripts",new() { ["revision"]=state.GetProperty("revision"),
                                                                            ["onDisk"]=changed });
                Check(replacement.GetProperty("changed").GetBoolean() &&
                      replacement.GetProperty("active").GetString()==changed,"Live rebuild was not applied");
                play = await Call("play_begin",new() { ["revision"]=replacement.GetProperty("state").GetProperty("revision") });
                sprint = await Call("play_step",new() { ["revision"]=play.GetProperty("revision"),
                    ["ticks"]=60, ["horizontal"]=1, ["held"]=new[]{"Sprint"} });
                await Watch(sprint,true,rest[12].GetSingle()+1.5);
                state = await Call("play_end",new() { ["revision"]=sprint.GetProperty("revision") });
                var notes = (await Call("play_logs")).GetProperty("records");
                Check(notes.GetArrayLength()==5 && notes[0].GetProperty("message").GetString()=="Move ready speed=0.75" &&
                      notes[3].GetProperty("message").GetString()=="Move ready speed=0.75",
                      "Rebuild lost authored speed or log continuity");
                Console.WriteLine("Rebuilt a running game. Sprint changed from 2x to 4x on the next play with the same settings.");
            }
            Console.WriteLine("Created and drove " + save.GetProperty("file").GetString());
        }
        if (scripts)
        {
            var play = await Call("play_begin", new() { ["revision"] = state.GetProperty("revision") });
            var step = await Call("play_step", new() { ["revision"] = play.GetProperty("revision"), ["ticks"] = 60 });
            var edit = await Call("play_end", new() { ["revision"] = step.GetProperty("revision") });
            Check(step.GetProperty("tick").GetString() == "60" && !edit.GetProperty("playing").GetBoolean() &&
                  edit.GetProperty("tick").GetString() == "0", "Starter play did not complete");
        }
        Console.WriteLine($"Starter client passed with {tools.Count} tools and {types.GetArrayLength()} script types");
    }

    // Edit a real rendered scene through the transport. Keep every matrix
    // unchanged, so only the material binding can explain the image change.
    internal static async Task<string> Author(string path, string folder, string host)
    {
        using var cancel = new CancellationTokenSource(TimeSpan.FromSeconds(45));
        var token = cancel.Token;
        var original = File.ReadAllBytes(path);
        await using var client = await McpClient.CreateAsync(new StdioClientTransport(new()
        {
            Name = "CosmicAuthor", Command = "dotnet", StandardErrorLines = Console.Error.WriteLine,
            Arguments = [Path.GetFullPath(host), "--stdio", "--preview", "--scene", Path.GetFullPath(path),
                         "--catalog", Path.GetFullPath(Path.Combine(Path.GetDirectoryName(path)!, "Orbit.assets.json")),
                         "--save-directory", Path.GetFullPath(folder)]
        }), cancellationToken: token);
        var tools = await client.ListToolsAsync(cancellationToken: token);
        Inventory(tools.Select(tool => tool.Name), catalog: true, preview: true, copies: true);
        async Task<JsonElement> Call(string name, Dictionary<string, object?> args)
        {
            var result = await client.CallToolAsync(name, args, cancellationToken: token);
            Check(result.IsError != true && result.StructuredContent != null, $"Missing result from {name}");
            return result.StructuredContent!.Value;
        }
        var assets = (await Call("scene_assets", new())).GetProperty("assets").EnumerateArray();
        string Material(string name) => assets.Single(asset => asset.GetProperty("kind").GetString() == "material" &&
            asset.GetProperty("name").GetString() == name).GetProperty("id").GetString()!;
        string lapis = Material("Lapis"), porcelain = Material("Porcelain");
        var users = await Call("scene_asset_users", new() { ["kind"] = "material", ["id"] = lapis });
        Check(users.GetProperty("objects").EnumerateArray().Any(id => id.GetString() == "18"), "Missing material user");
        var item = await Call("scene_get", new() { ["id"] = "18" });
        var data = item.GetProperty("objects")[0].GetProperty("components");
        var shape = data.GetProperty("mesh");
        Check(shape.GetProperty("asset").GetString() == "202" &&
              shape.GetProperty("materials")[0].GetString() == lapis, "Missing lapis sphere");
        var parts = new Dictionary<string, object?>
        {
            ["mesh"] = new { asset = shape.GetProperty("asset").GetString(), materials = new[] { porcelain } },
            ["light"] = data.GetProperty("light"), ["camera"] = data.GetProperty("camera")
        };
        var changed = await Call("scene_components", new()
        {
            ["revision"] = item.GetProperty("state").GetProperty("revision").GetString(),
            ["id"] = "18", ["components"] = parts
        });
        var copy = await Call("scene_save_copy", new() { ["revision"] = changed.GetProperty("revision").GetString() });
        var name = copy.GetProperty("file").GetString()!;
        Check(Path.GetFileName(name) == name && name.StartsWith("Cosmic-") && name.EndsWith(".scene.json"),
              "Unexpected saved path");
        var saved = Path.Combine(folder, name);
        using var reloaded = new Project(saved);
        Check(reloaded.Find(18).Mesh?.Materials[0] == 306 && original.SequenceEqual(File.ReadAllBytes(path)),
              "Material replacement was lost or original scene changed");
        return saved;
    }

    internal static async Task Run(string path, string folder, string host, bool saving, bool dedicated = false)
    {
        using var cancel = new CancellationTokenSource(TimeSpan.FromSeconds(45));
        var token = cancel.Token;
        var arguments = new List<string> { Path.GetFullPath(host) };
        if (!dedicated) arguments.Add("--stdio");
        arguments.AddRange(["--scene", Path.GetFullPath(path)]);
        if (saving)
        {
            arguments.AddRange(["--scripts", typeof(Orbit.Turntable).Assembly.Location,
                                "--catalog", Path.GetFullPath(Path.Combine(Path.GetDirectoryName(path)!, "Orbit.assets.json")),
                                "--save-directory", Path.GetFullPath(folder)]);
        }
        var original = File.ReadAllBytes(path);
        await using var client = await McpClient.CreateAsync(new StdioClientTransport(new()
        {
            Name = "CosmicChecks", Command = "dotnet", Arguments = arguments,
            StandardErrorLines = Console.Error.WriteLine
        }), cancellationToken: token);
        var tools = await client.ListToolsAsync(cancellationToken: token);
        Inventory(tools.Select(tool => tool.Name), scripts: saving, catalog: saving, copies: saving);

        async Task<CallToolResult> Send(string name, Dictionary<string, object?>? args = null) =>
            await client.CallToolAsync(name, args, cancellationToken: token);

        async Task<JsonElement> Call(string name, Dictionary<string, object?>? args = null)
        {
            var result = await Send(name, args);
            if (result.IsError == true || result.StructuredContent == null)
                throw new Exception($"Missing result from {name}: {string.Join(" ", result.Content.OfType<TextContentBlock>().Select(c => c.Text))}");
            return result.StructuredContent.Value;
        }

        static string Stamp(JsonElement state) => state.GetProperty("revision").GetString()!;
        string revision = Stamp(await Call("scene_status"));
        var page = await Call("scene_list", new() { ["limit"] = 2 });
        Check(page.GetProperty("objects").GetArrayLength() == 2, "Unbounded scene page");
        var empty = page.GetProperty("objects")[0].GetProperty("components");
        Check(empty.GetProperty("mesh").ValueKind == JsonValueKind.Null &&
              empty.GetProperty("camera").ValueKind == JsonValueKind.Null &&
              empty.GetProperty("light").ValueKind == JsonValueKind.Null, "Empty component fields were omitted");
        var scriptUsers = await Call("scene_asset_users", new() { ["kind"] = "script", ["id"] = "1002" });
        Check(scriptUsers.GetProperty("objects")[0].GetString() == "2" &&
              scriptUsers.GetProperty("next").GetUInt32() == 0, "Incorrect reference query");
        var catalogue = (await Call("scene_script_types")).GetProperty("scripts");
        Check(catalogue.GetArrayLength() == (saving ? 3 : 0), "Unexpected script catalogue");
        if (!saving)
        {
            var denied = await Send("play_begin", new() { ["revision"] = revision });
            Check(denied.IsError == true && !(await Call("scene_status")).GetProperty("playing").GetBoolean(),
                  "An unregistered script ran from the scene");
            Console.WriteLine("MCP read, no-save and no-trusted-assembly checks passed");
            return;
        }

        var assets = await Call("scene_assets", new() { ["offset"] = 1, ["limit"] = 1 });
        var sphere = assets.GetProperty("assets")[0];
        Check(assets.GetProperty("assets").GetArrayLength() == 1 &&
              assets.GetProperty("state").GetProperty("assetCount").GetUInt32() == 16 &&
              sphere.GetProperty("id").GetString() == "202" && sphere.GetProperty("kind").GetString() == "mesh" &&
              sphere.GetProperty("materialSlots").GetUInt32() == 1 &&
              sphere.GetProperty("source").GetString() == "gallery/globe", "Unexpected mesh catalog page");
        var reload = await Call("scene_reload_assets", new() { ["revision"] = revision });
        Check(Stamp(reload) != revision && (await Send("scene_reload_assets", new() { ["revision"] = revision })).IsError == true,
              "Catalog reload did not retire stale commands");
        revision = Stamp(reload);
        foreach (var list in new[] { new[] { "999" }, new[] { "301", "302" } })
        {
            var badBinding = await Send("scene_components", new()
            {
                ["revision"] = revision, ["id"] = "2",
                ["components"] = new { mesh = new { asset = "202", materials = list }, camera = (object?)null, light = (object?)null }
            });
            Check(badBinding.IsError == true && Stamp(await Call("scene_status")) == revision,
                  "Incorrect material binding changed scene");
        }
        Check(catalogue[0].GetProperty("id").GetString() == "1001" &&
              catalogue[1].GetProperty("name").GetString() == "Orbit.Float" &&
              catalogue[2].GetProperty("id").GetString() == "1003", "Incorrect script metadata");
        static object Edit(string id, string parent, float x) => new
        {
            id, parent, local = new float[] { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, 0, 0, 1 }
        };
        // The intermediate 1 -> 2 move is cyclical. A valid transaction
        // simultaneously unparents 2 and leaves 1 below it.
        foreach (var invalid in new[] { Edit("2", "1", 5), Edit("1", "0", 1), Edit("99", "0", 7) })
        {
            var rejected = await Send("scene_transform_batch", new()
            {
                ["revision"] = revision, ["changes"] = new[] { Edit("1", "2", 7), invalid }
            });
            Check(rejected.IsError == true && Stamp(await Call("scene_status")) == revision,
                  "Invalid batch left partial state");
        }
        revision = Stamp(await Call("scene_transform_batch", new()
        {
            ["revision"] = revision, ["changes"] = new[] { Edit("1", "2", 7), Edit("2", "0", 5) }
        }));
        Check((await Call("scene_get", new() { ["id"] = "1" })).GetProperty("objects")[0]
            .GetProperty("world")[12].GetSingle() == 12, "Valid batch did not apply");
        var restoredBatch = await Call("scene_undo", new() { ["revision"] = revision });
        Check(!restoredBatch.GetProperty("canUndo").GetBoolean(), "A batch created multiple undo actions");
        revision = Stamp(restoredBatch);
        var created = await Call("scene_create", new() { ["revision"] = revision, ["name"] = "Client object" });
        var id = created.GetProperty("selection").GetString()!;
        Check(id == "5", "Unexpected created ID");
        Check((await Send("scene_delete", new() { ["revision"] = revision, ["id"] = id })).IsError == true,
              "Stale edit reached a new world");
        revision = Stamp(created);
        const string label = "Light \u03a9";
        revision = Stamp(await Call("scene_rename", new() { ["revision"] = revision, ["id"] = id, ["name"] = label }));
        Check((await Send("scene_rename", new() { ["revision"] = revision, ["id"] = id,
            ["name"] = new string('\u03a9',513) })).IsError == true, "Unbounded UTF-8 name");
        Check((await Call("scene_get",new() { ["id"] = id })).GetProperty("objects")[0]
            .GetProperty("name").GetString() == label,"MCP lost Unicode in renamed object");
        revision = Stamp(await Call("scene_undo",new() { ["revision"] = revision }));
        Check((await Call("scene_get",new() { ["id"] = id })).GetProperty("objects")[0]
            .GetProperty("name").GetString() == "Client object","MCP rename undo failed");
        // Two callers raced the same revision. The returned state must
        // describe just one accepted edit even if the SDK runs them concurrently.
        var attempts = await Task.WhenAll(new[] { 1, 2 }.Select(x => Send("scene_position", new()
        {
            ["revision"] = revision, ["id"] = id, ["x"] = x, ["y"] = 3, ["z"] = 4
        })));
        Check(attempts.Count(r => r.IsError == true) == 1, "Conflicting MCP edits both succeeded");
        revision = Stamp(await Call("scene_status"));
        revision = Stamp(await Call("scene_reparent", new() { ["revision"] = revision, ["id"] = id, ["parent"] = "1" }));
        Check((await Send("scene_reparent", new() { ["revision"] = revision, ["id"] = "1", ["parent"] = id })).IsError == true,
              "MCP introduced a hierarchy cycle");
        revision = Stamp(await Call("scene_scripts", new() { ["revision"] = revision, ["id"] = id, ["scripts"] = new[] { "1002" } }));
        Check((await Send("scene_components", new()
        {
            ["revision"] = revision, ["id"] = id, ["components"] = new { camera = new { verticalFovRadians = 1.0 } }
        })).IsError == true, "Missing component keys silently removed data");
        static object Parts(float radius) => new
        {
            mesh = new { asset = "202", materials = new[] { "303" } },
            camera = new { verticalFovRadians = 0.9f },
            light = new { intensity = new[] { 40, 35, 20 }, range = 6, radius }
        };
        Check((await Send("scene_components", new()
        {
            ["revision"] = revision, ["id"] = id, ["components"] = Parts(20)
        })).IsError == true, "Invalid light was accepted");
        revision = Stamp(await Call("scene_components", new()
        {
            ["revision"] = revision, ["id"] = id, ["components"] = Parts(.1f)
        }));
        var components = (await Call("scene_get", new() { ["id"] = id })).GetProperty("objects")[0].GetProperty("components");
        Check(components.GetProperty("mesh").GetProperty("materials")[0].GetString() == "303" &&
              components.GetProperty("light").GetProperty("range").GetSingle() == 6, "Component output mismatch");
        revision = Stamp(await Call("scene_set_light_profile", new()
        {
            ["revision"] = revision, ["id"] = id, ["innerRadians"] = .2f, ["outerRadians"] = .45f, ["moving"] = true
        }));
        revision = Stamp(await Call("scene_components", new()
        {
            ["revision"] = revision, ["id"] = id, ["components"] = Parts(.2f)
        }));
        var spot = (await Call("scene_get",new() { ["id"] = id })).GetProperty("objects")[0]
            .GetProperty("components").GetProperty("light").GetProperty("profile");
        Check(spot.GetProperty("moving").GetBoolean() && spot.GetProperty("innerRadians").GetSingle()==.2f &&
              spot.GetProperty("outerRadians").GetSingle()==.45f,"Changing a component lost its spotlight profile");
        var env = await Call("scene_environment",new() { ["revision"] = revision });
        var sky = env.GetProperty("settings").GetProperty("skyLux").GetSingle();
        revision = Stamp(await Call("scene_set_environment",new()
        {
            ["revision"] = revision, ["values"] = new { sunLux=456f, toneMap="AgX", skyTint=new[] {.3f,.6f,.2f} }
        }));
        var changedEnv = await Call("scene_environment",new() { ["revision"] = revision });
        var settings = changedEnv.GetProperty("settings");
        Check(changedEnv.GetProperty("saved").GetBoolean() && settings.GetProperty("sunLux").GetSingle()==456 &&
            settings.GetProperty("toneMap").GetString()=="AgX" && settings.GetProperty("skyLux").GetSingle()==sky &&
            settings.GetProperty("skyTint")[1].GetSingle()==.6f,"Sparse MCP environment edit lost values");
        foreach (object invalid in new object[] { new {sunLux=-1}, new {skyTint=new[]{1f,2f}}, new {sunLux=2,unknown=1} })
            Check((await Send("scene_set_environment",new() { ["revision"]=revision,["values"]=invalid })).IsError==true
               && Stamp(await Call("scene_status"))==revision,"Invalid environment changed the revision");
        revision = Stamp(await Call("scene_set_environment",new() { ["revision"]=revision, ["reset"]=true }));
        Check(!(await Call("scene_environment",new() { ["revision"]=revision })).GetProperty("saved").GetBoolean(),
            "Environment reset retained authored settings");
        revision = Stamp(await Call("scene_undo",new() { ["revision"]=revision }));
        Check((await Call("scene_environment",new() { ["revision"]=revision })).GetProperty("settings").GetProperty("sunLux").GetSingle()==456,
            "Undo did not restore the authored environment");
        revision = Stamp(await Call("scene_undo",new() { ["revision"]=revision }));
        revision = Stamp(await Call("scene_components", new()
        {
            ["revision"] = revision, ["id"] = id, ["components"] = empty
        }));
        Check((await Call("scene_get", new() { ["id"] = id })).GetProperty("objects")[0]
            .GetProperty("components").GetProperty("mesh").ValueKind == JsonValueKind.Null, "Explicit removal failed");
        revision = Stamp(await Call("scene_undo", new() { ["revision"] = revision }));
        var duplicate = await Call("scene_duplicate", new() { ["revision"] = revision, ["id"] = "1" });
        Check(duplicate.GetProperty("selection").GetString() == "6" &&
              duplicate.GetProperty("objectCount").GetUInt32() == 9, "Incomplete hierarchy copy");
        revision = Stamp(await Call("scene_undo", new() { ["revision"] = Stamp(duplicate) }));
        revision = Stamp(await Call("scene_select", new() { ["revision"] = revision, ["id"] = "2" }));
        revision = Stamp(await Call("scene_delete", new() { ["revision"] = revision, ["id"] = id }));
        revision = Stamp(await Call("scene_undo", new() { ["revision"] = revision }));
        revision = Stamp(await Call("scene_redo", new() { ["revision"] = revision }));
        revision = Stamp(await Call("scene_undo", new() { ["revision"] = revision }));
        revision = Stamp(await Call("play_begin", new() { ["revision"] = revision }));
        var stepped = await Call("play_step", new() { ["revision"] = revision, ["ticks"] = 60 });
        Check(stepped.GetProperty("tick").GetString() == "60", "Incorrect MCP clock");
        Check((await Send("play_step", new() { ["revision"] = revision, ["ticks"] = 1 })).IsError == true,
              "Stale step advanced play twice");
        var lantern = await Call("scene_get", new() { ["id"] = "2" });
        Check(Math.Abs(lantern.GetProperty("objects")[0].GetProperty("world")[13].GetDouble() - 1.25) < 1e-5,
              "Script result missing from MCP");
        Check((await Send("play_step", new() { ["revision"] = Stamp(stepped), ["horizontal"] = 2 })).IsError == true,
              "Out-of-range input was accepted");
        var controlled = await Call("play_step", new()
        {
            ["revision"] = Stamp(stepped), ["ticks"] = 60, ["horizontal"] = -1, ["vertical"] = 1
        });
        var position = (await Call("scene_get", new() { ["id"] = "2" })).GetProperty("objects")[0].GetProperty("world");
        Check(Math.Abs(position[12].GetSingle() - 2) < 1e-5 && Math.Abs(position[13].GetSingle() - 1.5) < 1e-5,
              "Input axes did not reach the script");
        revision = Stamp(await Call("play_end", new() { ["revision"] = Stamp(controlled) }));
        var saved = await Call("scene_save_copy", new() { ["revision"] = revision });
        var file = saved.GetProperty("file").GetString()!;
        Check(Path.GetFileName(file) == file && file.StartsWith("Cosmic-") && file.EndsWith(".scene.json"),
              "Unexpected output path");
        string copy = Path.Combine(folder, file);
        try
        {
            using var restored = new Project(copy);
            var obj = restored.Find(5);
            Check(obj.Scripts.SequenceEqual([1002UL]) && obj.Parent == 1 && obj.Local.M42 == 3 &&
                  restored.Find(2).Local.M42 == 1, "MCP save lost edits or persisted preview motion");
            Check(obj.Mesh?.Asset == 202 && obj.Mesh.Materials.SequenceEqual([303UL]) &&
                   obj.Camera?.VerticalFovRadians == .9f && obj.Light?.Radius == .2f &&
                   obj.LightProfile == new LightSettings(.2f,.45f,true) && restored.State.Count == 5,
                  "Saved mesh, camera, light or copy undo changed");
        }
        finally { File.Delete(copy); }
        await CheckCreation(client, token);
        Check(File.ReadAllBytes(path).SequenceEqual(original), "MCP changed the source scene");
        Console.WriteLine($"{tools.Count} MCP tools advertised across stdio. Assets, components, copies, atomic batches, conflicts and isolated play passed");
    }

    private static async Task CheckCreation(McpClient client, CancellationToken token)
    {
        async Task<CallToolResult> Send(string tool, Dictionary<string, object?>? args = null) =>
            await client.CallToolAsync(tool, args, cancellationToken: token);
        async Task<JsonElement> Call(string tool, Dictionary<string, object?>? args = null)
        {
            var result = await Send(tool, args);
            Check(result.IsError != true && result.StructuredContent != null, $"Missing creation result from {tool}");
            return result.StructuredContent!.Value;
        }
        static string Stamp(JsonElement state) => state.GetProperty("revision").GetString()!;
        static Dictionary<string, object?> Request(string revision, object[] entries) =>
            new() { ["revision"] = revision, ["objects"] = entries };
        var before = await Call("scene_status");
        var initial = Stamp(before);
        const string tool = "scene_create_batch";
        var pivot = new { name = "Pivot", parent = "1" };
        var leaf = new { name = "Moon", parentIndex = 1 };
        object[] invalid =
        [
            new { name = "Cycle", parentIndex = 0 },
            new { name = "Two parents", parent = "0", parentIndex = 0 },
            new { name = "Range", parentIndex = 2 },
            new { name = "Typo", pratent = "1" },
            new { name = "Short", local = new float[] { 1, 0 } },
            new { name = "Scripts", scripts = new[] { "1002", "1002" } },
            new { name = "Unknown", components = new { mesh = new { asset = "202", materials = new[] { "999" } },
                camera = new { verticalFovRadians = .9f }, light = new { intensity = new[] { 1, 2, 3 }, range = 8, radius = .1f } } }
        ];
        foreach (var entry in invalid)
        {
            var result = await Send(tool, Request(initial, [leaf, entry]));
            Check(result.IsError == true && Stamp(await Call("scene_status")) == initial,
                  "Invalid MCP group changed the document");
        }
        Check((await Send(tool, Request(initial, []))).IsError == true &&
              (await Send(tool, Request(initial, Enumerable.Repeat<object>(pivot, 1025).ToArray()))).IsError == true,
              "MCP accepted a batch outside its limits");
        object[] objects = Enumerable.Repeat<object>(leaf, 1024).ToArray();
        objects[0] = new
        {
            name = "Άστρο", parentIndex = 1, scripts = new[] { "1002" },
            local = new float[] { 1,0,0,0, 0,1,0,0, 0,0,1,0, 4,1,0,1 },
            components = new { mesh = new { asset = "202", materials = new[] { "306" } },
                camera = new { verticalFovRadians = .9f }, light = new { intensity = new[] { 1, 2, 3 }, range = 8, radius = .1f } }
        };
        objects[1] = pivot;
        var request = Request(initial, objects);
        var race = await Task.WhenAll(Send(tool, request), Send(tool, request));
        Check(race.Count(r => r.IsError == true) == 1, "Conflicting groups both succeeded or failed");
        var resultPage = race.Single(r => r.IsError != true).StructuredContent!.Value;
        var after = resultPage.GetProperty("state");
        var ids = resultPage.GetProperty("ids");
        string id = ids[0].GetString()!;
        Check(ids.GetArrayLength() == 1024 && ids.EnumerateArray().Select(i => i.GetString()).Distinct().Count() == 1024 &&
              after.GetProperty("selection").GetString() == id && after.GetProperty("objectCount").GetInt32() == 1029,
              "MCP lost IDs or committed the batch twice");
        var item = (await Call("scene_get", new() { ["id"] = id })).GetProperty("objects")[0];
        Check(item.GetProperty("parent").GetString() == ids[1].GetString() &&
              item.GetProperty("name").GetString() == "Άστρο" && item.GetProperty("local")[12].GetSingle() == 4 &&
              item.GetProperty("components").GetProperty("mesh").GetProperty("materials")[0].GetString() == "306",
              "MCP lost links, names, components or transforms");
        var play = await Call("play_begin", new() { ["revision"] = Stamp(after) });
        Check((await Send(tool, Request(Stamp(play), [pivot]))).IsError == true, "Created an object during play");
        var tick = await Call("play_step", new() { ["revision"] = Stamp(play), ["ticks"] = 60 });
        item = (await Call("scene_get", new() { ["id"] = id })).GetProperty("objects")[0];
        Check(item.GetProperty("world")[13].GetSingle() == 1.25f, "Grouped script did not execute");
        var stop = await Call("play_end", new() { ["revision"] = Stamp(tick) });
        var restored = await Call("scene_undo", new() { ["revision"] = Stamp(stop) });
        Check(restored.GetProperty("objectCount").GetInt32() == 5 && restored.GetProperty("canRedo").GetBoolean() &&
              restored.GetProperty("selection").GetString() == before.GetProperty("selection").GetString(),
              "MCP group undo lost the original state");
        var redo = await Call("scene_redo", new() { ["revision"] = Stamp(restored) });
        Check(redo.GetProperty("selection").GetString() == id && redo.GetProperty("objectCount").GetInt32() == 1029,
              "MCP group redo assigned new IDs");
        Console.WriteLine("MCP creation: two competing batches, 1024 IDs, attachments, playback, undo and redo passed");
    }
}
