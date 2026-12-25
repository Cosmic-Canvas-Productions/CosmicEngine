using Cosmic;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.Diagnostics;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;
using static Checks.Program;

namespace Checks;

// One private project per run. Use the public CLI and a real stdio client,
// including a non-ASCII path and a file edit with unchanged size and time.
internal static class ContentChecks
{
    private static readonly byte[] Blue = Convert.FromBase64String(
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGNI2XKiAQAFwQJhbQfWhwAAAABJRU5ErkJggg==");
    private static readonly byte[] Red = Convert.FromBase64String(
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGO44pbyHwAF7gJ+cqWp/gAAAABJRU5ErkJggg==");

    private const string Document = """
        {
          "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],
          "nodes":[{"name":"Flag","mesh":0}],
          "meshes":[{"name":"Banner","primitives":[
            {"attributes":{"POSITION":0,"TEXCOORD_0":1},"material":0}]}],
          "materials":[{"name":"Paint","pbrMetallicRoughness":{
            "metallicFactor":0,"roughnessFactor":0.65,"baseColorTexture":{"index":0}}}],
          "textures":[{"source":0}],"images":[{"uri":"Paint%20%C3%A9.png"}],
          "buffers":[{"uri":"Shape.bin","byteLength":60}],
          "bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":24}],
          "accessors":[{"bufferView":0,"count":3,"componentType":5126,"type":"VEC3",
                        "min":[-1,-1,0],"max":[1,1,0]},
                       {"bufferView":1,"count":3,"componentType":5126,"type":"VEC2"}]
        }
        """;

    private sealed class Files(string root)
    {
        public readonly string Source = Path.Combine(root, "Model.gltf");
        public readonly string Folder = Path.Combine(root, "Game Ω");
        public readonly string Scene = Path.Combine(root, "Game Ω", "Game.scene.json");
        public readonly string Recipe = Path.Combine(root, "Game Ω", "Game.library.json");
        public readonly string Extended = Path.Combine(root, "Game Ω", "Extended.library.json");
        public readonly string Pack = Path.Combine(root, "Game Ω", "Game.cpack");
        public readonly string Texture = Path.Combine(root, "Game Ω", "Source", "Paint é.png");
        public readonly string Playable = Path.Combine(root, "Game Ω", "Play.scene.json");

        public async Task Create(string importer)
        {
            async Task Run(params string[] args)
            {
                var info = new ProcessStartInfo(Path.GetFullPath(importer))
                {
                    UseShellExecute = false, CreateNoWindow = true, RedirectStandardError = true
                };
                foreach (string arg in args) info.ArgumentList.Add(arg);
                using var process = Process.Start(info) ?? throw new Exception("Importer did not start");
                var error = process.StandardError.ReadToEndAsync();
                await process.WaitForExitAsync();
                string details = (await error).Trim();
                Check(process.ExitCode == 0,
                      $"CosmicImport {args[0]} failed in {root} (exit 0x{process.ExitCode:X8}). {details}");
            }
            File.WriteAllText(Source, Document);
            File.WriteAllBytes(Path.Combine(root, "Paint é.png"), Blue);
            using (var buffer = new BinaryWriter(File.Create(Path.Combine(root, "Shape.bin"))))
                foreach (float x in new float[] { -1,-1,0, 1,-1,0, 0,1,0, 0,1, 1,1, .5f,0 })
                    buffer.Write(x);
            await Run("create", Source, Folder, "--size", "128");
            await Run("cook", Recipe, Pack, "--workers", "1");
            File.WriteAllText(Path.Combine(Folder, "Source", "Extra.gltf"), Document.Replace("Banner", "Spare"));
            await Run("add", Recipe, "Source/Extra.gltf", Extended, "--mesh", "Spare", "--scene", "0");
        }
    }

    private static async Task Rejected(Task task, string message)
    {
        try { await task; }
        catch (InvalidOperationException) { return; }
        throw new Exception(message);
    }

    private static async Task ProjectChecks(Files files)
    {
        using var game = new Project(files.Scene, typeof(Orbit.Turntable).Assembly, libraryFile: files.Recipe);
        using var cooked = new Project(files.Scene, libraryFile: files.Pack);
        var original = game.Library;
        Check(game.HasLibrary && game.State.AssetCount == 2 && original.Files == 4 &&
              original.Digest.Length == 64 && original.DecodedImages == 1 && !original.Packed &&
              original.ChartsBaked == 1 && original.ChartBytes > 0 && original.CookedBytes > original.ChartBytes &&
              original is { ChartScratchPeak: > 0, ImageScratchPeak: > 0, GeometryStreams: 1, PixelStreams: 1 } &&
              original.PayloadBytes == original.CookedBytes &&
              cooked.Library is { Packed: true, ChartsBaked: 0, ChartScratchPeak: 0, ImageScratchPeak: 0 } &&
              cooked.Library.CookedBytes == original.CookedBytes &&
              original.Digest == cooked.Library.Digest, "Library identity mismatch");
        var root = cooked.CreateBatch(cooked.State.Revision,
            [new("Group"), new("Instance", ParentIndex: 0, ImportedMesh: 1)]);
        Check(cooked.Find(root + 1).Mesh is { Asset: 1, Materials: [1] } &&
              cooked.Find(root + 1).Parent == root, "Cooked project lost the material defaults");
        var extent = cooked.FitBox(cooked.State.Revision,root,recenter:true);
        Check(extent.Bounds == new VisualBounds(new(-1,-1,0),new(1,1,0),2,1) &&
              extent.Fit is { } plate && plate.HalfExtents==new System.Numerics.Vector3(1,1,.01f),
              "Cooked bounds or planar thickness diverged");
        var surface=cooked.FitCollider(cooked.State.Revision,root,CollisionFitKind.TriangleMesh);
        var boxes=cooked.FitCollider(cooked.State.Revision,root,CollisionFitKind.CompoundBoxes);
        Check(surface.Shape.Indices.Length==3 && surface.Shape.Vertices.Length==3 &&
              surface.Bounds==extent.Bounds && surface.Sources.SequenceEqual([root+1]) &&
              boxes.Shape.Parts.Length==1 && boxes.Shape.Parts[0].Shape.Size.Z==.01f,
              "Indexed surface or per-visual box lost its source placement");
        cooked.Transform(cooked.State.Revision,root+1,root,System.Numerics.Matrix4x4.CreateScale(-2,1,1));
        var mirrored=cooked.FitCollider(cooked.State.Revision,root,CollisionFitKind.TriangleMesh);
        Check(mirrored.Shape.Indices[1]==surface.Shape.Indices[2] &&
              mirrored.Shape.Indices[2]==surface.Shape.Indices[1] && mirrored.Bounds.Maximum.X==2,
              "Baking a mirrored visual lost front-face winding");
        cooked.Undo(cooked.State.Revision);
        cooked.Undo(cooked.State.Revision);
        var mesh = game.Origin(AssetKind.Mesh, 1);
        var paint = game.Origin(AssetKind.Material, 1);
        Check(mesh.Mesh is { Vertices: 3, Triangles: 1, ChartTexels: > 0 } &&
              mesh.Mesh.Lower == new System.Numerics.Vector3(-1,-1,0) &&
              mesh.Mesh.Upper == new System.Numerics.Vector3(1,1,0) && mesh.Material == null &&
              paint.Mesh == null && paint.Material is { Mode: "opaque", Cutoff: 0 } &&
              mesh.CookedBytes + paint.CookedBytes == original.CookedBytes, "Incorrect imported metrics");
        var file = game.SourceAt(paint.Files.Last());
        Check(mesh.Materials.SequenceEqual([1UL]) && mesh.Files.Length == 2 && paint.Files.Length == 2 &&
              file.Path == "Source/Paint é.png" && file.Size == (ulong)Blue.Length &&
              file.Digest == cooked.SourceAt(file.Index).Digest, "Incorrect imported origins");
        uint[] page = new uint[1];
        Check(game.SourceUsers(0, 0, page) == new ReferencePage(1, 1) && page[0] == 0 &&
              game.SourceUsers(0, 1, page) == new ReferencePage(1, 0) && page[0] == 1 &&
              game.SourceUsers(file.Index, 0, page) == new ReferencePage(1, 0) &&
              game.AssetAt(page[0]).Kind == AssetKind.Material, "Incorrect source user page");

        var initial = game.State;
        using (var cancel = new CancellationTokenSource())
        {
            cancel.Cancel();
            try
            {
                await game.ReloadAssetsAsync(initial.Revision, cancel.Token);
                throw new Exception("Pre-cancelled import committed");
            }
            catch (OperationCanceledException) { }
        }
        File.WriteAllBytes(files.Texture, [1,2,3]);
        await Rejected(game.ReloadAssetsAsync(initial.Revision), "Accepted invalid texture");
        Check(game.State == initial && game.Library == original, "Broken art replaced the accepted revision");
        File.WriteAllBytes(files.Texture, Blue);
        var stamp = File.GetLastWriteTimeUtc(files.Texture);
        await game.ReloadAssetsAsync(initial.Revision);
        Check(game.Library is { ReusedMaterials: 1, ReusedMeshes: 1, DecodedImages: 0, ChartsBaked: 0 },
              "Unchanged work repeated");
        File.WriteAllBytes(files.Texture, Red);
        File.SetLastWriteTimeUtc(files.Texture, stamp);
        await game.ReloadAssetsAsync(game.State.Revision);
        Check(game.Library is { ReusedMaterials: 0, ReusedMeshes: 1, DecodedImages: 1, ChartsBaked: 0 } &&
              game.SourceAt(file.Index).Digest != file.Digest && game.Origin(AssetKind.Mesh, 1).Inputs == mesh.Inputs &&
              game.Library.Digest != original.Digest, "Missed a same-size timestamp-preserving edit");
        File.WriteAllBytes(files.Texture, Blue);
        game.ReloadAssets(game.State.Revision);

        // Delete a user. Its mesh is still reachable by undo.
        game.Erase(game.State.Revision, 1);
        string recipe = File.ReadAllText(files.Recipe);
        var broken = JsonNode.Parse(recipe)!;
        broken["sources"]![0]!["meshes"]![0]!["id"] = "9";
        File.WriteAllText(files.Recipe, broken.ToJsonString());
        var removed = game.State;
        await Rejected(game.ReloadAssetsAsync(removed.Revision), "Reload stranded deleted geometry");
        Check(game.State == removed && game.Library.Digest == original.Digest, "Damaged undo branch");
        game.Undo(removed.Revision);
        File.WriteAllText(files.Recipe, recipe);
        game.SetScripts(game.State.Revision, 1, [1002UL]);
        game.SaveNew(game.State.Revision, files.Playable);
        game.Play(game.State.Revision);
        // A temporary art preview may refresh pixels, never the active
        // catalog layout, simulation clock, or editable revision's artwork.
        File.WriteAllBytes(files.Texture, Red);
        await game.ReloadAssetsAsync(game.State.Revision);
        var live=game.State;
        Check(live.Playing && live.RunTick==0 && game.Library.Digest==original.Digest,
              "Preview changed the authored library or advanced the clock");
        File.Copy(files.Extended,files.Recipe,true);
        await Rejected(game.ReloadAssetsAsync(live.Revision),"A live reload changed the catalog layout");
        Check(game.State==live && game.Library.Digest==original.Digest,"Failed reload changed the play session");
        File.WriteAllText(files.Recipe,recipe);
        game.Advance(game.State.Revision, 60);
        Check(MathF.Abs(game.Find(1).Local.M42 - .25f) < 1e-6f, "Script did not drive imported object");
        game.Stop(game.State.Revision);
        Check(game.Find(1).Local.M42 == 0 && game.Library.Digest==original.Digest,
              "Play changed the authored program or retained preview artwork");
        File.WriteAllBytes(files.Texture,Blue);
    }

    private static async Task Agent(Files files, string host, bool preview)
    {
        var temp = Directory.CreateDirectory(Path.Combine(files.Folder, "Scratch"));
        using var cancel = new CancellationTokenSource(TimeSpan.FromMinutes(5));
        var token = cancel.Token;
        List<string> args = [Path.GetFullPath(host), "--stdio", "--scene", files.Playable, "--library", files.Recipe,
                             "--scripts", typeof(Orbit.Turntable).Assembly.Location];
        if (preview) args.Add("--preview");
        await using var client = await McpClient.CreateAsync(new StdioClientTransport(new()
        {
            Name = "CosmicContent", Command = "dotnet", Arguments = args.ToArray(),
            EnvironmentVariables = new Dictionary<string, string?> { ["TEMP"] = temp.FullName, ["TMP"] = temp.FullName },
            StandardErrorLines = Console.Error.WriteLine
        }), cancellationToken: token);
        var tools = await client.ListToolsAsync(cancellationToken: token);
        McpChecks.Inventory(tools.Select(tool => tool.Name), scripts: true, library: true, preview: preview);
        async Task<CallToolResult> Send(string name, Dictionary<string, object?>? input = null) =>
            await client.CallToolAsync(name, input, cancellationToken: token);
        async Task<JsonElement> Call(string name, Dictionary<string, object?>? input = null)
        {
            var result = await Send(name, input);
            if (result.IsError == true) throw new Exception(string.Join(" ", result.Content.OfType<TextContentBlock>().Select(t => t.Text)));
            return result.StructuredContent!.Value;
        }
        async Task<string> Status() => (await Call("scene_status")).GetProperty("revision").GetString()!;
        async Task<string> Image(string revision, string label, bool reused = false)
        {
            if (!preview) return label;
            var result = await Send("scene_preview", new() { ["revision"] = revision });
            if (result.IsError == true) throw new Exception(string.Join(" ", result.Content.OfType<TextContentBlock>().Select(t => t.Text)));
            var info = JsonSerializer.Deserialize<JsonElement>(result.Content.OfType<TextContentBlock>().Single().Text);
            var image = result.Content.OfType<ImageContentBlock>().Single();
            Check(result.Meta?["cosmic/previewCacheHit"]?.GetValue<bool>() == reused, "Unexpected cache state " + label);
            Check(info.GetProperty("revision").GetString() == revision && image.MimeType == "image/png" &&
                  await Status() == revision && !temp.EnumerateDirectories("Cosmic-*").Any(), "Preview side effects");
            var bytes = image.DecodedData.ToArray();
            File.WriteAllBytes(Path.Combine(files.Folder, label + ".png"), bytes);
            return Convert.ToHexString(SHA256.HashData(bytes));
        }

        string edit = await Status();
        var page = await Call("scene_asset_sources", new() { ["limit"] = 1 });
        Check(page.GetProperty("next").GetInt32() == 1 && page.GetProperty("files")[0].GetProperty("index").GetUInt32() == 0,
              "Incorrect source cursor");
        var sources = await Call("scene_asset_sources");
        var texture = sources.GetProperty("files").EnumerateArray().Single(
            file => file.GetProperty("path").GetString() == "Source/Paint é.png");
        uint index = texture.GetProperty("index").GetUInt32();
        var user = (await Call("scene_source_users", new() { ["file"] = index })).GetProperty("assets")[0];
        var details = await Call("scene_asset_details", new() { ["id"] = "1", ["kind"] = "mesh", ["limit"] = 1 });
        var binding = await Call("scene_asset_details", new() { ["id"] = "1", ["kind"] = "mesh",
                                 ["fileOffset"] = 1, ["materialOffset"] = 1, ["limit"] = 1 });
        var material = await Call("scene_asset_details", new() { ["id"] = "1", ["kind"] = "material" });
        Check(details.GetProperty("mesh").GetProperty("triangles").GetInt32() == 1 &&
              details.GetProperty("mesh").GetProperty("upper")[1].GetDouble() == 1 &&
              material.GetProperty("material").GetProperty("mode").GetString() == "opaque" &&
              material.GetProperty("cookedBytes").GetUInt64() == 128 * 128 * 8 &&
              binding.GetProperty("nextFile").GetUInt32() == 0 && binding.GetProperty("files").GetArrayLength() == 1 &&
              binding.GetProperty("materials").GetArrayLength() == 0, "Incorrect MCP metrics or pagination");
        Check(user.GetProperty("kind").GetString() == "material" && user.GetProperty("id").GetString() == "1" &&
              details.GetProperty("materials")[0].GetString() == "1" && details.GetProperty("nextFile").GetUInt32() == 1 &&
              (await Call("scene_import_warnings")).GetProperty("warnings").GetArrayLength() == 0,
              "Missing asset dependency information");
        Check((await Send("scene_source_users", new() { ["file"] = 999 })).IsError == true &&
              (await Send("scene_asset_details", new() { ["kind"] = "mesh", ["id"] = "1", ["limit"] = 129 })).IsError == true &&
              (await Send("scene_asset_details", new() { ["kind"] = "material", ["id"] = "1", ["materialOffset"] = 1 })).IsError == true &&
              (await Send("scene_asset_details", new() { ["kind"] = "script", ["id"] = "1" })).IsError == true &&
              (await Send("scene_asset_sources", new() { ["limit"] = 129 })).IsError == true, "Unbounded query");

        string initial = await Image(edit, "Original");
        File.WriteAllText(files.Texture, "partial save");
        Check((await Send("scene_reload_assets", new() { ["revision"] = edit })).IsError == true &&
              await Status() == edit, "Rejected import affected scene revision");
        string kept = await Image(edit, "Rejected", true);
        File.WriteAllBytes(files.Texture, Red);
        var changed = await Call("scene_reload_assets", new() { ["revision"] = edit });
        string current = changed.GetProperty("revision").GetString()!;
        var verified = (await Call("scene_asset_sources")).GetProperty("library");
        Check(current != edit && verified.GetProperty("decodedImages").GetInt32() == 1 &&
              verified.GetProperty("chartsBaked").GetInt32() == 0 &&
              verified.GetProperty("reusedMeshes").GetInt32() == 1 &&
              verified.GetProperty("digest").GetString() != sources.GetProperty("library").GetProperty("digest").GetString() &&
              (await Send("scene_reload_assets", new() { ["revision"] = edit })).IsError == true, "Stale reload");
        string red = await Image(current, "Accepted");
        var play = await Call("play_begin", new() { ["revision"] = current });
        var step = await Call("play_step", new() { ["revision"] = play.GetProperty("revision"), ["ticks"] = 60 });
        string moving = await Image(step.GetProperty("revision").GetString()!, "Moving");
        File.WriteAllBytes(files.Texture,Blue);
        var live = await Call("scene_reload_assets", new() { ["revision"] = step.GetProperty("revision") });
        string temporary = await Image(live.GetProperty("revision").GetString()!, "Preview");
        if (preview) Check(temporary!=moving && temporary!=initial,"Moving preview retained the old texture or lost its pose");
        var stopped = await Call("play_end", new() { ["revision"] = live.GetProperty("revision") });
        string restored = await Image(stopped.GetProperty("revision").GetString()!, "Restored", true);
        if (preview) Check(initial == kept && red != initial && red != moving && red == restored,
                           "Stale asset, lost script pose or wrong edit state in frozen preview");
        File.WriteAllBytes(files.Texture, Blue);
        // Simulate an author accepting a new recipe in this disposable
        // project while the MCP server still has the old scene open.
        File.Copy(files.Extended, files.Recipe, true);
        var extended = await Call("scene_reload_assets", new() { ["revision"] = stopped.GetProperty("revision") });
        var storage = (await Call("scene_asset_sources")).GetProperty("library");
        var second = await Call("scene_asset_details", new() { ["kind"] = "mesh", ["id"] = "2" });
        Check(storage.GetProperty("geometryStreams").GetInt32() == 1 &&
              storage.GetProperty("pixelStreams").GetInt32() == 1 &&
              storage.GetProperty("payloadBytes").GetUInt64() * 2 == storage.GetProperty("cookedBytes").GetUInt64() &&
              second.GetProperty("storageOwner").GetString() == "1", "Lost shared storage in MCP");
        var revision = extended.GetProperty("revision");
        if (preview) Check(await Image(revision.GetString()!, "Extended") == initial,
                           "Scene did not return to its original color after a second asset installation");
        Check(extended.GetProperty("assetCount").GetInt32() == 4 &&
              (await Send("scene_create_batch", new() { ["revision"] = revision, ["objects"] = new object[]
              {
                  new { name = "Valid", importedMesh = "2" }, new { name = "Missing", importedMesh = "3" }
              }})).IsError == true && await Status() == revision.GetString(), "Invalid imported batch published");
        var created = await Call("scene_create_batch", new() { ["revision"] = revision, ["objects"] = new object[]
        {
            new { name = "Support" }, new { name = "Flag", parentIndex = 0, importedMesh = "2", scripts = new[] { "1002" } }
        }});
        var ids = created.GetProperty("ids");
        var flag = (await Call("scene_get", new() { ["id"] = ids[1] })).GetProperty("objects")[0];
        var mesh = flag.GetProperty("components").GetProperty("mesh");
        Check(flag.GetProperty("parent").GetString() == ids[0].GetString() &&
              flag.GetProperty("scripts")[0].GetString() == "1002" && mesh.GetProperty("asset").GetString() == "2" &&
              mesh.GetProperty("materials")[0].GetString() == "2", "Missing default materials or attachment");
        var bounds = await Call("scene_bounds", new()
        {
            ["revision"] = created.GetProperty("state").GetProperty("revision"), ["id"] = ids[0], ["recenter"] = true,
            ["collision"]="triangleMesh"
        });
        Check(bounds.GetProperty("meshes").GetInt32()==1 && bounds.GetProperty("minimum")[0].GetSingle()==-1 &&
              bounds.GetProperty("box").GetProperty("collider").GetProperty("halfExtents")[2].GetSingle()==.01f,
              "MCP imported geometry disagrees with cooked mesh bounds");
        var collision=bounds.GetProperty("collision").GetProperty("collider");
        Check(collision.GetProperty("type").GetString()=="triangleMesh" &&
              collision.GetProperty("indices").GetArrayLength()==3,"Missing MCP collision surface");
        var undone = await Call("scene_undo", new() { ["revision"] = created.GetProperty("state").GetProperty("revision") });
        Check(undone.GetProperty("objectCount").GetInt32() == 2, "Undo lost an authored object");
        Console.WriteLine($"Two model files, {tools.Count} MCP tools, default materials, rollback and simulation passed");
    }

    internal static async Task Run(string directory, string importer, string host, bool preview)
    {
        var root = Directory.CreateDirectory(Path.Combine(directory, "Import-" + Guid.NewGuid().ToString("N")));
        var files = new Files(root.FullName);
        await files.Create(importer);
        await ProjectChecks(files);
        await Agent(files, host, preview);
        Console.WriteLine($"Content checks passed in {root.FullName}");
    }
}
