using Cosmic.Studio;
using Cosmic.Tools;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.IO;
using System.Security.Cryptography;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task ProjectLevelAgent(string? entry,string output,string? cache,
        string? config=null,string? writeConfig=null)
    {
        var launch=await StudioGame.Create("desk-fan",output,entry,cache,config);
        var game=launch.Workspace;
        string folder=Path.GetDirectoryName(game.Scene)!;
        string list=Path.Combine(folder,"Game.levels.json");
        string level=Path.Combine(folder,"Levels","1.scene.json");
        var home=File.ReadAllBytes(game.Scene);
        string code=game.Capture().Digest;
        const string grant="--allow-level-writes";
        const string info="studio_levels",create="studio_create_level",rename="studio_rename_level";
        const string open="studio_open_level",save="studio_save_level";
        string[] operations=[create,rename,open,save];
        string[] writer=[..launch.Arguments,grant];
        if (writeConfig!=null)
        {
            var profile=JsonSerializer.Deserialize<JsonElement>(File.ReadAllText(writeConfig))
                .GetProperty("mcpServers").GetProperty("cosmic");
            var arguments=profile.GetProperty("args").Deserialize<string[]>()!;
            Require(profile.GetProperty("command").GetString()=="dotnet" && arguments.SequenceEqual(writer),
                "The installed level authoring configuration changed the project, cache or permissions");
            writer=arguments;
        }
        Decline(()=>Options.Read(["--project",game.Root,"--trust-project",grant]));
        Decline(()=>Options.Read(["--project",game.Root,"--stdio",grant]));
        Decline(()=>Options.Read(["--scene",game.Scene,"--catalog",game.Assets,"--stdio",grant]));
        Decline(()=>Options.Read([..writer.Skip(1),grant]));
        var pin=ProjectVersion.ReadFor(game);
        if (config==null)
        {
            Require(pin==null,"A development template unexpectedly selected an installation");
            var trusted=Options.Read(writer[1..]);
            Require(trusted.AllowLevelWrites && !trusted.AllowProjectExport && !trusted.AllowProjectCopies &&
                !trusted.AllowProjectAuthoring && !trusted.AllowPrefabWrites && !trusted.AllowModelImports &&
                !StartRequest.Next(trusted,false).ArgumentList.Contains(grant),
                "Level editing leaked into another capability or window");
        }
        else
        {
            // This process is the loose test host. Only the installed Studio below may use this project.
            Require(pin?.Policy=="pinned","Installed template has no engine pin");
            var decision=Compatibility.Development(ProjectInspection.Inspect(game.Manifest),"mcp");
            Require(!decision.CanOpen && decision.Status=="review-required","Loose host accepted an installed project");
            try
            {
                Options.Read(writer[1..]);
                throw new InvalidOperationException("The development parser opened a pinned project");
            }
            catch (InvalidDataException ex) when (ex.Message.StartsWith(decision.Reason,StringComparison.Ordinal)) { }
        }

        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(5));
        var cancel=limit.Token;
        int calls=0,rejections=0;
        static string Read(JsonElement data,string key)=>data.GetProperty(key).GetString()!;
        async Task<JsonElement> Call(McpClient agent,string name,Dictionary<string,object?>? values=null,bool reject=false)
        {
            ++calls;
            var reply=await agent.CallToolAsync(name,values,cancellationToken:cancel);
            var text=string.Join(" ",reply.Content.OfType<TextContentBlock>().Select(block=>block.Text));
            Require((reply.IsError==true)==reject,name+" returned the wrong status. "+text);
            if (name.StartsWith("studio_",StringComparison.Ordinal))
            {
                string json=reply.StructuredContent?.ToString() ?? "";
                foreach (string value in new[]{text,json})
                    Require(!value.Contains(Path.GetPathRoot(game.Scene)![..2],StringComparison.OrdinalIgnoreCase) &&
                        !value.Contains("cosmic-lock",StringComparison.OrdinalIgnoreCase) &&
                        !value.Contains(".scene.json",StringComparison.OrdinalIgnoreCase) &&
                        !value.Contains("Rotor.cs",StringComparison.OrdinalIgnoreCase),
                        "Local project information leaked into "+name);
            }
            if (!reject) return reply.StructuredContent!.Value;
            ++rejections;
            return default;
        }

        async Task CheckGrants(McpClient agent,bool writable)
        {
            var runtime=(await Call(agent,"studio_status")).GetProperty("runtime");
            var grants=runtime.GetProperty("granted");
            Require(grants.GetProperty("levels").GetBoolean()==writable &&
                grants.EnumerateObject().Where(p=>p.Name!="levels").All(p=>!p.Value.GetBoolean()),
                "Level editing leaked into another capability");
            if (pin!=null)
                Require(Read(runtime,"selection")=="exact" && Read(runtime,"contentId")==pin.PreferredEngine.ContentId &&
                    Read(runtime,"version")==pin.PreferredEngine.Version,"Studio did not use the pinned installation");
            var names=(await agent.ListToolsAsync(cancellationToken:cancel)).Select(t=>t.Name).ToHashSet();
            Require(names.Contains(info) && names.Contains("play_levels") && operations.All(x=>names.Contains(x)==writable)
                && !names.Overlaps(["studio_export_game","studio_export_info","studio_write_script","scene_save_copy",
                    "studio_open_copy","play_load_level","checkpoint_save","prefab_save","model_import"]),
                "Unexpected level tool permissions");
        }

        static Dictionary<string,object?> Args(JsonElement state,string? id=null,string? name=null,
            bool? blank=null,string? digest=null)
        {
            Dictionary<string,object?> values=new()
            {
                ["revision"]=Read(state,"revision"),["version"]=Read(state,"version")
            };
            if (id!=null) values.Add("id",id);
            if (name!=null) values.Add("name",name);
            if (blank.HasValue) values.Add("blank",blank.Value);
            if (digest!=null) values.Add("savedDigest",digest);
            return values;
        }

        async Task<ClientStamp> Reader(StudioGame read,bool empty)
        {
            await using var agent=await read.Start(cancel);
            await CheckGrants(agent,false);
            var state=await Call(agent,info);
            string digest=Read(state,"savedDigest"),version=Read(state,"version");
            Require(Read(state,"activeId")=="0" && state.GetProperty("canSave").GetBoolean() &&
                !state.GetProperty("modified").GetBoolean() && digest==Convert.ToHexString(SHA256.HashData(home)) &&
                (empty ? version=="none" : version.Length==64) &&
                state.GetProperty("entries").GetArrayLength()==(empty ? 1 : 3),"Wrong level directory on open");
            var play=await Call(agent,"play_levels",new(){ ["revision"]=Read(state,"revision") });
            Require(play.GetProperty("levels").GetArrayLength()==(empty ? 0 : 2),"Runtime list differs");
            return new(Read(state,"revision"),version);
        }

        var first=await Reader(launch,true);
        string latest;
        var edit=launch with { Arguments=writer,Folder=Directory.CreateDirectory(Path.Combine(output,"Editing")).FullName };
        await using (var agent=await edit.Start(cancel))
        {
            await CheckGrants(agent,true);
            Task<JsonElement> Send(string method,Dictionary<string,object?>? data=null,bool reject=false)=>
                Call(agent,method,data,reject);
            Task<JsonElement> Inspect()=>Send(info);
            async Task<string> ObjectName()=>Read((await Send("scene_get",new(){["id"]="1"})).GetProperty("objects")[0],"name");
            string original=await ObjectName();
            var initial=await Inspect();
            Require(Read(initial,"revision")!=first.Revision && Read(initial,"version")==first.Version,"Wrong edit epoch");
            var other=Args(initial,name:"Day",blank:false);
            other["revision"]=first.Revision;
            await Send(create,other,true);
            await Send(create,Args(initial,name:"Start",blank:true),true);
            await Send(create,Args(initial,name:" bad",blank:true),true);
            Require(!File.Exists(list),"An invalid request created a level list");
            await Send("scene_rename",new(){["id"]="1",["revision"]=Read(initial,"revision"),["name"]="Night"});
            var changed=await Inspect();
            await Send(create,Args(initial,name:"Lost",blank:false),true);
            var made=await Send(create,Args(changed,name:"Night & Ω",blank:false));
            var state=await Inspect();
            Require(Read(made,"id")=="1" && Read(state,"revision")==Read(made,"revision") &&
                Read(changed,"revision")!=Read(state,"revision") && Read(state,"version")==Read(made,"version") &&
                state.GetProperty("modified").GetBoolean() && File.Exists(level),"Creating a level discarded pending edits");
            var duplicate=Args(state,name:"Night & Ω",blank:true);
            await Send(create,duplicate,true);
            await Send(rename,Args(state,"0","Home"),true);
            var stale=Args(state,"1","Late");
            stale["version"]="none";
            await Send(rename,stale,true);
            await Send(open,Args(state,"1"),true);
            await Send("scene_undo",new(){["revision"]=Read(state,"revision")});
            state=await Inspect();
            Require(!state.GetProperty("modified").GetBoolean() && await ObjectName()==original,"Undo across registration failed");
            foreach (string bad in new[]{"01","-1","1 ","+1","4294967295","../1","8"})
                await Send(open,Args(state,bad),true);
            await Send(open,Args(state,"1"));
            state=await Inspect();
            string disk=Read(state,"savedDigest");
            Require(await ObjectName()=="Night" && Read(state,"activeId")=="1","The cloned level did not open");
            await Send(rename,Args(state,"1","New moon"));
            var renamed=await Inspect();
            Require(Read(renamed,"version")!=Read(state,"version") && Read(renamed,"savedDigest")==disk &&
                Read(renamed.GetProperty("entries")[1],"name")=="New moon","Rename rebound the file");
            await Send(create,Args(renamed,name:"Day",blank:true));
            state=await Inspect();
            await Send("scene_rename",new(){["id"]="1",["revision"]=Read(state,"revision"),["name"]="Revised"});
            var dirty=await Inspect();
            await Send(save,Args(state,"1",digest:disk),true);
            await Send(save,Args(dirty,"0",digest:disk),true);
            await Send(save,Args(dirty,"1",digest:new string('A',64)),true);
            byte[] previous=File.ReadAllBytes(level);
            File.AppendAllText(level," ");
            try
            {
                await Send(save,Args(dirty,"1",digest:disk),true);
                Require(File.ReadAllBytes(level).Length==previous.Length+1,"An external edit was overwritten");
            }
            finally { File.WriteAllBytes(level,previous); }
            var written=await Send(save,Args(dirty,"1",digest:disk));
            var clean=await Inspect();
            Require(Read(written,"savedDigest")!=disk && !written.GetProperty("warning").GetBoolean() &&
                !clean.GetProperty("modified").GetBoolean() && Read(clean,"savedDigest")==Read(written,"savedDigest") &&
                File.ReadAllBytes(Directory.GetFiles(Path.GetDirectoryName(level)!,"1.scene.json.*.bak").Single())
                    .SequenceEqual(previous),"The level was not saved with its backup");
            await Send(save,Args(clean,"1",digest:disk),true);
            var playing=await Send("play_begin",new(){["revision"]=Read(clean,"revision")});
            Require(Read(playing,"levelId")=="1" && Read(playing,"editLevelId")=="1","Play used the wrong scene");
            await Send(info,reject:true);
            await Send(open,Args(clean,"0"),true);
            var step=await Send("play_step",new(){["revision"]=Read(playing,"revision"),["ticks"]=60});
            await Send("play_end",new(){["revision"]=Read(step,"revision")});
            state=await Inspect();
            Require(Read(state,"activeId")=="1" && await ObjectName()=="Revised","Stopping changed the edit document");
            string blank=Path.Combine(folder,"Levels","2.scene.json");
            var valid=File.ReadAllBytes(blank);
            File.WriteAllText(blank,"{}");
            try { await Send(open,Args(state,"2"),true); }
            finally { File.WriteAllBytes(blank,valid); }
            Require(Read(await Inspect(),"revision")==Read(state,"revision") && await ObjectName()=="Revised",
                "A failed open damaged the live level");
            await Send(open,Args(state,"2"));
            Require(await ObjectName()=="Camera","The blank level is missing the camera");
            await Send(open,Args(await Inspect(),"1"));
            Require(await ObjectName()=="Revised","The saved scene did not survive a switch");
            await Send(open,Args(await Inspect(),"0"));
            Require(await ObjectName()==original,"Switching overwrote the home scene");
            latest=Read(await Inspect(),"version");
        }
        var reopened=await Reader(launch with { Folder=Directory.CreateDirectory(Path.Combine(output,"Reopen")).FullName },false);
        Require(reopened.Version==latest && home.SequenceEqual(File.ReadAllBytes(game.Scene)) &&
            game.Capture().Digest==code && !Directory.EnumerateFiles(folder,"*.part",SearchOption.AllDirectories).Any(),
            "Opening the game changed its sources or left staged files");
        Console.WriteLine($"Level MCP passed {calls} calls, {rejections} rejections, separate read and edit grants, " +
            "file conflict, unsaved clone, undo, rename, ID 1 play, blank, recovery, save and reopen.");
    }
    private sealed record ClientStamp(string Revision,string Version);
}
