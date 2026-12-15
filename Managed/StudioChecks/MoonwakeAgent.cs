using Cosmic;
using System.IO;
using System.Numerics;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task MoonwakeAgent(string output,string? entry,string? cache,string? config)
    {
        var launch=await StudioGame.Create("moonwake",output,entry,cache,config);
        var game=launch.Workspace;
        var original=File.ReadAllBytes(game.Scene);
        var sources=game.Capture().Digest;
        var (run,trace)=await Sail(game,output);

        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(4));
        await using var agent=await launch.Start(limit.Token);
        var session=new GameSession(agent,output,limit.Token);
        await session.Begin("play_pools","play_observe_batch","play_physics");
        string authored=await session.HashWorld();
        int rows=session.Count;
        string initial=await session.Capture("Initial");

        async Task<Voyage> Read()
        {
            var fields=await session.ReadFields("1","7401");
            int N(string key)=>fields[key].GetProperty("integer").GetInt32();
            float X(string key)=>fields[key].GetProperty("number").GetSingle();
            bool B(string key)=>fields[key].GetProperty("boolean").GetBoolean();
            return new(N("Wave"),N("Caught"),N("Score"),B("Playing"),B("Complete"),
                N("Issued"),N("Settled"),N("Cleared"),B("Retry"),X("Position"),X("NextX"),N("LitMask"),N("MissMask"));
        }

        async Task Compare(Sailing sample)
        {
            var pools=await session.Call("play_pools",new(){["revision"]=session.Revision,["template"]="2"});
            var slots=pools.GetProperty("instances");
            Require(pools.GetProperty("total").GetInt32()==4 && slots.GetArrayLength()==4 &&
                pools.GetProperty("state").GetProperty("revision").GetString()==session.Revision,
                "Incomplete MCP lantern pool");
            var ids=slots.EnumerateArray().Select(i=>i.GetProperty("root").GetString()!).ToArray();
            var table=await session.Call("play_observe_batch",new()
            {
                ["revision"]=session.Revision,["script"]="7402",["ids"]=ids
            });
            Require(table.GetProperty("state").GetProperty("revision").GetString()==session.Revision &&
                table.GetProperty("columns").EnumerateArray().Select(i=>i.GetProperty("name").GetString())
                    .SequenceEqual(["Drop","Uses","Falling","Launch"]),"Lantern observation schema");
            var observed=table.GetProperty("rows");
            for (int i=0;i<4;i++)
            {
                var slot=slots[i];
                var values=observed[i].GetProperty("values");
                var v=values[3].GetProperty("vector");
                Vector3 position=new(v[0].GetSingle(),v[1].GetSingle(),v[2].GetSingle());
                var lamp=sample.Lamps[i];
                Require(slot.GetProperty("ordinal").GetInt32()==i &&
                    slot.GetProperty("serial").GetString()==lamp.Serial.ToString() &&
                    slot.GetProperty("ageTicks").GetString()==lamp.Age.ToString() &&
                    slot.GetProperty("status").GetString()==lamp.Status.ToString().ToLowerInvariant() &&
                    slot.GetProperty("tag").GetUInt32()==lamp.Tag && ids[i]==lamp.Id.ToString() &&
                    observed[i].GetProperty("id").GetString()==ids[i] &&
                    values[0].GetProperty("integer").GetInt32()==lamp.Drop &&
                    values[1].GetProperty("integer").GetInt32()==lamp.Uses &&
                    values[2].GetProperty("boolean").GetBoolean()==lamp.Falling && position==lamp.Launch,
                    $"MCP disagreed on lantern {i} at {sample.Label}");
            }
            if (sample.Label is "Queued" or "Return")
            {
                File.WriteAllText(Path.Combine(output,sample.Label+"Pool.json"),pools.GetRawText());
                File.WriteAllText(Path.Combine(output,sample.Label+"Fields.json"),table.GetRawText());
            }
        }

        await session.Change("play_begin");
        Require(session.Count==rows+9,"Unexpected live object count");
        var commands=new List<object>();
        int tick=0;
        foreach (var sample in run.Points)
        {
            while (tick<sample.Tick)
            {
                int count=trace.RunLength(tick,sample.Tick-tick);
                var input=trace.Samples[tick];
                var taps=input.Buttons.Pulses==0 ? Array.Empty<string>() : new[]{"Sail"};
                commands.Add(new {ticks=count,horizontal=input.Move.X,taps});
                await session.Change("play_step",new()
                {
                    ["ticks"]=count,["horizontal"]=input.Move.X,["taps"]=taps
                });
                tick+=count;
            }
            await Compare(sample);
            Require(await Read()==sample.State && await session.HashWorld()==sample.World,
                $"MCP state, visibility or pose diverged at {sample.Label} ({tick})");
            Require(await session.Capture(sample.Label)!=initial,"Play failed to hide the original template");
        }
        Require(tick==run.Ticks && await Read() is { Complete:true,Score:18,Cleared:3 },
            "MCP did not finish Moonwake");
        File.WriteAllText(Path.Combine(output,"Input.json"),
            JsonSerializer.Serialize(commands,new JsonSerializerOptions{WriteIndented=true}));

        await session.Change("play_step",new(){["taps"]=new[]{"Restart"}});
        await session.Change("play_step",new(){["ticks"]=12});
        Require(await Read() is { Score:0,Wave:1,Cleared:0,Playing:false,Complete:false },"MCP restart");
        await session.Change("play_end");
        Require(session.Count==rows && await session.HashWorld()==authored && await session.Capture("Stopped")==initial &&
            File.ReadAllBytes(game.Scene).SequenceEqual(original) && game.Capture().Digest==sources,
            "Stopping Moonwake changed the authored scene, lighting or sources");
        Console.WriteLine($"Moonwake MCP {session.Calls} calls, {run.Points.Length} pose checks, {rows} authored transforms, world={run.World}");
    }
}
