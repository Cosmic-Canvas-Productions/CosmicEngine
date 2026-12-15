using System.Diagnostics;
using System.Security.Cryptography;
using System.Text;
using static Checks.Program;

namespace Checks;

// Check the delivered binaries, including the native player's background
// reload. Mutate only files staged in a fresh test-owned directory.
internal static class ImportedPlayer
{
    private sealed record Result(int Code, string Log);
    private static async Task<Result> Child(string executable, string log, IEnumerable<string> args,
                                             Action? afterLoad = null)
    {
        using var limit = new CancellationTokenSource(TimeSpan.FromMinutes(3));
        var settings = new ProcessStartInfo(executable)
        {
            UseShellExecute = false, CreateNoWindow = true,
            RedirectStandardInput = true, RedirectStandardOutput = true, RedirectStandardError = true
        };
        foreach (var arg in args) settings.ArgumentList.Add(arg);
        using var child = Process.Start(settings) ?? throw new Exception("Could not start " + executable);
        child.StandardInput.Close();
        var errors = child.StandardError.ReadToEndAsync();
        var lines = new StringBuilder();
        try
        {
            while (await child.StandardOutput.ReadLineAsync(limit.Token) is { } line)
            {
                lines.AppendLine(line);
                // The native host flushes this after acquiring all source
                // bytes and before creating Vulkan pipelines. No time-based
                // guessing about when to apply the edit.
                if (afterLoad != null && line.StartsWith("Library ready digest=", StringComparison.Ordinal))
                {
                    afterLoad();
                    afterLoad = null;
                }
            }
            await child.WaitForExitAsync(limit.Token);
        }
        catch
        {
            if (!child.HasExited) child.Kill();
            await child.WaitForExitAsync();
            throw;
        }
        finally
        {
            lines.Append(await errors);
            await File.WriteAllTextAsync(log, lines.ToString());
        }
        Check(afterLoad == null, "Missed the source load in " + log);
        return new(child.ExitCode, lines.ToString());
    }

    private static string Hash(string path) => Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(path)));

    internal static async Task Run(string assets, string script, string tools, string recording, string directory)
    {
        var toolsDir = Path.GetDirectoryName(Path.GetFullPath(tools))!;
        var importer = Path.Combine(toolsDir, "CosmicImport.exe");
        var player = Path.GetFullPath(Path.Combine(toolsDir, "../../Cosmic.Player/release/Cosmic.Player.exe"));
        var root = Directory.CreateDirectory(Path.Combine(directory, "Meridian-" + Guid.NewGuid().ToString("N"))).FullName;
        var folder = Directory.CreateDirectory(Path.Combine(root, "Artist Ω")).FullName;
        var art = Directory.CreateDirectory(Path.Combine(folder, "Source")).FullName;
        string input = Path.GetFullPath(recording);
        string scene = Path.Combine(folder, "Game.scene.json");
        string recipe = Path.Combine(folder, "Game.library.json");
        string pack = Path.Combine(folder, "Game.cpack");
        File.Copy(Path.Combine(assets, "Game.scene.json"), scene);
        File.Copy(Path.Combine(assets, "Game.library.json"), recipe);
        foreach (string file in new[] { "Celadon.png", "Ripple.png", "Spun.png", "Stars.png", "Walnut.png",
                                        "Meridian.gltf", "Meridian.bin" })
            File.Copy(Path.Combine(assets, "Source", file), Path.Combine(art, file));
        Console.WriteLine("Testing imported player in " + root);
        var cook = await Child(importer, Path.Combine(root, "Cook.log"), ["cook", recipe, pack, "--repeat", "2"]);
        Check(cook.Code == 0 && cook.Log.Contains("reusedMeshes=13 reusedMaterials=16 imagesDecoded=0 chartsBaked=0") &&
              cook.Log.Contains("Pack ms="), "Cook failed or rebuilt unchanged resources");
        var trusted = Path.GetFullPath(script);
        var world = await MeridianChecks.Agent(folder, trusted, tools, root, true);

        int applied = 0;
        string? changedDigest = null;
        async Task<string> Play(string label, string library, Action? edit = null, bool reject = false,
                                int at = 0, string? replacement = null, string? replay = null, string? bindings = null)
        {
            string log = Path.Combine(root, label + ".log");
            string png = Path.Combine(root, label + ".png");
            string csv = Path.Combine(root, label + ".csv");
            bool window = label.StartsWith("Keyboard", StringComparison.Ordinal);
            int frames = replay == null ? 100 : 201;
            string duration = frames.ToString(System.Globalization.CultureInfo.InvariantCulture);
            List<string> args = ["--scene", scene, "--library", library, "--scripts", trusted,
                                 "--verify", "--diagnostics", "--validation", "--size", "960x540",
                                 "--pipeline-cache", Path.Combine(root, "Cache"), "--capture", png];
            if (bindings != null) args.AddRange(["--bindings", bindings]);
            if (label is "KeyboardSpace" or "KeyboardHeld" or "ResetTap")
                args.AddRange(["--record", Path.Combine(root,label + ".creplay")]);
            if (window) args.AddRange(["--frames", "15", "--window-check", "--raster"]);
            else
            {
                args.AddRange(["--frames", duration, "--input", replay ?? input, "--benchmark-csv", csv]);
                if (at != 0) args.AddRange(["--apply-at", at.ToString(System.Globalization.CultureInfo.InvariantCulture)]);
                else if (library == recipe || replacement != null) args.AddRange(["--reload-at", "2"]);
                if (replacement != null) args.AddRange(["--reload-from", replacement]);
            }
            var run = await Child(player, log, args, edit);
            string text = run.Log;
            Check(!text.Contains("VUID-") && !text.Contains("Validation Error"), "Validation message in " + log);
            if (reject)
            {
                Check(run.Code != 0 && text.Contains("Asset reload failed") && text.Contains("Kept the current assets") &&
                      !File.Exists(png) && !File.Exists(csv), "Bad edit was published. See " + log);
                return string.Empty;
            }
            int ticks = window ? 53 : frames * 4;
            Check(run.Code == 0 && text.Contains("Validation errors: 0") && text.Contains("Managed fixed callback bytes=0") &&
                  text.Contains($"Headless replay matched all 22 world matrices at tick {ticks}") &&
                  File.Exists(png), "Failed player check. See " + log);
            if (!window)
                Check(text.Contains($"Cosmic frames={duration} ticks={ticks} retries=0 droppedTicks=0 world=" + world) &&
                      File.Exists(csv), "MCP and player disagreed. See " + log);
            if (library == pack && replacement == null)
                Check(text.Contains("imagesDecoded=0 chartsBaked=0") && !text.Contains("Asset reload"),
                      "Packed run repeated import work");
            if ((library == recipe || replacement != null) && !window)
            {
                string stats = text.Split('\n').Single(line => line.StartsWith("Asset reload ", StringComparison.Ordinal));
                Console.WriteLine(stats.TrimEnd());
                string frame = stats.Split(' ').Single(part => part.StartsWith("frame=", StringComparison.Ordinal));
                applied = int.Parse(frame.AsSpan(6), System.Globalization.CultureInfo.InvariantCulture);
                Check(at == 0 ? applied is >= 2 and <= 100 : applied == at, "Edit applied on the wrong frame");
                const string prefix = "Library accepted digest=";
                string digest = text.Split('\n').Single(line => line.StartsWith(prefix, StringComparison.Ordinal))
                                    [prefix.Length..].TrimEnd();
                Check(digest.Length == 64 && digest.All(Uri.IsHexDigit), "Missing active library identity");
                if (edit == null && replacement == null)
                    Check(stats.Contains("unchanged") && stats.Contains("installMs=0 layers=0 bytes=0") &&
                          text.Contains("Library ready digest=" + digest) &&
                          stats.Contains("reusedMeshes=13 reusedMaterials=16 imagesDecoded=0 chartsBaked=0"),
                          "Unchanged player reloaded data");
                else
                {
                    changedDigest ??= digest;
                    Check(changedDigest == digest && !text.Contains("Library ready digest=" + digest) &&
                          stats.Contains("patched") && stats.Contains("layers=4 bytes=4194304"),
                          "Live edit updated the wrong streams. See " + log);
                    if (replacement?.EndsWith(".cpack", StringComparison.Ordinal) == true)
                        Check(stats.Contains("imagesDecoded=0 chartsBaked=0"), "Packed transition repeated source work");
                    else if (library == pack)
                        // A pack's source digests do not certify its cooked bytes. The
                        // first editable revision must validate its own inputs in full.
                        Check(stats.Contains("reusedMeshes=0 reusedMaterials=0 imagesDecoded=5 chartsBaked=13"),
                              "Trusted pack metadata as a source cache");
                    else
                        Check(stats.Contains("reusedMeshes=13 reusedMaterials=12 imagesDecoded=2 chartsBaked=0"),
                              "Live edit rebuilt unrelated resources");
                }
            }
            return Hash(png);
        }

        string source = await Play("Source", recipe);
        Check(await Play("Packed", pack) == source, "Cooked output changed the puzzle image");
        string physical = await Play("Keyboard", recipe);
        Check(physical != source, "Keyboard test unexpectedly solved the puzzle");
        string alternate = Path.Combine(Path.GetDirectoryName(input)!, "Alternate.bindings.json");
        string tap = Path.Combine(Path.GetDirectoryName(input)!, "Reset.input.json");
        string held = Path.Combine(root, "Hold.input.json");
        File.WriteAllText(held, """
            [
              {"ticks":60,"horizontal":1,"vertical":1},{"ticks":60,"vertical":1},{"ticks":280},
              {"ticks":4,"held":["Reset"]},
              {"ticks":60,"held":["Reset"],"horizontal":1,"vertical":1},
              {"ticks":60,"held":["Reset"],"vertical":1},{"ticks":280}
            ]
            """);
        string tapped = await Play("ResetTap", pack, replay: tap, bindings: alternate);
        Check(await Play("ResetHeld", pack, replay: held) == tapped, "Holding reset changed replay");
        // D and W move the dials before a complete between-tick Space tap.
        // The independent managed replay resolves the logical actions from
        // their names, without the SDL adapter or packed binding table.
        string space = Path.Combine(root, "Space.bindings.json");
        File.WriteAllText(space, """{"cosmicBindings":1,"controls":{"Reset":["Key.Space"]}}""");
        Check(await Play("KeyboardSpace", pack, bindings: space) != physical, "The Space tap did not reset");
        string overlap = Path.Combine(root, "Overlap.bindings.json");
        File.WriteAllText(overlap, """{"cosmicBindings":1,"controls":{"Reset":["Key.D","Key.W"]}}""");
        Check(await Play("KeyboardHeld", pack, bindings: overlap) != physical, "The held reset had no effect");
        Check(await Play("KeyboardAlternate", pack, bindings: alternate) != physical, "Movement remapping had no effect");
        foreach (string label in new[] { "KeyboardSpace", "KeyboardHeld", "ResetTap" })
        {
            string path = Path.Combine(root,label + ".creplay");
            string png = Path.Combine(root,label + "Replay.png");
            string output = File.ReadAllText(Path.Combine(root,label + ".log"));
            string fingerprint = output.Split("world=")[1][..16];
            int ticks = label == "ResetTap" ? 804 : 53;
            // Deliberately omit the binding override on replay.
            var replayed = await Child(player,Path.Combine(root,label + "Replay.log"),
                ["--scene",scene,"--scripts",trusted,"--library",pack,"--replay",path,
                 "--verify","--validation","--diagnostics","--size","960x540",
                 "--pipeline-cache",Path.Combine(root, "Cache"),"--capture",png]);
            Check(replayed.Code == 0 && replayed.Log.Contains("world=" + fingerprint) &&
                  replayed.Log.Contains($"frames={(ticks+3)/4} ticks={ticks} retries=0 droppedTicks=0") &&
                  replayed.Log.Contains("Validation errors: 0") && !replayed.Log.Contains("VUID-") &&
                  replayed.Log.Contains("Managed fixed callback bytes=0") &&
                  replayed.Log.Contains($"Headless replay matched all 22 world matrices at tick {ticks}"),
                  "Recording did not survive replay outside its original input map");
            if (label == "ResetTap") Check(Hash(png) == tapped, "Recorded run changed the offscreen pixels");
            await ReplayChecks.Agent(scene,trusted,tools,path,pack,ticks,fingerprint);
        }
        string recorded = Path.Combine(root,"KeyboardSpace.creplay");
        string originalHash = Hash(recorded);
        string broken = Path.Combine(root,"Different.creplay");
        byte[] altered = File.ReadAllBytes(recorded);
        altered[16] ^= 1;
        File.WriteAllBytes(broken,altered);
        foreach (var options in new string[][] { ["--replay",broken], ["--record",recorded,"--frames","1"],
                     ["--replay",recorded,"--frames","1"], ["--replay",recorded,"--input",input],
                     ["--record",broken,"--replay",recorded] })
        {
            var invalid = await Child(player, Path.Combine(root,"Record-" + Guid.NewGuid().ToString("N") + ".log"),
                ["--scene",scene,"--scripts",trusted,"--library",pack,"--diagnostics",..options]);
            Check(invalid.Code != 0 && !invalid.Log.Contains("Library ready"), "Invalid recording reached the renderer");
        }
        SHA256.HashData(altered.AsSpan(0,altered.Length-32),altered.AsSpan(altered.Length-32));
        File.WriteAllBytes(broken,altered);
        string refused = Path.Combine(root,"Mismatch.png");
        var mismatch = await Child(player, Path.Combine(root,"Mismatch.log"),
            ["--scene",scene,"--library",pack,"--scripts",trusted,"--replay",broken,"--capture",refused,
             "--validation","--size","960x540","--pipeline-cache",Path.Combine(root,"Cache")]);
        Check(mismatch.Code != 0 && mismatch.Log.Contains("Replay diverged") && !File.Exists(refused) &&
              originalHash == Hash(recorded), "Divergent playback published a capture or overwrote the recording");
        void Replace(string name, string with) => File.Copy(Path.Combine(art, with), Path.Combine(art, name), true);
        void ChangeTextures()
        {
            Replace("Walnut.png", "Stars.png");
            Replace("Spun.png", "Celadon.png");
        }
        void RestoreTextures()
        {
            foreach (var name in new[] { "Walnut.png", "Spun.png" })
                File.Copy(Path.Combine(assets, "Source", name), Path.Combine(art, name), true);
        }
        var changed = await Play("Edited", recipe, ChangeTextures);
        Check(changed != source, "No visible change after editing two maps");
        // Reproducing the input alone is insufficient for a temporal
        // renderer. Record the asset transition too, then replay it.
        int observed = applied;
        string updated = Path.Combine(folder, "Edited art.cpack");
        var editedCook = await Child(importer, Path.Combine(root, "CookEdited.log"), ["cook", recipe, updated]);
        Check(editedCook.Code == 0 && editedCook.Log.Contains("blake3=" + changedDigest), "Edited cook lost the accepted revision");
        Check(await Play("ReplayEdit", pack, at: observed, replacement: updated) == changed,
              "Scheduled pack transition and input changed the final image");
        Check(await Play("EditedSource", pack, at: observed, replacement: recipe) == changed,
              "Changing back from a pack to editable art changed the replay");
        string original = Path.GetFullPath(Path.Combine(assets, "Game.library.json"));
        string early = await Play("FirstEdit", original, at: 1, replacement: recipe);
        Check(early != source, "The first frame ignored the scheduled edit");
        RestoreTextures();
        Check(await Play("RepeatFirst", recipe, at: 1, replacement: updated) == early,
              "First-frame edit changed across source and pack runs");
        await Play("LastEdit", pack, at: 100, replacement: updated);
        await Play("AsyncSwitch", pack, replacement: updated);
        await Play("Rejected", recipe, () => File.WriteAllText(Path.Combine(art, "Walnut.png"), "incomplete"), true);
        await Play("RejectedSource", pack, reject: true, at: observed, replacement: recipe);
        Check(await Play("ReplayDetached", pack, at: observed, replacement: updated) == changed,
              "Scheduled pack transition depended on external art");
        Check(!Directory.EnumerateFiles(root, "Orbit-*").Any(), "Player left temporary output");
        Check(await Play("Detached", pack) == source, "Pack depends on the state of external art");
        string bad = Path.Combine(root, "Bad.input.json");
        int count = 0;
        foreach (string json in new[] { "[]", "[{\"ticks\":0}]", "[{\"ticks\":5}]", "[{\"ticks\":1,\"horizontal\":2}]",
                                         "[{\"ticks\":1,\"vertical\":-2}]", "[{\"ticks\":1,\"typo\":1}]",
                                         "[{\"ticks\":1,\"ticks\":2}]",
                                         """[{"ticks":1,"taps":["reset"]}]""",
                                         """[{"ticks":1,"held":["Reset","Reset"]}]""",
                                         """[{"ticks":1,"taps":[],"taps":[]}]""",
                                         """[{"ticks":1,"taps":null}]""",
                                         """[{"ticks":1,"held":[null]}]""",
                                         """[{"ticks":1,"held":["MoveUp"]}]""" })
        {
            File.WriteAllText(bad, json);
            var result = await Child(player, Path.Combine(root, $"Bad-{++count}.log"),
                ["--scene", scene, "--library", pack, "--scripts", trusted, "--input", bad, "--frames", "1",
                 "--diagnostics"]);
            Check(result.Code != 0 && !result.Log.Contains("Library ready"), "Player accepted invalid input " + json);
        }
        foreach (string[] options in new string[][] {
                     ["--apply-at", "0"], ["--apply-at", "101"], ["--apply-at", "1", "--reload-at", "2"],
                     ["--apply-at", "2", "--apply-at", "3"], ["--window-check", "--apply-at", "1"],
                     ["--reload-from", updated], ["--apply-at", "1", "--reload-from", updated, "--reload-from", pack],
                     ["--window-check", "--reload-at", "2", "--reload-from", updated],
                     ["--bindings", bad], ["--bindings", alternate, "--bindings", space],
                     ["--input", input, "--input", input] })
        {
            var result = await Child(player, Path.Combine(root, $"BadSchedule-{++count}.log"),
                ["--scene", scene, "--library", pack, "--scripts", trusted, "--frames", "100", "--diagnostics", .. options]);
            Check(result.Code != 0 && !result.Log.Contains("Library ready"), "Player accepted an invalid schedule");
        }
        Console.WriteLine($"Verified source and pack playback, live edits, remapped controls, tap and hold replays, rejection and MCP. Replayed edit on frame {observed}.");
    }
}

