using Cosmic.Studio;
using Cosmic.Tools;
using System.Reflection;
using System.Globalization;
using System.IO;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static void CourseVariant(string file,byte[] original,bool night)
    {
        JsonNode scene=JsonNode.Parse(original)!;
        // Moving clouds expose a reset render clock even when all saved
        // transforms and the local tick of the returning level match.
        scene["cosmicScene"]=5;
        scene["environment"]=new JsonObject
        {
            ["skyModel"]="atmosphere",["cloudCoverage"]=.57f,["windX"]=100,["windZ"]=-80
        };
        var objects=scene["objects"]!.AsArray();
        int replaced=0;
        foreach (var item in objects)
        {
            if (item?["mesh"]?["materials"] is not JsonArray list) continue;
            for (int i=0;i<list.Count;++i)
            {
                if (list[i]!.GetValue<string>()!=(night ? "1" : "2")) continue;
                list[i]=night ? "2" : "1";
                ++replaced;
            }
        }
        Require(replaced>0,"Expected two painted surfaces on the imported course");
        if (night)
        {
            var camera=objects.Single(n=>n?["camera"]!=null)!;
            var id=checked(ulong.Parse(scene["lastId"]!.GetValue<string>(),CultureInfo.InvariantCulture)+1);
            scene["lastId"]=id.ToString(CultureInfo.InvariantCulture);
            camera["id"]=id.ToString(CultureInfo.InvariantCulture);
        }
        File.WriteAllText(file,scene.ToJsonString());
    }

    // A package can fit before the first frame's targets are known.
    // Size this check from the local adapter, including its alignment.
    private static async Task CheckPreloadBudget(string build,string output,string cache,string split,
                                                  string camera,CancellationToken cancel)
    {
        string root=CopyCourse(build,Path.Combine(output,"Budget"));
        string manifest=Path.Combine(root,"Game.cosmicbuild");
        var data=JsonNode.Parse(File.ReadAllBytes(manifest))!;
        var limits=data["streaming"]!;
        var estimate=JsonNode.Parse(File.ReadAllBytes(Path.Combine(output,"Estimate.json")))!;
        long together=(estimate["togetherBytes"]!.GetValue<long>()+1048575)>>20;
        limits["uploadMiB"]=together;
        limits["preloadMiB"]=together;
        File.WriteAllText(manifest,data.ToJsonString());
        string[] controls=["--verify","--validation","--diagnostics","--raster","--size","480x270",
            "--pipeline-cache",cache];
        string full=await RunCourse(root,output,cancel,"Warm",true,[..controls,"--frames","60","--no-checkpoints",
            "--capture",Path.Combine(output,"Warm.png")]);
        static string Assets(string log)=>log.Split('\n',StringSplitOptions.TrimEntries)
            .Single(s=>s.StartsWith("Level assets ",StringComparison.Ordinal));
        var visits=full.Split('\n',StringSplitOptions.TrimEntries)
            .Where(s=>s.StartsWith("Level assets ",StringComparison.Ordinal)).ToArray();
        Require(visits.Length==3 && visits.All(v=>v.EndsWith("preload=1",StringComparison.Ordinal)) &&
            visits.Skip(1).All(v=>v.Contains(" read=0 ") && v.Contains(" upload=0 ")) &&
            full.Contains("Validation errors: 0"),"A warmed level was not resident. "+full);
        var loaded=visits[0];
        static long Resident(string line)=>long.Parse(line.Split(" resident=")[1].Split(' ')[0],CultureInfo.InvariantCulture);
        long retained=Resident(loaded);
        Require(retained>0 && retained<estimate["startBytes"]!.GetValue<long>() &&
            visits.All(v=>Resident(v)==retained),"Preloaded lights lost their geometry accounting. "+full);
        long used=long.Parse(loaded.Split(" gpu=")[1].Split(' ')[0],CultureInfo.InvariantCulture);
        limits["gpuMiB"]=(used-1)>>20;
        File.WriteAllText(manifest,data.ToJsonString());
        string image=Path.Combine(output,"Reduced.png");
        string reduced=await RunCourse(root,output,cancel,"Reduced",true,[..controls,"--frames","1","--capture",image,
            "--checkpoint-directory",split,"--checkpoint-slot","0","--resume-checkpoint"]);
        Require(reduced.Split("Initial GPU budget requires per-level loading").Length==2 &&
            Assets(reduced).EndsWith("preload=0",StringComparison.Ordinal) &&
            reduced.Contains("Validation errors: 0") && reduced.Contains("Managed fixed callback bytes=0") &&
            reduced.Split('\n',StringSplitOptions.TrimEntries).Contains(camera) &&
            File.ReadAllBytes(image).SequenceEqual(File.ReadAllBytes(Path.Combine(output,"FirstFrame.png"))),
            "Budget fallback changed the restored scene or the first frame. "+reduced);
    }

    // Exercise the real Studio publication without a character or a UI
    // animation supplying a clock. The two visits to Start have identical
    // geometry, lighting settings, camera, cut phase and local tick.
    private static void StudioWeather(GameWorkspace game,string build,string cache)
    {
        var scripts=Assembly.LoadFrom(Path.Combine(build,"Scripts","Game.dll"));
        using var project=Project.OpenEditable(game.Id,game.Scene,game.Assets,game.Cache,scripts);
        var options=new Options(game.Scene,null,game.Assets,null,false,null,null,cache,null,false,true,true);
        using var display=new Display(options);
        Revision Now()=>project.State.Revision;
        uint[] Draw()
        {
            var request=new DisplayRequest(480,270,DisplayRequest.Cut|DisplayRequest.Snapshot,8);
            var pixels=new uint[480*270];
            display.Sync(project,request);
            var frame=display.Draw(request,pixels);
            Require(frame.Stamp==Now() && frame.HasCamera!=0 && frame.Errors==0,"Invalid Studio weather frame");
            return pixels;
        }
        project.Play(Now());
        var first=Draw();
        project.Advance(Now(),60);
        Require(project.State.LevelId==1,"Weather test missed the second level");
        project.Advance(Now(),120);
        Require(project.State.LevelId==0 && Now().Tick==0 && project.State.GameTick==180,
                "Weather test missed the return to Start");
        var second=Draw();
        var checkpoint=project.CaptureState(Now());
        project.Stop(Now());
        project.Play(Now(),checkpoint);
        var restored=Draw();
        project.Stop(Now());
        Require(!first.SequenceEqual(second),"Weather restarted at a level boundary");
        Require(restored.SequenceEqual(second),"Restoring game time changed Studio weather");
        Require(first.SequenceEqual(Draw()),"Edit inherited the last Play clock");
        Console.WriteLine("Studio weather continued through two levels and matched its restored frame.");
    }

    private static async Task ResumeCourse(string root,string output,string cache,CancellationToken cancel)
    {
        Guid game=JsonSerializer.Deserialize<JsonElement>(File.ReadAllBytes(Path.Combine(root,"Game.cosmicbuild")))
            .GetProperty("id").GetGuid();
        string split=Path.Combine(output,"Split"),whole=Path.Combine(output,"Whole");
        Directory.CreateDirectory(split);
        Directory.CreateDirectory(whole);
        async Task<SaveLoad> Play(string stage,string saves,int frames,ulong generation,uint level)
        {
            string log=await RunCourse(root,output,cancel,stage,true,"--verify","--validation","--diagnostics",
                "--size","480x270","--raster","--pipeline-cache",cache,
                "--checkpoint-directory",saves,"--use-save-profile","--capture",Path.Combine(output,stage+".png"),
                "--frames",frames.ToString(CultureInfo.InvariantCulture));
            string[] assets=log.Split('\n',StringSplitOptions.TrimEntries)
                .Where(s=>s.StartsWith("Level assets ",StringComparison.Ordinal)).ToArray();
            Require(log.Contains("Validation errors: 0") && log.Contains("Managed fixed callback bytes=0") &&
                log.Contains("droppedTicks=0") && assets.Length==(saves==whole ? 3 : 2) &&
                assets[0].Contains(" installMs=0 ") && assets[0].Contains(" reused=0 ") &&
                assets.All(s=>s.EndsWith("preload=0",StringComparison.Ordinal) &&
                    !s.Contains(" read=0 ") && !s.Contains(" upload=0 ")) &&
                assets.Skip(1).All(s=>!s.Contains(" reused=0 ")) &&
                (generation==2 || log.Contains("Game level id=1 tick=60 result=Entered")) &&
                (level==1 || log.Contains($"Game level id=0 tick={frames*4-60} result=Entered")),
                $"Expected only the current level at startup and one upload per crossing in {stage}. {log}");
            var result=new GameSaveSlot(saves,game,0).Read();
            Require(result.Revision.Latest==generation && !result.Revision.Recovered &&
                result.Snapshot is { Count:2 } snapshot && snapshot.LevelId==level && snapshot.Tick==(level==1 ? 60u : 240u),
                "Incorrect checkpoint after "+stage);
            return result;
        }

        // At tick 60 the level has just changed, and OnStart already requested
        // a return. Restore that request under the minimum two-level budget.
        var entry=await Play("Entry",split,15,1,1);
        // Texture history on the first frame differs from a continuing
        // process. Check the actual camera, visibility and all matrix bits.
        async Task<string> View(string name,bool restore)
        {
            string[] profile=restore
                ? ["--checkpoint-directory",split,"--checkpoint-slot","0","--resume-checkpoint"]
                : ["--no-checkpoints"];
            string log=await RunCourse(root,output,cancel,name,true,["--verify","--validation","--diagnostics",
                "--size","480x270","--raster","--pipeline-cache",cache,
                "--capture",Path.Combine(output,name+".png"),"--frames",restore ? "1" : "16",..profile]);
            var lines=log.Split('\n',StringSplitOptions.TrimEntries);
            Require(log.Contains("Validation errors: 0") && log.Contains("Managed fixed callback bytes=0") &&
                lines.Count(l=>l.StartsWith("Level assets ",StringComparison.Ordinal))==(restore ? 1 : 2),
                "Unexpected launch or extra upload. "+log);
            return lines.Single(l=>l.StartsWith("Level view camera=",StringComparison.Ordinal));
        }
        string saved=await View("FirstFrame",true);
        await CheckPreloadBudget(root,output,cache,split,saved,cancel);
        Require(saved==await View("SameTick",false) &&
            entry.Revision==new GameSaveSlot(split,game,0).Read().Revision,
            "The restored camera, world, visibility or read-only save changed");
        var resumed=await Play("Resume",split,45,2,0);
        var baseline=await Play("Continuous",whole,60,1,0);
        for (int i=0;i<baseline.Snapshot!.Count;++i)
        {
            var a=resumed.Snapshot![i];
            var b=baseline.Snapshot[i];
            Require(a.Key==b.Key && a.Version==b.Version && a.Payload.SequenceEqual(b.Payload),
                "An immediate return changed saved data");
        }
        byte[] Frame(string name)=>SHA256.HashData(File.ReadAllBytes(Path.Combine(output,name+".png")));
        Require(Frame("Resume").SequenceEqual(Frame("Continuous")),"The camera or scene changed after resume");
        Require(Frame("Warm").SequenceEqual(Frame("Continuous")),"Preloading changed the emissive course");
        Console.WriteLine("Streamed course matched uninterrupted play after an entry save, direct resume and return.");
    }
}
