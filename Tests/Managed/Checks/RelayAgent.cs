using System.Numerics;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

internal static partial class RelayChecks
{
    internal static async Task Agent(string configuration, string folder)
    {
        var config = JsonSerializer.Deserialize<JsonElement>(await File.ReadAllTextAsync(configuration))
            .GetProperty("mcpServers").GetProperty("cosmic");
        var args = config.GetProperty("args").EnumerateArray().Select(p=>p.GetString()!).ToArray();
        bool preview = args.Contains("--preview");
        Check(args.Contains("--stdio") && args.Contains("--replay") && args.Contains("--scripts") &&
              args.Contains("--reload-scripts") && args.Contains("--diagnostics") && args.Contains("--catalog") &&
              !args.Contains("--save-directory"),"Incomplete Relay client configuration");
        using var limit = new CancellationTokenSource(TimeSpan.FromMinutes(5));
        await using var scene = await SceneClient.Connect(config.GetProperty("command").GetString()!,args,limit.Token);

        var objects = await scene.Objects();
        string authored = MeridianChecks.Digest(objects);
        string Id(string name) => objects.EnumerateArray().Single(o=>o.GetProperty("name").GetString()==name)
                                 .GetProperty("id").GetString()!;
        string id = Id("Marble");
        string script = objects.EnumerateArray().Single(o=>o.GetProperty("id").GetString()==id)
                        .GetProperty("scripts").EnumerateArray().Single().GetString()!;
        var description = await scene.Call("scene_script_fields",new() { ["id"]=id, ["script"]=script });
        Check(description.GetProperty("observations").GetArrayLength()==8,"Missing marble fields");
        var expected = JsonSerializer.Deserialize<JsonElement>(await File.ReadAllTextAsync(Path.Combine(folder,"Lap.json")));
        string world = expected.GetProperty("world").GetString()!;
        int lap = expected.GetProperty("lap").GetInt32(), ticks = expected.GetProperty("ticks").GetInt32();

        async Task<Frame> Read()
        {
            var fields = await scene.Watch(id,script);
            int Count(string name) => fields[name].GetProperty("integer").GetInt32();
            Vector3 Get(string name)
            {
                var v = fields[name].GetProperty("vector");
                return new(v[0].GetSingle(),v[1].GetSingle(),v[2].GetSingle());
            }
            return new(Count("Score"),Get("Target"),Get("Position"),Get("Velocity"),
                fields["Complete"].GetProperty("boolean").GetBoolean(),Count("LapTicks"),Count("GateHits"));
        }

        // Change the real course, let the game reject it, then use undo
        // and play it again through this same connection.
        await scene.Change("scene_delete",new() { ["id"]=Id("Pad 3") });
        await scene.ExpectFailure("play_begin",new() { ["revision"]=scene.Revision });
        var failed = await scene.Refresh();
        var logs = (await scene.Call("play_logs")).GetProperty("records");
        Check(!failed.GetProperty("playing").GetBoolean() && logs.EnumerateArray().Any(log =>
              log.GetProperty("phase").GetString()=="Ready" && log.GetProperty("failed").GetBoolean() &&
              log.GetProperty("message").GetString()!.Contains("Missing pad 3",StringComparison.Ordinal)),
              "Missing registration was not reported");
        await scene.Change("scene_undo");
        Check(MeridianChecks.Digest(await scene.Objects())==authored,"Undo did not restore the board");
        await scene.Change("scene_set_script_fields",new() { ["id"]=id, ["script"]=script,
            ["values"]=new[] { new { field=2,integer=4 } } });
        await scene.Change("play_begin");
        string stale = scene.Revision;
        int elapsed = 0;
        var current = await Read();
        Check(current is { Score:0, Ticks:0, Complete:false },"Dirty course at tick zero");
        bool midway = false;
        while (!current.Complete && elapsed<ticks)
        {
            var input = Steer(current);
            await scene.Change("play_step",new() { ["ticks"]=Interval,["horizontal"]=input.X,["vertical"]=input.Y });
            elapsed += Interval;
            if (elapsed==Interval) await scene.ExpectFailure("play_step",new() { ["revision"]=stale });
            current = await Read();
            if (preview && !midway && current.Score==3)
            {
                await scene.Preview(Path.Combine(folder,"Midway.png"));
                midway = true;
            }
        }
        Check(current is { Score:6, Complete:true } && current.Ticks==lap && current.Hits==expected.GetProperty("hits").GetInt32(),
              "MCP failed to complete the lap");
        await scene.Change("play_step",new() { ["ticks"]=ticks-elapsed });
        Check(MeridianChecks.Digest(await scene.Objects())==world,"MCP solved a different world");
        string image = preview ? await scene.Preview(Path.Combine(folder,"Finish.png")) : "";
        await scene.Change("play_step",new() { ["taps"]=new[] { "NewLap" } });
        Check(await Read() is { Score:0, Ticks:0, Hits:0, Complete:false },"Lap reset failed");
        await scene.Change("play_end");
        await scene.Change("scene_undo");
        await scene.Change("play_begin");
        await scene.Change("play_replay",new() { ["ticks"]=lap-1 });
        Check(await Read() is { Complete:false, Score:5 },"Finish trigger fired too early");
        await scene.Change("play_replay",new() { ["ticks"]=1 });
        Check(await Read() is { Complete:true, Score:6 },"Missed finish trigger");
        var report = await scene.Change("play_replay",new() { ["ticks"]=ticks-lap });
        Check(report.GetProperty("matched").GetBoolean() && report.GetProperty("world").GetString()==world,
              "Relay replay mismatch");
        if (preview)
            Check(midway && image==await scene.Preview(Path.Combine(folder,"Replay.png"),true),
                  "The final replay image changed");
        await scene.Change("play_end");
        Check(MeridianChecks.Digest(await scene.Objects())==authored,"Physics persisted in the edit world");
        Console.WriteLine($"Relay MCP solved 6/6 in {lap} ticks, hits={current.Hits} calls={scene.Calls} replay={world}");
    }
}
