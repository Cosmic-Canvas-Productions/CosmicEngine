using Cosmic.Tools;
using ModelContextProtocol.Client;
using System.IO;
using System.Numerics;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task InspectRecording(string[] args)
    {
        Require(args is [var app,"--scene",_,"--library",_,"--game-id",_,"--replay",_,"--scripts",_,"--stdio","--reload-scripts"]
            && Path.IsPathFullyQualified(app) && Path.GetFileName(app)=="Cosmic.Tools.dll",
            "Unexpected headless replay configuration.");
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(2));
        await using var agent=await McpClient.CreateAsync(new StdioClientTransport(new()
        {
            Name="Recording inspector",Command="dotnet",Arguments=args,StandardErrorLines=Console.Error.WriteLine
        }),cancellationToken:limit.Token);
        var play=new GameSession(agent,Path.GetDirectoryName(args[8])!,limit.Token);
        var page=await play.Call("play_inputs",new(){ ["offset"]=65535 });
        Require(page.GetProperty("ticks").GetInt32()==65540 && page.GetProperty("next").GetInt32()==65540,
            "The recording page at the old tick limit was incomplete.");
        var state=await play.Call("scene_status");
        string Revision()=>state.GetProperty("revision").GetString()!;
        state=await play.Call("play_begin",new(){ ["revision"]=Revision() });
        int remaining=65540;
        while (remaining>0)
        {
            var progress=await play.Call("play_replay",new(){ ["revision"]=Revision() });
            remaining=Math.Max(0,remaining-1200);
            state=progress.GetProperty("state");
            Require(progress.GetProperty("remaining").GetInt32()==remaining &&
                    (remaining!=0 || progress.GetProperty("matched").GetBoolean()),
                    "MCP replay lost ticks or failed to match.");
        }
        var result=await play.Call("play_observe",new(){ ["revision"]=Revision(),["id"]="1",["script"]="807" });
        var values=result.GetProperty("fields").EnumerateArray().Select(f=>f.GetProperty("value").GetProperty("integer").GetInt32());
        Require(values.SequenceEqual([65540,-1,237]),"The MCP inspector returned incorrect final gameplay fields.");
        await play.Call("play_end",new(){ ["revision"]=Revision() });
        Console.WriteLine("MCP matched 65,540 ticks in 55 replay calls with the recorded seed and inputs.");
    }

    // Produce verified recordings with the installed game's assembly. Inputs
    // change on both sides of the old 65,536-tick limit, a page boundary.
    private static void RecordInspection(string root,string output)
    {
        var game=GameWorkspace.ReadLayout(root);
        using var scripts=new ScriptSource(game.AssemblyPath);
        Directory.CreateDirectory(output);
        void Record(Guid id,string name)
        {
            using var project=scripts.Open(game.Scene,null,game.Assets,id);
            project.ReplaySeed=237;
            project.Play(project.State.Revision);
            var writer=new InputReplay.Recorder(project.Actions);
            writer.Observe(project);
            void Step(int count,int wind)
            {
                TickInput input=new(new Vector2(wind,0),default);
                project.AdvanceInput(project.State.Revision,(uint)count,input);
                for (int i=0;i<count;++i) writer.Add(input);
                writer.Observe(project);
            }
            Step(65535,0);
            Step(1,-1);
            Step(2,1);
            Step(2,-1);
            var trace=writer.Finish(project);
            Require(trace.Ticks==65540 && trace.Origin?.Game==id && trace.Checks.Length==3 &&
                    trace.Checks[^1].Contributors==1,"Missing long replay evidence.");
            trace.SaveNew(Path.Combine(output,name));
            project.Stop(project.State.Revision);
        }

        Record(game.Id,"Project Ω.creplay");
        Record(Guid.Empty,"Loose.replay");
        Record(Guid.NewGuid(),"Other.creplay");

        // The original format had neither project metadata nor a seed.
        using var legacy=scripts.Open(game.Scene,null,game.Assets);
        legacy.Play(legacy.State.Revision);
        legacy.Advance(legacy.State.Revision,8);
        InputReplay.Capture(legacy.Actions,new TickInput[8],legacy.WorldDigest(legacy.State.Revision))
            .SaveNew(Path.Combine(output,"Legacy.creplay"));
        legacy.Stop(legacy.State.Revision);
    }
}
