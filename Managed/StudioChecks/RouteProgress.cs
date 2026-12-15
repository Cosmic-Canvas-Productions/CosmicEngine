using ModelContextProtocol.Protocol;
using System.IO;
using System.Security.Cryptography;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Each recorded tick moves right. The first 60 ticks earn one
    // credit each, the next 120 earn three and the rest earn one.
    private static ulong ExpectedCredit(ulong tick)=>
        9007199254740993UL+tick+2*(Math.Clamp(tick,60UL,180UL)-60);

    private static async Task CheckCredit(GameSession play,ulong tick)
    {
        var reply=await play.Call("play_game_state",new(){ ["revision"]=play.Revision });
        var fields=reply.GetProperty("fields");
        static string Read(JsonElement data,string key)=>data.GetProperty(key).GetString()!;
        Require(Read(reply.GetProperty("state"),"revision")==play.Revision &&
            fields.GetArrayLength()==2 && reply.GetProperty("total").GetInt32()==2 &&
            reply.GetProperty("next").GetInt32()==0 &&
            Read(fields[0],"stateId")=="1" && Read(fields[0],"fieldId")=="1" &&
            Read(fields[0],"name")=="Credit" && Read(fields[0],"kind")=="ulong" &&
            Read(fields[0],"value")==ExpectedCredit(tick).ToString(System.Globalization.CultureInfo.InvariantCulture) &&
            Read(fields[1],"stateId")=="1" && Read(fields[1],"fieldId")=="2" &&
            Read(fields[1],"name")=="Nights" && Read(fields[1],"kind")=="uint" &&
            Read(fields[1],"value")==(tick>=60 ? "1" : "0"),
            $"Wrong game-wide ledger at tick {tick}");
    }

    private static async Task RouteProgress(StudioGame launch,string output,CancellationToken cancel)
    {
        const string status="checkpoint_status",save="checkpoint_save",restore="checkpoint_restore";
        string[] read=[..launch.Arguments,"--checkpoint-slot","5"];
        string? identity=null;
        int calls=0,rejections=0;
        var game=launch.Workspace;
        string folder=Path.Combine(game.Root,"UserData");
        string night=Path.Combine(Path.GetDirectoryName(game.Scene)!,"Levels","1.scene.json");
        static string Value(JsonElement blob,string name)=>blob.GetProperty(name).GetString()!;
        string Expected(string name)=>Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(Path.Combine(output,name+".png"))));

        foreach (bool write in new[] {true,false})
        {
            string target=Directory.CreateDirectory(Path.Combine(output,write ? "Save" : "Resume")).FullName;
            var server=launch with { Folder=target,Arguments=write ? [..read,"--allow-checkpoint-writes"] : read };
            await using var agent=await server.Start(cancel);
            var tools=(await agent.ListToolsAsync(cancellationToken:cancel)).Select(t=>t.Name).ToHashSet();
            Require(tools.Contains(save)==write && !tools.Overlaps(["studio_save_level","studio_open_level",
                "studio_export_game","studio_build_scripts","studio_write_script","scene_save_copy"]),
                "A checkpoint grant changed unrelated project permissions");
            var play=new GameSession(agent,target,cancel);
            await play.Begin("play_levels",restore,status);
            var original=await play.HashWorld();
            async Task Reject(string operation,string revision,string version)
            {
                var response=await agent.CallToolAsync(operation,new Dictionary<string,object?>
                    { ["revision"]=revision,["version"]=version },cancellationToken:cancel);
                string message=string.Join(' ',response.Content.OfType<TextContentBlock>().Select(block=>block.Text));
                Require(response.IsError==true && !message.Contains(game.Root,StringComparison.OrdinalIgnoreCase),
                    "A stale or damaged checkpoint was accepted or exposed a path. "+message);
                ++rejections;
            }
            var info=await play.Call(status);
            Require(Value(info,"game")==game.Id.ToString("D") && Value(info,"slot")=="5" &&
                info.GetProperty("writable").GetBoolean()==write,"Bad project progress capability");
            if (write)
            {
                Require(Value(info,"version")=="empty","A different game shared the progress slot");
                await play.Change("play_begin");
                await play.Change("play_step",new(){ ["ticks"]=108,["horizontal"]=1 });
                Require(await play.Capture("Before")==Expected("Moving"),"The second level changed before saving");
                await CheckCredit(play,108);
                var receipt=await play.Call(save,new(){["version"]="empty",["revision"]=play.Revision});
                info=receipt.GetProperty("checkpoint");
                identity=Value(info,"version");
                await Reject(save,play.Revision,"empty");
                await Reject(restore,play.Revision,identity);
                await play.Change("play_end");
            }
            Require(Value(info,"version")==identity && Value(info,"tick")=="108" && Value(info,"levelId")=="1" &&
                info.GetProperty("records").GetInt32()==3 && info.GetProperty("gameStates").GetInt32()==1 &&
                Value(info,"latest")=="1","Wrong saved progress");

            var slot=new GameSaveSlot(folder,game.Id,5);
            var version=slot.Read().Revision;
            string start=play.Revision;
            if (write)
            {
                var bytes=File.ReadAllBytes(night);
                try
                {
                    File.WriteAllText(night,"{}");
                    await Reject(restore,start,identity!);
                    Require(Value(await play.Call("scene_status"),"revision")==start &&
                        await play.HashWorld()==original && slot.Read().Revision==version,
                        "A failed level restore changed the scene, revision or slot");
                }
                finally { File.WriteAllBytes(night,bytes); }
            }

            var reply=await play.Call(restore,new(){["version"]=identity,["revision"]=start});
            var state=reply.GetProperty("state");
            Require(Value(state,"restoredTick")=="108" && Value(state,"tick")=="0" &&
                Value(state,"gameTick")=="108" && Value(state,"levelId")=="1" &&
                Value(state,"editLevelId")=="0" && state.GetProperty("inLevel").GetBoolean(),
                "The saved clock or game document changed");
            await play.Begin("play_levels","play_game_state",status,restore);
            await CheckCredit(play,108);
            Require(await play.Capture("Restored")==Expected("Moving") && play.Count==95,
                "A directly restored level displayed the wrong scene");
            var values=await play.ReadFields("2","2");
            Require(values["Clock"].GetProperty("integer").GetInt32()==108,"Wrong script restoration tick");
            await play.Change("play_step",new(){ ["ticks"]=72,["horizontal"]=1 });
            await CheckCredit(play,180);
            var returned=await play.Call("scene_status");
            Require(Value(returned,"tick")=="0" && Value(returned,"gameTick")=="180" &&
                Value(returned,"restoredTick")=="108" && Value(returned,"levelId")=="0" &&
                play.Count==94 && await play.Capture("Returned")==Expected("Back"),
                "Crossing from a saved world changed the route or frame");
            await play.Change("play_end");
            await Reject(restore,start,identity!);
            Require(await play.HashWorld()==original && slot.Read().Revision==version &&
                Value(await play.Call(status),"version")==identity,"Restoring changed the authoring world or slot");
            calls+=play.Calls;
        }
        Console.WriteLine($"Shift checkpoint MCP passed {calls} calls and {rejections} rejections. " +
            "Separate readers and writers restored identical frames and returned home.");
    }
}
