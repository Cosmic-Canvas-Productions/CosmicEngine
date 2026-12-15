using Cosmic.Tools;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.IO;
using System.Security.Cryptography;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task CheckpointAgent(string output,string? entry,string? cache,
        string? config,string? readConfig)
    {
        if (Directory.Exists(output)) throw new IOException("Choose a fresh checkpoint test directory");
        Directory.CreateDirectory(output);
        string[] Arguments(string file,bool write)
        {
            var profile=JsonSerializer.Deserialize<JsonElement>(File.ReadAllText(file))
                .GetProperty("mcpServers").GetProperty("cosmic");
            var arguments=profile.GetProperty("args").Deserialize<string[]>()!;
            Require(profile.GetProperty("command").GetString()=="dotnet" && arguments.Length==(write ? 10 : 9) &&
                Path.IsPathFullyQualified(arguments[0]) && Path.GetFileName(arguments[0])=="Cosmic.Studio.dll" &&
                arguments[1]=="--project" && arguments[3]=="--trust-project" && arguments[4]=="--cache" &&
                Path.IsPathFullyQualified(arguments[5]) && arguments[6]=="--stdio" &&
                arguments[7]=="--checkpoint-slot" && arguments[8]=="0" &&
                (!write || arguments[9]=="--allow-checkpoint-writes"),"Unexpected checkpoint launch flags");
            return arguments;
        }
        GameWorkspace game;
        string[] writer,reader;
        if (config==null)
        {
            game=GameWorkspace.Create(Path.Combine(output,"Progress & Ω"),"Workshop",ProjectTemplate.DeskFan);
            reader=[entry!,"--project",game.Manifest,"--trust-project","--cache",cache!,"--stdio","--checkpoint-slot","0"];
            writer=[..reader,"--allow-checkpoint-writes","--allow-project-copies"];
        }
        else
        {
            writer=Arguments(config,true);
            reader=Arguments(readConfig!,false);
            Require(writer.AsSpan(0,reader.Length).SequenceEqual(reader),"Checkpoint configurations differ");
            game=GameWorkspace.Open(writer[2]);
            Require(Path.GetFullPath(game.Root).StartsWith(Path.GetDirectoryName(output)!+Path.DirectorySeparatorChar,
                StringComparison.OrdinalIgnoreCase),"Only run a generated game in the test folder");
        }
        string before=game.Capture().Digest;
        byte[] source=File.ReadAllBytes(game.Scene);
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(4));
        var cancel=limit.Token;
        int calls=0;
        string? first=null,second=null,firstPose=null,secondPose=null,accepted=null;
        foreach (bool write in new[] {true,false})
        {
            var args=write ? writer : reader;
            bool copies=write && config==null;
            await using var agent=await McpClient.CreateAsync(new StdioClientTransport(new()
            {
                Name="Checkpoints",Command="dotnet",Arguments=[..args,"--validation","--check",
                    Path.Combine(output,write ? "Writer" : "Reader")],StandardErrorLines=Console.Error.WriteLine
            }),cancellationToken:cancel);
            var names=(await agent.ListToolsAsync(cancellationToken:cancel)).Select(t=>t.Name).ToHashSet();
            Require(names.Contains("checkpoint_status") && names.Contains("checkpoint_restore") &&
                names.Contains("checkpoint_save")==write && names.Contains("studio_frame") &&
                !names.Contains("studio_project_status") && !names.Contains("studio_script_source") &&
                !names.Contains("studio_build_scripts") && !names.Contains("studio_export_game") &&
                names.Contains("play_load_level")==copies && names.Contains("scene_save_copy")==copies &&
                names.Contains("studio_open_copy")==copies,
                "Unexpected checkpoint capabilities");
            async Task<CallToolResult> Send(string name,Dictionary<string,object?>? values=null,bool reject=false)
            {
                ++calls;
                var result=await agent.CallToolAsync(name,values,cancellationToken:cancel);
                string detail=string.Join(" ",result.Content.OfType<TextContentBlock>().Select(block=>block.Text));
                Require((result.IsError==true)==reject,name+" returned the wrong status. "+detail);
                Require(!detail.Contains(game.Root,StringComparison.OrdinalIgnoreCase),"Checkpoint exposed a local path");
                return result;
            }
            async Task<JsonElement> Call(string name,Dictionary<string,object?>? values=null)=>
                (await Send(name,values)).StructuredContent!.Value;
            static string Read(JsonElement data,string key)=>data.GetProperty(key).GetString()!;
            static string Revision(JsonElement state)=>Read(state,"revision");
            async Task<string> Pose()=>(await Call("scene_get",new(){["id"]="1"})).GetProperty("objects")[0]
                .GetProperty("world").GetRawText();
            async Task<string> Frame(JsonElement state,string name)
            {
                while (true)
                {
                    var status=await Call("studio_status");
                    Require(!status.GetProperty("failed").GetBoolean() && !status.GetProperty("running").GetBoolean() &&
                        !status.GetProperty("checkpointPanelOpen").GetBoolean() &&
                        Revision(status.GetProperty("state"))==Revision(state),"Lost the intended paused revision");
                    if (!status.GetProperty("displayed").GetBoolean())
                    {
                        await Task.Delay(20,cancel);
                        continue;
                    }
                    var result=await Send("studio_frame",new(){["revision"]=Revision(state),["view"]=Read(status,"view")});
                    byte[] image=result.Content.OfType<ImageContentBlock>().Single().DecodedData.ToArray();
                    await File.WriteAllBytesAsync(Path.Combine(output,name+".png"),image,cancel);
                    return Convert.ToHexString(SHA256.HashData(image));
                }
            }

            var edit=await Call("scene_status");
            string initial=await Pose();
            var savedScene=copies ? Read(await Call("scene_save_copy",new(){ ["revision"]=Revision(edit) }),"file") : null;
            var info=await Call("checkpoint_status");
            var version=Read(info,"version");
            Require(Read(info,"game")==game.Id.ToString("D") && Read(info,"slot")=="0" &&
                info.GetProperty("writable").GetBoolean()==write,"Wrong checkpoint identity");
            if (write)
            {
                Require(version=="empty","Unexpected checkpoint in a fresh project");
                await Send("checkpoint_restore",new(){["revision"]=Revision(edit),["version"]=version},true);
                var play=await Call("play_begin",new(){["revision"]=Revision(edit)});
                var a=await Call("play_step",new(){["revision"]=Revision(play),["ticks"]=120});
                firstPose=await Pose();
                first=await Frame(a,"First");
                await Send("checkpoint_save",new(){["revision"]=Revision(play),["version"]=version},true);
                var receipt=await Call("checkpoint_save",new(){["revision"]=Revision(a),["version"]=version});
                info=receipt.GetProperty("checkpoint");
                Require(Read(info,"tick")=="120" && Read(info,"selected")=="1","Unexpected saved tick");
                await Send("checkpoint_save",new(){["revision"]=Revision(a),["version"]=version},true);
                var b=await Call("play_step",new(){["revision"]=Revision(a),["ticks"]=120});
                secondPose=await Pose();
                second=await Frame(b,"Continuous");
                Require(initial!=firstPose && firstPose!=secondPose && first!=second,"Motor is stationary");
                edit=await Call("play_end",new(){["revision"]=Revision(b)});
                accepted=Read(info,"version");
                await Send("checkpoint_restore",new(){["revision"]=Revision(edit),["version"]=version},true);
                version=accepted;
            }
            Require(version==accepted && Read(info,"tick")=="120","The second process lost saved progress");
            var resumed=await Call("checkpoint_restore",new(){["revision"]=Revision(edit),["version"]=version});
            var origin=resumed.GetProperty("state");
            Require(Read(origin,"tick")=="0" && Read(origin,"gameTick")=="120" && Read(origin,"restoredTick")=="120" &&
                Read(resumed.GetProperty("checkpoint"),"tick")=="120" &&
                await Pose()==firstPose,"Unexpected restore origin");
            var restored=await Frame(origin,write ? "Restored" : "Reopened");
            var step=await Call("play_step",new(){["revision"]=Revision(origin),["ticks"]=120});
            Require(await Pose()==secondPose && Read(step,"gameTick")=="240","Resumed game changed pose or clock");
            var continued=await Frame(step,write ? "Continued" : "Replayed");
            Require(restored==first && continued==second,"Same motor pose rendered differently after restoring");
            if (write)
            {
                var run=await Call("studio_resume",new(){["revision"]=Revision(step)});
                await Send("checkpoint_save",new(){["revision"]=Revision(step),["version"]=version},true);
                step=(await Call("studio_pause",new(){["run"]=Read(run,"run")})).GetProperty("state");
            }
            if (savedScene!=null)
            {
                var changed=await Call("play_load_level",new(){["revision"]=Revision(step),["file"]=savedScene});
                step=changed.GetProperty("state");
                Require(step.GetProperty("inLevel").GetBoolean() && !step.TryGetProperty("restoredTick",out _) &&
                    !step.TryGetProperty("gameTick",out _) && Read(step,"tick")=="0" && await Pose()==initial,
                    "The checkpoint origin leaked into a loaded level");
                var refused=await Send("checkpoint_save",new(){["revision"]=Revision(step),["version"]=version},true);
                Require(refused.Content.OfType<TextContentBlock>().Any(x=>x.Text.Contains("starting scene")),
                    "A transient level used the original scene's save slot");
            }
            await Call("play_end",new(){["revision"]=Revision(step)});
            Require(initial==await Pose() && Read(await Call("checkpoint_status"),"version")==version,
                "Restore changed the slot or the authored scene");
        }
        Require(before==game.Capture().Digest && source.SequenceEqual(File.ReadAllBytes(game.Scene)),
            "MCP play changed project sources");
        Console.WriteLine($"Studio checkpoints passed {calls} calls, two processes, three matching views per pose");
    }
}
