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
        Console.WriteLine("Streamed course matched uninterrupted play after an entry save, direct resume and return.");
    }
}
