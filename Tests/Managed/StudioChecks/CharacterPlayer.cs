using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.IO;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task<string> PublishCharacter(StudioGame launch,CancellationToken cancel,bool scenery=false)
    {
        var game=launch.Workspace;
        using var all=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        string assets=Path.GetDirectoryName(game.Scene)!;
        var levels=Convert.FromHexString(game.Capture().Digest);
        if (!scenery)
        {
            all.AppendData("Cosmic.Export.Levels.1"u8);
            all.AppendData(levels);
            all.AppendData(SHA256.HashData(File.ReadAllBytes(Path.Combine(assets,"Game.levels.json"))));
            all.AppendData(SHA256.HashData(File.ReadAllBytes(Path.Combine(assets,"Levels","1.scene.json"))));
            levels=all.GetHashAndReset();
        }
        using var accepted=Project.OpenCharacter(game.Id,game.Scene,game.Assets,game.Motion);
        string[] dependencies;
        if (game.Motion is {} pair)
        {
            all.AppendData("Cosmic.Export.Character.1"u8);
            all.AppendData(levels);
            all.AppendData(SHA256.HashData(File.ReadAllBytes(game.Assets)));
            all.AppendData(SHA256.HashData(File.ReadAllBytes(pair)));
            dependencies=[game.Assets,pair];
        }
        else
        {
            all.AppendData("Cosmic.Export.Character.Source.1"u8);
            all.AppendData(levels);
            all.AppendData(Convert.FromHexString(accepted.Library.Digest));
            dependencies=Enumerable.Range(0,(int)accepted.Library.Files).Select(i=>
                Path.Combine(assets,accepted.SourceAt((uint)i).Path)).ToArray();
        }
        string expected=Convert.ToHexString(all.GetHashAndReset());
        await using var agent=await launch.Start(cancel);
        async Task<JsonElement> Query(string name,Dictionary<string,object?>? values=null,bool reject=false)
        {
            var result=await agent.CallToolAsync(name,values,cancellationToken:cancel);
            string message=string.Join(" ",result.Content.OfType<TextContentBlock>().Select(block=>block.Text));
            Require((result.IsError==true)==reject,name+" returned the wrong status. "+message);
            Require(!message.Contains(game.Root,StringComparison.OrdinalIgnoreCase),"An export exposed a private path");
            return reject ? default : result.StructuredContent!.Value;
        }
        const string inspect="studio_export_info",publish="studio_export_game";
        static string Read(JsonElement data,string key)=>data.GetProperty(key).GetString()!;
        var plan=await Query(inspect);
        var motion=plan.GetProperty("animation");
        Require(Read(plan,"sources")==expected && motion.GetProperty("slots").GetInt32()==(scenery ? 1 : 3) &&
            plan.GetProperty("streamingDefaults").GetProperty("assetMiB").GetUInt32()>0,
            "Studio did not pin the character files and slot budget");
        string revision=Read(plan,"revision");
        var request=new Dictionary<string,object?> { ["revision"]=revision,["sources"]=expected };
        foreach (string path in dependencies)
        {
            byte[] original=File.ReadAllBytes(path);
            try
            {
                var other=original.ToArray();
                other[^1]^=1;
                File.WriteAllBytes(path,other);
                if (game.EditableLibrary) await Query(inspect,reject:true);
                else
                {
                    var changed=await Query(inspect);
                    Require(Read(changed,"revision")==revision && Read(changed,"sources")!=expected,
                        "Changing a character file did not invalidate the export token");
                }
                await Query(publish,request,true);
            }
            finally { File.WriteAllBytes(path,original); }
        }
        var invalid=new Dictionary<string,object?>(request)
        {
            ["streaming"]=new { assetMiB=0,uploadMiB=512,gpuMiB=2048,preloadMiB=128 }
        };
        await Query(publish,invalid,true);
        Require(!Directory.Exists(game.ExportFolder) ||
            !Directory.EnumerateFileSystemEntries(game.ExportFolder).Any(),"A refused build reached the export folder");
        var receipt=await Query(publish,request);
        string relative=Read(receipt,"directory");
        string root=Path.GetFullPath(relative,game.Root);
        Require(relative=="Builds/"+Path.GetFileName(root) && Path.GetDirectoryName(root)==game.ExportFolder &&
            !File.GetAttributes(root).HasFlag(FileAttributes.ReparsePoint) &&
            Read(receipt,"revision")==revision && Read(receipt,"sources")==expected &&
            JsonElement.DeepEquals(motion,receipt.GetProperty("animation")),"Incorrect character receipt");
        if (game.EditableLibrary)
        {
            using var shipped=Project.OpenCharacter(game.Id,game.Scene,Path.Combine(root,"Assets","Game.cpack"),
                Path.Combine(root,"Assets","Game.crig"));
            Require(shipped.Library.Packed && shipped.Library.Digest==accepted.Library.Digest &&
                shipped.Character!.Parts.SequenceEqual(accepted.Character!.Parts) &&
                shipped.Character.Clips.SequenceEqual(accepted.Character.Clips) &&
                shipped.CharacterBounds()==accepted.CharacterBounds(),"The cooked character differs from its accepted sources");
        }
        else foreach (string path in dependencies)
            Require(File.ReadAllBytes(path).AsSpan().SequenceEqual(File.ReadAllBytes(
                Path.Combine(root,"Assets",Path.GetFileName(path)))),"The exported character changed");
        string manifest=Path.Combine(root,"Game.cosmicbuild");
        Require(Read(receipt,"manifest")==Convert.ToHexStringLower(SHA256.HashData(File.ReadAllBytes(manifest))),
            "Character manifest digest changed");
        File.WriteAllText(Path.Combine(launch.Folder,"Build.json"),receipt.GetRawText());
        return root;
    }

    private static async Task TestCharacterBuild(string build,string output,string cache,string expected,
                                                StageChecks stages,CancellationToken cancel)
    {
        Task<string> Run(string stage,bool ok,params string[] controls)=>RunCourse(build,output,cancel,stage,ok,controls);
        var first=await Run("Verify",true,"--verify-build");
        Require(first.Contains("Verified Sail,") && first.Contains("2 objects") &&
            first.Contains("Verified 1 additional levels"),"Incomplete character verification");
        string recording=Path.Combine(output,"Sail.creplay");
        async Task<byte[]> Play(string stage,params string[] controls)
        {
            string image=Path.Combine(output,stage+".png");
            string log=await Run(stage,true,["--verify","--diagnostics","--validation","--size","480x270",
                "--raster","--pipeline-cache",cache,"--no-checkpoints","--capture",image,..controls]);
            Require(log.Contains("Character ready controllers=1 slots=3 clips=3 joints=2") &&
                log.Contains("Headless replay matched all 2 world matrices at tick 76") &&
                log.Contains("droppedTicks=0 world="+expected) && log.Contains("Managed fixed callback bytes=0") &&
                log.Contains("Validation errors: 0"),"Studio and the character player disagreed. "+log);
            return File.ReadAllBytes(image);
        }
        var frame=await Play("Player","--frames","19","--input",Path.Combine(output,"Input.json"),"--record",recording);
        var replay=await Play("Replay","--replay",recording);
        Require(frame.AsSpan().SequenceEqual(replay),"Character replay changed a rendered transition");
        await StageRestores(build,output,cache,stages,cancel);
        // Mutate only this test's fresh export, and restore every input before returning.
        foreach (string path in new[]{"Game.crig","Game.cpack"})
        {
            string file=Path.Combine(build,"Assets",path);
            var original=File.ReadAllBytes(file);
            try
            {
                var changed=original.ToArray();
                changed[^1]^=1;
                File.WriteAllBytes(file,changed);
                var log=await Run("Bad"+Path.GetExtension(file)[1..],false,"--verify-build");
                Require(log.Contains("Game file check failed for Assets/"+path),"Did not detect a damaged "+path);
            }
            finally { File.WriteAllBytes(file,original); }
        }
        string manifest=Path.Combine(build,"Game.cosmicbuild");
        var good=File.ReadAllBytes(manifest);
        try
        {
            foreach (string key in new[]{"motionMiB","solverMiB","uploadMiB","gpuMiB","slots"})
            {
                var test=JsonNode.Parse(good)!;
                test["animation"]![key]=key=="slots" ? 4097 : 0;
                File.WriteAllText(manifest,test.ToJsonString());
                await Run("Bad-"+key,false,"--verify-build");
            }
        }
        finally { File.WriteAllBytes(manifest,good); }
        await Run("VerifyAgain",true,"--verify-build");
        Console.WriteLine("Character build passed MCP export, both source pins, five limits, corruption, input and replay");
    }
}
