using Cosmic;
using System.IO;
using System.Numerics;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task HighlineAgent(string output,string? entry,string? cache,string? config)
    {
        var launch=await StudioGame.Create("highline",output,entry,cache,config);
        var game=launch.Workspace;
        var original=File.ReadAllBytes(game.Scene);
        var sources=game.Capture().Digest;
        var (run,trace)=await Traverse(game,output);

        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(4));
        await using var agent=await launch.Start(limit.Token);
        var session=new GameSession(agent,output,limit.Token);
        await session.Begin("play_test_moves","play_trace_capsule","play_timing_summary");
        var authored=await session.HashWorld();
        string initial=await session.Capture("Initial");

        async Task<CourierState> Read()
        {
            var fields=await session.ReadFields("1","7301");
            int Count(string key)=>fields[key].GetProperty("integer").GetInt32();
            bool Flag(string key)=>fields[key].GetProperty("boolean").GetBoolean();
            Vector3 V(string key)
            {
                var v=fields[key].GetProperty("vector");
                return new(v[0].GetSingle(),v[1].GetSingle(),v[2].GetSingle());
            }
            return new(V("Position"),V("Velocity"),V("SupportNormal"),Flag("Grounded"),
                Count("Stars"),Count("Jumps"),Count("Falls"),Flag("Complete"),Count("TravelTicks"));
        }

        await session.Change("play_begin");
        var start=await Read();
        var current=start.Position;
        var stats=await session.Call("play_physics",new(){["revision"]=session.Revision});
        Require(stats.GetProperty("stats").GetProperty("bodies").GetInt32()==19,"Missing course bodies");
        var point=new[]{current.X,current.Y,current.Z};
        var a=new {position=point,velocity=new[]{2,-.15f,0},radius=.26f,halfCylinderLength=.32f,mask=1};
        var b=new {position=point,velocity=new[]{2,6.25f,0},radius=.26f,halfCylinderLength=.32f,mask=1};
        var proposal=await session.Call("play_test_moves",new(){["revision"]=session.Revision,["moves"]=new[]{a,b}});
        var moves=proposal.GetProperty("results");
        Require(moves[0].GetProperty("support").GetString()=="floor" &&
            moves[1].GetProperty("position")[1].GetSingle()>current.Y+.04f &&
            await Read()==start && await session.HashWorld()==authored,"Testing moves changed the course");
        File.WriteAllText(Path.Combine(output,"Moves.json"),proposal.GetRawText());

        int tick=0;
        var commands=new List<object>();
        foreach (var sample in run.Points)
        {
            while (tick<sample.Tick)
            {
                int count=trace.RunLength(tick,sample.Tick-tick);
                var input=trace.Samples[tick];
                var taps=input.Buttons.Pulses==0 ? Array.Empty<string>() : new[]{"Jump"};
                commands.Add(new {ticks=count,horizontal=input.Move.X,taps});
                await session.Change("play_step",new()
                {
                    ["ticks"]=count,["horizontal"]=input.Move.X,["taps"]=taps
                });
                tick+=count;
            }
            var state=await Read();
            var digest=await session.HashWorld();
            Require(state==sample.State && digest==sample.Digest,$"MCP diverged at {sample.Label} ({tick})");
            if (sample.Label=="Launch")
            {
                var move=new
                {
                    position=new[]{state.Position.X,state.Position.Y,state.Position.Z},
                    velocity=new[]{3.8f,6.25f,0}, radius=.26f, halfCylinderLength=.32f,
                    ignore="1", mask=1, slopeDegrees=44, stepUp=.28f, snapDown=.28f
                };
                var preview=await session.Call("play_trace_capsule",new()
                {
                    ["revision"]=session.Revision, ["move"]=move, ["gravityY"]=-18,
                    ["steps"]=run.Flight.Length, ["stride"]=2
                });
                File.WriteAllText(Path.Combine(output,"Preview.json"),preview.GetRawText());
                var points=preview.GetProperty("samples");
                var steps=Enumerable.Range(1,run.Flight.Length)
                    .Where(i=>i==1 || i%2==0 || i==run.Peak || i==run.Landing).ToArray();
                Require(preview.GetProperty("peakStep").GetInt32()==run.Peak &&
                    preview.GetProperty("landingStep").GetInt32()==run.Landing &&
                    points.GetArrayLength()==steps.Length,"MCP jump timing differs");
                for (int i=0;i<steps.Length;i++)
                {
                    var v=points[i].GetProperty("result").GetProperty("position");
                    Require(points[i].GetProperty("step").GetInt32()==steps[i] &&
                        new Vector3(v[0].GetSingle(),v[1].GetSingle(),v[2].GetSingle())==run.Flight[steps[i]-1],
                        "MCP jump position differs");
                }
                Require(await Read()==state && await session.HashWorld()==digest,"MCP prediction advanced the game");
            }
            Require(await session.Capture(sample.Label)!=initial,"The course camera did not move");
        }
        Require(tick==run.Ticks && await Read() is { Complete:true,Stars:3,Falls:0,Jumps:3 },
            "MCP did not finish Highline");
        File.WriteAllText(Path.Combine(output,"Input.json"),
            JsonSerializer.Serialize(commands,new JsonSerializerOptions{WriteIndented=true}));

        await session.Change("play_step",new(){["taps"]=new[]{"Restart"}});
        await session.Change("play_step",new(){["ticks"]=12});
        Require(await Read() is { Stars:0,Jumps:0,Falls:0,Ticks:0,Complete:false,Grounded:true },"MCP restart");
        await session.Change("play_end");
        Require(await session.HashWorld()==authored && await session.Capture("Stopped")==initial &&
            File.ReadAllBytes(game.Scene).SequenceEqual(original) && game.Capture().Digest==sources,
            "Stopping the course changed the authored scene, lighting or sources");
        Console.WriteLine($"Highline MCP {session.Calls} calls, {run.Points.Length} pose checks, {session.Count} transforms, world={run.World}");
    }
}
