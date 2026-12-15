using Cosmic.Tools;
using Cosmic.Studio;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.IO;
using System.Security.Cryptography;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task ModelAgent(string fixture,string output,string? entry,string? cache,
                                         string? config,string? readConfig,string? exportConfig)
    {
        if (Directory.Exists(output)) throw new IOException("Choose a fresh model test directory");
        Directory.CreateDirectory(output);
        string[] Arguments(string file,string? grant)
        {
            var profile=JsonSerializer.Deserialize<JsonElement>(File.ReadAllText(file))
                .GetProperty("mcpServers").GetProperty("cosmic");
            var arguments=profile.GetProperty("args").Deserialize<string[]>()!;
            Require(profile.GetProperty("command").GetString()=="dotnet" && arguments.Length==(grant==null ? 7 : 8) &&
                Path.IsPathFullyQualified(arguments[0]) && Path.GetFileName(arguments[0])=="Cosmic.Studio.dll" &&
                arguments[1]=="--project" && arguments[3]=="--trust-project" && arguments[4]=="--cache" &&
                Path.IsPathFullyQualified(arguments[5]) && arguments[6]=="--stdio" &&
                (grant==null || arguments[7]==grant),"Unexpected model launch flags");
            return arguments;
        }
        GameWorkspace game;
        string[] writer,reader,exporter;
        if (config==null)
        {
            var result=await GameWorkspace.FromModel(Path.Combine(output,"Clock & Ω"),"Clock",
                new(Path.Combine(fixture,"Meridian.gltf"),128,12,0,false,["Walnut instrument case","Engraved bezel"]));
            game=result.Workspace;
            reader=[entry!,"--project",game.Manifest,"--trust-project","--cache",cache!,"--stdio"];
            writer=[..reader,"--allow-model-imports"];
            exporter=[..reader,"--allow-project-export"];
        }
        else
        {
            writer=Arguments(config,"--allow-model-imports");
            reader=Arguments(readConfig!,null);
            exporter=Arguments(exportConfig!,"--allow-project-export");
            Require(writer.AsSpan(0,reader.Length).SequenceEqual(reader) &&
                    exporter.AsSpan(0,reader.Length).SequenceEqual(reader),"Model configurations differ");
            game=GameWorkspace.Open(writer[2]);
            Require(Path.GetFullPath(game.Root).StartsWith(Path.GetDirectoryName(output)!+Path.DirectorySeparatorChar,
                StringComparison.OrdinalIgnoreCase),"Only run a generated game in the test folder");
        }
        static void Refuse(string[] args)
        {
            try { Options.Read(args); }
            catch (ArgumentException) { return; }
            throw new InvalidOperationException("Model import grant accepted without an imported Studio project");
        }
        Refuse(["--project",game.Root,"--trust-project","--allow-model-imports"]);
        Refuse(["--project",game.Root,"--stdio","--allow-model-imports"]);
        Refuse(["--scene",game.Scene,"--library",game.Assets,"--stdio","--allow-model-imports"]);
        var builtIn=GameWorkspace.Create(Path.Combine(output,"Gallery"),"Gallery",ProjectTemplate.Empty);
        Refuse(["--project",builtIn.Manifest,"--trust-project","--stdio","--allow-model-imports"]);
        var incoming=Path.Combine(game.Incoming,"Unit Ω");
        Require(Directory.Exists(game.Incoming) && !Directory.Exists(incoming),"Use a fresh imported project");
        Directory.CreateDirectory(incoming);
        foreach (var f in Directory.EnumerateFiles(fixture))
            File.Copy(f,Path.Combine(incoming,Path.GetFileName(f)));
        var external=Path.Combine(incoming,"Meridian.gltf");
        BinaryInstrument(external,Path.Combine(incoming,"Binary.glb"));
        File.WriteAllText(Path.Combine(incoming,"Notes.txt"),"Never import this file");
        const string modelFile="Unit Ω/Meridian.gltf";
        var parts=new[]{"Solar dial","Lunar dial","30 tooth wheel","18 tooth wheel","Western leaf","Eastern leaf","Pole star"};
        var firstRecipe=File.ReadAllBytes(game.Assets);
        var scene=File.ReadAllBytes(game.Scene);
        string code=game.Capture().Digest;
        string? identity=null,digest=null,playHash=null,world=null;
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(6));
        var cancel=limit.Token;
        int calls=0;
        foreach (var args in new[]{writer,reader,exporter})
        {
            bool write=args==writer, export=args==exporter;
            await using var agent=await McpClient.CreateAsync(new StdioClientTransport(new()
            {
                Name="Project models",Command="dotnet",Arguments=[..args,"--validation","--check",
                    Path.Combine(output,write ? "Writer" : export ? "Exporter" : "Reader")],StandardErrorLines=Console.Error.WriteLine
            }),cancellationToken:cancel);
            var names=(await agent.ListToolsAsync(cancellationToken:cancel)).Select(t=>t.Name).ToHashSet();
            Require(names.Contains("model_list") && names.Contains("model_instantiate") &&
                new[]{"model_review","model_review_warnings","model_incoming","model_import"}.All(n=>names.Contains(n)==write) &&
                !names.Contains("prefab_capture") && !names.Contains("studio_project_status") &&
                !names.Contains("studio_script_source") && !names.Contains("studio_build_scripts") &&
                names.Contains("studio_export_game")==export && names.Contains("studio_export_info")==export &&
                !names.Contains("checkpoint_status") &&
                !names.Contains("play_load_level") && !names.Contains("scene_save_copy") && !names.Contains("studio_open_copy"),"Unexpected model grants");
            async Task<CallToolResult> Send(string name,Dictionary<string,object?>? values=null,bool reject=false)
            {
                ++calls;
                var result=await agent.CallToolAsync(name,values,cancellationToken:cancel);
                string detail=string.Join(" ",result.Content.OfType<TextContentBlock>().Select(block=>block.Text));
                Require((result.IsError==true)==reject,name+" returned the wrong status. "+detail);
                Require(!detail.Contains(game.Root,StringComparison.OrdinalIgnoreCase),"Model operation exposed a local path");
                return result;
            }
            async Task<JsonElement> Call(string name,Dictionary<string,object?>? values=null)=>
                (await Send(name,values)).StructuredContent!.Value;
            static string Read(JsonElement data,string key)=>data.GetProperty(key).GetString()!;
            static string Revision(JsonElement state)=>Read(state,"revision");
            async Task<JsonElement> WaitForView(JsonElement state)
            {
                while (true)
                {
                    var status=await Call("studio_status");
                    Require(!status.GetProperty("failed").GetBoolean() && !status.GetProperty("running").GetBoolean() &&
                        !status.GetProperty("checkpointPanelOpen").GetBoolean() &&
                        Revision(status.GetProperty("state"))==Revision(state),"Lost the intended paused revision");
                    if (status.GetProperty("displayed").GetBoolean()) return status;
                    await Task.Delay(20,cancel);
                }
            }
            async Task<string> Frame(JsonElement state,string name)
            {
                var status=await WaitForView(state);
                var result=await Send("studio_frame",new(){["revision"]=Revision(state),["view"]=Read(status,"view")});
                byte[] image=result.Content.OfType<ImageContentBlock>().Single().DecodedData.ToArray();
                await File.WriteAllBytesAsync(Path.Combine(output,name+".png"),image,cancel);
                return Convert.ToHexString(SHA256.HashData(image));
            }

            var state=await Call("scene_status");
            var sources=await Call("scene_asset_sources",new(){["limit"]=1});
            var info=sources.GetProperty("library");
            var conversions=info.GetProperty("cache");
            string wanted=write || export ? "Hit" : "Changed";
            Require(Read(conversions,"state")==wanted && conversions.GetProperty("acceptedBytes").GetUInt64()>0 &&
                    !conversions.GetProperty("writeFailed").GetBoolean() &&
                    (conversions.GetProperty("writtenBytes").GetUInt64()==0)==(wanted=="Hit") &&
                    info.GetProperty("reusedMeshes").GetInt32()>0 &&
                    (wanted!="Hit" || (info.GetProperty("chartsBaked").GetInt32()==0 &&
                                      info.GetProperty("decodedImages").GetInt32()==0)),
                    "Unexpected trusted-project cache. "+info.GetRawText());
            Console.WriteLine($"Model cache {wanted}, {info.GetProperty("reusedMeshes")} meshes reused, "+
                              $"{conversions.GetProperty("acceptedBytes")} bytes accepted");
            var list=await Call("model_list",new(){["revision"]=Revision(state)});
            Require(list.GetProperty("canImport").GetBoolean()==write &&
                    list.GetProperty("total").GetInt32()==(write ? 1 : 2) &&
                    Read(list.GetProperty("items")[0],"name")=="Clock","Wrong model inventory");
            string prefix=write ? "Write" : export ? "Export" : "Read";
            string initial=await Frame(state,prefix+"Initial");
            if (write)
            {
                var files=await Call("model_incoming",new(){["limit"]=1});
                Require(files.GetProperty("count").GetInt32()==2 && Read(files,"version").Length==64 &&
                        files.GetProperty("files")[0].GetString()=="Unit Ω/Binary.glb","Unexpected incoming files");
                await Send("model_incoming",new(){["offset"]=1},true);
                var next=await Call("model_incoming",new(){["offset"]=1,["version"]=Read(files,"version")});
                Require(next.GetProperty("files")[0].GetString()==modelFile,"Lost incoming glTF");
                Dictionary<string,object?> Request(string file)=>new()
                {
                    ["revision"]=Revision(state),["name"]="Clock assembly",["file"]=file,["meshes"]=parts,["scene"]=0
                };
                Dictionary<string,object?> Receipt(JsonElement preview)=>new()
                {
                    ["revision"]=Revision(state),["id"]=Read(preview,"id"),["digest"]=Read(preview,"digest")
                };
                foreach (string invalid in new[]{"../Game.cosmicproject","Unit Ω/../Unit Ω/Meridian.gltf",
                           "Unit Ω/Notes.txt","D:/outside.gltf","Unit Ω/meridian.gltf"})
                    await Send("model_review",Request(invalid),true);
                var duplicate=Request(modelFile);
                duplicate["meshes"]=new[]{"Solar dial","Solar dial"};
                await Send("model_review",duplicate,true);
                var rejected=await Call("model_review",Request(modelFile));
                var stale=Receipt(rejected);
                string selected=Read(state,"selection")=="1" ? "2" : "1";
                state=await Call("scene_select",new(){["revision"]=Revision(state),["id"]=selected});
                Require(Revision(state)!=Revision(rejected),"Selection did not advance the test revision");
                await WaitForView(state);
                await Send("model_import",stale,true);
                var earlier=await Call("model_review",Request("Unit Ω/Binary.glb"));
                var changed=await Call("model_review",Request(modelFile));
                await Send("model_import",Receipt(earlier),true);
                var original=File.ReadAllBytes(external);
                var date=File.GetLastWriteTimeUtc(external);
                var modified=File.ReadAllText(external).Replace("Solar drive","Early drive");
                Require(modified.Contains("Early drive"),"Missing source node");
                File.WriteAllText(external,modified);
                File.SetLastWriteTimeUtc(external,date);
                Require(File.ReadAllBytes(external).Length==original.Length,"Expected a same-size source change");
                await Send("model_import",Receipt(changed),true);
                File.WriteAllBytes(external,original);
                await Send("model_import",Receipt(changed),true);
                Require(firstRecipe.SequenceEqual(File.ReadAllBytes(game.Assets)) &&
                        !Directory.EnumerateDirectories(Path.GetDirectoryName(game.Assets)!,"Model-*").Any(),
                        "Rejected review installed content");
                var preview=await Call("model_review",Request(modelFile));
                var wrong=Receipt(preview);
                wrong["digest"]=new string('F',64);
                await Send("model_import",wrong,true);
                var warning=Receipt(preview);
                warning["offset"]=0;
                var warnings=await Call("model_review_warnings",warning);
                Require(preview.GetProperty("objects").GetInt32()==12 && preview.GetProperty("instances").GetInt32()==11 &&
                        preview.GetProperty("meshes").GetInt32()==7 && Read(preview,"firstMesh")=="3" &&
                        warnings.GetProperty("count").GetInt32()==0 && firstRecipe.SequenceEqual(File.ReadAllBytes(game.Assets)),
                        "Incorrect preview or premature publication");
                var valid=Receipt(preview);
                var accepted=await Call("model_import",valid);
                identity=Read(preview,"id");
                digest=Read(preview,"digest");
                state=accepted.GetProperty("state");
                Require(Read(accepted,"digest")==digest && Read(accepted,"id")==identity &&
                        !accepted.GetProperty("review").GetBoolean() &&
                        state.GetProperty("objectCount").GetInt32()==3 &&
                        File.ReadAllBytes(Path.Combine(Path.GetDirectoryName(game.Assets)!,Read(accepted,"backup")))
                            .SequenceEqual(firstRecipe),"Unexpected publication result");
                await Send("model_import",valid,true);
                await WaitForView(state);
                list=await Call("model_list",new(){["revision"]=Revision(state)});
                Directory.Move(incoming,Path.Combine(output,"Offline"));
            }
            var items=list.GetProperty("items");
            Require(items.GetArrayLength()==2 && Read(items[0],"name")=="Clock","Lost original model");
            var item=items[1];
            Require(Read(list,"digest")==digest && Read(item,"id")==identity &&
                    Read(item,"name")=="Clock assembly" && item.GetProperty("objects").GetInt32()==12,
                    "Lost accepted model");
            var batch=new Dictionary<string,object?>
            {
                ["revision"]=Revision(state),["index"]=1,["id"]=Guid.NewGuid(),
                ["placements"]=new[]{new{name="Rebuilt clock"}}
            };
            await Send("model_instantiate",batch,true);
            batch["id"]=Read(items[0],"id");
            await Send("model_instantiate",batch,true);
            batch["id"]=identity;
            var placed=await Call("model_instantiate",batch);
            string root=placed.GetProperty("roots")[0].GetString()!;
            var after=placed.GetProperty("state");
            Require(placed.GetProperty("stride").GetInt32()==12 && after.GetProperty("objectCount").GetInt32()==15,
                    "Missing clock instances");
            var assembled=await Frame(after,prefix+"Placed");
            await Send("model_instantiate",batch,true);
            var undo=await Call("scene_undo",new(){["revision"]=Revision(after)});
            await WaitForView(undo);
            var redo=await Call("scene_redo",new(){["revision"]=Revision(undo)});
            await WaitForView(redo);
            var scripted=await Call("scene_scripts",new(){["revision"]=Revision(redo),["id"]=root,["scripts"]=new[]{"1"}});
            await WaitForView(scripted);
            var playing=await Call("play_begin",new(){["revision"]=Revision(scripted)});
            batch["revision"]=Revision(playing);
            await Send("model_instantiate",batch,true);
            var moved=await Call("play_step",new(){["revision"]=Revision(playing),["ticks"]=92,["horizontal"]=1});
            var check=await Call("scene_get",new(){["id"]=root});
            var offset=check.GetProperty("objects")[0].GetProperty("world")[12].GetSingle();
            var active=await Frame(moved,prefix+"Running");
            Require(Math.Abs(offset-92f/120)<.0001f && active!=assembled && assembled!=initial &&
                    undo.GetProperty("objectCount").GetInt32()==3,"Missing pose, undo or script motion");
            if (write) playHash=active;
            else Require(playHash==active,"Reopened clock did not reproduce the running image");
            string digestOfWorld=ModelWorld(await Call("scene_list",new(){["limit"]=64}),Revision(moved));
            if (write) world=digestOfWorld;
            else Require(world==digestOfWorld,"Reopened clock changed world matrices");
            var stopped=await Call("play_end",new(){["revision"]=Revision(moved)});
            if (export)
            {
                await WaitForView(stopped);
                var plan=await Call("studio_export_info");
                Require(plan.GetProperty("modified").GetBoolean() && plan.GetProperty("packed").GetBoolean() &&
                    Revision(plan)==Revision(stopped),"Lost the live scene or imported library during export");
                var receipt=await Call("studio_export_game",new()
                {
                    ["revision"]=Revision(plan),["sources"]=Read(plan,"sources")
                });
                Require(Revision(receipt)==Revision(stopped),"Wrong export revision");
                DetachModelGame(game,output,receipt);
            }
        }
        await VerifyModelGame(output,reader[5],world!,cancel);
        Require(code==game.Capture().Digest && scene.SequenceEqual(File.ReadAllBytes(game.Scene)) &&
                !Directory.EnumerateDirectories(game.Cache,".model-*").Any(),"Agent changed saved scene or scripts");
        Console.WriteLine($"Model agent passed {calls} calls, independent grants, staged conflict, assembly, undo, "+
            $"script motion and reopen. Frame {playHash}");
    }
}
