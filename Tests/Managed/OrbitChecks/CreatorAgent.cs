using Cosmic.Tools;
using System.Diagnostics;
using System.Numerics;
using System.Text.Json;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static async Task<AgentDriver> ConnectCreator(Crossing file,bool create,CancellationToken cancel)
    {
        string binary=Path.Combine(GameWorkspace.RuntimeRoot,"bin","Cosmic.Studio","release","Cosmic.Studio.dll");
        string[] grants=create ? ["--allow-project-authoring","--allow-model-imports","--allow-audio-imports","--allow-project-save"] :
            ["--allow-source-read","--allow-project-settings","--allow-project-export"];
        string[] flags=["--project",file.Root,"--trust-project","--raster","--cache",file.At("Cache"),
            "--stdio","--profile",file.At("Private"),"--no-user-packages","--validation","--check",file.At("Evidence"),
            "--allow-agent-workspaces",..grants];
        file.Save("Launch",new{command="dotnet",binary,flags});
        var agent=await AgentDriver.Connect("dotnet",[binary,..flags],file.Run,cancel);
        try
        {
            await Until(()=>File.Exists(file.At("Evidence/Studio.png")),"No Studio ready signal.",120);
            var tools=await agent.Tools();
            agent.Save("Discovery",tools);
            agent.Save("Session",await agent.Call("studio_session"));
            Require(!tools.Contains("studio_write_editor") && !tools.Contains("studio_package_activate") &&
                tools.Contains("studio_write_script")==create && tools.Contains("studio_export_game")!=create,"Unexpected capabilities.");
            agent.Save("Health",await agent.Call("studio_health"));
            return agent;
        }
        catch {await agent.DisposeAsync();throw;}
    }

    private static async Task<int> CreateViaMcp(Crossing file)
    {
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(6));
        var cancel=limit.Token;
        try
        {
            var start=new ProcessStartInfo(Path.Combine(GameWorkspace.RuntimeRoot,"bin","Cosmic.Tools","release","Cosmic.Tools.exe"))
            {
                UseShellExecute=false,CreateNoWindow=true,RedirectStandardError=true,RedirectStandardOutput=true
            };
            foreach (string value in new[]{"--create-studio-project",file.Root,"--name","Bellwater","--allow-approximation"})
                start.ArgumentList.Add(value);
            using var child=Process.Start(start) ?? throw new Exception("Could not launch the kit CLI.");
            var info=child.StandardOutput.ReadToEndAsync(cancel);
            var errors=child.StandardError.ReadToEndAsync(cancel);
            await child.WaitForExitAsync(cancel);
            Require(child.ExitCode==0,"Could not create agent workspace. "+await errors);
            file.Save("Empty",JsonDocument.Parse(await info).RootElement);
            file.CheckPin();
            string Input(string path)=>Path.Combine(file.Root,"Incoming",Path.GetFileName(path));
            string[] Listing()=>Directory.EnumerateFiles(Path.Combine(file.Root,"Incoming"),"*",SearchOption.AllDirectories)
                .Select(p=>Path.GetRelativePath(Path.Combine(file.Root,"Incoming"),p)).Order(StringComparer.Ordinal).ToArray();
            var initial=Listing();
            Require(initial.All(name=>name==".gitkeep"),"Expected an empty Incoming folder.");
            var files=file.Sounds.Select(clip=>clip.File).Append(file.Art).ToArray();
            foreach (var sourcePath in files) File.Copy(sourcePath,Input(sourcePath));
            // The verification harness, outside the Studio protocol, created
            // this empty project and supplied these authoring inputs.
            var incoming=Listing().Except(initial).ToArray();
            Require(incoming.SequenceEqual(files.Select(Path.GetFileName).Order(StringComparer.Ordinal)) &&
                files.All(path=>File.ReadAllBytes(path).AsSpan().SequenceEqual(File.ReadAllBytes(Input(path)))),
                "Unexpected staged inputs.");
            file.Save("BeforeMcp",new
            {
                project="Cosmic.Tools --create-studio-project",initial,incoming,inputs="Inputs.json",
                authoredExamples=new[]{"Skipper.cs","Voyage.cui"},fixture="Layout, lane route, camera and placement data",
                sourceConflict="One external comment edit after studio_create_script"
            });
            await using var a=await ConnectCreator(file,true,cancel);
            Require((await a.State()).GetProperty("objectCount").GetInt32()==0,"Expected an empty project.");
            file.Pass("Empty installed project and scoped grants",await a.Call("studio_project"));

            var clips=file.Sounds.Select(clip=>new{id=clip.Id.ToString(),name=clip.Name,file=Path.GetFileName(clip.File)}).ToArray();
            var audioRev=await a.Revision();
            var review=await a.Call("studio_review_audio",new{revision=audioRev,clips});
            var bank=await a.Call("studio_import_audio",new{revision=audioRev,clips,fingerprint=StringOf(review,"fingerprint")});
            Require(bank.GetProperty("clips").GetArrayLength()==9,"Audio bank incomplete.");
            a.Save("Sound",bank);
            var create=await a.Call("studio_project_status");
            var input=await a.Call("studio_create_script",new{revision=await a.Revision(),sources=StringOf(create,"sources"),name="Input_Launch"});
            var launch=await a.Call("studio_write_script",new{revision=await a.Revision(),path=StringOf(input,"path"),digest=StringOf(input,"digest"),
                content="using Cosmic;\n\n[assembly: GameAction(1, \"Launch\", \"Key.Space\", \"Pad.South\")]\n"});
            async Task Compile(string label)
            {
                var files=await a.Call("studio_project_status");
                var built=await a.Call("studio_build_scripts",new{revision=await a.Revision(),sources=StringOf(files,"sources")});
                a.Save(label,built);
                Require(built.GetProperty("succeeded").GetBoolean(),label+" failed. "+built);
            }
            await Compile("Controls");
            var layout=await a.Call("studio_write_screen",new{revision=await a.Revision(),name="Voyage",fingerprint="absent",content=file.Hud});
            var publish=await a.Call("studio_publish_screen",new{revision=await a.Revision(),name="Voyage",
                fingerprint=StringOf(layout,"fingerprint"),scriptDigest="absent"});
            a.Save("Screen",new{launch,layout,publish});
            var code=await a.Call("studio_project_status");
            var newScript=await a.Call("studio_create_script",new{revision=await a.Revision(),sources=StringOf(code,"sources"),name="Skipper"});
            string path=StringOf(newScript,"path");
            Require(path=="Scripts/Skipper.cs","Unexpected script location.");
            // Simulate an authorized edit in the external code editor between review and save.
            // Keep the new attribution comment while replacing the initial behaviour template.
            const string note="// Bellwater • Movement uses A and D. Release to centre the marble.";
            var disk=Path.Combine(file.Root,path);
            await File.AppendAllTextAsync(disk,"\n"+note+"\n",cancel);
            var edited=await File.ReadAllTextAsync(disk,cancel);
            await a.Call("studio_write_script",new{revision=await a.Revision(),path,digest=StringOf(newScript,"digest"),content=file.Gameplay},true);
            Require(edited==await File.ReadAllTextAsync(disk,cancel),"Stale edit changed the file.");
            var current=await a.Call("studio_project_status");
            var item=current.GetProperty("files").EnumerateArray().Single(x=>StringOf(x,"path")==path);
            var source=await a.Call("studio_script_source",new{path,digest=StringOf(item,"digest"),limit=32768});
            Require(StringOf(source,"content").TrimEnd().EndsWith(note,StringComparison.Ordinal),"External edit was lost.");
            var updated=await a.Call("studio_write_script",new{revision=await a.Revision(),path,digest=StringOf(item,"digest"),
                content=note+"\n"+file.Gameplay});
            file.Pass("Sound, UI and stale source recovery",new{old=StringOf(newScript,"digest"),current=StringOf(item,"digest"),updated});
            await Compile("Gameplay");
            var scripts=await a.Call("scene_script_types");
            Require(scripts.GetProperty("scripts").EnumerateArray().Count(x=>StringOf(x,"id") is "26841" or "26842")==2,"Behaviour discovery.");
            a.Save("Scripts",scripts);
            // Match the exact public Scene camera placement operation, including
            // the order of its single-precision basis calculations.
            var camera=Matrix4x4.CreateWorld(file.Eye,file.Aim-file.Eye,Vector3.UnitY);
            var objects=new List<Draft>
            {
                new("Follow camera",Local:ActorPose(camera),Components:new(null,new(Crossing.Fov),null)),
                new("Warm key",Local:ActorPose(Matrix4x4.CreateTranslation(0,4,1.8f)),Components:new(null,null,new([48,42,36],9,.12f)))
            };
            objects.AddRange(file.Parts.Select((prop,index)=>new Draft(prop.Name,Local:ActorPose(prop.Local),
                Components:new(new(prop.Mesh.ToString(),[prop.Material.ToString()]),null,null),
                Scripts:index==1 ? ["26841"] : index is >=2 and <=7 ? ["26842"] : null)));
            var block=await a.Call("scene_create_batch",new{revision=await a.Revision(),objects});
            var ids=block.GetProperty("ids");
            Require(ids.GetArrayLength()==objects.Count && ids[3].GetString()=="4","Unexpected level IDs.");
            await a.Call("studio_attach_screen",new{revision=await a.Revision(),id="1",name="Voyage"});
            var floor=await a.Call("scene_group",new{revision=await a.Revision(),name="Causeway body",members=new[]{"3"},
                body=new BodySpec("static",new("box",[3.2f,.22f,24.5f]))});
            var bodies=await a.Call("scene_set_bodies",new{revision=await a.Revision(),changes=new[]{
                new BodyAssignment("4",new("dynamic",new("sphere",Radius:.5f),Continuous:true))}});
            file.Pass("Grouped level, scripts, physics and attached HUD",new{floor,bodies});
            var placements=file.Lanterns.Select(l=>(object)new{name=l.Name,local=ActorPose(l.Local)}).ToArray();
            var placed=await AgentModel(a,"Lantern.glb","Lantern",placements);
            var roots=placed.GetProperty("roots").EnumerateArray().Select(x=>x.GetString()!).ToArray();
            var lights=file.Lanterns.Select(l=>new Draft(l.Name+" flame",Local:ActorPose(Matrix4x4.CreateTranslation(l.Position)),
                Components:new(null,null,new([5.1f,2.1f,.48f],4.8f,.12f)))).ToArray();
            await a.Call("scene_create_batch",new{revision=await a.Revision(),objects=lights});
            var grouped=await a.Call("scene_group",new{revision=await a.Revision(),name="Lanterns",members=roots});
            var undo=await a.Call("scene_undo",new{revision=await a.Revision()});
            var redo=await a.Call("scene_redo",new{revision=await a.Revision()});
            int count=redo.GetProperty("objectCount").GetInt32();
            Require(undo.GetProperty("objectCount").GetInt32()==count-1 && count==file.Parts.Count+4+file.Lanterns.Count*6,
                "Grouped operation could not be undone.");
            file.Pass("Reviewed art, material assignment, undo and redo",new{grouped,undo,redo});
            var view=await a.Call("studio_workspace",new{action="begin",width=1280,height=720});
            string token=StringOf(view,"token");
            a.Save("Preview",await a.Call("studio_workspace_frame",new{token,revision=await a.Revision()},image:"Preview"));
            await a.Call("studio_workspace",new{action="close",token});
            var saved=await a.Call("studio_save",new{revision=await a.Revision()});
            a.Save("Audit",await a.Call("studio_activity",new{limit=64}));
            file.Save("Saved",new{count,saved,hash=ProjectProof(file.Root,true),file.Kit});
            file.Pass("Reviewed and saved through the installed Studio stdio host",saved);
            return 0;
        }
        catch(Exception e)
        {
            File.WriteAllText(file.At("Failure.txt"),e.ToString());
            throw;
        }
    }
}
