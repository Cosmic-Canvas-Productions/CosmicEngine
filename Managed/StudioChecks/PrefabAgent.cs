using Cosmic.Tools;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.IO;
using System.Security.Cryptography;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static void AddPrefabProbe(GameWorkspace game)
    {
        using (var probe=new StreamWriter(new FileStream(Path.Combine(game.Scripts,"PrefabProbe.cs"),
                   FileMode.CreateNew,FileAccess.Write,FileShare.None)))
            probe.Write("""
                using Cosmic;
                [Script(4001)]
                public sealed class PrefabProbe : Behaviour
                {
                    [Expose(1)] public ObjectReference Eye;
                    [Expose(2)] public ObjectReference Room;
                    [Expose(3)] public ObjectReference Foot;
                    public override void OnStart(ScriptContext item)
                    {
                        if (Eye.Id==Room.Id || (item.ObjectId!=1 && Foot.Id==30))
                            throw new System.InvalidOperationException("Bad input or shared foot");
                        _=item.WorldOf(Eye);
                        _=item.WorldOf(Room);
                        _=item.WorldOf(Foot);
                    }
                }
                """);
    }

    private static async Task PrefabAgent(string output,string? entry,string? cache,
        string? config,string? readConfig)
    {
        if (Directory.Exists(output)) throw new IOException("Choose a fresh prefab test directory");
        Directory.CreateDirectory(output);
        string[] Arguments(string file,bool write)
        {
            var profile=JsonSerializer.Deserialize<JsonElement>(File.ReadAllText(file))
                .GetProperty("mcpServers").GetProperty("cosmic");
            var arguments=profile.GetProperty("args").Deserialize<string[]>()!;
            Require(profile.GetProperty("command").GetString()=="dotnet" && arguments.Length==(write ? 8 : 7) &&
                Path.IsPathFullyQualified(arguments[0]) && Path.GetFileName(arguments[0])=="Cosmic.Studio.dll" &&
                arguments[1]=="--project" && arguments[3]=="--trust-project" && arguments[4]=="--cache" &&
                Path.IsPathFullyQualified(arguments[5]) && arguments[6]=="--stdio" &&
                (!write || arguments[7]=="--allow-prefab-writes"),"Unexpected prefab launch flags");
            return arguments;
        }
        GameWorkspace game;
        string[] writer,reader;
        if (config==null)
        {
            game=GameWorkspace.Create(Path.Combine(output,"Library & Ω"),"Workshop",ProjectTemplate.DeskFan);
            reader=[entry!,"--project",game.Manifest,"--trust-project","--cache",cache!,"--stdio"];
            writer=[..reader,"--allow-prefab-writes"];
        }
        else
        {
            writer=Arguments(config,true);
            reader=Arguments(readConfig!,false);
            Require(writer.AsSpan(0,reader.Length).SequenceEqual(reader),"Prefab configurations differ");
            game=GameWorkspace.Open(writer[2]);
            Require(Path.GetFullPath(game.Root).StartsWith(Path.GetDirectoryName(output)!+Path.DirectorySeparatorChar,
                StringComparison.OrdinalIgnoreCase),"Only run a generated game in the test folder");
        }
        // Add one independent probe to the fresh fixture. The agent has
        // no access to the project sources or the build command.
        AddPrefabProbe(game);
        const string label="Desktop fan Ω";
        static float[] PoseAt(float x,float s)=>[s,0,0,0,0,s,0,0,0,0,s,0,x,0,0,1];
        string before=game.Capture().Digest;
        byte[] source=File.ReadAllBytes(game.Scene);
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(6));
        var cancel=limit.Token;
        int calls=0;
        string? initialHash=null,rowHash=null,playHash=null,expectedDigest=null;
        foreach (bool write in new[] {true,false})
        {
            var args=write ? writer : reader;
            await using var agent=await McpClient.CreateAsync(new StdioClientTransport(new()
            {
                Name="Prefab library",Command="dotnet",Arguments=[..args,"--validation","--check",
                    Path.Combine(output,write ? "Writer" : "Reader")],StandardErrorLines=Console.Error.WriteLine
            }),cancellationToken:cancel);
            var names=(await agent.ListToolsAsync(cancellationToken:cancel)).Select(t=>t.Name).ToHashSet();
            Require(names.Contains("prefab_list") && names.Contains("prefab_inspect") &&
                names.Contains("prefab_instantiate") && names.Contains("prefab_capture")==write &&
                !names.Contains("studio_project_status") && !names.Contains("studio_script_source") &&
                !names.Contains("studio_build_scripts") && !names.Contains("studio_export_game") &&
                !names.Contains("play_load_level") && !names.Contains("scene_save_copy") && !names.Contains("checkpoint_status") &&
                !names.Contains("studio_open_copy"),"Unexpected prefab permissions");
            async Task<CallToolResult> Send(string name,Dictionary<string,object?>? values=null,bool reject=false)
            {
                ++calls;
                var result=await agent.CallToolAsync(name,values,cancellationToken:cancel);
                string detail=string.Join(" ",result.Content.OfType<TextContentBlock>().Select(block=>block.Text));
                Require((result.IsError==true)==reject,name+" returned the wrong status. "+detail);
                Require(!detail.Contains(game.Root,StringComparison.OrdinalIgnoreCase),"Prefab exposed a local path");
                return result;
            }
            async Task<JsonElement> Call(string name,Dictionary<string,object?>? values=null)=>
                (await Send(name,values)).StructuredContent!.Value;
            static string Read(JsonElement data,string key)=>data.GetProperty(key).GetString()!;
            static string Revision(JsonElement state)=>Read(state,"revision");
            async Task<string> Pose()=>(await Call("scene_get",new(){["id"]="1"})).GetProperty("objects")[0]
                .GetProperty("world").GetRawText();
            // Studio can coalesce unpresented edits. Lighting in the editable
            // viewport accumulates across draws. Submit exactly the same edits
            // to both viewports before comparing their rendered pixels.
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

            var edit=await Call("scene_status");
            await WaitForView(edit);
            string originalPose=await Pose();
            var index=await Call("prefab_list");
            Require(index.GetProperty("writable").GetBoolean()==write &&
                    index.GetProperty("count").GetInt32()==(write ? 0 : 2),"Unexpected initial library");
            var bound=await Call("scene_scripts",new(){["revision"]=Revision(edit),["id"]="1",
                ["scripts"]=new[]{"1","4001"}});
            await WaitForView(bound);
            var linked=await Call("scene_set_script_fields",new(){["revision"]=Revision(bound),["script"]="4001",
                ["id"]="1",["values"]=new[] {new {field=1,target="2"},new {field=2,target="4"},new {field=3,target="30"}}});
            await WaitForView(linked);
            var group=await Call("scene_group",new(){["revision"]=Revision(linked),["name"]="Fan",
                ["members"]=new[]{"1","3"},["pivot"]=PoseAt(0,1)});
            await WaitForView(group);
            string root=Read(group,"selection");
            var change=await Call("scene_rename",new(){["revision"]=Revision(group),["id"]=root,["name"]="Fan assembly"});
            await WaitForView(change);
            string revision=Revision(change);
            if (write)
            {
                async Task<JsonElement> Capture(string asset,string expected,string id)=>
                    await Call("prefab_capture",new(){["revision"]=revision,["root"]=id,["name"]=asset,["expected"]=expected});
                await Send("prefab_capture",new(){["revision"]=Revision(group),["root"]=root,["name"]=label,["expected"]="new"},true);
                await Send("prefab_capture",new(){["revision"]=revision,["root"]=root,["name"]="../outside",["expected"]="new"},true);
                var first=await Capture(label,"new","1");
                var older=first.GetProperty("asset");
                expectedDigest=Read(older,"digest");
                await Send("prefab_capture",new(){["revision"]=revision,["root"]=root,["name"]=label,["expected"]="new"},true);
                var second=await Capture(label,expectedDigest,root);
                var updated=second.GetProperty("asset");
                Require(Read(older,"id")==Read(updated,"id") && Read(updated,"digest")!=expectedDigest &&
                    second.GetProperty("changed").GetBoolean() && !second.GetProperty("review").GetBoolean() &&
                    Read(second,"backup").EndsWith(".bak",StringComparison.Ordinal) && Revision(second.GetProperty("state"))==revision,
                    "Replacement did not preserve prefab identity");
                await Send("prefab_capture",new(){["revision"]=revision,["root"]=root,["name"]=label,["expected"]=expectedDigest},true);
                await Send("prefab_instantiate",new(){["revision"]=revision,["name"]=label,["digest"]=expectedDigest,
                    ["placements"]=new[]{new {inputs=new[]{"2","4"}}}},true);
                expectedDigest=Read(updated,"digest");
                await Capture("Stand","new","3");
                await Send("prefab_list",new(){["version"]=Read(index,"version")},true);
            }
            var page=await Call("prefab_list",new(){["limit"]=1});
            Require(page.GetProperty("names")[0].GetString()==label && page.GetProperty("next").GetInt32()==1,"Wrong library order");
            var rest=await Call("prefab_list",new(){["offset"]=1,["version"]=Read(page,"version")});
            Require(rest.GetProperty("names")[0].GetString()=="Stand","Lost the second asset");
            await Send("prefab_list",new(){["offset"]=1},true);
            var view=await Call("prefab_inspect",new(){["name"]=label,["limit"]=1});
            var meta=view.GetProperty("asset");
            var firstLink=view.GetProperty("inputs")[0];
            string digest=Read(meta,"digest");
            int objects=meta.GetProperty("objects").GetInt32();
            Require(digest==expectedDigest && Read(meta,"rootName")=="Fan assembly" &&
                meta.GetProperty("inputCount").GetInt32()==2 && Read(firstLink,"name")=="Camera" &&
                Read(firstLink,"source")=="Rotor" && Read(firstLink,"script")=="4001","Incorrect prefab inventory");
            await Send("prefab_inspect",new(){["name"]=label,["offset"]=1},true);
            var next=await Call("prefab_inspect",new(){["name"]=label,["offset"]=1,["digest"]=digest});
            Require(Read(next.GetProperty("inputs")[0],"name")=="Workshop","Missing room binding");
            await Send("prefab_instantiate",new(){["revision"]=revision,["name"]=label,["digest"]=digest,
                ["placements"]=new[]{new{inputs=new[]{"2","4"}},new{inputs=new[]{"2","0"}}}},true);
            var prefix=write ? "Write" : "Read";
            string initial=await Frame(change,prefix+"Original");
            var batch=await Call("prefab_instantiate",new(){["revision"]=revision,["name"]=label,["digest"]=digest,
                ["placements"]=new[] {new {name="Port",local=PoseAt(-1.85f,.55f),inputs=new[]{"2","4"}},
                                      new {name="Starboard",local=PoseAt(1.85f,.55f),inputs=new[]{"4","2"}}}});
            var added=batch.GetProperty("state");
            var roots=batch.GetProperty("roots").Deserialize<string[]>()!;
            Require(roots.Length==2 && Read(added,"selection")==roots[0] &&
                    added.GetProperty("objectCount").GetInt32()==change.GetProperty("objectCount").GetInt32()+objects*2 &&
                    batch.GetProperty("stride").GetInt32()==objects,"Invalid placement count");
            for (int i=0;i<2;++i)
            {
                var rotor=ulong.Parse(roots[i])+ulong.Parse(Read(firstLink,"object"))-1;
                var fields=(await Call("scene_script_fields",new(){["id"]=rotor.ToString(),["script"]="4001"})).GetProperty("values");
                var foot=ulong.Parse(Read(fields[2],"target"));
                Require(Read(fields[0],"target")==(i==0?"2":"4") && Read(fields[1],"target")==(i==0?"4":"2") &&
                        foot>=ulong.Parse(roots[i]) && foot<ulong.Parse(roots[i])+(ulong)objects,"Link crossed a placement");
            }
            string row=await Frame(added,prefix+"Placed");
            await Send("prefab_instantiate",new(){["revision"]=revision,["name"]=label,["digest"]=digest,
                ["placements"]=new[]{new {inputs=new[]{"2","4"}}}},true);
            var undone=await Call("scene_undo",new(){["revision"]=Revision(added)});
            Require(undone.GetProperty("objectCount").GetInt32()==change.GetProperty("objectCount").GetInt32(),
                "The agent had to undo the two placements separately");
            await WaitForView(undone);
            var redone=await Call("scene_redo",new(){["revision"]=Revision(undone)});
            await WaitForView(redone);
            var playing=await Call("play_begin",new(){["revision"]=Revision(redone)});
            await Send("prefab_instantiate",new(){["revision"]=Revision(playing),["name"]=label,["digest"]=digest,
                ["placements"]=new[]{new {inputs=new[]{"2","4"}}}},true);
            var motion=await Call("play_step",new(){["revision"]=Revision(playing),["ticks"]=87});
            var pose=await Frame(motion,prefix+"Running");
            Require(originalPose!=await Pose() && initial!=row && row!=pose && pose!=initial,"Missing visible instance or motion");
            await Call("play_end",new(){["revision"]=Revision(motion)});
            Require(originalPose==await Pose(),"Leaving play changed the authored scene");
            if (write) (initialHash,rowHash,playHash)=(initial,row,pose);
            else Require(initialHash==initial && rowHash==row && playHash==pose,
                $"Reopened prefabs differed. Initial {initialHash} vs {initial}, placed {rowHash} vs {row}, play {playHash} vs {pose}");
        }
        Require(before==game.Capture().Digest && source.SequenceEqual(File.ReadAllBytes(game.Scene)) &&
            (await game.InspectPrefab(label)).Digest==expectedDigest,"Prefab agent changed project sources or the asset");
        Console.WriteLine($"Prefab library passed {calls} calls across two sessions. Three matching views, two bindings, "+
            "internal links, placement, play and undo passed.");
    }
}
