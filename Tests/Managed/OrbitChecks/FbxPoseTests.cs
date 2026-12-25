using Cosmic.Tools;

namespace Cosmic.OrbitChecks;

// The two unrelated artists used the same action and mesh names. One
// authored weighted shape drivers, the other layered transform curves.
[Script(44145)]
public sealed class InterchangePoseProbe : AnimatedBehaviour
{
    [Observe(1)] public float Offset;
    [Observe(2)] public float Tilt;
    [Observe(3)] public float Fold;
    [Observe(4)] public float Corner;

    private static ulong Mesh(CharacterInfo rig,int source)=>rig.Parts[rig.Sources[source].FirstPart].Mesh;

    public override void OnStart(ScriptContext item)
    {
        if (item.IsRestoring) return;
        var control=item.Animation;
        var rig=control.Character!;
        control.ReservePose(0);
        control.Play(rig.Clip(Mesh(rig,0),"Fold"),false,5);
        control.CrossFade(rig.Clip(Mesh(rig,1),"Fold"),48,false,11);
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var control=item.Animation;
        var rig=control.Character!;
        int shape=rig.Bone(Mesh(rig,0),"Plate"),pivot=rig.Bone(Mesh(rig,1),"Plate");
        Span<float> weights=stackalloc float[5];
        if (control.ReadMorphWeights(shape,weights)!=5 || control.ReadMorphWeights(pivot,weights)!=0)
            throw new InvalidDataException("A name collision mixed separate FBX actors.");
        var transform=control.Bone(pivot).Model;
        switch (item.GameTick)
        {
            case 8: control.CrossFade(rig.Clip(Mesh(rig,0),"Fold"),24,false,23); break;
            case 15: control.CrossFade(rig.Clip(Mesh(rig,1),"Fold"),31,false,61); break;
            case 21: control.FadeOut(9); break;
            case 24: control.Pause(); break;
            case 26: control.Resume(); break;
        }
        Span<float> captured=stackalloc float[5];
        if (control.ReadMorphWeights(shape,captured)!=5 || !weights.SequenceEqual(captured) ||
            transform!=control.Bone(pivot).Model)
            throw new InvalidDataException("An FBX transition changed the captured shape or transform.");
        Offset=transform.Translation.Length();
        Tilt=transform.M11;
        Fold=weights[0];
        Corner=weights[4];
    }
}

internal static partial class Checks
{
    private static void InterchangePose(string output)
    {
        Directory.CreateDirectory(output);
        var game=GameStarter.Find("empty").Create(Path.Combine(output,"Project"),"Shape and pivot",default).GetAwaiter().GetResult();
        using var p=Project.OpenEditable(game.Id,game.Scene,game.Assets,game.Cache,typeof(InterchangePoseProbe).Assembly);
        var tools=new SceneTools(p,game.Saves,null,p.Actions,null);
        Revision Now()=>p.State.Revision;
        foreach (var name in new[]{"Curves","Transforms"})
        {
            string model=Path.Combine(output,name+" Ω.fbx");
            using (var stream=typeof(Checks).Assembly.GetManifestResourceStream("Shape."+name)!)
            using (var file=File.Create(model)) stream.CopyTo(file);
            var original=File.ReadAllBytes(model);
            using var draft=game.PrepareModel(tools,tools.Status().Revision,name,new(model,0)).GetAwaiter().GetResult();
            draft.Accept(draft.Review.Digest).GetAwaiter().GetResult();
            Require(original.SequenceEqual(File.ReadAllBytes(model)),"Import rewrote the source FBX.");
        }
        var rig=p.Character!;
        Require(rig.Sources.Count==2 && rig.Clips.Count==2,"A direct FBX import lost a model or its animation.");
        var actor=p.CreateBatch(Now(),[new("Probe",ImportedMesh:rig.Mesh,Scripts:[44145])]);
        const int steps=40;
        var worlds=new ulong[steps];
        var saves=new SaveSnapshot[steps];
        var traces=new ScriptField[steps][];
        p.Play(Now());
        for (int tick=0;tick<steps;++tick)
        {
            if (tick!=0) p.Advance(Now(),1);
            worlds[tick]=p.WorldDigest(Now());
            saves[tick]=p.CaptureState(Now());
            traces[tick]=p.Observe(Now(),actor,44145).ToArray();
        }
        p.Stop(Now());
        Require(traces.Skip(1).Select(value=>(value[0].Number,value[1].Number)).Distinct().Count()>12 &&
                traces.Skip(1).Select(value=>(value[2].Number,value[3].Number)).Distinct().Count()>12,
            "The reference FBX pivot or shape stayed stationary.");
        tools.ReloadAssets(tools.Status().Revision,default).GetAwaiter().GetResult();
        for (int split=0;split<steps;++split)
        {
            p.Play(Now(),saves[split]);
            Require(p.CaptureState(Now()).ExportArchive().SequenceEqual(saves[split].ExportArchive()) &&
                    p.WorldDigest(Now())==worlds[split],$"Wrong FBX replay state at tick {split}.");
            for (int tick=split+1;tick<steps;++tick)
            {
                p.Advance(Now(),1);
                Require(p.WorldDigest(Now())==worlds[tick] && traces[tick].SequenceEqual(p.Observe(Now(),actor,44145)),
                    $"The FBX pose jumped at tick {tick} after restoring tick {split}.");
            }
            p.Stop(Now());
        }
        Console.WriteLine("Passed 40 checkpoints over two directly imported FBX models with weighted shapes and layered transforms.");
    }
}
