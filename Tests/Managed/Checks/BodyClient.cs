using Cosmic;
using System.Diagnostics;
using System.Globalization;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

internal static partial class BodyChecks
{
    private static async Task CheckClient(string tools,string path,string root,int landing)
    {
        using var limit=new CancellationTokenSource(TimeSpan.FromSeconds(90));
        var token=limit.Token;
        async Task<JsonElement> Run(int tick,params string[] flags)
        {
            var start=new ProcessStartInfo("dotnet")
            {
                RedirectStandardOutput=true,RedirectStandardError=true,UseShellExecute=false,CreateNoWindow=true
            };
            string[] stepping=tick>0 ? ["--ticks",tick.ToString(CultureInfo.InvariantCulture)] : [];
            foreach (string value in new[]{tools,"--scene",path}.Concat(stepping).Concat(flags))
                start.ArgumentList.Add(value);
            using var process=Process.Start(start)!;
            var result=process.StandardOutput.ReadToEndAsync(token);
            var errors=process.StandardError.ReadToEndAsync(token);
            try { await process.WaitForExitAsync(token); }
            catch (OperationCanceledException) { if (!process.HasExited) process.Kill(true); throw; }
            Check(process.ExitCode==0,await errors);
            return JsonSerializer.Deserialize<JsonElement>(await result);
        }

        // Exercise the real shipping executable, without a scripts flag.
        var editOptions=await Run(0,"--physics-settings");
        var playOptions=await Run(1,"--physics-settings");
        Check(!editOptions.GetProperty("Saved").GetBoolean() &&
            editOptions.GetProperty("Active").ValueKind==JsonValueKind.Null &&
            editOptions.GetProperty("Settings").GetProperty("MaxCommands").GetInt32()==4096 &&
            playOptions.GetProperty("Active").GetProperty("Gravity")[1].GetSingle()==-9.81f,
            "CLI lost defaults or reported a solver in edit mode");
        var body=await Run(1,"--body","1");
        Check(body.GetProperty("State").GetProperty("Tick").GetString()=="1" &&
              body.GetProperty("Stats").GetProperty("Bodies").GetInt32()==5 &&
              body.GetProperty("Bodies")[0].GetProperty("LinearVelocity")[1].GetDouble()<0,
              "CLI did not step an authored body");
        var snapshot=await Run(landing,"--physics");
        var log=await Run(landing,"--contacts");
        Check(snapshot.GetProperty("Bodies").GetArrayLength()==5 &&
              log.GetProperty("Contacts")[0].GetProperty("Second").GetString()=="2",
              "CLI missed the first floor contact");
        await using var agent=await SceneClient.Connect("dotnet",
            [tools,"--scene",path,"--stdio","--save-directory",root],token);
        async Task<JsonElement> Item(string id) =>
            (await agent.Call("scene_get",new(){["id"]=id})).GetProperty("objects")[0];

        var original=await Item("1");
        var saved=original.GetProperty("body");
        Check(saved.GetProperty("motion").GetString()=="dynamic" &&
              saved.GetProperty("mass").GetSingle()==2 && saved.GetProperty("lockRotation").GetBoolean() &&
              saved.GetProperty("continuous").GetBoolean() && !saved.GetProperty("sensor").GetBoolean() &&
              saved.GetProperty("collider").GetProperty("radius").GetSingle()==.5f &&
              !saved.GetProperty("collider").TryGetProperty("halfExtents",out _),
              "Missing body settings or unrelated dimensions");
        const string inspect="scene_physics_settings", change="scene_set_physics_settings";
        Task<JsonElement> Options() => agent.Call(inspect,new(){["revision"]=agent.Revision});
        var firstStamp=agent.Revision;
        var baseline=await Options();
        Check(!baseline.GetProperty("saved").GetBoolean() &&
            baseline.GetProperty("settings").GetProperty("workers").GetInt32()==1,"Unexpected solver owner");
        await agent.ExpectFailure(change,new(){["revision"]=firstStamp});
        await agent.ExpectFailure(change,new(){["revision"]=firstStamp,["settings"]=new { },["clear"]=true});
        foreach (var bad in new object[] { new { gravity=new[]{1,2} },new { gravity=new[]{0,0,10001} },
            new { workers=17 }, new { substeps=0 },new { maxCommands=-1 },new { workerCount=2 } })
            await agent.ExpectFailure(change,new(){["revision"]=firstStamp,["settings"]=bad});
        await agent.Change(change,new(){["settings"]=new { }});
        Check(agent.Revision!=firstStamp && (await Options()).GetProperty("saved").GetBoolean(),
            "Default ownership request vanished");
        await agent.ExpectFailure(inspect,new(){["revision"]=firstStamp});
        await agent.ExpectFailure(change,new(){["revision"]=firstStamp,["clear"]=true});
        await agent.Change(change,new(){["settings"]=new {gravity=new[]{0,-2,0},maxCommands=66}});
        await agent.Change(change,new(){["settings"]=new {workers=2,substeps=3}});
        var custom=(await Options()).GetProperty("settings");
        Check(custom.GetProperty("gravity")[1].GetInt32()==-2 && custom.GetProperty("workers").GetInt32()==2 &&
            custom.GetProperty("substeps").GetInt32()==3 && custom.GetProperty("maxCommands").GetInt32()==66,
            "Settings patch reset a different field");
        var stable=agent.Revision;
        await agent.Change(change,new(){["settings"]=custom});
        Check(stable==agent.Revision,"Resubmitting the same settings changed the revision");
        var usingOptions=await agent.Change("scene_save_copy");
        using (var readback=new Project(Path.Combine(root,usingOptions.GetProperty("file").GetString()!)))
        {
            var cfg=readback.GetScenePhysics(readback.State.Revision);
            Check(cfg is { Substeps:3,Workers:2,MaxCommands:66 } && cfg.Value.Gravity.Y==-2,
                "The saved MCP copy lost solver ownership");
        }
        await agent.Change("play_begin");
        await agent.ExpectFailure(change,new(){["revision"]=agent.Revision,["clear"]=true});
        await agent.Change("play_step",new(){["ticks"]=60});
        var liveOptions=await Options();
        var ball=await agent.Call("play_physics",new(){["revision"]=agent.Revision,["id"]="1"});
        Check(liveOptions.GetProperty("active").GetRawText()==custom.GetRawText() &&
            MathF.Abs(ball.GetProperty("bodies")[0].GetProperty("linearVelocity")[1].GetSingle()+1)<.0001f,
            "Agent did not observe the configured gravity");
        await agent.Change("play_end");
        await agent.Change(change,new(){["clear"]=true});
        Check(!(await Options()).GetProperty("saved").GetBoolean(),"Clear retained solver settings");
        await agent.Change("scene_undo");
        Check((await Options()).GetProperty("settings").GetRawText()==custom.GetRawText(),"Undo lost solver settings");
        await agent.Change("scene_redo");
        Check(!(await Options()).GetProperty("saved").GetBoolean(),"Redo retained solver settings");
        var before=agent.Revision;
        var cube=new { motion="dynamic",collider=new { type="box",halfExtents=new[]{.3,.5,.4} } };
        var trigger=new { motion="static",collider=new { type="capsule",radius=.4,halfCylinderLength=.7 },sensor=true };
        var noBody=JsonSerializer.Deserialize<JsonElement>("""{"id":"1","body":null}""");

        async Task Invalid(params object[] changes)
        {
            await agent.ExpectFailure("scene_set_bodies",new(){["revision"]=before,["changes"]=changes});
            Check(agent.Revision==before,"A failed group changed the local cursor");
        }
        await Invalid();
        await Invalid(new {id="1"});
        await Invalid(new {id="1",body=cube},new {id="1",body=trigger});
        await Invalid(noBody,new {id="3",body=cube});
        await Invalid(noBody,new {id="5",body=new { trigger.motion,trigger.collider,mass=4 }});
        await Invalid(new {id="4",body=new { trigger.motion,trigger.collider,friciton=.2 }});
        await Invalid(new {id="1",body=new { motion="dynamic",collider=new { type="sphere",radius=.5,halfCylinderLength=.2 } }});
        await Invalid(new {id="1",body=new { motion="dynamic",cube.collider,linearVelocity=new[]{1,2} }});
        await Invalid(new {id="1",body=new { motion="dynamic",cube.collider,mask=-1 }});
        await Invalid(new {id="1",body=new { motion="dynamic",cube.collider,startSuspended=true,linearVelocity=new[]{1,0,0} }});
        await Invalid(new {id="1",body=new { motion="dynamic",cube.collider,layer=32 }});
        await Invalid(noBody,new {id="4",body=new { motion="static",cube.collider,linearVelocity=new[]{0f,1e-26f,0f} }});
        await Invalid(new {id="4",body=new { motion="dynamic",cube.collider,lockRotation=true,angularVelocity=new[]{-1e-26f,0f,0f} }});
        await Invalid(new {id="4",body=new { motion="dynamic",cube.collider,linearVelocity=new[]{800f,.01f,600f} }});
        await Invalid(new {id="1",body=new { motion="static",cube.collider,continuous=true,sensor=false }});
        await agent.ExpectFailure("scene_reparent",new(){["revision"]=before,["id"]="1",["parent"]="2"});
        await agent.ExpectFailure("play_physics",new(){["revision"]=before});
        Check((await agent.Refresh()).GetProperty("revision").GetString()==before &&
              (await Item("1")).GetProperty("body").GetRawText()==saved.GetRawText(),"Invalid MCP body edit was not atomic");

        var swept=new {motion="static",cube.collider,sensor=true,continuous=true,layer=31,mask=uint.MaxValue};
        await agent.Change("scene_set_bodies",new(){["changes"]=new[]{new { id="1",body=swept }}});
        var sensor=(await Item("1")).GetProperty("body");
        Check(sensor.GetProperty("layer").GetInt32()==31 && sensor.GetProperty("mask").GetUInt32()==uint.MaxValue &&
              sensor.GetProperty("continuous").GetBoolean() && sensor.GetProperty("sensor").GetBoolean(),
              "MCP lost extended layer filters or continuous sensing");
        await agent.Change("scene_undo");
        var advanced=new { motion="dynamic",collider=new { type="compound",parts=new object[] {
            new { type="box",halfExtents=new[]{1f,.2f,.5f},position=new[]{0f,1f,0f} },
            new { type="convexHull",vertices=new[]{new[]{0,0,0},new[]{1,0,0},new[]{0,1,0},new[]{0,0,1}} }
        }},joints=new[]{new {type="hinge",pivot=new[]{-1,0,0},axis=new[]{0,1,0},minimum=-1,maximum=1,other="2"}} };
        await agent.Change("scene_set_bodies",new(){["changes"]=new[]{new { id="1",body=advanced }}});
        var assembly=(await Item("1")).GetProperty("body");
        Check(assembly.GetProperty("collider").GetProperty("parts")[1].GetProperty("vertices").GetArrayLength()==4 &&
              assembly.GetProperty("joints")[0].GetProperty("other").GetString()=="2","MCP lost joint or compound data");
        await agent.Change("scene_undo");
        Check((await Item("1")).GetProperty("body").GetRawText()==saved.GetRawText(),"MCP undo lost prior collider");
        await agent.Change("scene_set_bodies",new(){["changes"]=new object[]{noBody,new {id="4",body=trigger}}});
        Check(!(await Item("1")).TryGetProperty("body",out _) &&
              (await Item("4")).GetProperty("body").GetProperty("collider").GetProperty("halfCylinderLength").GetSingle()==.7f,
              "Agent removal or replacement failed");
        await agent.ExpectFailure("scene_set_bodies",new(){["revision"]=before,["changes"]=new[] {new {id="1",body=cube}}});
        await agent.Change("scene_undo");
        Check((await Item("1")).GetProperty("body").GetRawText()==saved.GetRawText() &&
              (await Item("4")).GetProperty("body").GetProperty("collider").GetProperty("type").GetString()=="box",
              "An agent body group required multiple undos");
        await agent.Change("scene_redo");
        await agent.Change("scene_set_bodies",new(){["changes"]=new[] {new {id="1",body=saved}}});
        Check((await Item("1")).GetProperty("body").GetRawText()==saved.GetRawText(),
              "A scene_get body could not round-trip");
        await agent.Change("scene_undo");
        await agent.Change("scene_undo");

        await agent.Change("scene_set_bodies",new(){["changes"]=new[] {
            new {id="1",body=new {cube.motion,cube.collider,startSuspended=true}} }});
        Check((await Item("1")).GetProperty("body").GetProperty("startSuspended").GetBoolean(),
              "Agent could not park a body");
        await agent.Change("play_begin");
        await agent.Change("play_step",new(){["ticks"]=75});
        var parked=await agent.Call("play_physics",new(){["revision"]=agent.Revision,["id"]="1"});
        var pose=parked.GetProperty("bodies")[0];
        Check(pose.GetProperty("suspended").GetBoolean() && !pose.GetProperty("active").GetBoolean() &&
            pose.GetProperty("position")[1].GetSingle()==5 && parked.GetProperty("stats").GetProperty("suspended").GetInt32()==1 &&
            parked.GetProperty("stats").GetProperty("membershipChanges").GetInt32()==0,"Agent lost a parked pose");
        await agent.Change("play_end");
        await agent.Change("scene_undo");
        Check((await Item("1")).GetProperty("body").GetRawText()==saved.GetRawText(),"Parked body undo failed");

        var source=await Item("3");
        Check(!(source.GetProperty("canHostBody").GetBoolean()) && original.GetProperty("canHostBody").GetBoolean(),
              "The client cannot distinguish a rigid root from a scaled visual");
        var live=agent.Revision;
        async Task InvalidGroup(string[] members,float[]? matrix=null)
        {
            var args=new Dictionary<string,object?> { ["revision"]=live,["name"]="Bad",["members"]=members,["body"]=cube };
            if (matrix!=null) args["pivot"]=matrix;
            await agent.ExpectFailure("scene_group",args);
        }
        await InvalidGroup([]);
        await InvalidGroup(["1"]);
        await InvalidGroup(["3","3"]);
        await InvalidGroup(["3","002"]);
        await InvalidGroup(["3","81"]);
        await InvalidGroup(["3"],[1,2]);
        await InvalidGroup(["3"],[2,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]);
        var assembled=await agent.Change("scene_group",new()
        {
            ["name"]="Visual physics",["members"]=new[]{"3"},["body"]=cube,
            ["pivot"]=new float[]{1,0,0,0,0,1,0,0,0,0,1,0,0,5,0,1}
        });
        var parent=assembled.GetProperty("selection").GetString()!;
        Check((await Item(parent)).GetProperty("body").GetProperty("collider").GetProperty("type").GetString()=="box" &&
            (await Item("3")).GetProperty("parent").GetString()==parent &&
            (await Item("3")).GetProperty("world").GetRawText()==source.GetProperty("world").GetRawText(),
            "Wrapping a visual through MCP changed the world pose");
        await agent.ExpectFailure("scene_group",new(){["revision"]=live,["name"]="Stale",["members"]=new[]{"3"}});
        await agent.Change("scene_undo");
        Check((await Item("3")).GetRawText()==source.GetRawText(),"The agent needed multiple undos to restore the visual");
        await agent.Change("scene_redo");
        Check((await Item("3")).GetProperty("parent").GetString()==parent,"Restored parent changed ID");
        await agent.Change("scene_undo");

        var added=await agent.Change("scene_create_batch",new(){["objects"]=new object[]
        {
            new {name="Test",body=cube},new {name="Visual",parentIndex=0}
        }});
        string id=added.GetProperty("ids")[0].GetString()!;
        var defaults=(await Item(id)).GetProperty("body");
        Check(defaults.GetProperty("mass").GetSingle()==1 && defaults.GetProperty("mask").GetInt32()==255 &&
            defaults.GetProperty("gravityFactor").GetSingle()==1 && defaults.GetProperty("friction").GetSingle()==.5f,
            "MCP body defaults diverged from the script and scene APIs");
        var copy=await agent.Change("scene_save_copy");
        var file=copy.GetProperty("file").GetString()!;
        Check(file==Path.GetFileName(file),"Scene copies require a relative filename");
        using (var readback=new Project(Path.Combine(root,file)))
        {
            var expected=BodyDefinition.Dynamic(Collider.Box(new(.3f,.5f,.4f)));
            Check(readback.Find(ulong.Parse(id,CultureInfo.InvariantCulture)).Body==expected,
                "The agent copy lost physics properties");
        }
        await agent.Change("scene_undo");
        await agent.Change("play_begin");
        string initial=agent.Revision;
        await agent.ExpectFailure("scene_set_bodies",new(){["revision"]=initial,["changes"]=new[]{noBody}});
        await agent.Change("play_step",new(){["ticks"]=landing});
        await agent.ExpectFailure("play_physics",new(){["revision"]=initial});
        await agent.ExpectFailure("play_physics",new(){["revision"]=agent.Revision,["id"]="3"});
        await agent.ExpectFailure("play_physics",new(){["revision"]=agent.Revision,["id"]="1",["contacts"]=true});
        await agent.ExpectFailure("play_physics",new(){["revision"]=agent.Revision,["limit"]=129});
        await agent.ExpectFailure("play_physics",new(){["revision"]=agent.Revision,["offset"]=6});
        var first=await agent.Call("play_physics",new(){["revision"]=agent.Revision,["id"]="1"});
        var last=await agent.Call("play_physics",new(){["revision"]=agent.Revision,["offset"]=3,["limit"]=2});
        var hits=await agent.Call("play_physics",new(){["revision"]=agent.Revision,["contacts"]=true});
        Check(first.GetProperty("bodies").GetArrayLength()==1 &&
              first.GetProperty("bodies")[0].GetProperty("position")[1].GetSingle()==
                  snapshot.GetProperty("Bodies")[0].GetProperty("Position")[1].GetSingle() &&
              first.GetProperty("stats").GetProperty("bodies").GetInt32()==5 &&
              last.GetProperty("bodies")[1].GetProperty("id").GetString()=="6" && last.GetProperty("next").GetInt32()==5 &&
              hits.GetProperty("contacts")[0].GetProperty("normal")[1].GetSingle()<-.99f &&
              hits.GetProperty("contacts")[0].GetProperty("transition").GetString()=="added",
              "CLI and MCP disagreed about the live solver");
        const string level="play_load_level";
        string beforeLoad=agent.Revision;
        string copyPath=Path.Combine(root,file);
        foreach (var otherFile in new[] { "../"+file,copyPath,"Unknown.scene.json","",file.ToUpperInvariant() })
            await agent.ExpectFailure(level,new(){["revision"]=beforeLoad,["file"]=otherFile});
        await agent.ExpectFailure(level,new(){["revision"]=initial,["file"]=file});
        byte[] intact=File.ReadAllBytes(copyPath);
        try
        {
            // Still valid JSON. Only an exact byte check distinguishes this edit.
            File.AppendAllText(copyPath," ");
            await agent.ExpectFailure(level,new(){["revision"]=beforeLoad,["file"]=file});
        }
        finally { File.WriteAllBytes(copyPath,intact); }
        var same=await agent.Refresh();
        var unchanged=await agent.Call("play_physics",new(){["revision"]=agent.Revision,["id"]="1"});
        Check(agent.Revision==beforeLoad && !same.TryGetProperty("inLevel",out _) &&
              first.GetProperty("bodies").GetRawText()==unchanged.GetProperty("bodies").GetRawText(),
              "A rejected level load changed the current generation or body");
        var switched=await agent.Change(level,new(){["file"]=file,["requirePrepared"]=true});
        var firstLevel=switched.GetProperty("state");
        Check(agent.Revision!=beforeLoad && firstLevel.GetProperty("inLevel").GetBoolean() &&
            firstLevel.GetProperty("tick").GetString()=="0" &&
            switched.GetProperty("solver").GetString()=="Prepared" &&
            !switched.GetProperty("cleanupFailed").GetBoolean() &&
            switched.GetProperty("usage").GetProperty("bodies").GetInt32()==6 &&
            switched.GetProperty("preparationMilliseconds").GetDouble()>=0 &&
            switched.GetProperty("activationMilliseconds").GetDouble()>=0 &&
            (await Item(id)).GetProperty("body").GetRawText()==defaults.GetRawText(),
            "The verified copy lost a body, solver or level receipt");
        await agent.ExpectFailure("play_physics",new(){["revision"]=beforeLoad});
        await agent.ExpectFailure(level,new(){["revision"]=beforeLoad,["file"]=file});
        await agent.Change("play_step",new(){["ticks"]=1});
        string afterStep=agent.Revision;
        var next=await agent.Change(level,new(){["file"]=usingOptions.GetProperty("file")});
        Check(agent.Revision!=afterStep && next.GetProperty("state").GetProperty("inLevel").GetBoolean() &&
            (await Options()).GetProperty("active").GetRawText()==custom.GetRawText(),
            "Second level inherited the previous solver settings");
        await agent.Change("play_step",new(){["ticks"]=60});
        var loaded=await agent.Call("play_physics",new(){["revision"]=agent.Revision,["id"]="1"});
        Check(loaded.GetProperty("bodies").GetRawText()==ball.GetProperty("bodies").GetRawText(),
            "The new solver diverged from direct play");
        var stopped=await agent.Change("play_end");
        Check(!stopped.TryGetProperty("inLevel",out _) && stopped.GetProperty("canRedo").GetBoolean() &&
            !(await Options()).GetProperty("saved").GetBoolean(),"Stop retained the level or lost editor history");
        await agent.ExpectFailure(level,new(){["revision"]=agent.Revision,["file"]=file});
        await agent.Change("scene_redo");
        Check((await Item(id)).GetProperty("body").GetRawText()==defaults.GetRawText(),
            "The level change broke the edit world's redo");
        await agent.Change("scene_undo");
        Console.WriteLine("MCP switched two verified levels, matched six bodies and custom gravity, rejected changed bytes and restored redo");
        Check((await Item("1")).GetProperty("body").GetRawText()==saved.GetRawText() &&
              (await Item("1")).GetProperty("world")[13].GetInt32()==5,"Agent stop changed the source scene");
        Console.WriteLine($"Authored bodies without a script assembly passed 5 CLI runs and {agent.Calls} MCP calls");
    }
}
