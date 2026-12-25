using Cosmic.Tools;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.IO;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task UiAgent(string output,string? entry=null,string? project=null,string? cache=null,
                                      string? config=null,string? exportConfig=null)
    {
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(5));
        var cancel=limit.Token;
        StudioGame launch;
        if (config==null)
        {
            Require(!Path.Exists(output),"Choose a fresh game UI test directory");
            Directory.CreateDirectory(output);
            var workspace=GameWorkspace.Open(project!);
            launch=new(workspace,[entry!,"--project",workspace.Manifest,"--trust-project","--cache",cache!,"--stdio"],output);
        }
        else launch=await StudioGame.Create("",output,null,null,config);
        var source=launch.Workspace;
        Require(source.Name=="Deck controls" && source.Root==Path.Combine(Path.GetDirectoryName(output)!,"Deck controls"),
                "Only run game UI checks on the generated project");

        string world,hash;
        await using (var agent=await launch.Start(cancel))
        {
            var play=new GameSession(agent,output,cancel);
            await play.Begin("play_ui","play_actions","play_step","studio_frame");
            string edit=play.Revision;
            async Task RejectPage(Dictionary<string,object?> values)
            {
                var response=await agent.CallToolAsync("play_ui",values,cancellationToken:cancel);
                Require(response.IsError==true,"An invalid UI request was accepted");
            }
            await RejectPage(new(){["revision"]=edit});
            await play.Change("play_begin");
            await RejectPage(new(){["revision"]=edit});
            foreach (var (key,value) in new[]{("offset",-1),("offset",18),("limit",0),("limit",33),
                ("width",0),("height",32769),("x",77),("y",12)})
                await RejectPage(new(){["revision"]=play.Revision,[key]=value});
            Task<JsonElement> Page(int x,int offset=0,int size=32)=>play.Call("play_ui",
                new(){["revision"]=play.Revision,["offset"]=offset,["limit"]=size,
                      ["width"]=640,["height"]=360,["x"]=x,["y"]=258});
            var first=await Page(65,0,9);
            var last=await Page(135,9);
            static string Field(JsonElement obj,string key)=>obj.GetProperty(key).GetString()!;
            var power=Field(first,"hit");
            var reverse=Field(last,"hit");
            var tail=last.GetProperty("commands");
            Require(power=="Power" && reverse=="Reverse" && first.GetProperty("buttons").GetInt32()==2 &&
                    first.GetProperty("total").GetInt32()==17 && Field(first,"hash")==Field(last,"hash") &&
                    tail.GetArrayLength()==8 && Field(tail[1],"text")=="0°" &&
                    Field(tail[7],"owner")=="1" && Field(tail[7],"script")=="1" &&
                    Field(tail[7],"action")==reverse && tail[7].GetProperty("actionId").GetInt32()==64,
                    "UI hit testing or page order changed");
            var end=await Page(411,17);
            Require((!end.TryGetProperty("hit",out var miss) || miss.ValueKind==JsonValueKind.Null) &&
                    end.GetProperty("commands").GetArrayLength()==0,"Empty UI page or miss changed");
            string initial=play.Revision;
            await play.Change("play_step",new(){["ticks"]=9});
            await RejectPage(new(){["revision"]=initial});
            await play.Capture("Active");
            await play.Change("play_step",new(){["ticks"]=4,["taps"]=new[]{reverse}});
            await play.Capture("Reverse");
            await play.Change("play_step",new(){["ticks"]=12,["taps"]=new[]{power}});
            var page=await Page(60);
            hash=Field(page,"hash");
            var items=page.GetProperty("commands");
            Require(Field(page,"tick")=="25" && Field(items[10],"text")=="1°" &&
                    Field(items[12],"text")=="Reverse rotation" && Field(items[14],"text")=="Resume",
                    "Incorrect paused game UI");
            world=await play.HashWorld();
            await play.Capture("Stopped");
            await play.Change("play_end");
            await RejectPage(new(){["revision"]=play.Revision});
            File.WriteAllText(Path.Combine(output,"Commands.json"),items.GetRawText());
            Console.WriteLine($"UI MCP passed {play.Calls} calls, 12 refusals, 3 views, hash={hash}, world={world}");
        }
        var writer=launch with { Arguments=launch.ExportArguments(exportConfig),
            Folder=Directory.CreateDirectory(Path.Combine(output,"Publisher")).FullName };
        var build=await PublishPanel(writer,cancel);
        await TestPanel(build,output,launch.Arguments[5],world,hash,cancel);
    }

    private static async Task<string> PublishPanel(StudioGame launch,CancellationToken cancel)
    {
        var game=launch.Workspace;
        var saved=game.CaptureExport(new(null,0),cancel);
        string expected=saved.Digest;
        if (File.Exists(Path.Combine(game.Root,"ProjectSettings","Windows.json")))
            Require(expected!=saved.Code,"Saved window profiles were missing from the reviewed export.");
        await using var agent=await launch.Start(cancel);
        var session=new GameSession(agent,launch.Folder,cancel);
        var info=await session.Call("studio_export_info");
        Require(info.GetProperty("sources").GetString()==expected,"UI source changed before review");
        var receipt=await session.Call("studio_export_game",new(){
            ["revision"]=info.GetProperty("revision").GetString(),["sources"]=expected });
        string relative=receipt.GetProperty("directory").GetString()!;
        string root=Path.GetFullPath(relative,game.Root);
        Require(relative=="Builds/"+Path.GetFileName(root) && Path.GetDirectoryName(root)==game.ExportFolder &&
                !File.GetAttributes(root).HasFlag(FileAttributes.ReparsePoint) &&
                receipt.GetProperty("sources").GetString()==expected,"Wrong UI player folder or sources");
        File.WriteAllText(Path.Combine(launch.Folder,"Build.json"),receipt.GetRawText());
        return root;
    }

    private static async Task TestPanel(string build,string output,string cache,string world,string hash,
                                        CancellationToken cancel)
    {
        Task<string> Run(string stage,bool ok,params string[] flags)=>RunCourse(build,output,cancel,stage,ok,flags);
        string recording=Path.Combine(output,"Controls.creplay");
        var result=await Run("Verify",true,"--verify-build");
        Require(result.Contains("Verified Deck controls"),"Wrong game");
        await Run("Unattended",false,"--window-tap","1","1","--frames","8","--no-checkpoints");
        await Run("Outside",false,"--window-check","--window-tap","640","1","--frames","8","--size","640x360","--no-checkpoints");
        async Task<string> Play(string stage,params string[] flags)
        {
            var log=await Run(stage,true,["--raster","--validation","--size","640x360","--no-checkpoints",
                "--diagnostics","--verify","--pipeline-cache",cache,"--capture",Path.Combine(output,stage+".png"),..flags]);
            Require(log.Contains("world="+world) && log.Contains($"Game UI tick=25 hash={hash} commands=17") &&
                log.Contains("Managed fixed callback bytes=0") && log.Contains("Validation errors: 0") &&
                log.Contains("Headless replay matched all 94 world matrices"),"UI export disagrees with Studio. "+log);
            return log;
        }
        var window=await Play("Window","--frames","8","--window-check","--window-tap","135","258",
                              "--record",recording,"--profile","scripts","--profile-csv",Path.Combine(output,"Timing.csv"));
        Require(window.Contains("Window tap action=64"),"The pointer did not hit Reverse");
        await Play("Replay","--replay",recording);
        string held=Path.Combine(output,"Held.creplay");
        var hold=await Run("Hold",true,"--raster","--size","640x360","--no-checkpoints","--diagnostics",
            "--verify","--pipeline-cache",cache,"--frames","36","--window-check","--window-tap","135","258",
            "--window-hold-frames","30","--record",held);
        Require(hold.Contains("Window hold ticks=120 presses=1 releases=1") && hold.Contains("Headless replay matched"),
            "The Player lost a held control or its release outside");
        var replay=await Run("ReplayHold",true,"--raster","--size","640x360","--no-checkpoints","--verify",
            "--pipeline-cache",cache,"--replay",held);
        Require(replay.Contains("Headless replay matched"),"Recorded hold did not replay");
        Console.WriteLine($"UI export matched the agent, pointer, recorded input and headless simulation at {hash}");
    }
}
