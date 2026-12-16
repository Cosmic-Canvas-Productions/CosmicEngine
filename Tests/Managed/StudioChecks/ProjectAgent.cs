using Cosmic.Tools;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task KitProject(string config,string output,string cache)
    {
        var root=JsonSerializer.Deserialize<JsonElement>(File.ReadAllText(config)).GetProperty("mcpServers").GetProperty("cosmic");
        var args=root.GetProperty("args").Deserialize<string[]>()!;
        Require(root.GetProperty("command").GetString()=="dotnet" && args.Length==8 &&
            Path.IsPathFullyQualified(args[0]) && Path.GetFileName(args[0])=="Cosmic.Studio.dll" &&
            args[1]=="--project" && args[3]=="--trust-project" && args[4]=="--cache" &&
            Path.IsPathFullyQualified(args[5]) &&
            Path.GetFullPath(Path.Combine(Path.GetDirectoryName(args[0])!,"..","..","..","StudioCache"))==args[5] &&
            args[6]=="--stdio" && args[7]=="--allow-project-authoring","Unexpected project MCP configuration");
        await ProjectAgent(args[0],output,cache,args[2],args);
    }

    private static async Task ProjectAgent(string entry,string output,string cache,string? existing=null,
        string[]? kitArguments=null)
    {
        if (Directory.Exists(output)) throw new IOException("Use a new project agent check folder");
        Directory.CreateDirectory(output);
        var game=existing==null ? GameWorkspace.Create(Path.Combine(output,"Agent game & Ω"),"Agent game",ProjectTemplate.DeskFan)
            : GameWorkspace.Open(existing);
        Require(Path.GetFullPath(game.Root).StartsWith(Path.GetDirectoryName(output)!+Path.DirectorySeparatorChar,
            StringComparison.OrdinalIgnoreCase),"Only run this test in an isolated generated project");
        // A project opens the authored document before it has any script
        // assembly. Resolve project-defined bindings only after compilation.
        using (var file=new StreamWriter(new FileStream(Path.Combine(game.Scripts,"SpinInput.cs"),
            FileMode.CreateNew,FileAccess.Write)))
            file.WriteLine("""[assembly: Cosmic.GameAction(17, "Reverse", "Key.Space")]""");
        string bindings=Path.Combine(output,"Controls.json");
        File.WriteAllText(bindings,"""{"cosmicBindings":1,"controls":{"Reverse":["Key.Q","Pad.North"]}}""");
        using var cancel=new CancellationTokenSource(TimeSpan.FromSeconds(245));
        var token=cancel.Token;
        int calls=0;
        string[] authoring=["studio_project_status","studio_script_source","studio_create_script",
            "studio_write_script","studio_build_scripts"];
        async Task<McpClient> Start(bool allow)
        {
            var args=new List<string> {entry,"--project",game.Manifest,"--trust-project","--stdio"};
            if (allow)
            {
                if (kitArguments!=null) args=[..kitArguments];
                else args.Add("--allow-project-authoring");
            }
            if (!allow || kitArguments==null) args.AddRange(["--cache",cache]);
            args.AddRange(["--bindings",bindings,"--validation","--check",Path.Combine(output,allow ? "Authoring" : "Standard")]);
            var client=await McpClient.CreateAsync(new StdioClientTransport(new()
            {
                Name="Project tests",Command="dotnet",Arguments=args,StandardErrorLines=Console.Error.WriteLine
            }),cancellationToken:token);
            var names=(await client.ListToolsAsync(cancellationToken:token)).Select(t=>t.Name).ToHashSet();
            foreach (var name in authoring) Require(names.Contains(name)==allow,"Wrong project permission for "+name);
            var status=await client.CallToolAsync("studio_status",cancellationToken:token);
            var runtime=status.StructuredContent!.Value.GetProperty("runtime");
            var grants=runtime.GetProperty("granted");
            Require(runtime.GetProperty("version").GetString()==ReleaseProfile.Current.Version &&
                runtime.GetProperty("mcpSchema").GetInt32()==1 &&
                runtime.GetProperty("capabilities").EnumerateArray().Any(item=>item.GetString()=="export") &&
                grants.GetProperty("authoring").GetBoolean()==allow &&
                grants.EnumerateObject().Where(p=>p.Name!="authoring").All(p=>!p.Value.GetBoolean()),
                "Engine capabilities and operator permissions were mixed");
            Require(!names.Contains("checkpoint_status") && !names.Contains("checkpoint_save") &&
                !names.Contains("checkpoint_restore"),"Opening a project granted access to local progress");
            Require(!names.Contains("studio_export_info") && !names.Contains("studio_export_game"),
                "Export requires explicit permission even with source access");
            Require(!names.Contains("scene_reload_scripts") && !names.Contains("scene_script_status") &&
                !names.Contains("play_load_level") && !names.Contains("scene_save_copy") && !names.Contains("studio_open_copy") &&
                names.Contains("scene_scripts") && names.Contains("studio_frame"),"Project exposed an unrelated binary command");
            return client;
        }

        await using (var normal=await Start(false))
        {
            var status=await normal.CallToolAsync("studio_status",cancellationToken:token);
            Require(status.IsError!=true,"Studio without code access could not read the scene");
        }
        await using var agent=await Start(true);
        async Task<CallToolResult> Send(string name,Dictionary<string,object?>? values=null,bool reject=false)
        {
            Interlocked.Increment(ref calls);
            var result=await agent.CallToolAsync(name,values,cancellationToken:token);
            Require((result.IsError==true)==reject,name+" returned an unexpected response. "+
                new string(string.Join(" ",result.Content.OfType<TextContentBlock>().Select(t=>t.Text)).Take(450).ToArray()));
            return result;
        }
        async Task<JsonElement> Call(string name,Dictionary<string,object?>? values=null)=>
            (await Send(name,values)).StructuredContent!.Value;
        static string Read(JsonElement json,string key)=>json.GetProperty(key).GetString()!;
        async Task CheckBindings()
        {
            var actions=await Call("play_actions");
            var button=actions.GetProperty("buttons").EnumerateArray().Single();
            Require(button.GetProperty("id").GetInt32()==17 && Read(button,"name")=="Reverse" &&
                button.GetProperty("controls").Deserialize<string[]>()!.SequenceEqual(["Key.Q","Pad.North"]),
                "Lost project bindings at startup or script replacement");
        }
        await CheckBindings();
        JsonElement index=await Call("studio_project_status");
        string Sources()=>Read(index,"sources");
        string Revision()=>Read(index.GetProperty("state"),"revision");
        var first=index.GetProperty("files")[0];
        string path=Read(first,"path"),digest=Read(first,"digest");
        Require(Sources()==Read(index,"acceptedSources") && path=="Scripts/Rotor.cs","Unexpected template");
        async Task<string> ReadAll(string value)
        {
            int offset=0;
            var merged=new StringBuilder();
            do
            {
                var page=await Call("studio_script_source",new()
                {
                    ["path"]=path,["digest"]=value,["offset"]=offset,["limit"]=67
                });
                Require(page.GetProperty("offset").GetInt32()==offset && Read(page,"digest")==value,"Changed source page");
                merged.Append(Read(page,"content"));
                if (!page.TryGetProperty("next",out var after) || after.ValueKind==JsonValueKind.Null) break;
                offset=after.GetInt32();
                Require(offset==merged.Length,"Invalid source cursor");
            } while (true);
            return merged.ToString();
        }
        string code=await ReadAll(digest);
        Require(code==game.ReadScript(path).Text && code.Contains(" = 45;"),"Code did not round-trip");
        await Send("studio_script_source",new(){["path"]="../Game.csproj",["digest"]=digest},true);
        await Send("studio_create_script",new(){["revision"]=Revision(),["sources"]=Sources(),["name"]="../Bad"},true);
        await Send("studio_write_script",new(){["revision"]=Revision(),["path"]="Game.csproj",
            ["digest"]=digest,["content"]="bad"},true);
        var old=Revision();
        async Task<string> Capture(string filename)
        {
            while (true)
            {
                var status=await Call("studio_status");
                if (!status.GetProperty("displayed").GetBoolean())
                {
                    Require(!status.GetProperty("failed").GetBoolean(),"Failed to display project");
                    await Task.Delay(20,token);
                    continue;
                }
                var response=await Send("studio_frame",new(){["revision"]=Read(status.GetProperty("state"),"revision"),
                    ["view"]=Read(status,"view")});
                byte[] png=response.Content.OfType<ImageContentBlock>().Single().DecodedData.ToArray();
                await File.WriteAllBytesAsync(Path.Combine(output,filename+".png"),png,token);
                return Convert.ToHexString(SHA256.HashData(png));
            }
        }
        string initial=await Capture("Initial");
        async Task<string> Run(string file,double angle,int observed=-1)
        {
            var playing=await Call("play_begin",new(){["revision"]=Revision()});
            // Vary the number of frames actually displayed before arriving
            // at the same authored transform. A driver or scheduler may
            // coalesce the start, or show it before the next command.
            if (observed>0)
                playing=await Call("play_step",new(){["revision"]=Read(playing,"revision"),["ticks"]=observed});
            if (observed>=0) await Capture(file+"Before");
            var ticks=await Call("play_step",new(){["revision"]=Read(playing,"revision"),["ticks"]=120-Math.Max(observed,0)});
            var item=await Call("scene_get",new(){["id"]="1"});
            var matrix=item.GetProperty("objects")[0].GetProperty("local");
            Require(Math.Abs(matrix[0].GetDouble()-Math.Cos(angle*Math.PI/180))<.0001 &&
                    Math.Abs(matrix[1].GetDouble()-Math.Sin(angle*Math.PI/180))<.0001,"Player did not run the edited source");
            await Send("studio_build_scripts",new(){["revision"]=Read(ticks,"revision"),["sources"]=Sources()},true);
            string picture=await Capture(file);
            await Call("play_end",new(){["revision"]=Read(ticks,"revision")});
            index=await Call("studio_project_status");
            return picture;
        }
        string earlier=await Run("Original",45);
        var args=new Dictionary<string,object?>{["path"]=path,["digest"]=digest,["revision"]=old,["content"]="bad"};
        await Send("studio_write_script",args,true);
        args["revision"]=Revision();
        args["content"]="#error Build rejection test\n";
        var changed=await Call("studio_write_script",args);
        await Send("studio_write_script",args,true);
        await Send("studio_build_scripts",new(){["revision"]=Revision(),["sources"]=Sources()},true);
        index=await Call("studio_project_status");
        string previous=Read(index,"active");
        var error=await Call("studio_build_scripts",new(){["revision"]=Revision(),["sources"]=Sources()});
        Require(!error.GetProperty("succeeded").GetBoolean() && Read(error,"active")==previous &&
            Read(error,"output").Contains("error CS"),"Compiler errors changed the running game");
        args["digest"]=Read(changed,"digest");
        string revised="// "+new string('X',63)+"🌠\n"+code.Replace(" = 45;"," = 105;");
        args["content"]=revised;
        var written=await Call("studio_write_script",args);
        Require(await ReadAll(Read(written,"digest"))==revised,"Non-BMP paging split a Unicode scalar");
        index=await Call("studio_project_status");
        var addition=await Call("studio_create_script",new(){["revision"]=Revision(),["sources"]=Sources(),["name"]="Turntable"});
        await Send("studio_create_script",new(){["revision"]=Revision(),["sources"]=Sources(),["name"]="Stale"},true);
        index=await Call("studio_project_status");
        var commit=await Call("studio_build_scripts",new(){["revision"]=Revision(),["sources"]=Sources()});
        Require(commit.GetProperty("succeeded").GetBoolean() && Read(commit,"active")!=previous &&
            Read(commit.GetProperty("state"),"revision")!=Revision(),"A working script failed to publish");
        index=await Call("studio_project_status");
        await CheckBindings();
        string current=await Run("Updated",105);
        string delayed=await Run("Delayed",105,0);
        string split=await Run("Split",105,60);
        Require(current==delayed && current==split,
            $"A paused step inherited timing-dependent frames. Immediate={current}, start={delayed}, split={split}");
        Require(initial!=current && earlier!=current && initial!=earlier,"A new rotation produced stale pixels");
        var added=await Call("scene_scripts",new(){["revision"]=Revision(),["id"]="1",
            ["scripts"]=new[]{"1",Read(addition,"id")}});
        await Call("scene_undo",new(){["revision"]=Read(added,"revision")});
        index=await Call("studio_project_status");
        var fast=await Call("studio_build_scripts",new(){["revision"]=Revision(),["sources"]=Sources()});
        Require(fast.GetProperty("cached").GetBoolean() && !fast.GetProperty("changed").GetBoolean(),
            "Unchanged agent build replaced scripts");
        // A fractional override lives only in redo. The proposed integer
        // field must still reject it, preserving the active assembly.
        async Task Override(float speed)
        {
            await Call("scene_set_script_fields",new(){["revision"]=Revision(),["script"]="1",
                ["id"]="1",["values"]=new[] {new { field=1,number=speed }}});
            index=await Call("studio_project_status");
        }
        await Override(105.5f);
        await Call("scene_undo",new(){["revision"]=Revision()});
        index=await Call("studio_project_status");
        var working=Read(index,"active");
        args["revision"]=Revision();
        args["digest"]=Read(written,"digest");
        args["content"]=revised.Replace("[Expose(1,","[FormerField(1, ScriptFieldKind.Float)]\n    [Expose(8,")
            .Replace("float DegreesPerSecond","int DegreesPerSecond");
        await Call("studio_write_script",args);
        index=await Call("studio_project_status");
        var denied=await Call("studio_build_scripts",new(){["revision"]=Revision(),["sources"]=Sources()});
        Require(!denied.GetProperty("succeeded").GetBoolean() && Read(denied,"active")==working &&
            Read(denied,"issue").Contains("Edit history"),"Agent build lost an incompatible redo field");
        await Override(105);
        var upgraded=await Call("studio_build_scripts",new(){["revision"]=Revision(),["sources"]=Sources()});
        Require(upgraded.GetProperty("succeeded").GetBoolean() &&
            upgraded.GetProperty("migration").GetProperty("fields").GetInt32()==1,"No migration report");
        index=await Call("studio_project_status");
        var fields=await Call("scene_script_fields",new(){["id"]="1",["script"]="1"});
        var former=fields.GetProperty("former")[0];
        var value=fields.GetProperty("values")[0];
        Require(former.GetProperty("field").GetInt32()==1 && Read(former,"type")=="number" &&
            former.GetProperty("target").GetInt32()==8 && value.GetProperty("field").GetInt32()==8 &&
            value.GetProperty("integer").GetInt32()==105 && fields.GetProperty("lastMigration").GetProperty("objects").GetInt32()==1,
            "The agent cannot reconcile the new field");
        await Send("scene_set_script_fields",new(){["revision"]=Revision(),["id"]="1",["script"]="1",
            ["values"]=new[]{new {field=1,number=120}}},true);
        Require(await Run("Migrated",105)==current,"A migrated game changed the rendered pose");
        await Call("scene_undo",new(){["revision"]=Revision()});
        Console.WriteLine("Agent rejected lossy redo, migrated exact speed, inspected metadata, refused obsolete keys and matched the original image");
        Console.WriteLine($"Studio project agent permissions, custom bindings, source paging, failures, attach, undo and playback passed. Calls={calls}, 45={earlier}, 105={current}");
    }
}
