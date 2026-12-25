using Cosmic.Studio;
using System.Diagnostics;
using System.Reflection;
using System.Text.Json;

namespace Cosmic.OrbitChecks;
internal static partial class Checks
{
    private static async Task<int> AgentWorkflow(string repo,string output)
    {
        if (Path.Exists(output)) throw new IOException("Use a fresh agent evidence folder.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        var game=NewMeridian(repo,output);
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(6));
        var cancel=limit.Token;
        string host=Assembly.GetExecutingAssembly().Location;
        string[] options=["--project",game,"--trust-project","--raster","--cache",Path.Combine(repo,"out","Phase3","Cache"),
            "--stdio","--profile",At("Profile"),"--validation"];
        string limited=At("Limited");
        Directory.CreateDirectory(limited);
        await using (var read=await AgentDriver.Connect("dotnet",[host,"--agent-limited",..options,
            "--check",At("LimitedHost"),"--mcp-read-only","--allow-agent-proposals"],limited,cancel))
        {
            var names=await read.Tools();
            read.Save("Discovery",names);
            Require(names.Contains("scene_status") && names.Contains("studio_propose") &&
                names.Contains("scene_environment") && names.Contains("studio_propose_scene") && !names.Intersect(new[]{
                "scene_set_environment","scene_set_light_profile",
                "studio_build_scripts","studio_editor_source","scene_position","play_begin","studio_save","studio_export_game",
                "studio_package_apply","studio_package_activate","studio_workspace","studio_write_script"}).Any(),"Read-only discovery.");
            string revision=await read.Revision();
            await read.Call("scene_environment",new{revision});
            await read.Call("scene_set_environment",new{revision,values=new{sunLux=123}},true);
            await read.Call("scene_set_light_profile",new{revision,id="19",innerRadians=.1f,outerRadians=.5f,moving=true},true);
            await read.Call("scene_position",new{revision,id="13",x=1,y=2,z=3},true);
            await read.Call("studio_package_activate",new{id="no.access"},true);
            Require(await read.Revision()==revision,"A disabled tool mutated the scene.");
            read.Save("Session",await read.Call("studio_session"));
        }
        await Until(()=>File.Exists(At("LimitedHost/Studio.png")) && Directory.EnumerateFiles(At("Profile"),
            "Activity.json",SearchOption.AllDirectories).Any(),"Limited host cleanup.");
        string[] full=[host,"--agent-host",output,..options,"--check",At("Evidence"),"--allow-agent-workspaces",
            "--allow-project-authoring","--allow-project-save","--allow-project-export","--allow-level-writes",
            "--allow-agent-proposals","--trust-editor-code","--allow-editor-authoring","--allow-audio-imports"];
        await using var a=await AgentDriver.Connect("dotnet",full,output,cancel);
        async Task Wait(string stage)
        {
            await Until(()=>File.Exists(At(stage+".ready")) || File.Exists(At("Failure.txt")),"Local step "+stage,100);
            if (File.Exists(At("Failure.txt"))) throw new InvalidOperationException(File.ReadAllText(At("Failure.txt")));
        }
        void Send(string stage)=>File.WriteAllText(At(stage+".ready"),"Ready");
        var passed=new List<string>();
        void Pass(string stage)
        {
            passed.Add(stage);
            Console.Error.WriteLine("Passed "+stage);
            a.Save("Steps",passed);
        }
        await Wait("Draft");
        var tools=await a.Tools();
        a.Save("Discovery",tools);
        var permissions=await a.Call("studio_session");
        a.Save("Grants",permissions);
        Require(tools.Contains("studio_editor_source") && tools.Contains("studio_propose") &&
            tools.Contains("studio_workspace_frame") && !tools.Contains("studio_package_activate"),"Missing enabled tools.");
        await a.Call("studio_package_activate",new{id="com.cosmic.selection"},true);
        await a.Call("studio_package_apply",new{token="invalid"},true);
        var status=await a.Call("studio_status");
        string rev=StringOf(status.GetProperty("state"),"revision");
        string view=StringOf(status,"view");
        Require(status.GetProperty("pendingSections").GetInt32()==1,"Expected the pending local edit.");
        a.Save("Panels",await a.Call("studio_panels"));
        await a.Call("studio_export_info",reject:true);
        Pass("Read-only discovery and denied operations, active grants, pending local input");

        var workspace=await a.Call("studio_workspace",new{action="begin",width=960,height=540});
        string token=StringOf(workspace,"token");
        var image=await a.Call("studio_workspace_frame",new{revision=rev,token},image:"Private");
        var camera=image.GetProperty("view").GetProperty("camera");
        var pick=await a.Call("studio_workspace_pick",new{revision=rev,token,x=.5f,y=.5f});
        a.Save("Hit",pick);
        Require(StringOf(pick,"id")!="0" && pick.GetProperty("vertex").GetArrayLength()==3,"Missing private surface hit.");
        var shared=await a.Call("studio_pick",new{revision=rev,view,x=.5f,y=.5f});
        Require(StringOf(pick,"id")==StringOf(shared,"id"),"Private and shared surface disagree.");
        await a.Call("studio_workspace",new{action="configure",token,width=4096,height=4096},true);
        var configured=await a.Call("studio_workspace",new{action="configure",token,width=920,height=600,
            camera,shading="Albedo",parallel=true});
        await a.Call("studio_workspace_frame",new{revision=rev,token},true);
        token=StringOf(configured,"token");
        await a.Call("studio_workspace_frame",new{revision=rev,token},image:"Parallel");
        Pass("Temporary Vulkan view and private pick, stale view rejection, parallel projection");

        string source=File.ReadAllText(Path.Combine(repo,"Templates","Inventory.cui"));
        var screen=await a.Call("studio_write_screen",new{revision=rev,name="Inventory",fingerprint="absent",content=source});
        string fingerprint=StringOf(screen,"fingerprint");
        await a.Call("studio_write_screen",new{revision=rev,name="Inventory",fingerprint="absent",content=source},true);
        var disk=await a.Call("studio_screen_source",new{name="Inventory"});
        Require(StringOf(disk,"content")==source,"Changed XML on read.");
        await a.Call("studio_write_screen",new{revision=rev,name="Inventory",fingerprint,content="<UI>"},true);
        var publish=await a.Call("studio_publish_screen",new{revision=rev,name="Inventory",fingerprint,scriptDigest="absent"});
        a.Save("Screen",publish);
        string code=File.ReadAllText(Path.Combine(repo,"Templates","Editor","InventoryTool.cs"));
        const string editorName="InventoryTool";
        async Task<string> Write(string text,string digest)
        {
            var result=await a.Call("studio_write_editor",new{revision=rev,name=editorName,digest,content=text});
            return StringOf(result,"digest");
        }
        async Task<JsonElement> Reload()
        {
            var inputs=await a.Call("studio_editor_status");
            return await a.Call("studio_reload_editor",new{revision=rev,digest=StringOf(inputs,"digest")});
        }
        var editor=await Write(code,"absent");
        var compiled=await Reload();
        a.Save("Editor",compiled);
        Require(compiled.GetProperty("succeeded").GetBoolean(),"Failed to compile C# window.");
        var file=await a.Call("studio_editor_source",new{path="Editor/InventoryTool.cs",digest=editor});
        Require(StringOf(file,"content")==code,"Unexpected editor source.");
        await a.Call("studio_write_editor",new{revision=rev,name="../Scripts/Other",digest="absent",content=code},true);
        await a.Call("studio_write_editor",new{revision=rev,name=editorName,digest="stale",content="secret payload"},true);
        var commands=await a.Call("studio_commands",new{search="museum.inventory"});
        a.Save("Commands",commands);
        var id=StringOf(commands.GetProperty("commands")[0],"tool");
        await a.Call("studio_workspace_tool",new{revision=rev,token,id},image:"Tool");
        string bad=await Write(code+"\npublic class Unfinished {",editor);
        var failed=await Reload();
        a.Save("Compiler",failed);
        Require(!failed.GetProperty("succeeded").GetBoolean() &&
            failed.GetProperty("status").GetProperty("diagnostics").GetString()!.Contains("CS"),"Missing C# diagnostic.");
        await a.Call("studio_workspace_tool",new{revision=rev,token,id},image:"Fallback");
        Require(File.ReadAllBytes(At("Tool.png")).SequenceEqual(File.ReadAllBytes(At("Fallback.png"))),"A failed tool replaced the window.");
        Require(await Write(code,bad)==editor && (await Reload()).GetProperty("succeeded").GetBoolean(),"Editor repair failed.");
        Pass("Saved XML, guarded editor C# source, discovered command, captured tool, diagnostics and fallback");
        Send("Private");
        await Wait("Preserved");

        var move=new{revision=rev,id="13",x=.375f,y=.125f,z=0};
        await a.Call("scene_position",move);
        await a.Call("scene_position",move,true);
        Send("Conflict");
        await Wait("Human");
        string current=await a.Revision();
        await a.Call("scene_undo",new{revision=current},true);
        await a.Call("studio_save",new{revision=current},true);
        Send("Blocked");
        await Wait("HumanSaved");
        Pass("Conflict retains draft, human changes block remote undo and save");

        var ticket=await a.Call("studio_propose",new{revision=await a.Revision(),changes=new[]{
            new{id="13",x=.5f,y=.125f,z=0f},new{id="14",x=-1f,y=-.75f,z=0f}}});
        var pending=await a.Call("studio_activity");
        a.Save("Pending",pending);
        Require(pending.GetProperty("pending").GetInt32()==1,"Wrong pending request count.");
        Send("Proposed");
        await Wait("Reviewed");
        var review=await a.Call("studio_activity",new{limit=64});
        a.Save("Review",review);
        Require(review.GetProperty("pending").GetInt32()==0 && review.GetProperty("events").EnumerateArray().Any(e=>
            e.GetProperty("id").GetInt64()==ticket.GetProperty("id").GetInt64() && StringOf(e,"status")=="Applied"),
            "Decision missing from the journal.");
        Pass("Approval only in Studio, exact Activity entry, grouped local Undo");

        var proposedAt=await a.Revision();
        await a.Call("studio_propose_scene",new{revision=proposedAt,
            changes=new[]{new{id="13",materials=new[]{new{slot=0,id="9999999"}}}}},true);
        var sceneTicket=await a.Call("studio_propose_scene",new
        {
            revision=proposedAt,
            changes=new object[]
            {
                new{id="13",rotationDegrees=new[]{10f,20f,30f},materials=new[]{new{slot=0,id="9"}}},
                new{id="19",lightProfile=new{innerRadians=.2f,outerRadians=.4f,moving=true}}
            },
            environment=new{sunLux=321f,skyTint=new[]{.5f,.2f,.9f}}
        });
        Require(sceneTicket.GetProperty("changes").GetArrayLength()>=5 && await a.Revision()==proposedAt,
            "Mixed review missing details or mutated the document.");
        a.Save("SceneProposal",sceneTicket);
        Send("Mixed");
        await Wait("MixedReviewed");
        Pass("Reviewed rotation, material, spotlight and environment in one undoable edit");

        string before=await a.Revision();
        var copy=await a.Call("studio_branches",new{revision=before,operation="duplicate",ids=new[]{"13","14"}});
        Require(copy.GetProperty("ids").GetArrayLength()==2,"Branch duplication failed.");
        var undone=await a.Call("scene_undo",new{revision=await a.Revision()});
        Require(undone.GetProperty("objectCount").GetInt32()==22,"Grouped undo failed.");
        await a.Call("scene_redo",new{revision=await a.Revision()});
        await a.Call("scene_undo",new{revision=await a.Revision()});
        await a.Call("studio_assign",new{revision=await a.Revision(),id="13",kind="material",target="9",index=0});
        await a.Call("studio_save",new{revision=await a.Revision()});
        var levels=await a.Call("studio_levels");
        string version=StringOf(levels,"version");
        var registered=await a.Call("studio_create_level",new{revision=StringOf(levels,"revision"),version,name="Second",blank=true});
        var levelId=StringOf(registered,"id");
        var renamed=await a.Call("studio_rename_level",new{revision=StringOf(registered,"revision"),version=StringOf(registered,"version"),
            name="Crossing",id=levelId});
        version=StringOf(renamed,"version");
        await a.Call("studio_propose_scene",new{revision=StringOf(renamed,"revision"),environment=new{skyLux=1234}});
        var open=await a.Call("studio_open_level",new{revision=StringOf(renamed,"revision"),version,id=levelId});
        Send("LevelChanged");
        await Wait("LevelProposalExpired");
        await a.Call("scene_create",new{revision=StringOf(open,"revision"),name="Survey record"});
        await a.Call("studio_save_level",new{revision=await a.Revision(),version,id=levelId,savedDigest="stale"},true);
        var saved=await a.Call("studio_save_level",new{revision=await a.Revision(),version,id=levelId,savedDigest=StringOf(open,"savedDigest")});
        await a.Call("studio_open_level",new{revision=StringOf(saved,"revision"),version,id="0"});
        a.Save("Levels",await a.Call("studio_levels"));
        Pass("Independent branches, guarded save, level create, rename, open, stale rejection and reload");

        var incoming=Directory.CreateDirectory(Path.Combine(game,"Incoming")).FullName;
        var wave=Path.Combine(incoming,"Signal.wav");
        Chime(wave);
        var clips=new[]{new{id="51",name="Signal",file="Signal.wav"}};
        var audioRevision=await a.Revision();
        await a.Call("studio_review_audio",new{revision=audioRevision,clips=new[]{new{id="52",name="Outside",file="../Signal.wav"}}},true);
        var preview=await a.Call("studio_review_audio",new{revision=audioRevision,clips});
        var bankArgs=new{revision=audioRevision,clips,fingerprint=StringOf(preview,"fingerprint")};
        File.Move(wave,wave+".original");
        Chime(wave,659.255);
        await a.Call("studio_import_audio",bankArgs,true);
        Require(!Directory.Exists(Path.Combine(game,"Assets","Audio")),"Changed clip was installed.");
        File.Move(wave,wave+".changed");
        File.Move(wave+".original",wave);
        var audio=await a.Call("studio_import_audio",bankArgs);
        a.Save("Audio",audio);
        Require(StringOf(audio,"revision")!=audioRevision,"Installing a bank retained the old revision.");
        await a.Call("studio_import_audio",bankArgs,true);
        var priorCode=await a.Call("studio_project_status");
        var basis=priorCode.GetProperty("files").EnumerateArray().Single(x=>StringOf(x,"path")=="Scripts/Meridian.cs");
        var script=await a.Call("studio_script_source",new{path=StringOf(basis,"path"),digest=StringOf(basis,"digest"),limit=32768});
        await a.Call("studio_write_script",new{revision=await a.Revision(),path=StringOf(basis,"path"),digest=StringOf(basis,"digest"),
            content=StringOf(script,"content").Replace("rest = item.Local;","rest = item.Local; if (this is SunRing) item.Sound.OneShot(51, .42f);")});
        Pass("Reviewed sound bank, approved paths and changed-source rejection");
        var sourceInfo=await a.Call("studio_project_status");
        var build=await a.Call("studio_build_scripts",new{revision=await a.Revision(),sources=StringOf(sourceInfo,"sources")});
        if (!build.GetProperty("succeeded").GetBoolean()) throw new InvalidOperationException(StringOf(build,"output"));
        await a.Call("studio_attach_screen",new{revision=await a.Revision(),id="13",name="Inventory"});
        await a.Call("studio_save",new{revision=await a.Revision()});
        await a.Call("play_begin",new{revision=await a.Revision()});
        var step=await a.Call("play_step",new{revision=await a.Revision(),ticks=180});
        var mix=await a.Call("play_audio",new{revision=StringOf(step,"revision")});
        a.Save("Mix",mix);
        Require(mix.GetProperty("mix").GetProperty("peak").GetDouble()>.01,"The sound bank produced silence.");
        var gameView=await a.Call("studio_workspace",new{action="configure",token,width=1280,height=720,game=true});
        token=StringOf(gameView,"token");
        await a.Call("studio_workspace_frame",new{revision=StringOf(step,"revision"),token},image:"Game");
        var playback=await a.Call("studio_status");
        Require(playback.GetProperty("game").GetBoolean() && !playback.GetProperty("visible").GetBoolean(),
            "The reference Game capture must work with Scene in front.");
        var gameRequest=new{revision=StringOf(step,"revision"),view=StringOf(playback,"view")};
        var captured=await a.Call("studio_frame",gameRequest,image:"PausedGame");
        Require(captured.GetProperty("game").GetBoolean() && !captured.GetProperty("visible").GetBoolean() &&
            captured.GetProperty("displayed").GetBoolean() && !captured.GetProperty("failed").GetBoolean() &&
            StringOf(captured.GetProperty("state"),"revision")==gameRequest.revision,"Capture disturbed the live tab or revision.");
        var comparison=CrossingImage(At("Game.png"),At("PausedGame.png"));
        a.Save("PausedComparison",comparison);
        Require(comparison.Mean<1 && comparison.P99<=8,"The default Play capture differs from the private Game camera and UI.");
        var sourceFile=sourceInfo.GetProperty("files").EnumerateArray().Single(x=>StringOf(x,"path")=="Scripts/Meridian.cs");
        string path=StringOf(sourceFile,"path"),digest=StringOf(sourceFile,"digest");
        var original=await a.Call("studio_script_source",new{path,digest,limit=32768});
        string updated=StringOf(original,"content").Replace("60, moon","62, moon");
        Require(updated!=StringOf(original,"content"),"No gameplay code change.");
        await a.Call("studio_write_script",new{revision=await a.Revision(),path,digest,content=updated});
        var gameSources=await a.Call("studio_project");
        var staged=await a.Call("studio_stage_scripts",new{revision=await a.Revision(),sources=StringOf(gameSources,"sources")});
        Require(staged.GetProperty("succeeded").GetBoolean(),"Play staging failed.");
        var debug=await a.Call("studio_debug");
        a.Save("Queued",debug);
        Require(StringOf(debug,"active")!=StringOf(staged,"compiled") && StringOf(debug,"pending")==StringOf(staged,"compiled"),
            "Code switched before Stop.");
        await a.Call("play_end",new{revision=await a.Revision()});
        await a.Call("studio_frame",gameRequest,true);
        for(int i=0;i<120;i++)
        {
            debug=await a.Call("studio_debug");
            if (debug.GetProperty("ready").GetBoolean() && StringOf(debug,"active")==StringOf(staged,"compiled")) break;
            await Task.Delay(100,cancel);
        }
        a.Save("Activated",debug);
        Require(StringOf(debug,"active")==StringOf(staged,"compiled"),"Queued build failed to activate.");
        Pass("Authored game UI, native Game capture and compatible code activation after Stop");

        var plan=await a.Call("studio_export_info");
        var export=new{revision=StringOf(plan,"revision"),sources=StringOf(plan,"sources")};
        Send("Cancel");
        await a.Call("studio_export_game",export,true);
        await Wait("Cancelled");
        var receipt=await a.Call("studio_export_game",export);
        a.Save("Export",receipt);
        Require(StringOf(receipt,"audioHash")==StringOf(audio,"fileHash"),"Audio did not reach the exported player.");
        Require(File.Exists(Path.Combine(game,StringOf(receipt,"directory"),"Play.exe")),"Published player missing.");
        Send("Success");
        await Wait("RevokeReady");
        await a.Call("studio_export_game",export,true);
        await Wait("Revoked");
        var reduced=await a.Tools();
        a.Save("AfterRevoke",reduced);
        Require(reduced.Contains("scene_status") && !reduced.Any(t=>t is "studio_export_game" or "studio_editor_source"
            or "scene_position" or "scene_set_environment" or "scene_set_light_profile" or "studio_propose" or
                "studio_propose_scene" or "studio_workspace_tool"),"Refreshed discovery exposed revoked tools.");
        await a.Call("studio_export_game",export,true);
        await a.Call("studio_editor_status",reject:true);
        await a.Call("scene_position",new{revision=await a.Revision(),id="13",x=0,y=0,z=0},true);
        Pass("Cancel in preparation, full publication, revocation during export and cached command checks");

        var control=await a.Call("studio_session");
        a.Save("Remaining",control);
        Require(!control.GetProperty("grants").EnumerateArray().Any(x=>x.GetString() is "Export" or "Scene" or "EditorSource"),
            "Revoked grants remain visible.");
        Send("Pause");
        await Wait("Paused");
        await a.Call("scene_status",reject:true);
        Send("Resume");
        await Wait("Resumed");
        for (int i=0;i<256;i++) await a.State();
        a.Save("Counts",await a.Call("studio_activity",new{limit=64}));
        Send("Finish");
        await Wait("Closed");
        Pass("Pause, resume, coalesced reads, review counts and disconnect with local draft");
        return 0;
    }
}
