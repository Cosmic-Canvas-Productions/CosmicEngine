using Cosmic;
using System.Diagnostics;
using System.Numerics;
using System.Reflection;

namespace Checks;

[Script(2001)]
public sealed class Probe : Behaviour
{
    internal static readonly List<string> Trace = [];
    public override void OnStart(ScriptContext item) => Trace.Add($"start-{item.ObjectId}");
    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Time.DeltaSeconds != 1.0 / 120 || item.Time.Tick == 0 || item.Generation == 0)
            throw new InvalidOperationException("Bad tick");
        item.Local.M41 += 1;
    }
    public override void OnStop() => Trace.Add("stop");
}

[Script(2002)]
public sealed class FailStart : Behaviour
{
    public override void OnStart(ScriptContext item) => throw new InvalidOperationException("startup exception");
    public override void OnStop() => Probe.Trace.Add("partial-stop");
}

[Script(2003)]
public sealed class FailTick : Behaviour
{
    public override void FixedUpdate(ScriptContext item) => throw new InvalidOperationException("tick exception");
    public override void OnStop()
    {
        Probe.Trace.Add("tick-stop");
        throw new InvalidOperationException("secondary shutdown");
    }
}

[Script(2004)]
public sealed class InvalidMatrix : Behaviour
{
    public override void FixedUpdate(ScriptContext item) => item.Local.M42 = float.NaN;
    public override void OnStop() => throw new InvalidOperationException("secondary shutdown");
}

[Script(2005)]
public sealed class FailStop : Behaviour
{
    public override void OnStop() => throw new InvalidOperationException("shutdown exception");
}

internal static class Program
{
    internal static void Check(bool value, string reason)
    {
        if (!value) throw new Exception(reason);
    }

    private static void Reject(Action operation, string message)
    {
        try { operation(); }
        catch (InvalidOperationException error) when (error.Message.Contains(message, StringComparison.OrdinalIgnoreCase))
        {
            return;
        }
        throw new Exception("Invalid command accepted or wrong error: " + message);
    }

    private static void RunOrbit(string path, string folder)
    {
        using var game = new Project(path, typeof(Orbit.Turntable).Assembly, true);
        var initial = game.Find(2);
        Check(initial.Light?.Intensity == new Vector3(80,55,35) && initial.Parent == 1 &&
              initial.Scripts.SequenceEqual([1002UL]), "Lantern binding");
        Check(game.Find(3).Camera?.VerticalFovRadians == 1.04f && game.State.Count == 4, "Camera or count");
        var before = game.State.Revision;
        game.Select(before, 2);
        Reject(() => game.Erase(before, 1), "Stale");
        game.Play(game.State.Revision);
        var start = game.State.Revision;
        game.Advance(start, 60);
        var item = game.Find(2);
        Check(Math.Abs(item.Local.M42 - 1.25f) < 1e-5f &&
              Vector3.Distance(item.World.Translation, new(MathF.Sqrt(2), 1.25f, -MathF.Sqrt(2))) < .00001f,
              "C# to GLM matrix convention changed");
        Reject(() => game.Advance(start, 1), "Stale");
        Reject(() => game.Erase(game.State.Revision, 1), "play");
        game.Advance(game.State.Revision, 60);
        Check(game.State.Revision.Tick == 120 &&
              Vector3.Distance(game.Find(2).World.Translation, new(0, 1, -2)) < .00001f, "Clock drift");
        game.Stop(game.State.Revision);
        Check(game.Find(2).World == initial.World && game.State.Selection == 2, "Play dirtied authored state");
        game.SetScripts(game.State.Revision, 2, []);
        Check(game.Find(2).Scripts.Length == 0, "Detach");
        game.Undo(game.State.Revision);
        Check(game.Find(2).Scripts.SequenceEqual([1002UL]), "Undo detach");
        game.Redo(game.State.Revision);
        game.SetScripts(game.State.Revision, 2, [1002]);
        Reject(() => game.SetScripts(game.State.Revision, 2, [1002, 1002]), "duplicate");
        game.Create(game.State.Revision, "New Ω", 1);
        Check(game.State.Selection == 5 && game.Find(5).Name == "New Ω", "Create or UTF-8 name");
        game.Transform(game.State.Revision, 5, 2, Matrix4x4.CreateTranslation(1, 2, 3));
        Check(game.Find(5).World.Translation == new Vector3(3, 3, 3), "Managed edit");
        var copy = Path.Combine(folder, "managed-" + Guid.NewGuid().ToString("N") + ".json");
        game.SaveNew(game.State.Revision, copy);
        try
        {
            using var restored = new Project(copy);
            Check(restored.Find(5).World == game.Find(5).World && restored.Find(2).Scripts.SequenceEqual([1002UL]),
                  "Saved scene changed");
            Reject(() => restored.Play(restored.State.Revision), "No trusted");
            Check(!restored.State.Playing, "Unbound assembly entered play");
        }
        finally { File.Delete(copy); }

        game.Play(game.State.Revision);
        game.Advance(game.State.Revision, 4096);
        long allocated = game.ScriptAllocatedBytes;
        var watch = Stopwatch.StartNew();
        for (int i = 0; i < 10; ++i) game.Advance(game.State.Revision, 50_000);
        watch.Stop();
        long bytes = game.ScriptAllocatedBytes - allocated;
        Check(bytes == 0 && game.State.Revision.Tick == 504096, "Steady script callbacks allocated or skipped ticks");
        Console.WriteLine($"Orbit: 500000 ticks, {watch.Elapsed.TotalNanoseconds / 500000:F1} ns/tick, {bytes} managed callback bytes");
        game.Stop(game.State.Revision);
    }

    private static void Observatory(string path)
    {
        using var game = new Project(path, typeof(Orbit.Turntable).Assembly);
        var authored = game.Find(6);
        Check(authored.Scripts.SequenceEqual([1003UL]), "Missing moving support");
        game.Play(game.State.Revision);
        var start = game.State.Revision;
        Reject(() => game.Advance(start, 1, new(float.NaN, 0)), "axis");
        Check(game.State.Revision == start, "Invalid input changed the play clock");
        float low = float.MaxValue, high = float.MinValue;
        for (int tick = 0; tick < 1440; ++tick)
        {
            var input = new Vector2((tick / 90) % 2 == 0 ? 1 : -1, (tick / 360) % 2 == 0 ? 1 : -1);
            game.Advance(game.State.Revision, 1, input);
            var post = game.Find(6).World;
            var moon = game.Find(2).World.Translation;
            var basePoint = Vector3.Transform(new Vector3(0, -0.5f, 0), post);
            var top = Vector3.Transform(new Vector3(0, 0.5f, 0), post);
            Check(Vector3.Distance(top, moon) < 1e-5 && MathF.Abs(basePoint.Y - 0.24f) < 1e-5,
                  "Satellite detached from its support");
            low = MathF.Min(low, moon.Y);
            high = MathF.Max(high, moon.Y);
        }
        Check(MathF.Abs(low - 0.73f) < 1e-5 && MathF.Abs(high - 2.23f) < 1e-5, "Input range was not exercised");
        game.Stop(game.State.Revision);
        Check(game.Find(6).World == authored.World, "Player changed the scene");
        Console.WriteLine("Observatory: both input axes, fixed base and full telescope travel passed for 1440 ticks");
    }

    private static void Catalog(string path, string folder)
    {
        string source = Path.Combine(Path.GetDirectoryName(path)!, "Orbit.assets.json");
        string scene = Path.Combine(Path.GetDirectoryName(path)!, "Observatory.scene.json");
        string copy = Path.Combine(folder, "catalog-" + Guid.NewGuid().ToString("N") + ".json");
        File.Copy(source, copy, false);
        try
        {
            using var game = new Project(scene, typeof(Orbit.Turntable).Assembly, catalogFile: copy);
            var original = game.State;
            var files = File.ReadAllText(copy);
            Check(original.HasCatalog && original.AssetCount == 16 && game.AssetAt(1).Slots == 1, "Missing catalog");
            Reject(() => game.SetComponents(original.Revision, 18, new(202, [999]), null, null), "material");
            Reject(() => game.SetComponents(original.Revision, 18, new(202, [301, 302]), null, null), "slots");
            File.WriteAllText(copy, files.Replace("\"305\"", "\"977\""));
            Reject(() => game.ReloadAssets(original.Revision), "material");
            File.WriteAllText(copy, "{");
            Reject(() => game.ReloadAssets(original.Revision), "Malformed");
            Check(original == game.State && game.AssetAt(10).Name == "Lapis", "A bad reload changed the catalog");
            File.WriteAllText(copy, files.Replace("Lapis", "Lapis Ω"));
            game.ReloadAssets(original.Revision);
            Check(game.AssetAt(10).Name == "Lapis Ω" && game.Find(18).Mesh!.Materials[0] == 305,
                  "Renamed material lost its identity");
            Reject(() => game.ReloadAssets(original.Revision), "Stale");
            game.Play(game.State.Revision);
            Reject(() => game.ReloadAssets(game.State.Revision), "edit mode");
            game.Advance(game.State.Revision, 10);
            game.Stop(game.State.Revision);
            Console.WriteLine("Managed catalog discovery, failed reload preservation and successful replacement passed");
        }
        finally { File.Delete(copy); }
    }

    private static void Failures(string path)
    {
        using var game = new Project(path, Assembly.GetExecutingAssembly());
        game.SetScripts(game.State.Revision, 1, [2001]);
        game.SetScripts(game.State.Revision, 2, [2002]);
        Reject(() => game.Play(game.State.Revision), "startup exception");
        Check(!game.State.Playing && Probe.Trace.SequenceEqual(["start-1", "stop"]), "Incomplete start teardown");
        Probe.Trace.Clear();
        game.SetScripts(game.State.Revision, 2, [2003]);
        game.Play(game.State.Revision);
        Reject(() => game.Advance(game.State.Revision, 4), "tick exception");
        Check(!game.State.Playing && game.Find(1).Local == Matrix4x4.Identity &&
              Probe.Trace.SequenceEqual(["start-1", "tick-stop", "stop"]), "Failure did not unwind in reverse order");
        game.SetScripts(game.State.Revision, 2, [2004]);
        game.Play(game.State.Revision);
        Reject(() => game.Advance(game.State.Revision, 1), "Nonfinite");
        Check(!game.State.Playing && game.Find(2).Local.M42 == 1, "Invalid local transform survived");
        game.SetScripts(game.State.Revision, 2, [2005]);
        game.Play(game.State.Revision);
        Reject(() => game.Stop(game.State.Revision), "shutdown exception");
        Check(!game.State.Playing, "Shutdown exception retained play world");
        game.SetScripts(game.State.Revision, 2, [2001]);
        for (int i = 0; i < 100; ++i)
        {
            game.Play(game.State.Revision);
            game.Advance(game.State.Revision, 5);
            Check(game.Find(2).World.M41 == 12, "Unclean component restart");
            game.Stop(game.State.Revision);
        }
        Check(game.Find(2).World.M41 == 2, "Unexpected residual transform");
        Console.WriteLine("C# lifecycle, failure containment, stale controls and 100 play restarts passed");
    }

    public static async Task<int> Main(string[] args)
    {
        if (args is ["--gameplay-checks",var gameplayDirectory])
        {
            GameplayChecks.Run(Path.GetFullPath(gameplayDirectory));
            return 0;
        }
        if (args is ["--input-checks",var inputDirectory])
        {
            InputChecks.Run(Path.GetFullPath(inputDirectory));
            return 0;
        }
        if (args.Length == 3 && args[0] == "--checkpoint-client")
        {
            await CheckpointClient.Run(args[1],args[2]);
            return 0;
        }
        if (args.Length == 2 && args[0] == "--prefab-checks")
        {
            PrefabChecks.Run(args[1]);
            return 0;
        }
        if (args.Length == 3 && args[0] == "--game-state-agent")
        {
            await LevelChecks.ReadGameValues(args[1],args[2]);
            return 0;
        }
        if (args.Length == 2 && args[0] == "--game-state-checks")
        {
            LevelChecks.GameStates(args[1]);
            return 0;
        }
        if (args.Length == 2 && args[0] == "--level-writer-checks")
        {
            LevelChecks.Writers(args[1]);
            return 0;
        }
        if (args.Length == 2 && args[0] == "--level-save-checks")
        {
            LevelChecks.Positions(args[1]);
            return 0;
        }
        if (args.Length == 3 && args[0] == "--level-guide")
        {
            LevelChecks.Guide(args[1],args[2]);
            return 0;
        }
        if (args.Length == 2 && args[0] == "--level-input-checks")
        {
            LevelChecks.BoundaryButtons(args[1]);
            return 0;
        }
        if (args.Length == 2 && args[0] == "--live-level-checks")
        {
            LevelChecks.Live(args[1]);
            return 0;
        }
        if (args.Length == 2 && args[0] == "--level-checks")
        {
            await LevelChecks.Run(args[1]);
            return 0;
        }
        if (args is ["--sound-fixture",var soundsDirectory])
        {
            SoundChecks.Fixture(soundsDirectory);
            return 0;
        }
        if (args is ["--sound-scale-checks",var scaleOutput])
        {
            SoundChecks.Scale(scaleOutput);
            return 0;
        }
        if (args is ["--sound-checks",_] or ["--sound-checks",_,"--fixtures",_])
        {
            SoundChecks.Run(args[1],args.Length==4 ? args[3] : null);
            return 0;
        }
        if (args is ["--ui-checks",var uiOutput])
        {
            UserInterfaceChecks.Run(uiOutput);
            return 0;
        }
        if (args.Length == 2 && args[0] == "--animation-checks")
        {
            AnimationChecks.Run(args[1]);
            return 0;
        }
        if (args is ["--character-fixture",var modelOutput])
        {
            Console.WriteLine(Cosmic.TestAssets.CharacterFixture.Write(modelOutput));
            return 0;
        }
        if (args is ["--character-guide",var guideProject,var guideOutput])
        {
            AnimationChecks.Guide(guideProject,guideOutput);
            return 0;
        }
        if (args is ["--character-checks",var characterOutput,var characterTool])
        {
            await AnimationChecks.Character(characterOutput,characterTool);
            return 0;
        }
        if (args.Length == 2 && args[0] == "--save-checks")
        {
            await SaveChecks.Run(args[1]);
            Checkpoints.Run(args[1]);
            CheckpointRequestChecks.Run(args[1]);
            return 0;
        }
        if (args.Length == 3 && args[0] is "--id-checks" or "--id-checks-reverse" or
            "--id-batches" or "--id-batches-reverse")
        {
            WideIdChecks.Run(args[1],int.Parse(args[2],System.Globalization.CultureInfo.InvariantCulture),
                             args[0].EndsWith("-reverse",StringComparison.Ordinal),
                             args[0].StartsWith("--id-batches",StringComparison.Ordinal));
            return 0;
        }
        if (args.Length == 3 && args[0] == "--foundation-soak")
        {
            FoundationSoak.Run(args[1],int.Parse(args[2],System.Globalization.CultureInfo.InvariantCulture));
            return 0;
        }
        if (args.Length == 2 && args[0] == "--component-upgrades")
        {
            ComponentUpgradeChecks.Run(args[1]);
            return 0;
        }
        if (args is ["--scene-cache",var cacheFolder,var cacheTool])
        {
            SceneCacheChecks.Run(Path.GetFullPath(cacheFolder),Path.GetFullPath(cacheTool));
            return 0;
        }
        if (args.Length == 2 && args[0] == "--fixed-batches")
        {
            Directory.CreateDirectory(args[1]);
            var empty=Path.Combine(args[1],"Batches-"+Guid.NewGuid().ToString("N")+".json");
            File.WriteAllText(empty,"{\"cosmicScene\":1,\"lastId\":\"0\",\"objects\":[]}");
            FixedBatchChecks.Run(empty);
            return 0;
        }
        if (args.Length == 2 && args[0] == "--profile-checks")
        {
            Directory.CreateDirectory(args[1]);
            var empty = Path.Combine(args[1], "Profile-" + Guid.NewGuid().ToString("N") + ".json");
            File.WriteAllText(empty, "{\"cosmicScene\":1,\"lastId\":\"0\",\"objects\":[]}");
            ProfileChecks.Run(empty);
            return 0;
        }
        if (args.Length == 3 && args[0] == "--patch-edits")
        {
            FieldScale.Patch(args[1], int.Parse(args[2], System.Globalization.CultureInfo.InvariantCulture));
            return 0;
        }
        if (args.Length == 3 && args[0] == "--field-edits")
        {
            FieldScale.Edit(args[1], int.Parse(args[2], System.Globalization.CultureInfo.InvariantCulture));
            return 0;
        }
        if (args.Length == 4 && args[0] is "--profile-scale" or "--profile-scale-reverse")
        {
            FieldScale.Run(args[1],int.Parse(args[2],System.Globalization.CultureInfo.InvariantCulture),
                           args[0] == "--profile-scale-reverse",Enum.Parse<ProfileMode>(args[3],true));
            return 0;
        }
        if (args.Length == 3 && args[0] is "--field-scale" or "--field-scale-reverse")
        {
            FieldScale.Run(args[1], int.Parse(args[2], System.Globalization.CultureInfo.InvariantCulture),
                           args[0] == "--field-scale-reverse");
            return 0;
        }
        if (args.Length == 3 && args[0] is "--log-scale" or "--log-scale-reverse")
        {
            Scale.Logs(args[1],int.Parse(args[2],System.Globalization.CultureInfo.InvariantCulture),
                       args[0] == "--log-scale-reverse");
            return 0;
        }
        if (args.Length == 4 && args[0] == "--reload-checks")
        {
            await ReloadChecks.Run(Path.GetFullPath(args[1]),Path.GetFullPath(args[2]),
                int.Parse(args[3],System.Globalization.CultureInfo.InvariantCulture));
            return 0;
        }
        if (args.Length == 5 && args[0] == "--query-scale")
        {
            int Number(int index) => int.Parse(args[index],System.Globalization.CultureInfo.InvariantCulture);
            QueryScale.Run(Number(1),Number(2),args[3],args[4]);
            return 0;
        }
        if (args.Length == 7 && args[0] == "--physics-scale")
        {
            int Number(int index) => int.Parse(args[index],System.Globalization.CultureInfo.InvariantCulture);
            PhysicsScale.Run(args[1],Number(2),Number(3),Number(4),Number(5),args[6]);
            return 0;
        }
        if (args.Length == 2 && args[0] == "--rack-agent")
        {
            await RackClient.Run(args[1]);
            return 0;
        }
        if (args.Length == 3 && args[0] == "--relay-agent")
        {
            await RelayChecks.Agent(args[1],args[2]);
            return 0;
        }
        if (args.Length == 5 && args[0] == "--relay")
        {
            RelayChecks.Test(args[1],args[2],args[3],args[4]);
            return 0;
        }
        if (args.Length == 3 && args[0] == "--spawn-checks")
        {
            await BodyChecks.SpawnChecks(args[1],args[2]);
            return 0;
        }
        if (args.Length == 3 && args[0] == "--body-checks")
        {
            await BodyChecks.Run(args[1],args[2]);
            CheckpointRequestChecks.Physics(args[1]);
            return 0;
        }
        if (args.Length == 2 && args[0] == "--physics-checks")
        {
            await PhysicsChecks.Run(args[1]);
            return 0;
        }
        if (args.Length == 3 && args[0] == "--diagnostic-checks")
        {
            var root = Directory.CreateDirectory(Path.Combine(args[1],"Logs-" + Guid.NewGuid().ToString("N"))).FullName;
            var empty = Path.Combine(root,"Blank.scene.json");
            File.WriteAllText(empty,"{\"cosmicScene\":1,\"lastId\":\"0\",\"objects\":[]}");
            await DiagnosticChecks.Run(empty,root,args[2]);
            return 0;
        }
        if (args.Length == 3 && args[0] == "--fields")
        {
            await FieldChecks.Run(args[1], args[2]);
            return 0;
        }
        if (args.Length == 6 && args[0] == "--import-soak")
        {
            await ImportSoak.Run(args[1], args[2], args[3],
                int.Parse(args[4], System.Globalization.CultureInfo.InvariantCulture), args[5]);
            return 0;
        }
        if (args.Length == 6 && args[0] == "--imported-player")
        {
            await ImportedPlayer.Run(args[1], args[2], args[3], args[4], args[5]);
            return 0;
        }
        if (args.Length == 6 && args[0] == "--switchyard-mcp")
        {
            await SwitchyardChecks.AgentSoak(args[1],args[2],args[3],
                int.Parse(args[4],System.Globalization.CultureInfo.InvariantCulture),args[5]);
            return 0;
        }
        if (args.Length == 6 && args[0] == "--switchyard-soak")
        {
            SwitchyardChecks.Soak(args[1],args[2],args[3],int.Parse(args[4],System.Globalization.CultureInfo.InvariantCulture),args[5]);
            return 0;
        }
        if (args.Length == 4 && args[0] == "--switchyard-config")
        {
            await SwitchyardChecks.Generated(args[1],args[2],args[3]);
            return 0;
        }
        if ((args.Length==7 || (args.Length==9 && args[7]=="--states")) &&
            args[0]=="--compare-loose-input" && args[3] is "--catalog" or "--library")
        {
            Cosmic.TestAssets.SampleRecording.Compare(args[1],args[2],args[3]=="--catalog" ? args[4] : null,
                args[3]=="--library" ? args[4] : null,args[5],args[6],statesPath:args.Length==9 ? args[8] : null);
            return 0;
        }
        if (args.Length == 5 && args[0] is "--switchyard" or "--switchyard-preview")
        {
            await SwitchyardChecks.Run(args[1],args[2],args[3],args[4],args[0] == "--switchyard-preview");
            return 0;
        }
        if (args.Length == 5 && args[0] is "--meridian" or "--meridian-preview")
        {
            await MeridianChecks.Agent(args[1], args[2], args[3], args[4], args[0] == "--meridian-preview");
            return 0;
        }
        if (args.Length == 4 && args[0] is "--content" or "--content-preview")
        {
            await ContentChecks.Run(args[1], args[2], args[3], args[0] == "--content-preview");
            return 0;
        }
        if (args.Length == 4 && args[0] == "--script-soak")
        {
            var culture = System.Globalization.CultureInfo.InvariantCulture;
            Scale.Soak(args[1], uint.Parse(args[2], culture), int.Parse(args[3], culture));
            return 0;
        }
        if (args.Length == 3 && args[0] == "--creation-scale")
        {
            CreationScale.Run(args[1], int.Parse(args[2], System.Globalization.CultureInfo.InvariantCulture));
            return 0;
        }
        if (args.Length == 2 && args[0] == "--document-scale")
        {
            DocumentScale.Run(args[1]);
            return 0;
        }
        if (args.Length == 4 && args[0] == "--mcp-stress")
        {
            await McpStress.Run(args[1], int.Parse(args[2], System.Globalization.CultureInfo.InvariantCulture), args[3]);
            return 0;
        }
        if ((args.Length == 2 && args[0] is "--starter" or "--starter-import") ||
            (args.Length == 3 && args[0] == "--starter-import"))
        {
            await McpChecks.Starter(args[1], args[0] == "--starter-import",args.Length == 3 ? args[2] : null);
            return 0;
        }
        if (args.Length == 5 && args[0] == "--previews")
        {
            await PreviewChecks.Run(args[1], args[2], args[3], args[4]);
            return 0;
        }
        if (args.Length is 2 or 3 && args[0] is "--topology" or "--layouts")
        {
            Scale.Study(args[1], args[0] == "--topology", args.Length == 3 ? args[2] : null);
            return 0;
        }
        if (args.Length == 4 && args[0] == "--author")
        {
            Console.WriteLine(await McpChecks.Author(args[1], args[2], args[3]));
            return 0;
        }
        if (args.Length == 2 && args[0]=="--scene-files")
        {
            await SceneFileChecks.Run(args[1]);
            return 0;
        }
        if (args is ["--mcp-host",var scenePath,var workFolder,var mcpHost])
        {
            await McpChecks.Run(scenePath,workFolder,mcpHost,false,dedicated:true);
            await McpChecks.Run(scenePath,workFolder,mcpHost,true,dedicated:true);
            return 0;
        }
        if (args.Length != 3) throw new ArgumentException("Supply the Orbit scene, a scratch folder and the host DLL");
        NativeBindingChecks.Run();
        RunOrbit(args[0], args[1]);
        await SceneFileChecks.Run(args[0]);
        Observatory(Path.Combine(Path.GetDirectoryName(Path.GetFullPath(args[0]))!, "Observatory.scene.json"));
        Failures(args[0]);
        Lifetime.Run(args[0]);
        CreationChecks.Run(args[0]);
        await FieldChecks.Run(args[1], args[2]);
        Catalog(args[0], args[1]);
        await McpChecks.Run(args[0], args[1], args[2], false);
        await McpChecks.Run(args[0], args[1], args[2], true);
        Scale.Run(args[1]);
        return 0;
    }
}
