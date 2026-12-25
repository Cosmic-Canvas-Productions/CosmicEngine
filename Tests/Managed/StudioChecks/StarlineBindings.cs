using Cosmic.Tools;
using System.IO;
using System.Numerics;
using System.Reflection;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Use the actual game scripts with a different rig, clip order, number
    // of pickups, sound catalog, object order and arrival schedule.
    private static async Task StarlineBindings(string repository,string output)
    {
        Require(!Path.Exists(output),"Choose a fresh Starline test folder");
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(3));
        var cancel=limit.Token;
        var game=await NewCharacter(output,cancel);
        string source=Path.Combine(repository,"Samples","Starline","Scripts");
        foreach (var file in Directory.EnumerateFiles(source,"*.cs"))
            File.Copy(file,Path.Combine(game.Scripts,Path.GetFileName(file)),true);
        string compiler=Directory.CreateDirectory(Path.Combine(output,"Scripts")).FullName;
        var scripts=await ProjectCompiler.Run(game,Path.GetRelativePath(game.Root,compiler),cancel);
        Require(scripts.ExitCode==0,scripts.Output);
        var assembly=Assembly.LoadFrom(Path.Combine(compiler,"Game.dll"));
        Project Open(string scene)=>Project.OpenCharacter(game.Id,scene,game.Assets,game.Motion,assembly,true);
        string path=Path.Combine(output,"Retargeted.scene.json");
        using (var project=Open(game.Scene))
        {
            Revision Now()=>project.State.Revision;
            using var blank=project.PrepareScene(Now(),"""{"cosmicScene":1,"lastId":"0","objects":[]}"""u8);
            project.CommitScene(blank);
            project.CreateBatch(Now(),[
                new("Camera",Camera:new(1.05f),Scripts:[47002]),
                new("Moved star",Local:Matrix4x4.CreateTranslation(0,1.03f,-2),Scripts:[47002]),
                new("Independent gate",Local:Matrix4x4.CreateTranslation(0,0,-4),Scripts:[47002]),
                new("First star",Local:Matrix4x4.CreateTranslation(0,1.03f,-1),Scripts:[47002]),
                new("Follower",Scripts:[47002]),
                new("Replacement",ImportedMesh:project.Character!.Mesh,Scripts:[47001])]);
            void Bind(ulong owner,int part,int slot=0)=>project.SetScriptFields(Now(),owner,47002,
                [new(47002,1,part),new(47002,2,slot)]);
            Bind(1,1);
            Bind(2,4,61);
            Bind(3,7,61);
            Bind(4,4,63);
            Bind(5,3);
            project.SetScriptFields(Now(),6,47001,[
                new(47001,101,"Reach"),new(47001,102,"Turn"),new(47001,103,"Drift Ω"),
                new(47001,104,""),new(47001,105,2),new(47001,106,""),new(47001,107,"")]);
            project.SaveNew(Now(),path);
        }
        using var run=Open(path);
        using var copy=Open(path);
        run.Play(run.State.Revision);
        Require(run.TryReadAnimation(run.State.Revision,6,out var runner) && runner.Animation.To.Clip==2,
            "The replacement controller assumed clip zero");
        run.Advance(run.State.Revision,1,default,run.Actions.Sample(taps:["Launch"]));
        run.Advance(run.State.Revision,240);
        Require(run.TryReadAnimation(run.State.Revision,6,out runner) && runner.Animation.To.Clip==1,
            "The run state ignored the configured clip");
        int Read(int id)=>run.Observe(run.State.Revision,6,47001)[id-1].Integer;
        run.Advance(run.State.Revision,30);
        Require(Read(3)==1 && Read(13)==1 && run.Find(5).World.Translation.Z==-1,
            "The first star or a follower read stale driver state");
        run.Advance(run.State.Revision,30);
        Require(Read(3)==2 && Read(4)==0 && Read(5)==220,"Moved star retained its previous position");
        run.Advance(run.State.Revision,60);
        Require(Read(4)==1 && Read(6)==0,"The gate incorrectly moved with its pickup");
        var save=run.CaptureState(run.State.Revision);
        copy.Play(copy.State.Revision,save);
        run.Advance(run.State.Revision,120);
        copy.Advance(copy.State.Revision,120);
        Require(run.WorldDigest(run.State.Revision)==copy.WorldDigest(copy.State.Revision) &&
            run.ScriptAllocatedBytes==0 && copy.ScriptAllocatedBytes==0,"Retargeted route diverged or allocated");
        Console.WriteLine("Starline passed replacement clips, reordered owners, independent gates, moved pickups and resume");
    }
}
