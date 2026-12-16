using Cosmic.Tools;
using System.IO;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static void ConfigureRoute(GameWorkspace game)
    {
        File.WriteAllText(Path.Combine(game.Scripts,"Passage.cs"),"""
            using Cosmic;
            [assembly: SaveOnCheckpoint(0)]
            // Use an amount above the exact-integer range of JSON doubles.
            // Credit depends on player input and on which room processed it.
            [GameState(1)]
            public struct ShiftLedger : ISaveState
            {
                [Observe(1)] public ulong Credit;
                [Observe(2)] public uint Nights;
                public uint StateVersion=>1;
                public void WriteState(StateWriter writer)
                {
                    writer.Write(Credit);
                    writer.Write(Nights);
                }
                public void ReadState(ref StateReader reader,uint version,ulong tick)
                {
                    if (version!=1) throw new InvalidOperationException("Unsupported ledger");
                    Credit=reader.ReadUInt64();
                    Nights=reader.ReadUInt32();
                }
            }

            [Script(2)]
            public sealed class Passage : Behaviour
            {
                public Passage()
                {
                    if (Environment.GetEnvironmentVariable("COSMIC_CHECK_NO_PASSAGE")=="1")
                        throw new InvalidOperationException("Constructed during verification");
                }
                [Observe(1)] public int Clock;
                [Observe(2)] public int Horizontal;

                public override void OnStart(ScriptContext item)
                {
                    Clock=checked((int)item.GameTick);
                    var levels=item.Levels;
                    ref var ledger=ref item.GameState<ShiftLedger>();
                    if (!item.IsRestoring)
                    {
                        if (Clock==0) ledger.Credit=9007199254740993UL;
                        if (levels.Current==1) ++ledger.Nights;
                    }
                    // Enter the first destination on demand. Prepare the
                    // return journey ahead of the second crossing.
                    if (!levels.Enabled || (levels.Current==1 && !levels.TryPrepare(0)))
                        throw new InvalidOperationException("Could not prepare destination");
                }

                public override void FixedUpdate(ScriptContext item)
                {
                    Clock=checked((int)item.GameTick);
                    if (item.Move.X>.5f)
                    {
                        ++Horizontal;
                        item.GameState<ShiftLedger>().Credit+=item.Levels.Current==1 ? 3UL : 1UL;
                    }
                    if (Clock==60 && !item.Levels.TryEnter(1) || Clock==180 && !item.Levels.TryEnter(0))
                        throw new InvalidOperationException("Busy destination");
                    if (Clock is 60 or 180) item.TryRequestCheckpoint();
                }
            }
            """);
        string assets=Path.GetDirectoryName(game.Scene)!;
        string folder=Directory.CreateDirectory(Path.Combine(assets,"Levels")).FullName;
        using (var edit=new Project(game.Scene,catalogFile:game.Assets))
        {
            Revision Now()=>edit.State.Revision;
            edit.SetScripts(Now(),2,[2]);
            using (var scene=File.Create(game.Scene)) edit.WriteAuthored(Now(),scene);
            edit.Rename(Now(),1,"Night shift");
            var move=edit.Find(2).Local;
            move.M41+=.77f;
            edit.Transform(Now(),2,0,move);
            edit.Create(Now(),"Bell");
            edit.SaveNew(Now(),Path.Combine(folder,"1.scene.json"));
        }
        File.WriteAllText(Path.Combine(assets,"Game.levels.json"),
            """{"cosmicLevels":1,"levels":[{"id":1,"name":"Night shift"}]}""");
    }

    private static async Task RouteAgent(string? entry,string output,string? cache,
                                         string? config=null,string? exportConfig=null)
    {
        var launch=await StudioGame.Create("desk-fan",output,entry,cache,config);
        var game=launch.Workspace;
        var writer=launch.ExportArguments(exportConfig);
        ConfigureRoute(game);
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(6));
        var expected=new Dictionary<int,string>();
        await FollowRoute(launch,output,expected,limit.Token);
        await RouteProgress(launch,output,limit.Token);
        var inbox=Directory.CreateDirectory(Path.Combine(output,"Publisher")).FullName;
        var publisher=launch with { Arguments=writer,Folder=inbox };
        string build=await ExportRoute(publisher,output,limit.Token);
        await RunExportedRoute(build,output,launch.Arguments[5],expected,limit.Token);
    }

    private static async Task FollowRoute(StudioGame launch,string output,Dictionary<int,string> expected,
                                           CancellationToken cancel)
    {
        await using var agent=await launch.Start(cancel);
        var names=await agent.ListToolsAsync(cancellationToken:cancel);
        Require(!names.Any(t=>t.Name is "studio_export_game" or "studio_export_info" or "checkpoint_status"
            or "checkpoint_save" or "checkpoint_restore"),"Unexpected export or checkpoint access in a default session");
        var play=new GameSession(agent,output,cancel);
        await play.Begin("play_levels","play_game_state","play_step","studio_resume","studio_pause");
        Task<JsonElement> Levels()=>play.Call("play_levels",new(){ ["revision"]=play.Revision });
        static string Read(JsonElement data,string key)=>data.GetProperty(key).GetString()!;
        var index=(await Levels()).GetProperty("levels");
        Require(index.GetArrayLength()==1 && Read(index[0],"id")=="1" && Read(index[0],"name")=="Night shift",
            "Registered levels differ from the saved list");
        var home=await play.HashWorld();
        int objects=play.Count;
        await play.Change("play_begin");
        async Task<string> Walk(int steps,uint id,ulong tick,ulong run,int horizontal,string label)
        {
            if (steps>0) await play.Change("play_step",new(){["ticks"]=steps,["horizontal"]=1});
            var details=await Levels();
            var state=details.GetProperty("state");
            var progress=await play.ReadFields("2","2");
            await CheckCredit(play,run);
            Require(Read(state,"levelId")==id.ToString() && Read(state,"tick")==tick.ToString() &&
                Read(state,"gameTick")==run.ToString() && play.Count==objects+id &&
                progress["Clock"].GetProperty("integer").GetInt32()==(int)run && progress["Horizontal"].GetProperty("integer").GetInt32()==horizontal,
                "The hierarchy, input or script clock did not follow "+label);
            if (run>=60)
            {
                var last=details.GetProperty("last");
                Require(Read(last,"result")=="Entered" && Read(last,"id")==id.ToString() &&
                    Read(last,"runTick")== (id==1 ? "60" : "180"),"Missing crossing receipt");
            }
            string pixels=await play.Capture(label);
            string pose=await play.HashWorld();
            string digest=RouteDigest(pose,run);
            Require(expected.TryAdd((int)run,digest) || expected[(int)run]==digest,"Batching changed the route hash");
            Console.WriteLine($"Shift {label} level={id} local={tick} run={run} scene={pose} frame={pixels}");
            return pixels;
        }
        string morning=await Walk(0,0,0,0,0,"Start");
        string evening=await Walk(60,1,0,60,0,"Evening");
        await Walk(48,1,48,108,48,"Moving");
        string back=await Walk(72,0,0,180,0,"Back");
        string end=await Walk(60,0,60,240,60,"Finish");
        Require(morning==back && morning!=evening && morning!=end,"Level rendering or camera reset failed");
        await play.Change("play_end");
        Require(home==await play.HashWorld(),"The route changed the source scene");
        await play.Change("play_begin");
        await Walk(108,1,48,108,48,"LongStep");
        Require(end==await Walk(132,0,60,240,60,"Across"),"Input batches changed the final frame");
        await play.Change("play_end");

        // The real-time worker must retain its uninterrupted run token
        // through two changes even when local ticks repeat.
        await play.Change("play_begin");
        var started=await play.Call("studio_resume",new(){["revision"]=play.Revision});
        string key=Read(started,"run");
        for (;;)
        {
            await Task.Delay(20,cancel);
            var view=await play.Call("studio_status");
            Require(view.GetProperty("running").GetBoolean() && Read(view,"run")==key,
                "The real-time worker lost its clock at a crossing");
            if (int.Parse(Read(view.GetProperty("state"),"gameTick"))>=210) break;
        }
        var paused=await play.Call("studio_pause",new(){["run"]=key});
        var now=paused.GetProperty("state");
        Require(Read(now,"levelId")=="0" && int.Parse(Read(now,"gameTick"))-int.Parse(Read(now,"tick"))==180,
            "The live game never returned to its starting scene");
        await play.Begin("play_levels");
        await play.Change("play_end");
        Require(home==await play.HashWorld(),"Live play changed the edit document");
        Console.WriteLine($"Shift MCP passed {play.Calls} calls, three round trips, shared input, clocks, camera and history");
    }
}
