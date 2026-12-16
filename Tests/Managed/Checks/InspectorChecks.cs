using Cosmic;
using System.Diagnostics;
using System.Numerics;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

internal static class InspectorChecks
{
    internal static async Task Run(string path, string folder, string host)
    {
        using var limit = new CancellationTokenSource(TimeSpan.FromSeconds(90));
        async Task<JsonElement> Run(string scene, string[] options, bool success = true, bool trusted = true)
        {
            var launch = new ProcessStartInfo("dotnet")
            {
                RedirectStandardOutput = true, RedirectStandardError = true, UseShellExecute = false, CreateNoWindow = true
            };
            launch.ArgumentList.Add(Path.GetFullPath(host));
            launch.ArgumentList.Add("--scene");
            launch.ArgumentList.Add(scene);
            if (trusted)
            {
                launch.ArgumentList.Add("--scripts");
                launch.ArgumentList.Add(typeof(FollowProbe).Assembly.Location);
            }
            launch.ArgumentList.Add("--inspect");
            foreach (var option in options) launch.ArgumentList.Add(option);
            using var child = Process.Start(launch) ?? throw new Exception("Could not start the inspector");
            var log = child.StandardError.ReadToEndAsync();
            var output = child.StandardOutput.ReadToEndAsync();
            try { await child.WaitForExitAsync(limit.Token); }
            finally
            {
                if (!child.HasExited) { child.Kill(); await child.WaitForExitAsync(); }
            }
            string text = await output, errors = await log;
            Check((child.ExitCode == 0) == success && (success || errors.Contains("Cosmic: ")),
                  "Unexpected inspector result " + errors + text);
            return success ? JsonSerializer.Deserialize<JsonElement>(text) : default;
        }

        string[] component = ["--object", "1", "--component", "2101"];
        var index = await Run(path, []);
        Check(index.GetProperty("objects").GetArrayLength() == 2, "Inspector index");
        var unloaded = await Run(path,component,true,false);
        Check(unloaded.GetProperty("values").GetArrayLength() == 6 &&
              !unloaded.GetProperty("registered").GetBoolean(), "Stored inspector values require an assembly");
        string edited = Path.Combine(folder,"Script overrides Ω.scene.json");
        var saved = await Run(path,[.. component, "--set", "Gain=2", "--set", "2=1.5, 0, -4",
            "--set", "Target=2", "--set", "Enabled=true", "--set", "Priority=9", "--set", "Caption=Ω = 5 ✦",
            "--save-as", edited]);
        Check(saved.GetProperty("values").GetArrayLength() == 6, "Inspector lost fields");
        using (var game = new Project(edited, typeof(FollowProbe).Assembly))
        {
            game.Play(game.State.Revision);
            game.Advance(game.State.Revision,1);
            Check(game.Find(1).Local.Translation == new Vector3(9.5f,9,-4) && FollowProbe.LastCaption == "Ω = 5 ✦",
                  "Player lost edited script data");
        }
        byte[] source = File.ReadAllBytes(edited);
        string reduced = Path.Combine(folder,"Cleared.scene.json");
        var reset = await Run(edited, [.. component, "--reset", "Gain", "--reset", "6", "--save-as", reduced]);
        Check(reset.GetProperty("values").GetArrayLength() == 4, "Single-field reset changed other fields");
        string temp = Path.Combine(folder,"Invalid.scene.json");
        foreach (string[] bad in new string[][] {
                     ["--set","Gain=3","--set","1=1"], ["--set","Gain=4.5"], ["--set","Gain=1e-49"],
                     ["--set","Offset=3,1"], ["--set","Target=4"], ["--set","Enabled=1"], ["--set","Hidden=3"],
                     ["--attach"], ["--reset","6","--detach"], ["--set","Priority=1.5"], ["--set","Priority=2147483648"]
                 })
        {
            await Run(edited,[.. component, .. bad, "--save-as", temp],false);
            Check(!File.Exists(temp), "Invalid edit published a file");
        }
        await Run(edited,[.. component, "--set","1=3","--save-as",edited],false);
        await Run(edited,[.. component, "--reset","6","--save-as",temp],false,false);
        Check(!File.Exists(temp) && File.ReadAllBytes(edited).SequenceEqual(source), "Failed edit changed a document");
        string detached = Path.Combine(folder,"Detached.scene.json"), attached = Path.Combine(folder,"Attached.scene.json");
        await Run(edited,[.. component, "--detach","--save-as",detached]);
        var restored = await Run(detached,[.. component,"--attach","--set","Target=0","--save-as",attached]);
        Check(restored.GetProperty("values").GetArrayLength() == 1, "Reattachment restored detached fields");
        Console.WriteLine("Local inspector, typed edits, Unicode, play, reset, detach, reattach and save-new protections passed");
    }
}

