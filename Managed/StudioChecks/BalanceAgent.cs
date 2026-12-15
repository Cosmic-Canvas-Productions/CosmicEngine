using System.IO;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task BalanceAgent(string output,string? entry,string? cache,string? config)
    {
        var launch=await StudioGame.Create("balance",output,entry,cache,config);
        var game=launch.Workspace;
        var original=File.ReadAllBytes(game.Scene);
        var sources=game.Capture().Digest;
        var expected=await Pilot(game,output);

        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(4));
        await using var agent=await launch.Start(limit.Token);
        var session=new GameSession(agent,output,limit.Token);
        await session.Begin();
        async Task<BalanceState> Watch()
        {
            var values=await session.ReadFields("1","1");
            int Count(string key)=>values[key].GetProperty("integer").GetInt32();
            float Number(string key)=>values[key].GetProperty("number").GetSingle();
            return new(Count("Score"),Number("Target"),Number("Position"),Number("Speed"),Number("Angle"),
                Number("Progress"),values["Complete"].GetProperty("boolean").GetBoolean(),Count("ElapsedTicks"));
        }
        var authored=await session.HashWorld();
        string initial=await session.Capture("Initial");
        var bounds=await session.Call("scene_bounds",new(){["revision"]=session.Revision,["id"]="1"});
        Require(bounds.GetProperty("meshes").GetInt32()>20,"Beam geometry missing");
        await session.Change("play_begin");
        var frame=await Watch();
        var physics=await session.Call("play_physics",new(){["revision"]=session.Revision});
        Require(physics.GetProperty("stats").GetProperty("bodies").GetInt32()==6,"Missing balance bodies");
        int elapsed=0;
        List<int> scores=[];
        while (!frame.Complete && elapsed<3600)
        {
            var move=InputFor(frame);
            await session.Change("play_step",new()
            {
                ["ticks"]=BalanceInterval,["horizontal"]=move.Side,
                ["held"]=move.Brake ? new[]{"Brake"} : Array.Empty<string>()
            });
            var next=await Watch();
            elapsed+=BalanceInterval;
            if (elapsed==120)
                Require(await session.Capture("Tilt")!=initial && next.Angle<0,"A held key did not tilt the beam");
            if (next.Score!=frame.Score)
            {
                scores.Add(elapsed);
                if (scores.Count==1) await session.Capture("First");
            }
            frame=next;
        }
        Require(frame.Complete && elapsed+120==expected.Ticks && frame.Ticks==expected.Finish &&
            expected.Scores.SequenceEqual(scores),"Independent controller did not finish on the same ticks");
        await session.Change("play_step",new(){["ticks"]=120});
        string final=await session.Capture("Solved");
        Require(await Watch()==expected.Settled && await session.HashWorld()==expected.World && final!=initial,
            "The Studio run diverged from the headless game");
        await session.Change("play_step",new(){["taps"]=new[]{"Restart"}});
        Require(await Watch() is { Score:0,Ticks:0,Complete:false },"The R action failed through MCP");
        await session.Change("play_end");
        Require(await session.HashWorld()==authored && await session.Capture("Stopped")==initial &&
            File.ReadAllBytes(game.Scene).SequenceEqual(original) && game.Capture().Digest==sources,
            "Play or stop changed the authored scene, lighting or script sources");
        Console.WriteLine($"Balance MCP {session.Calls} calls, 3/3 in {expected.Finish} ticks, {session.Count} transforms, world={expected.World}");
    }
}
