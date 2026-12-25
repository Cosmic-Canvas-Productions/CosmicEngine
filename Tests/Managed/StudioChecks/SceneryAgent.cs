using Cosmic.TestAssets;
using Cosmic.Tools;
using System.IO;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Use the complete path, including a fresh Studio process and the
    // exported executable. The fixture has two kites sharing one rigid
    // mesh and a skinned sail. The actor is deliberately not object 1.
    private static async Task SceneryAgent(string? entry,string output,string? cache,
                                         string? config=null,string? exportConfig=null)
    {
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(5));
        var cancel=limit.Token;
        StudioGame launch;
        if (config==null)
        {
            Require(!Path.Exists(output),"Choose a new test directory");
            string file=CharacterFixture.Write(Path.Combine(output,"Model"),true);
            var request=CharacterImport.Parse(file,["--size","32","--pose-slots","1","--scenery"]);
            var project=await GameWorkspace.FromCharacter(Path.Combine(output,"Sail & kites"),"Harbor",request,cancel);
            var game=project.Workspace;
            launch=new(game,[entry!,"--project",game.Manifest,"--trust-project","--cache",cache!,"--stdio"],output);
        }
        else launch=await StudioGame.Create("",output,null,null,config);
        var source=launch.Workspace;
        var before=File.ReadAllBytes(source.Scene);
        string digest;
        await using (var agent=await launch.Start(cancel))
        {
            var play=new GameSession(agent,output,cancel);
            await play.Begin("play_step","studio_animations","studio_frame");
            Require(play.Count==5,"The scenery hierarchy was lost");
            var list=await play.Call("scene_list",new(){["offset"]=0,["limit"]=5});
            var rows=list.GetProperty("objects").EnumerateArray().ToDictionary(
                row=>row.GetProperty("id").GetString()!,row=>row);
            string Field(string id,string name)=>rows[id].GetProperty(name).GetString()!;
            Require(Field("1","name")=="Port" && Field("3","name")=="Starboard" &&
                    Field("2","name")=="Rigging" && Field("1","parent")=="2" && Field("3","parent")=="2" &&
                    Field("4","name")=="Performer" && Field("5","name")=="Camera","Wrong scenery object IDs");
            var original=await play.HashWorld();
            await play.Change("play_begin");
            Task<JsonElement> Cursors(string id)=>play.Call("studio_animations",new()
            {
                ["revision"]=play.Revision,["id"]=id,["offset"]=0,["limit"]=3
            });
            foreach (string rigid in new[]{"1","2","3","5"})
            {
                var response=await Cursors(rigid);
                Require(response.GetProperty("active").GetInt32()==1 &&
                    (!response.TryGetProperty("playback",out var value) || value.ValueKind==JsonValueKind.Null),
                    "A prop or camera acquired a skin");
            }
            var input=new List<object>();
            var cursors=new List<JsonElement>();
            async Task<JsonElement> Pose(int ticks,int target,int local,string name,params string[] taps)
            {
                input.Add(new { ticks,taps });
                await play.Change("play_step",new(){["ticks"]=ticks,["taps"]=taps});
                var sample=(await Cursors("4")).GetProperty("playback");
                var to=sample.GetProperty("to");
                Require(sample.GetProperty("objectId").GetString()=="4" &&
                    sample.GetProperty("script").GetString()=="47001" &&
                    to.GetProperty("clip").GetInt32()==target && to.GetProperty("tick").GetString()==local.ToString() &&
                    await play.HashWorld()==original,"Clip change moved the stage or lost its controller");
                cursors.Add(sample);
                await play.Capture(name);
                return sample;
            }
            await Pose(12,0,12,"Straight");
            var blend=await Pose(13,1,12,"Blend","NextClip");
            Require(Math.Abs(blend.GetProperty("weight").GetDouble()-.5)<1e-6,"Missing half turn");
            var turn=await Pose(55,1,67,"Turn");
            string[] images=["Straight","Blend","Turn"];
            var frames=images.Select(name=>File.ReadAllBytes(Path.Combine(output,name+".png"))).ToArray();
            Require(!frames[0].SequenceEqual(frames[1]) && !frames[0].SequenceEqual(frames[2]) &&
                    !frames[1].SequenceEqual(frames[2]),"The sail did not move in front of the kites");
            digest=CharacterDigest(original,turn);
            File.WriteAllBytes(Path.Combine(output,"Input.json"),JsonSerializer.SerializeToUtf8Bytes(input));
            File.WriteAllBytes(Path.Combine(output,"Cursors.json"),JsonSerializer.SerializeToUtf8Bytes(cursors));
            await play.Change("play_end");
            Require(await play.HashWorld()==original,"Play changed the authored scene");
            Console.WriteLine($"Harbor MCP matched {play.Calls} calls, 3 poses, 5 objects and world {digest}");
        }
        var writer=launch with { Arguments=launch.ExportArguments(exportConfig),
            Folder=Directory.CreateDirectory(Path.Combine(output,"Publisher")).FullName };
        var build=await PublishCharacter(writer,cancel,scenery:true);
        Require(File.ReadAllBytes(source.Scene).AsSpan().SequenceEqual(before),"Character export modified the scene");
        var verify=await RunCourse(build,output,cancel,"Verify",true,"--verify-build");
        Require(verify.Contains("Verified Harbor,") && verify.Contains("5 objects"),"Wrong game exported");
        string path=Path.Combine(output,"Harbor.creplay");
        async Task<byte[]> Play(string stage,string executable,params string[] args)
        {
            string image=Path.Combine(output,stage+".png");
            var log=await RunStandalonePlayer(executable,output,cancel,stage,true,["--verify","--diagnostics","--validation",
                "--size","480x270","--pipeline-cache",launch.Arguments[5],"--no-checkpoints","--capture",image,..args]);
            Require(log.Contains("Character ready controllers=1 slots=1 clips=3 joints=2") &&
                    log.Contains("Headless replay matched all 5 world matrices at tick 80") &&
                    log.Contains("droppedTicks=0 world="+digest) && log.Contains("Managed fixed callback bytes=0") &&
                    log.Contains("Validation errors: 0"),"Mixed character replay lost scene state. "+log);
            return File.ReadAllBytes(image);
        }
        string published=Path.Combine(build,"Play.exe"),tape=Path.Combine(output,"Input.json");
        var player=await Play("Player",published,"--frames","20","--input",tape,"--record",path);
        var replay=await Play("Replay",published,"--replay",path);
        Require(player.AsSpan().SequenceEqual(replay),"Character and scenery replay changed the rendered pose");
        if (config==null && source.EditableLibrary)
        {
            // No motion flags, recording, replay or level index should be
            // needed to animate an ordinary fixed-frame source launch.
            string loose=Path.Combine(GameWorkspace.RuntimeRoot,"bin","Cosmic.Player",
                GameWorkspace.HostConfiguration,"Cosmic.Player.exe");
            var preview=await Play("LooseSource",loose,"--scene",source.Scene,"--library",source.Assets,
                "--scripts",Path.Combine(build,"Scripts","Game.dll"),"--frames","20","--input",tape);
            Require(player.AsSpan().SequenceEqual(preview),"Loose animation and its export rendered different poses");
            Require(File.ReadAllBytes(source.Scene).AsSpan().SequenceEqual(before),"Loose animation modified its source");
        }
        Console.WriteLine("Harbor passed MCP, source verification, 5 objects with a single pose slot and player replay");
    }
}
