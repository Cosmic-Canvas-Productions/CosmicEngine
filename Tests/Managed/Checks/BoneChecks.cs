using Cosmic;
using Cosmic.TestAssets;
using System.Diagnostics;
using System.Numerics;
using static Checks.Program;

namespace Checks;

[Script(8094)]
public sealed class Retarget : AnimatedBehaviour
{
    public override void OnStart(ScriptContext item)
    {
        var control=item.Animation;
        var character=control.Character!;
        Check(character.Bones.Count==3 && character.Bones[1].IsJoint && character.Bones[1].Parent==0 &&
              character.Bones[0].Parent==-1 && !character.Bones[2].IsJoint,"Incorrect bone hierarchy");
        control.ReservePose(2);
        if (!item.IsRestoring) control.Play(character.Clip("Drift Ω"));
        var pose=control.Bone(1);
        Check(pose.Components!=null,"Missing joint components");
        try { control.SetBone(1,default); throw new Exception("Invalid bone transform accepted"); }
        catch (ArgumentException) { }
        Check(pose==control.Bone(1),"Rejected edit changed bone pose");
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var control=item.Animation;
        switch (item.GameTick)
        {
            case 1: control.CrossFade(1,12); break;
            case 4:
            case 6:
                var before=control.Bone(1);
                control.CrossFade(item.GameTick==4 ? 2 : 0,10,false,11);
                Check(control.Current.FrozenFrom && control.Bone(1)==before,"Mid-transition pose popped");
                break;
            case 7: control.Pause(); break;
            case 9: control.Resume(); break;
            case 10: control.FadeOut(7); break;
        }
        if (item.GameTick is >=2 and <=12)
        {
            var parent=control.Bone(0).Components!.Value;
            control.SetBone(0,parent with { Translation=new(7,4,3) });
            var tip=control.Bone(1).Components!.Value;
            control.SetBone(1,tip with { Translation=new(0,2,0) });
            Check(control.Bone(1).Model.Translation==new Vector3(7,6,3),"Parent and child edits did not compose");
        }
        if (item.GameTick==13)
        {
            control.ClearBone(0);
            Check(control.Bone(1).Local.Translation.Y==2,"Clearing a parent also cleared its child");
            control.ClearBones();
            Check(control.Bone(1).Local.Translation.Y==1,"Clearing edits failed");
        }
    }
}

[Script(8095)]
public sealed class FollowJoint : Behaviour,IAfterFixedUpdate
{
    [Expose(1)] public ObjectReference Actor;
    public override void OnStart(ScriptContext item)
    {
        if (item.GameTick!=0) AfterFixedUpdate(item);
    }

    public void AfterFixedUpdate(ScriptContext item)
    {
        item.Local=item.BoneOf(Actor,1).Socket(Matrix4x4.CreateTranslation(0,0,.25f));
    }
}

[Script(8096,PoolSize=4)]
public sealed class EnsemblePool : Behaviour { }

internal static partial class AnimationChecks
{
    private static async Task CharacterAssembly(string root,ProcessStartInfo launch)
    {
        string input=CharacterFixture.Ensemble(Path.Combine(root,"Cast assets"));
        string home=Path.Combine(root,"Cast");
        var args=launch.ArgumentList;
        args[args.IndexOf("--create-project")+1]=home;
        args[args.IndexOf("--character")+1]=input;
        args[args.IndexOf("--pose-slots")+1]="2";
        args.Add("--mesh-id");
        args.Add("130");
        using (var child=Process.Start(launch)!)
        {
            string log=await child.StandardOutput.ReadToEndAsync();
            await child.WaitForExitAsync();
            Check(child.ExitCode==0,"Ensemble creation failed. "+log);
        }
        string assets=Path.Combine(home,"Assets");
        Project Open(string scene,uint capacity=3)=>Project.OpenCharacter(Game,scene,Path.Combine(assets,"Game.library.json"),
            null,typeof(EnsemblePool).Assembly,true,poseSlots:capacity);
        using var project=Open(Path.Combine(assets,"Game.scene.json"));
        var character=project.Character!;
        Check(character.Parts.Count==4 && character.Mesh==130 && character.Animates(133) && !character.Animates(134) &&
              character.Bones[character.Bone("Sword")].Parent==character.Bone("Hand") &&
              character.Clip("Claw wave")==3,"Missing independent rigs or socket hierarchy");
        Check(project.Find(4).Name=="Body" && project.Find(5).Parent==4 && project.Find(5).Name=="Jacket" &&
              project.Find(6).Name=="Second body" && project.Find(6).Parent==0 && project.Find(7).Parent==4 &&
              project.Find(7).Name=="Sword" && project.Find(8).Camera!=null,"Wrong imported actor hierarchy");
        Check(project.Bounds(project.State.Revision,6).Minimum.X>20 &&
              project.Bounds(project.State.Revision,7).Minimum.Z==.5f,"Selection bounds used a different actor");
        var library=project.Library;
        Check(!library.Packed && library.Files==3,"Editable character dependencies were not retained");
        string model=Path.Combine(assets,project.SourceAt(1).Path);
        var source=System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(model))!;
        var revision=project.State.Revision;
        File.WriteAllText(model,"{}");
        Reject(()=>project.ReloadAssets(revision));
        Check(project.State.Revision==revision && project.Character==character &&
              project.Library.Digest==library.Digest && project.Bounds(revision,7).Minimum.Z==.5f,
              "Rejected reimport changed the rig, mesh binding or selection bounds");
        source["animations"]![3]!["name"]="Claw curl";
        source["nodes"]![10]!["translation"]![2]=.75f;
        File.WriteAllText(model,source.ToJsonString());
        await project.ReloadAssetsAsync(revision);
        Check(project.Character!.Clip("Claw curl")==3 && project.Library.Digest!=library.Digest &&
              character.Clip("Claw wave")==3 && project.Bounds(project.State.Revision,7).Minimum.Z==.75f,
              "Reload did not replace clip and attachment metadata atomically");
        project.SetScripts(project.State.Revision,4,[8082]);
        project.SetScripts(project.State.Revision,6,[8082]);
        var two=project.EstimateCharacter(project.State.Revision);
        var six=project.EstimateCharacter(project.State.Revision,6);
        Check(two.Controllers==2 && two.MinimumSlots==2 && two.SolverBytes==character.SolverBytes*2 &&
              six.UploadBytes>two.UploadBytes && six.SolverBytes==two.SolverBytes*3 &&
              six.RemappedJoints==two.RemappedJoints*3 && six.RemappedJoints!=0,"Broken ensemble capacity estimate");
        string saved=Path.Combine(root,"Ensemble.scene.json");
        project.SaveNew(project.State.Revision,saved);
        using var copy=Open(saved);
        Check(copy.Character!.Clip("Claw curl")==3 && copy.Library.Digest==project.Library.Digest &&
              copy.Bounds(copy.State.Revision,7).Minimum.Z==.75f,"Cold actor reload disagreed with the editor");
        copy.Play(copy.State.Revision);
        copy.Advance(copy.State.Revision,12);
        Check(copy.AnimationCount==2 && copy.TryReadAnimation(copy.State.Revision,4,out var body) &&
              copy.TryReadAnimation(copy.State.Revision,6,out var companion) && body.Animation!=companion.Animation,
              "Independent actor clocks did not survive reopening");
        project.CreateBatch(project.State.Revision,[new("Pool",Scripts:[8096]),
            new("Branch",ParentIndex:0),new("Body",ParentIndex:1,ImportedMesh:130,Scripts:[8082]),
            new("Coat",ParentIndex:2,ImportedMesh:131)]);
        Check(project.EstimateCharacter(project.State.Revision).MinimumSlots==6,"Pool descendants omitted from estimate");
        var before=project.State;
        Reject(()=>project.Play(before.Revision),"pooled branches");
        Check(project.State==before,"Rejected pooled actors replaced the edit session");
        string pooled=Path.Combine(root,"Pool.scene.json");
        project.SaveNew(project.State.Revision,pooled);
        var live=copy.State.Revision;
        ulong digest=copy.WorldDigest(live);
        Reject(()=>copy.PrepareLevel(live,File.ReadAllBytes(pooled)).Dispose(),"reserved character slots");
        Check(copy.State.Revision==live && copy.WorldDigest(live)==digest,"A rejected pooled level replaced the world");
        copy.Stop(copy.State.Revision);
        Console.WriteLine("Ensemble passed two skeletons, a jacket, a mounted prop, arbitrary IDs and pooled branch capacity");
    }

    private static void PoseChecks(Project game)
    {
        var rig=game.Character!;
        game.SetScripts(game.State.Revision,1,[8094]);
        game.CreateBatch(game.State.Revision,[
            new NewObject("Attached",Parent:1,Scripts:[8095]),
            new NewObject("Second",Scripts:[8082],ImportedMesh:rig.Mesh),
            new NewObject("Independent",ParentIndex:1,Scripts:[8095])]);
        game.SetScriptFields(game.State.Revision,3,8095,[ScriptField.Reference(8095,1,1)]);
        game.SetScriptFields(game.State.Revision,5,8095,[ScriptField.Reference(8095,1,4)]);
        game.Play(game.State.Revision);
        const int steps=21;
        var saves=new SaveSnapshot[steps];
        var hashes=new ulong[steps];
        for (int tick=0;tick<steps;++tick)
        {
            if (tick!=0) game.Advance(game.State.Revision,1);
            var stamp=game.State.Revision;
            if (tick is >=2 and <=12)
                Check(game.Find(3).World.Translation==new Vector3(7,6,3.25f) && game.Find(5).World.Translation.X==16,
                      "Socket followed the wrong instance");
            Check(game.TryReadAnimation(stamp,1,out var actor) && actor.Animation.FrozenFrom==(tick is >=4 and <17),
                  "Interrupted fade state");
            saves[tick]=game.CaptureState(stamp);
            hashes[tick]=game.WorldDigest(stamp);
        }
        Check(game.ScriptAllocatedBytes==0,"Bone playback allocated after reservation");
        game.Stop(game.State.Revision);
        for (int begin=0;begin<steps;++begin)
        {
            game.Play(game.State.Revision,saves[begin]);
            for (int i=begin;i<steps;++i)
            {
                if (i!=begin) game.Advance(game.State.Revision,1);
                var stamp=game.State.Revision;
                Check(game.WorldDigest(stamp)==hashes[i],$"Saved pose or independent playback changed at {begin} -> {i}");
                Match(saves[i],game.CaptureState(stamp));
            }
            game.Stop(game.State.Revision);
        }
    }
}
