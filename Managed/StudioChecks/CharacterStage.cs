using Cosmic.Tools;
using System.IO;
using System.Numerics;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Enter at tick 96. Two independent clocks and a rest instance occupy
    // all three slots. At 132, return to a single animated instance.
    private static void ConfigureStage(GameWorkspace game)
    {
        string assets=Path.GetDirectoryName(game.Scene)!;
        string folder=Directory.CreateDirectory(Path.Combine(assets,"Levels")).FullName;
        File.WriteAllText(Path.Combine(game.Scripts,"Stage.cs"),"""
            using Cosmic;
            [assembly: SaveOnExit(0)]

            [Script(47002)]
            public sealed class Partner : AnimatedBehaviour
            {
                public override void OnStart(ScriptContext item)
                {
                    if (item.Animation.Character?.Clips.Count!=3) throw new InvalidOperationException("Missing clips");
                    if (!item.IsRestoring) item.Animation.Play(2,true,30);
                }
            }

            [Script(47003)]
            public sealed class Stage : Behaviour
            {
                public override void FixedUpdate(ScriptContext item)
                {
                    if (item.GameTick==2 && !item.Levels.TryPrepare(1) ||
                        item.GameTick==96 && !item.Levels.TryEnter(1) ||
                        item.GameTick==132 && !item.Levels.TryEnter(0))
                        throw new InvalidOperationException("Stage transfer failed");
                }
            }
            """);
        using (var project=Project.OpenCharacter(game.Id,game.Scene,game.Assets,game.Motion,poseSlots:3))
        {
            project.SetScripts(project.State.Revision,2,[47003]);
            using (var start=File.Create(game.Scene)) project.WriteAuthored(project.State.Revision,start);
            ulong mesh=project.Character!.Mesh;
            project.CreateBatch(project.State.Revision,[
                new NewObject("Partner",Local:Matrix4x4.CreateTranslation(1.48f,0,0),Scripts:[47002],ImportedMesh:mesh),
                new NewObject("Silent",Local:Matrix4x4.CreateTranslation(-1.48f,0,0),ImportedMesh:mesh)]);
            project.SaveNew(project.State.Revision,Path.Combine(folder,"1.scene.json"));
        }
        File.WriteAllText(Path.Combine(assets,"Game.levels.json"),
            """{"cosmicLevels":1,"levels":[{"id":1,"name":"Ensemble"}]}""");
    }

    private static async Task StageRestores(string build,string output,string cache,StageChecks stages,
                                            CancellationToken cancel)
    {
        var id=JsonSerializer.Deserialize<JsonElement>(File.ReadAllBytes(Path.Combine(build,"Game.cosmicbuild")))
            .GetProperty("id").GetGuid();
        string split=Directory.CreateDirectory(Path.Combine(output,"Split")).FullName;
        string whole=Directory.CreateDirectory(Path.Combine(output,"Whole")).FullName;
        async Task<SaveSnapshot> Visit(string name,string saves,string frames,ulong generation,uint level,
                                       ulong tick,string digest)
        {
            string[] input=generation==1 ? ["--input",Path.Combine(output,"Input112.json")] : [];
            string log=await RunCourse(build,output,cancel,name,true,["--verify","--validation","--diagnostics",
                "--size","480x270","--raster","--pipeline-cache",cache,
                "--checkpoint-directory",saves,"--use-save-profile","--capture",Path.Combine(output,name+".png"),
                "--frames",frames,..input]);
            Require(log.Contains("Validation errors: 0") && log.Contains("Managed fixed callback bytes=0") &&
                log.Contains("droppedTicks=0") && log.Contains("world="+digest) &&
                (generation==2 || log.Contains("Game level id=1 tick=96 result=Entered")) &&
                (level==1 || log.Contains($"Game level id=0 tick={(generation==2 ? 20 : 132)} result=Entered")),
                "Incorrect animation route. "+log);
            var result=new GameSaveSlot(saves,id,0).Read();
            Require(result.Revision.Latest==generation && !result.Revision.Recovered &&
                result.Snapshot is { } snapshot && snapshot.LevelId==level && snapshot.Tick==tick &&
                snapshot.Count==(level==1 ? 3 : 2),"Missing animated character records after "+name);
            return result.Snapshot!;
        }

        // Check a transition with two active scripts and a third rest instance.
        // Save partway through the blend and compare records before the return.
        var start=await Visit("Ensemble",split,"28",1,1,112,stages.Duet);
        var resumed=await Visit("Continued",split,"2",2,1,120,stages.Held);
        var control=await Visit("SameTime",whole,"30",1,1,120,stages.Continuous);
        Compare(resumed,control);
        Require(start.Tick==112 && resumed.Tick==120,"A restored clock restarted at zero");
        string across=Directory.CreateDirectory(Path.Combine(output,"Across")).FullName;
        string all=Directory.CreateDirectory(Path.Combine(output,"All")).FullName;
        Compare(start,await Visit("Held",across,"28",1,1,112,stages.Duet));
        var home=await Visit("Home",across,"8",2,0,144,stages.Back);
        var reference=await Visit("Continuous",all,"36",1,0,144,stages.StartAgain);
        Compare(home,reference);
        Require(File.ReadAllBytes(Path.Combine(output,"Home.png")).AsSpan().SequenceEqual(
                File.ReadAllBytes(Path.Combine(output,"Continuous.png"))),
            "The rendered scene did not settle to the same image on return");
        static void Compare(SaveSnapshot a,SaveSnapshot b)
        {
            Require(a.Count==b.Count && a.GameId==b.GameId && a.Tick==b.Tick,"Mismatched stage snapshots");
            for (int i=0;i<a.Count;++i)
                Require(a[i].Key==b[i].Key && a[i].Version==b[i].Version && a[i].Payload.SequenceEqual(b[i].Payload),
                    "A saved animation clock changed after a restart");
        }
        Console.WriteLine("Animation stages matched independent controls, mid-fade resume and return home");
    }
}
