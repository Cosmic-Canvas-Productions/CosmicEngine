using System.Numerics;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;
using Cosmic.Studio;
using Cosmic.Studio.Motion;
using Cosmic.TestAssets;
using Cosmic.Tools;

namespace Cosmic.OrbitChecks;

[Script(44130)]
public sealed class JoinedPoseProbe : AnimatedBehaviour
{
    public override void OnStart(ScriptContext item)
    {
        if (item.IsRestoring) return;
        var control=item.Animation;
        var sources=control.Character!.Sources;
        int offset=(int)item.World.Translation.X;
        control.ReservePose(2);
        control.Play(sources[0].FirstClip,false,(ulong)(offset+16));
        control.CrossFade(sources[1].FirstClip,12,false,(ulong)(offset+9));
        // Insert in reverse order. Both ranges must survive independently
        // even while an animation is driving other bones in the same model.
        for (int i=1;i>=0;--i)
        {
            int node=sources[i].FirstNode+1;
            var tip=control.Bone(node).Components!.Value;
            control.SetBone(node,tip with { Translation=new(0,offset+i+3,0) });
        }
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var control=item.Animation;
        var sources=control.Character!.Sources;
        if (item.GameTick==2) control.CrossFade(sources[0].FirstClip+1,12);
        if (item.GameTick==4) control.FadeOut(12);
        if (item.GameTick==7) control.CrossFade(sources[1].FirstClip+1,10);
        if (item.GameTick==10) control.ClearBones();
        if (item.GameTick>=10) return;
        for (int i=0;i<2;++i)
            if (control.Bone(sources[i].FirstNode+1).Components!.Value.Translation.Y!=item.World.Translation.X+i+3)
                throw new InvalidOperationException("The saved edits moved to a different source or actor.");
    }
}

internal static partial class Checks
{
    // All actors deliberately reuse the same skeleton, clip names and node
    // numbers. An ordinary reimport can move both clip ranges and node ranges.
    private static int PoseLifetime(string output)
    {
        if (Path.Exists(output)) throw new IOException("Choose a new test directory.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        var game=GameStarter.Find("empty").Create(At("Project"),"Independent actions",default).GetAwaiter().GetResult();
        using var scripts=new ScriptSource(game.AssemblyPath,deferred:true);
        using var p=scripts.Open(game.Scene,null,game.Assets,game.Id,game.Cache);
        var tools=new SceneTools(p,game.Saves,null,p.Actions,null,scripts);
        string Stamp()=>tools.Status().Revision;
        CharacterInfo Rig()=>p.Character ?? throw new InvalidDataException("Animation directory disappeared.");
        (string File,ulong Mesh) Import(string name)
        {
            var path=CharacterFixture.Write(At(name));
            uint index=p.Library.Models;
            using var draft=game.PrepareModel(tools,Stamp(),name,new(path,0)).GetAwaiter().GetResult();
            draft.Accept(draft.Review.Digest).GetAwaiter().GetResult();
            var rig=Rig();
            var mesh=rig.Parts[rig.Sources[^1].FirstPart].Mesh;
            string file=Path.Combine(Path.GetDirectoryName(game.Assets)!,p.SourceAt(p.ModelAt(index).File).Path);
            return (file,mesh);
        }
        void Revise(string path,Action<JsonObject> change)
        {
            var json=JsonNode.Parse(File.ReadAllText(path))!.AsObject();
            change(json);
            File.WriteAllText(path,json.ToJsonString());
            tools.ReloadAssets(Stamp(),default).GetAwaiter().GetResult();
        }
        var amber=Import("First");
        var blue=Import("Second");
        var initial=Rig();
        var source=initial.SourceFor(blue.Mesh)!;
        var take=Take.New("Step",initial,blue.Mesh) with
        {
            States=[new(0,source.FirstClip,0,0,false),new(30,source.FirstClip+1,0,6,false)],
            Pose=new(source.SkeletonDigest,[new(source.FirstNode+1,
                [new(0,new(new Vector3(0,2,0),Quaternion.Identity,Vector3.One),Ease.Linear)])])
        };
        take=take.BindForPublish(initial,null,blue.Mesh);
        take.Validate(initial);
        var bytes=JsonSerializer.SerializeToUtf8Bytes(take,Take.Format);
        var hash=Convert.ToHexString(SHA256.HashData(bytes));
        var asset=Path.Combine(game.Root,TimelineCode.PathTo(take.Id,hash));
        Directory.CreateDirectory(Path.GetDirectoryName(asset)!);
        File.WriteAllBytes(asset,bytes);
        var code=TimelineCode.Code(take,hash);
        var produced=game.Generate(take.Type,null,code,default,()=>{});
        game.VerifyTimelines(initial,default);
        File.WriteAllText(Path.Combine(game.Scripts,"Actors.cs"),ReusableTimelineActors);
        var build=game.Start(tools).GetAwaiter().GetResult();
        Require(build.Succeeded,build.Issue+" "+build.Output);
        var actor=p.CreateBatch(p.State.Revision,[new("Probe",ImportedMesh:blue.Mesh,Scripts:[take.Script])]);
        Take Open()
        {
            var generated=game.CompareTimeline(produced.Path,code,Rig());
            Require(generated.Matches,"Reimport changed the generated controller.");
            return generated.Take;
        }
        SaveSnapshot? checkpoint=null;
        void Playback(string label,int driftSlot=1,int turnSlot=2,bool resume=true)
        {
            var model=Rig().SourceFor(blue.Mesh)!;
            int drift=model.FirstClip+driftSlot,turn=model.FirstClip+turnSlot;
            var editor=Open();
            Require(editor.Pose!.Channels.Single().Node==model.FirstNode+1 &&
                TimelineCode.Schedule(editor)==TimelineCode.Schedule(take),"Pose binding or save schedule changed.");
            p.Play(p.State.Revision);
            Require(p.TryReadAnimation(p.State.Revision,actor,out var started) && started.Animation.To.Clip==drift,
                $"Reimport {label} redirected controller playback from clip {drift} to {started.Animation.To.Clip}.");
            Require(editor.States[0].Clip==drift && editor.States[1].Clip==turn,
                $"Reimport {label} redirected the editor from clips {drift},{turn} to {editor.States[0].Clip},{editor.States[1].Clip}.");
            for (int tick=0;tick<40;tick++)
            {
                if (tick!=0) p.Advance(p.State.Revision,1);
                Require(p.TryReadAnimation(p.State.Revision,actor,out var sample) &&
                    sample.Animation==editor.Cursor(tick),
                    $"Reimport {label} redirected the generated controller at tick {tick}.");
                if (tick==33) checkpoint??=p.CaptureState(p.State.Revision);
            }
            p.Stop(p.State.Revision);
            Console.WriteLine($"Passed {label}, actions {drift} and {turn}.");
            if (!resume) return;
            p.Play(p.State.Revision,checkpoint!);
            for (int tick=33;tick<45;tick++)
            {
                if (tick!=33) p.Advance(p.State.Revision,1);
                Require(p.TryReadAnimation(p.State.Revision,actor,out var sample) &&
                    sample.Animation==editor.Cursor(tick),
                    $"Reimport {label} redirected the saved transition at tick {tick}.");
            }
            p.Stop(p.State.Revision);
            Console.WriteLine($"Resumed mid-fade after {label}.");
        }
        Playback("initial",0,1);
        Revise(blue.File,data=>
        {
            var clips=data["animations"]!.AsArray();
            var reached=clips[2]!;
            clips.RemoveAt(2);
            clips.Insert(0,reached);
        });
        Playback("reorder");
        Revise(amber.File,data=>
        {
            var clips=data["animations"]!.AsArray();
            var earlier=clips[0]!.DeepClone();
            earlier["name"]="Drift earlier";
            clips.Insert(0,earlier);
        });
        Playback("insert");
        Revise(amber.File,data=>data["animations"]!.AsArray().RemoveAt(0));
        Playback("remove");
        Revise(blue.File,data=>
        {
            var clips=data["animations"]!.AsArray();
            clips[0]!["name"]="Turn";
            clips.Add(clips[2]!.DeepClone());
            var unnamed=clips[1]!.DeepClone();
            unnamed.AsObject().Remove("name");
            clips.Add(unnamed);
        });
        Playback("duplicate names");
        var same=Rig().SourceFor(blue.Mesh)!;
        var scaling=Rig().ClipReference(same.FirstClip);
        var turning=Rig().ClipReference(same.FirstClip+2);
        var alias=Rig().ClipReference(same.FirstClip+3);
        var blank=Rig().ClipReference(same.FirstClip+4);
        Require(!turning.UniqueName && turning.Name==scaling.Name && turning.Digest!=scaling.Digest &&
            (turning with {Occurrence=2})==alias && !blank.UniqueName && blank.Name.Length==0,
            "Distinct, identical and blank action names need distinct resolution policies.");
        Revise(blue.File,data=>
        {
            var clips=data["animations"]!.AsArray();
            var first=clips[0]!;
            clips.RemoveAt(0);
            clips.Add(first);
        });
        Playback("reorder aliases",0,1);
        void Aliases()
        {
            int start=Rig().SourceFor(blue.Mesh)!.FirstClip;
            Require(Rig().ResolveClip(turning)==start+1 && Rig().ResolveClip(alias)==start+2 &&
                Rig().ResolveClip(blank)==start+3 && Rig().ResolveClip(scaling)==start+4,
                "The action resolver confused duplicate or anonymous clips.");
        }
        Aliases();
        Revise(amber.File,data=>
        {
            var nodes=data["nodes"]!.AsArray();
            data["scenes"]![0]!["nodes"]![0]=nodes.Count;
            nodes.Add(new JsonObject {["name"]="New parent",["children"]=new JsonArray(0)});
        });
        Require(Rig().SourceFor(blue.Mesh)!.FirstNode==same.FirstNode+1,"The referenced model did not move.");
        Aliases();
        Playback("an unrelated skeleton grew",0,1);

        // Artist keyframe edits can follow a unique named action. Historical
        // checkpoints must retain the exact motion and reject later keys.
        var buffer=Path.Combine(Path.GetDirectoryName(blue.File)!,"Sail.bin");
        var original=File.ReadAllBytes(buffer);
        var changed=original.ToArray();
        BitConverter.TryWriteBytes(changed.AsSpan(336),16.75f);
        File.WriteAllBytes(buffer,changed);
        tools.ReloadAssets(Stamp(),default).GetAwaiter().GetResult();
        Playback("named keyframe edit",0,1,resume:false);
        void Reject(Action operation,string issue)
        {
            try {operation();}
            catch (Exception ex) when (ex.ToString().Contains(issue) && !p.State.Playing) {return;}
            throw new Exception("Expected rejection of "+issue);
        }
        Reject(()=>p.Play(p.State.Revision,checkpoint!),"unknown clip");
        File.WriteAllBytes(buffer,original);
        tools.ReloadAssets(Stamp(),default).GetAwaiter().GetResult();
        Playback("restored keyframes",0,1);

        // A missing action with the same name on an unrelated source must
        // fail, even through direct assignment of an already-built script.
        string intact=File.ReadAllText(blue.File);
        Revise(blue.File,data=>data["animations"]!.AsArray().RemoveAt(0));
        Reject(()=>Open(),"Missing or ambiguous action");
        Reject(()=>p.Play(p.State.Revision),"Missing or ambiguous action");
        File.WriteAllText(blue.File,intact);
        tools.ReloadAssets(Stamp(),default).GetAwaiter().GetResult();
        Playback("restored action",0,1);

        // Once two same-named actions are resolved by content, deleting
        // one may not redirect references to the remaining namesake.
        Revise(blue.File,data=>
        {
            var clips=data["animations"]!.AsArray();
            clips.RemoveAt(2);
            clips.RemoveAt(1);
        });
        Reject(()=>Rig().ResolveClip(turning),"Missing or ambiguous action");
        Reject(()=>Rig().ResolveClip(alias),"Missing or ambiguous action");
        Require(Rig().ResolveClip(scaling)==Rig().SourceFor(blue.Mesh)!.FirstClip+2,
            "The remaining namesake lost its own identity.");
        File.WriteAllText(blue.File,intact);
        tools.ReloadAssets(Stamp(),default).GetAwaiter().GetResult();
        Playback("restored duplicate names",0,1);

        // The same compiled action table must work in active and pooled
        // instances after a previous model has gained another node.
        var emitter=p.CreateBatch(p.State.Revision,[
            new("Emitter",Scripts:[410],Fields:[ScriptField.Draft(410,1,1)]),
            new("Bolt",Scripts:[411]),
            new("Tip",ParentIndex:1,ImportedMesh:blue.Mesh,Scripts:[take.Script])]);
        ulong tip=emitter+2;
        var active=Open();
        p.Play(p.State.Revision);
        for (int tick=1;tick<=64;++tick)
        {
            p.Advance(p.State.Revision,1);
            int phase=tick%4;
            if (phase==0) continue;
            Require(p.TryReadAnimation(p.State.Revision,tip,out var pooled) &&
                    pooled.Animation==active.Cursor(phase-1) &&
                    p.TryReadAnimation(p.State.Revision,actor,out var regular) &&
                    regular.Animation==active.Cursor(tick),
                $"Generated pooled and persistent actions interfered at tick {tick}.");
        }
        p.Stop(p.State.Revision);
        Console.WriteLine("Passed 16 reactivations of the reimported controller alongside a persistent actor.");

        // Raw behaviour scripts can blend separate models. Retain all
        // participating sources through a second consecutive interruption,
        // including a fade to rest with no remaining clip cursor.
        using var joined=Project.OpenEditable(game.Id,game.Scene,game.Assets,game.Cache,typeof(JoinedPoseProbe).Assembly);
        Revision Now()=>joined.State.Revision;
        joined.CreateBatch(Now(),[
            new("First",ImportedMesh:amber.Mesh,Scripts:[44130]),
            new("Second",ImportedMesh:blue.Mesh,Local:Matrix4x4.CreateTranslation(5,0,0),Scripts:[44130])]);
        joined.Play(Now());
        const int steps=22;
        var worlds=new ulong[steps];
        var saves=new SaveSnapshot[steps];
        for (int i=0;i<steps;++i)
        {
            if (i>0) joined.Advance(Now(),1);
            worlds[i]=joined.WorldDigest(Now());
            saves[i]=joined.CaptureState(Now());
        }
        joined.Stop(Now());
        for (int split=0;split<steps;++split)
        {
            joined.Play(Now(),saves[split]);
            Require(saves[split].Count==2 &&
                joined.CaptureState(Now()).ExportArchive().SequenceEqual(saves[split].ExportArchive()),
                $"The two actors did not restore their exact save at tick {split}.");
            for (int i=split;i<steps;++i)
            {
                if (i>split) joined.Advance(Now(),1);
                Require(worlds[i]==joined.WorldDigest(Now()),
                    $"Cross-source transition changed at tick {i} after restoring tick {split}.");
            }
            joined.Stop(Now());
        }
        Console.WriteLine("Passed 22 checkpoints with two actors, simultaneous edits and cross-source interruptions.");
        return 0;
    }
}
