using Cosmic.Studio;
using Cosmic.Tools;
using Cosmic.TestAssets;
using System.IO;
using System.Numerics;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task IndexedCharacter(string root)
    {
        Require(!Path.Exists(root),"Choose a fresh character streaming folder");
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(5));
        var cancel=limit.Token;
        string file=CharacterFixture.Write(Path.Combine(root,"Model"),true);
        var request=CharacterImport.Parse(file,["--size","32","--scenery"]);
        var imported=await GameWorkspace.FromCharacter(Path.Combine(root,"Harbor"),"Regatta",request,cancel);
        var game=imported.Workspace;
        string assets=Path.GetDirectoryName(game.Scene)!;
        string levels=Directory.CreateDirectory(Path.Combine(assets,"Levels")).FullName;
        File.WriteAllText(Path.Combine(game.Scripts,"Race.cs"),"""
            using Cosmic;
            [assembly: SaveOnExit(0)]
            [Script(47102)]
            public sealed class Challenger : AnimatedBehaviour
            {
                public override void OnStart(ScriptContext item)
                {
                    if (item.Animation.Character?.Clips.Count!=3) throw new InvalidOperationException("Lost the rig");
                    if (!item.IsRestoring) item.Animation.Play(2,true,30);
                }
            }
            [Script(47103)]
            public sealed class Race : Behaviour
            {
                public override void FixedUpdate(ScriptContext item)
                {
                    var levels=item.Levels;
                    if (item.GameTick==2 && !levels.TryPrepare(1) ||
                        item.GameTick==4 && !levels.TryEnter(1) ||
                        item.GameTick==10 && !levels.TryPrepare(2) ||
                        item.GameTick==16 && !levels.TryEnter(2) ||
                        item.GameTick==24 && !levels.TryEnter(0))
                        throw new InvalidOperationException("Race transition failed");
                }
            }
            """);
        // Use the ordinary Studio transactions on an actor library. The
        // new model and graph must survive a later source rig replacement.
        string accepted;
        ulong prop,material;
        var options=Options.Read(["--project",game.Root,"--profile",Path.Combine(root,"LocalProfile"),
            "--trust-project","--stdio","--allow-model-imports","--allow-material-writes"]);
        using (var session=new Session(options))
        {
            await session.Start();
            Require(session.StartupIssue==null,session.StartupIssue+" "+session.CompilerOutput);
            var project=session.Project;
            var tools=session.Tools;
            string RevisionText()=>tools.Status().Revision;
            Revision Now()=>project.State.Revision;
            Require(game.EditableLibrary && project.Character!=null && !project.Library.Packed,
                "Studio disabled character source editing");
            var import=new AssetOperations(session);
            var result=await import.Import(new ModelSelection(file,0,["Buoy"]),"Buoys",
                review=>Task.FromResult(review.Meshes==1 && review.FirstMesh>2),cancel);
            Require(result!=null && project.Library.Models==1,"The prop was not added to the actor project");
            prop=result!.Model.FirstMesh;
            var graph=new GraphLibrary(session);
            var published=await graph.Publish(new(SurfaceGraph.New("Signal"),[],null),RevisionText(),cancel);
            material=ulong.Parse(published.Document.Graph.Instances[0].Material);
            string source=Path.Combine(assets,project.SourceAt(1).Path);
            var json=System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(source))!;
            json["animations"]![1]!["name"]="Turn into wind";
            File.WriteAllText(source,json.ToJsonString());
            await import.Reload(cancel);
            accepted=project.Library.Digest;
            Require(project.Character!.Clip("Turn into wind")==1 && graph.Open(material,cancel).Origin==published.Document.Origin,
                "Source reload lost the clip name or the published material");
            var model=await tools.PlaceModel(game,RevisionText(),0,result.Model.Id,[new(Local:Matrix4x4.CreateTranslation(0,0,-1))],cancel);
            Require(project.Find(model.Instances.FirstId).Name=="Buoys","Could not place the added model after a rig update");
            project.SetScripts(Now(),imported.SceneryObjects+2,[47103]);
            project.CreateBatch(Now(),[
                new("Challenger",Local:Matrix4x4.CreateTranslation(1.48f,0,0),Scripts:[47102],ImportedMesh:1),
                new("Rest",Local:Matrix4x4.CreateTranslation(-1.48f,0,0),ImportedMesh:1)]);
            project.SaveNew(Now(),Path.Combine(levels,"1.scene.json"));
            using var blank=project.PrepareScene(Now(),"""{"cosmicScene":1,"lastId":"0","objects":[]}"""u8);
            project.CommitScene(blank);
            project.CreateBatch(Now(),[new("Camera",Camera:new(1.05f),Scripts:[47103])]);
            using (var start=File.Create(game.Scene)) project.WriteAuthored(Now(),start);
            project.CreateBatch(Now(),[new("Scenery",ImportedMesh:2),new("Marker",Mesh:new(prop,[material]))]);
            project.SaveNew(Now(),Path.Combine(levels,"2.scene.json"));
        }
        using (var reopened=Project.OpenCharacter(game.Id,game.Scene,game.Assets,game.Motion))
            Require(reopened.Library.Digest==accepted && reopened.ModelAt(0).Name=="Buoys" &&
                reopened.Character!.Clip("Turn into wind")==1,"Cold reopen lost the actor, prop or material state");
        File.WriteAllText(Path.Combine(assets,"Game.levels.json"),"""
            {"cosmicLevels":1,"levels":[{"id":1,"name":"Race"},{"id":2,"name":"Dock"}]}
            """);
        var normal=await GameWorkspace.ExportSaved(game.Root,Path.Combine(root,"Full"),cancel);
        static uint PublishedSlots(ExportedGame export)
        {
            using var manifest=System.Text.Json.JsonDocument.Parse(File.ReadAllBytes(Path.Combine(export.Directory,"Game.cosmicbuild")));
            return manifest.RootElement.GetProperty("animation").GetProperty("slots").GetUInt32();
        }
        Require(PublishedSlots(normal)==3,"The exporter did not reserve the peak number of simultaneous actors");
        Directory.CreateDirectory(Path.Combine(game.Root,"ProjectSettings"));
        async Task<string> Export(string name,uint preload)
        {
            File.WriteAllText(Path.Combine(game.Root,GameWorkspace.WindowsFile),$$"""
                {"format":1,"default":"Race","profiles":[{"name":"Race","requireSaved":false,
                 "requireAudio":false,"minimumLevels":0,"maximumMiB":0,
                 "streaming":{"assetMiB":2,"uploadMiB":2,"gpuMiB":1024,"preloadMiB":{{preload}} } }]}
                """);
            var result=await GameWorkspace.ExportSaved(game.Root,Path.Combine(root,name),cancel);
            Require(PublishedSlots(result)==3 && result.Verification.Contains("Verified indexed assets levels=3") &&
                result.Verification.Contains("preload="+(preload==0?0:1)),"Indexed character verification failed");
            return result.Directory;
        }
        string streamed=await Export("Indexed",0);
        string warm=await Export("Preloaded",2);
        string[] controls=["--verify","--diagnostics","--validation","--size","320x180",
            "--raster","--pipeline-cache",Path.Combine(root,"Pipeline")];
        async Task<SaveSnapshot> Visit(string directory,string stage,string slot,int frames,bool image=false)
        {
            string saves=Directory.CreateDirectory(Path.Combine(root,slot)).FullName;
            string[] shot=image ? ["--capture",Path.Combine(root,stage+".png")] : [];
            var log=await RunCourse(directory,root,cancel,stage,true,[..controls,"--frames",frames.ToString(),
                "--checkpoint-directory",saves,"--use-save-profile",..shot]);
            Require(log.Contains("Validation errors: 0") && log.Contains("Managed fixed callback bytes=0"),
                "Validation, replay or allocation failure in "+stage);
            if (stage=="Tour")
            {
                var usage=log.Split('\n').Where(x=>x.StartsWith("Level assets ",StringComparison.Ordinal)).ToArray();
                Require(usage.Length==4 && usage.Select(x=>x.Contains(" selected=0 resident=0 "))
                    .SequenceEqual([true,false,false,true]),"The indexed actor remained resident in the menu. "+log);
            }
            return new GameSaveSlot(saves,game.Id,0).Read().Snapshot!;
        }
        var baseline=await Visit(normal.Directory,"Baseline","Original",2,true);
        var split=await Visit(streamed,"OnDemand","Split",2,true);
        var loaded=await Visit(warm,"Warm","Preload",2,true);
        Require(baseline.LevelId==1 && baseline.Tick==8 && baseline.Count>=3 &&
            baseline.ExportArchive().SequenceEqual(split.ExportArchive()) &&
            baseline.ExportArchive().SequenceEqual(loaded.ExportArchive()),"Animation clocks diverged");
        var reference=File.ReadAllBytes(Path.Combine(root,"Baseline.png"));
        foreach (string output in new[]{"OnDemand","Warm"})
            Require(reference.SequenceEqual(File.ReadAllBytes(Path.Combine(root,output+".png"))),
                "Indexed character rendering differs from the original in "+output);
        var tour=await Visit(streamed,"Tour","Tour",7);
        var restored=await Visit(streamed,"Resume","Split",5);
        Require(tour.LevelId==0 && tour.Tick==28 && tour.ExportArchive().SequenceEqual(restored.ExportArchive()),
            "The resumed character game did not return to the menu");
        // A single-stage game can infer slots from the compiled controllers.
        // Before compilation the editor only knows that a pose is necessary.
        var single=(await GameWorkspace.FromCharacter(Path.Combine(root,"Duet"),"Duet",
            CharacterImport.Parse(file,["--size","32","--scenery"]),cancel)).Workspace;
        Directory.CreateDirectory(Path.Combine(single.Root,"ProjectSettings"));
        File.Copy(Path.Combine(game.Root,GameWorkspace.WindowsFile),Path.Combine(single.Root,GameWorkspace.WindowsFile));
        ulong minimum;
        using (var project=Project.OpenCharacter(single.Id,single.Scene,single.Assets,single.Motion))
        {
            project.CreateBatch(project.State.Revision,[
                new("Partner",Local:Matrix4x4.CreateTranslation(1.48f,0,0),Scripts:[47001],ImportedMesh:1),
                new("Audience",Local:Matrix4x4.CreateTranslation(-1.48f,0,0),ImportedMesh:1)]);
            using (var target=File.Create(single.Scene)) project.WriteAuthored(project.State.Revision,target);
            var tools=new SceneTools(project,null,null,project.Actions,null);
            string revision=tools.Status().Revision;
            var estimate=single.PlanBuild(tools,revision,tools.ExportLevels(revision),true,cancel).Estimate!;
            Require(estimate.UploadIsLowerBound,"Automatic pose count was reported as exact before compilation");
            minimum=estimate.UploadBytes;
        }
        var automatic=await GameWorkspace.ExportSaved(single.Root,Path.Combine(root,"Inferred"),cancel);
        string amount=automatic.Verification.Split("maxUpload=")[1].Split(' ')[0];
        Require(PublishedSlots(automatic)==3 && ulong.Parse(amount)>minimum,
            "Verification did not account for the two actors and the rest pose");
        await RunCourse(automatic.Directory,root,cancel,"InferredRun",true,
            [..controls,"--frames","2","--no-checkpoints"]);
        // Recreate a packed-only authoring project using the published
        // character pair. Review and convert it through Studio's start flow.
        string legacy=Path.Combine(root,"Legacy Duet"),destination=Path.Combine(root,"Recovered Duet");
        foreach (string folder in new[]{"API","Assets","Scripts","Scenes"})
            Directory.CreateDirectory(Path.Combine(legacy,folder));
        foreach (string relative in new[]{"Game.csproj","API/Cosmic.dll","Assets/Game.scene.json","Scripts/Performance.cs"})
            File.Copy(Path.Combine(single.Root,relative),Path.Combine(legacy,relative));
        foreach (string relative in new[]{"Assets/Game.cpack","Assets/Game.crig"})
            File.Copy(Path.Combine(automatic.Directory,relative),Path.Combine(legacy,relative));
        File.WriteAllText(Path.Combine(legacy,"Game.cosmicproject"),
            File.ReadAllText(single.Manifest).Replace("\"characterLibrary\"","\"character\""));
        var report=ProjectHealth.Read(legacy,Path.Combine(root,"LocalProfile"),cancel);
        Require(report.Content=="character","The packed project did not offer source recovery");
        Decline(()=>ProjectStart.PrepareEditable(report,destination,file,"-1",cancel));
        Decline(()=>ProjectStart.PrepareEditable(report,destination,"","",cancel));
        var review=ProjectStart.PrepareEditable(report,destination,file,"",cancel);
        var recovered=GameWorkspace.Open(await review.Publish(cancel));
        var health=ProjectHealth.Read(recovered.Root,Path.Combine(root,"LocalProfile"),cancel);
        Require(health.Ready && health.Content=="characterLibrary","Recovered project cannot open. "+
            string.Join(" ",health.Findings.Select(issue=>issue.Detail)));
        using (var project=Project.OpenCharacter(recovered.Id,recovered.Scene,recovered.Assets,recovered.Motion))
            Require(recovered.EditableLibrary && recovered.Id==single.Id && project.State.Count==7 &&
                project.Character!.Clips.Count==3 && project.EstimateCharacter(project.State.Revision,0,[47001]).Slots==3,
                "Studio lost the scenery, actor bindings or poses when recovering an editable copy");
        await CharacterComposition(Path.Combine(root,"Composition"),cancel);
        Console.WriteLine("Indexed and preloaded character scenes matched the full pack, including pixels, checkpoint cursors and Studio source recovery.");
    }
}
