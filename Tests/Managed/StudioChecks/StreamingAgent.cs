using Cosmic.Tools;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.IO;
using System.Security.Cryptography;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // One imported game, two visits and the same itinerary as RouteDigest.
    // Studio loads its editable library. The exported player uses the index.
    private static void ConfigureCourse(GameWorkspace game)
    {
        File.WriteAllText(Path.Combine(game.Scripts,"Evening.cs"),"""
            using Cosmic;
            [assembly: SaveOnExit(0)]
            [Script(7377)]
            public sealed class Evening : Behaviour,ISaveState
            {
                private uint elapsed;
                public uint StateVersion=>1;
                public void WriteState(StateWriter writer)=>writer.Write(elapsed);
                public void ReadState(ref StateReader reader,uint version,ulong tick)
                {
                    if (version!=1) throw new InvalidOperationException("Bad version");
                    elapsed=reader.ReadUInt32();
                }
                public override void OnStart(ScriptContext item)
                {
                    if (item.Levels.Current==1 && !item.Levels.TryPrepare(0))
                        throw new InvalidOperationException("Could not prepare Start");
                }
                public override void FixedUpdate(ScriptContext item)
                {
                    ++elapsed;
                    if (item.GameTick==60 && !item.Levels.TryEnter(1) ||
                        item.GameTick==180 && !item.Levels.TryEnter(0))
                        throw new InvalidOperationException("Could not change course");
                }
            }
            """);
        string assets=Path.GetDirectoryName(game.Scene)!;
        string folder=Directory.CreateDirectory(Path.Combine(assets,"Levels")).FullName;
        using (var edit=Project.OpenEditable(game.Id,game.Scene,game.Assets,game.Cache))
        {
            Revision Now()=>edit.State.Revision;
            edit.Create(Now(),"Bell");
            ulong id=edit.State.Selection;
            edit.SetScripts(Now(),id,[7377]);
            using (var scene=File.Create(game.Scene)) edit.WriteAuthored(Now(),scene);
            edit.Rename(Now(),id,"Night bell");
            edit.Create(Now(),"Twilight");
            edit.SaveNew(Now(),Path.Combine(folder,"1.scene.json"));
        }
        File.WriteAllText(Path.Combine(assets,"Game.levels.json"),
            """{"cosmicLevels":1,"levels":[{"id":1,"name":"Twilight"}]}""");
    }

    private static async Task StreamAgent(string? entry,string output,string? cache,
                                         string? config=null,string? exportConfig=null)
    {
        var launch=await StudioGame.Create("highline",output,entry,cache,config);
        var game=launch.Workspace;
        var writer=launch with { Arguments=launch.ExportArguments(exportConfig),
            Folder=Directory.CreateDirectory(Path.Combine(output,"Publisher")).FullName };
        ConfigureCourse(game);
        var home=File.ReadAllBytes(game.Scene);
        string level=Path.Combine(game.Root,"Assets","Levels","1.scene.json");
        var second=File.ReadAllBytes(level);
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(5));
        var cancel=limit.Token;
        string expected;
        await using (var agent=await launch.Start(cancel))
        {
            var names=await agent.ListToolsAsync(cancellationToken:cancel);
            Require(!names.Any(t=>t.Name is "studio_export_game" or "studio_export_info"),
                "Default session can export the project");
            var play=new GameSession(agent,output,cancel);
            await play.Begin("play_levels","play_step");
            int count=play.Count;
            await play.Change("play_begin");
            await play.Change("play_step",new(){ ["ticks"]=60 });
            Require(play.Count==count+1,"The second course did not load");
            await play.Change("play_step",new(){ ["ticks"]=180 });
            var info=await play.Call("play_levels",new(){ ["revision"]=play.Revision, ["recent"]=2 });
            var history=info.GetProperty("recent");
            Require(play.Count==count && history.GetArrayLength()==2 &&
                history[0].GetProperty("id").GetString()=="1" && history[1].GetProperty("id").GetString()=="0" &&
                history[1].GetProperty("gameTick").GetString()=="180","Did not return to Start");
            expected=RouteDigest(await play.HashWorld(),240);
            await play.Change("play_end");
        }
        string build=await PublishCourse(writer,cancel);
        Require(File.ReadAllBytes(game.Scene).SequenceEqual(home) && File.ReadAllBytes(level).SequenceEqual(second),
            "An export changed the project");
        await TestCourse(build,output,launch.Arguments[5],expected,cancel);
        var materials=File.ReadAllBytes(game.Assets);
        var small=writer with { Folder=Directory.CreateDirectory(Path.Combine(output,"Return")).FullName };
        try
        {
            // Different material sets make the first room's leases observable.
            // A fresh camera ID catches stale bindings on direct startup.
            CourseVariant(game.Scene,home,false);
            CourseVariant(level,second,true);
            // Give the copper material a small emission. The fixed binding
            // must keep its CPU triangle source through both crossings.
            var library=System.Text.Json.Nodes.JsonNode.Parse(materials)!;
            var copper=library["sources"]![0]!["materials"]!.AsArray()
                .Single(m=>m?["name"]?.GetValue<string>()=="Copper")!;
            copper["surface"]=new System.Text.Json.Nodes.JsonObject { ["model"]="emitter",["nits"]=40 };
            File.WriteAllText(game.Assets,library.ToJsonString());
            string demand=await PublishCourse(small,cancel,tight:true);
            await ResumeCourse(demand,small.Folder,launch.Arguments[5],cancel);
            StudioWeather(game,demand,launch.Arguments[5]);
        }
        finally
        {
            File.WriteAllBytes(game.Assets,materials);
            File.WriteAllBytes(game.Scene,home);
            File.WriteAllBytes(level,second);
        }
    }

    private static async Task<string> PublishCourse(StudioGame launch,CancellationToken cancel,bool tight=false)
    {
        var game=launch.Workspace;
        await using var agent=await launch.Start(cancel);
        var names=(await agent.ListToolsAsync(cancellationToken:cancel)).Select(t=>t.Name).ToHashSet();
        const string inspect="studio_export_info",publish="studio_export_game";
        Require(names.Contains(inspect) && names.Contains(publish) &&
            !names.Overlaps(["studio_write_script","studio_build_scripts","studio_save_level","scene_save_copy"]),
            "Unexpected controls for a model export");
        async Task<JsonElement> Call(string name,Dictionary<string,object?>? values=null,bool reject=false)
        {
            var reply=await agent.CallToolAsync(name,values,cancellationToken:cancel);
            string message=string.Join(" ",reply.Content.OfType<TextContentBlock>().Select(block=>block.Text));
            Require((reply.IsError==true)==reject,name+" returned the wrong status. "+message);
            Require(!message.Contains(game.Root,StringComparison.OrdinalIgnoreCase),"An export exposed a private path");
            return reject ? default : reply.StructuredContent!.Value;
        }
        static string Read(JsonElement data,string key)=>data.GetProperty(key).GetString()!;
        var plan=await Call(inspect);
        Require(!plan.TryGetProperty("streamingCosts",out var unmeasured) ||
            unmeasured.ValueKind==JsonValueKind.Null,"Measured assets without a request");
        var measured=await Call(inspect,new(){ ["measureStreaming"]=true });
        var costs=measured.GetProperty("streamingCosts");
        ulong bytes=costs.GetProperty("overlapBytes").GetUInt64();
        Require(bytes>1048576 && costs.GetProperty("togetherBytes").GetUInt64()==bytes &&
            costs.GetProperty("minimumAssetMiB").GetUInt64()==(bytes+1048575)/1048576 &&
            costs.GetProperty("uploadBytes").GetUInt64()<=bytes &&
            Read(plan,"sources")==Read(measured,"sources") && Read(plan,"revision")==Read(measured,"revision"),
            "A measurement changed the export token or missed an alias");
        File.WriteAllBytes(Path.Combine(launch.Folder,"Estimate.json"),JsonSerializer.SerializeToUtf8Bytes(costs));
        var settings=plan.GetProperty("streamingDefaults");
        var defaults=JsonSerializer.SerializeToElement(new { assetMiB=512,uploadMiB=512,gpuMiB=2048,preloadMiB=128 });
        Require(JsonElement.DeepEquals(settings,defaults),"Unexpected streaming defaults");
        var revision=Read(plan,"revision");
        var sources=Read(plan,"sources");
        Task<JsonElement> Submit(object limits,bool reject=true,string? saved=null)=>Call(publish,new()
        {
            ["revision"]=revision,["sources"]=saved ?? sources,["streaming"]=limits
        },reject);
        if (tight)
        {
            Require(costs.GetProperty("largestBytes").GetUInt64()<bytes,
                "The two courses must use different source pages");
            settings=JsonSerializer.SerializeToElement(new
            {
                assetMiB=costs.GetProperty("minimumAssetMiB").GetUInt32(),
                uploadMiB=costs.GetProperty("minimumUploadMiB").GetUInt32(),
                gpuMiB=1024,preloadMiB=0
            });
        }
        else
        {
            await Submit(settings,saved:new string('0',64));
            await Submit(new { assetMiB=512,uploadMiB=512,gpuMiB=2048 });
            await Submit(new { assetMiB=512,uploadMiB=-1,gpuMiB=2048,preloadMiB=0 });
            await Submit(new { assetMiB=512,uploadMiB=512,gpuMiB=0,preloadMiB=128 });
            await Submit(new { assetMiB=512,uploadMiB=512,gpuMiB=2048,preloadMiB=65537 });
            await Submit(new { assetMiB=512,uploadMiB=512,gpuMiB=2048,preloadMiB=0,extra=true });
            await Submit(new { assetMiB=1,uploadMiB=512,gpuMiB=2048,preloadMiB=0 });
            await Submit(new { assetMiB=512,uploadMiB=1,gpuMiB=2048,preloadMiB=128 });
            Require(!Directory.Exists(game.ExportFolder) ||
                !Directory.EnumerateFileSystemEntries(game.ExportFolder).Any(),"A refused export left a build behind");
        }
        var receipt=await Submit(settings,false);
        string folder=Path.GetFullPath(Read(receipt,"directory"),game.Root);
        Require(Path.GetDirectoryName(folder)==game.ExportFolder && Read(receipt,"revision")==revision &&
            Read(receipt,"sources")==sources && JsonElement.DeepEquals(receipt.GetProperty("streaming"),settings) &&
            !receipt.TryGetProperty("verification",out _),"Bad export receipt");
        byte[] manifest=File.ReadAllBytes(Path.Combine(folder,"Game.cosmicbuild"));
        var data=JsonSerializer.Deserialize<JsonElement>(manifest);
        Require(data.GetProperty("cosmicBuild").GetInt32()==3 &&
            JsonElement.DeepEquals(data.GetProperty("streaming"),settings) &&
            Convert.ToHexStringLower(SHA256.HashData(manifest))==Read(receipt,"manifest") &&
            data.GetProperty("files").GetArrayLength()+1==receipt.GetProperty("files").GetInt32() &&
            JsonElement.DeepEquals(plan,await Call(inspect)),"The staged build or the project changed");
        File.WriteAllBytes(Path.Combine(launch.Folder,"Receipt.json"),JsonSerializer.SerializeToUtf8Bytes(receipt));
        return folder;
    }
}
