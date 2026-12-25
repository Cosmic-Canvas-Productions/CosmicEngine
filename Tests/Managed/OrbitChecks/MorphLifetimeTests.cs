using System.Buffers.Binary;
using System.Numerics;
using System.Text.Json.Nodes;
using Cosmic.Tools;

namespace Cosmic.OrbitChecks;

// The model order, action names and target counts are deliberately alike.
// Every actor blends all three models, with its own start tick and edits.
[Script(44142)]
public sealed class JoinedShapeProbe : AnimatedBehaviour
{
    [Observe(1)] public float First;
    [Observe(2)] public float Second;
    [Observe(3)] public float Third;
    [Observe(4)] public float Center;

    private static ulong Mesh(CharacterInfo rig,int source)=>rig.Parts[rig.Sources[source].FirstPart].Mesh;

    public override void OnStart(ScriptContext item)
    {
        if (item.IsRestoring) return;
        var control=item.Animation;
        var rig=control.Character!;
        control.ReservePose(2);
        control.Play(rig.Clip(Mesh(rig,0),"Spread"),false,(ulong)item.World.Translation.X+18);
    }

    private static float Read(AnimationControl control,int source,int slot=5)
    {
        var rig=control.Character!;
        int node=rig.Bone(Mesh(rig,source),"Canvas");
        Span<float> weights=stackalloc float[6];
        if (rig.MorphTargets(node)!=6 || control.ReadMorphWeights(node,weights)!=6)
            throw new InvalidDataException("A pose lost its target group.");
        return weights[slot];
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var control=item.Animation;
        var rig=control.Character!;
        var before=(Read(control,0),Read(control,1),Read(control,2));
        int offset=(int)item.World.Translation.X;
        switch (item.GameTick)
        {
            case 2:
                control.CrossFade(rig.Clip(Mesh(rig,1),"Curve"),4,false,(ulong)(18+offset));
                break;
            case 4:
                // The first joint crosses from a reflected scale to rest.
                // Interrupt exactly at the singular midpoint, before edits.
                int first=rig.Sources[0].FirstNode+1;
                var middle=control.Bone(first);
                if (middle.Components!.Value.Scale!=new Vector3(0,.5f,1) || middle.Local.M11!=0)
                    throw new InvalidDataException("A blended zero scale was substituted.");
                control.CrossFade(rig.Clip(Mesh(rig,2),"Switch"),27,false,67);
                if (middle!=control.Bone(first))
                    throw new InvalidDataException("Freezing a zero scale changed the pose.");
                for (int i=2;i>=0;i-=2)
                {
                    int node=rig.Sources[i].FirstNode+1;
                    var tip=control.Bone(node).Components!.Value;
                    control.SetBone(node,tip with { Translation=new(0,offset+i+3,0),Scale=new(0,i,-i) });
                    try
                    {
                        control.SetBone(node,tip with { Scale=new(float.PositiveInfinity,0,1) });
                        throw new InvalidDataException("A non-finite joint scale was accepted.");
                    }
                    catch (ArgumentException) { }
                }
                break;
            case 6: control.FadeOut(29); break;
            case 7: control.Pause(); break;
            case 8: control.CrossFade(rig.Clip(Mesh(rig,2),"Curve"),31,false,33); break;
            case 9: control.Resume(); break;
            case 11: control.ClearBones(); break;
            case 12: control.FadeOut(6); break;
        }
        (First,Second,Third)=(Read(control,0),Read(control,1),Read(control,2));
        Center=Read(control,0,0);
        if (before!=(First,Second,Third))
            throw new InvalidDataException("Interrupting a transition changed this tick's visible shape.");
        if (item.GameTick is >=4 and <=10)
            for (int i=0;i<3;i+=2)
            {
                var tip=control.Bone(rig.Sources[i].FirstNode+1).Components!.Value;
                if (tip.Translation.Y!=offset+i+3 || tip.Scale!=new Vector3(0,i,-i))
                    throw new InvalidDataException("A shape interrupted an independent local override.");
            }
        if (item.GameTick>=18 && ((First,Center) is not ((-.5f,0) or (0,-.5f)) || (Second,Third)!=(-.5f,-.5f)))
            throw new InvalidDataException("The finished fade left non-rest weights active.");
    }
}

internal static partial class Checks
{
    private static void MorphLifetime(string output)
    {
        Directory.CreateDirectory(output);
        var game=GameStarter.Find("empty").Create(Path.Combine(output,"Project"),"Shape lifetime",default).GetAwaiter().GetResult();
        using var p=Project.OpenEditable(game.Id,game.Scene,game.Assets,game.Cache,typeof(JoinedShapeProbe).Assembly);
        var tools=new SceneTools(p,game.Saves,null,p.Actions,null);
        Revision Now()=>p.State.Revision;
        string Append(string name,bool skin)
        {
            string model=MorphExamples.Write(Path.Combine(output,name),skin,collapse:skin);
            var data=JsonNode.Parse(File.ReadAllText(model))!;
            data["meshes"]![0]!["extras"]=new JsonObject { ["targetNames"]=new JsonArray(
                "Move","Lift","Lower","Forward","Tip","Width") };
            File.WriteAllText(model,data.ToJsonString());
            uint index=p.Library.Models;
            using var draft=game.PrepareModel(tools,tools.Status().Revision,name,new(model,0)).GetAwaiter().GetResult();
            draft.Accept(draft.Review.Digest).GetAwaiter().GetResult();
            return Path.Combine(Path.GetDirectoryName(game.Assets)!,p.SourceAt(p.ModelAt(index).File).Path);
        }
        var primary=Append("First",true);
        Append("Matrix",false);
        Append("Last",true);
        var rig=p.Character!;
        var actor=p.CreateBatch(Now(),[
            new("First",ImportedMesh:rig.Mesh,Scripts:[44142]),
            new("Last",Local:Matrix4x4.CreateTranslation(7,0,0),ImportedMesh:rig.Parts[rig.Sources[2].FirstPart].Mesh,Scripts:[44142])]);
        ScriptField[] Sample()=>[..p.Observe(Now(),actor,44142),..p.Observe(Now(),actor+1,44142)];
        const int steps=22;
        var worlds=new ulong[steps];
        var saves=new SaveSnapshot[steps];
        var traces=new ScriptField[steps][];
        void Capture()
        {
            p.Play(Now());
            for (int tick=0;tick<steps;++tick)
            {
                if (tick!=0) p.Advance(Now(),1);
                worlds[tick]=p.WorldDigest(Now());
                saves[tick]=p.CaptureState(Now());
                traces[tick]=Sample();
            }
            p.Stop(Now());
        }
        Capture();
        Require(traces.Skip(1).Select(value=>value[0]).Distinct().Count()>8,"The reference shape was stationary.");
        void Replay(int split,bool exact=true)
        {
            var save=saves[split];
            p.Play(Now(),save);
            if (exact)
                Require(save.Count==2 && p.CaptureState(Now()).ExportArchive().SequenceEqual(save.ExportArchive()) &&
                    p.WorldDigest(Now())==worlds[split],$"Wrong restored pose or checkpoint bytes at tick {split}.");
            for (int tick=split+1;tick<steps;++tick)
            {
                p.Advance(Now(),1);
                Require((!exact || p.WorldDigest(Now())==worlds[tick]) && traces[tick].SequenceEqual(Sample()),
                    $"The restored pose jumped at tick {tick} after restoring tick {split}.");
            }
            p.Stop(Now());
        }
        for (int tick=0;tick<steps;++tick) Replay(tick);
        Console.WriteLine("Passed 22 checkpoints of two actors blending skinned targets, zero scales and matrix-only targets across three models.");
        const int header=40+1+8,group=8+32+4+1,scale=12+16;
        int matrix=rig.Bone(rig.Parts[rig.Sources[1].FirstPart].Mesh,"Canvas");
        int second=header+group+44+40*rig.Sources[0].Nodes+4+6*4;
        int translation=second+group+40*(matrix-rig.Sources[1].FirstNode);
        void Damaged(int offset,float replacement,string expected)
        {
            var sample=saves[6];
            var builder=new SaveBuilder(game.Id,sample.Tick,sample.Count);
            for (int i=0;i<sample.Count;++i)
            {
                var row=sample[i];
                var bytes=row.Payload.ToArray();
                if (i==1)
                {
                    Require(BinaryPrimitives.ReadUInt64LittleEndian(bytes.AsSpan(second))==
                        rig.Parts[rig.Sources[1].FirstPart].Mesh && rig.Bones[matrix].MatrixOnly &&
                        BinaryPrimitives.ReadInt32LittleEndian(bytes.AsSpan(translation))==0,
                        "Unexpected checkpoint fixture layout.");
                    BinaryPrimitives.WriteSingleLittleEndian(bytes.AsSpan(offset),replacement);
                }
                builder.Add(row.Key,row.Version,w=>w.WriteBytes(bytes));
            }
            try { p.Play(Now(),builder.Finish()); }
            catch (Exception ex) when (ex.ToString().Contains(expected))
            {
                Require(!p.State.Playing,"A damaged frozen pose started the project.");
                return;
            }
            throw new InvalidDataException($"A forged pose was accepted at byte {offset}.");
        }
        // A matrix-only node has no TRS channels. A finite translation
        // would change the replay digest invisibly. A joint may collapse
        // to zero, but edits and frozen components must remain finite.
        Damaged(translation,9,"matrix-only");
        Damaged(header+group+4+scale,float.NaN,"Invalid saved bone transform");
        Damaged(header+group+44+40+scale,float.NegativeInfinity,"Invalid saved bone transform");
        Replay(6);
        // Reorder two authored shape targets without changing a single
        // key. A frozen pose and a live cursor must agree on compatibility.
        void Reload(string descriptor)
        {
            File.WriteAllText(primary,descriptor);
            tools.ReloadAssets(tools.Status().Revision,default).GetAwaiter().GetResult();
        }
        var original=File.ReadAllText(primary);
        var data=JsonNode.Parse(original)!;
        var mesh=data["meshes"]![0]!;
        foreach (var list in new[]{mesh["extras"]!["targetNames"]!.AsArray(),mesh["primitives"]![0]!["targets"]!.AsArray()})
        {
            var first=list[0]!.DeepClone();
            list[0]=list[^1]!.DeepClone();
            list[^1]=first;
        }
        Reload(data.ToJsonString());
        Require(rig.Sources[0].SkeletonDigest!=p.Character!.Sources[0].SkeletonDigest,
            "The reordered shape group retained its skeleton identity.");
        void Reject(int tick)
        {
            try { p.Play(Now(),saves[tick]); }
            catch (Exception ex) when (ex.ToString().Contains("different skeleton") || ex.ToString().Contains("unknown clip"))
            {
                Require(!p.State.Playing,"An incompatible shape checkpoint started playback.");
                return;
            }
            throw new InvalidDataException($"The game applied weights to reordered targets at tick {tick}.");
        }
        Reject(6);
        Reject(1);
        // An artist can reorder the targets, defaults and animated channels
        // together. The original pose then has one unambiguous representation.
        // ReadMorphWeights must still expose the new author's order.
        var defaults=data["nodes"]![2]!["weights"]!.AsArray();
        defaults[0]=-.5f;
        defaults[5]=0;
        var binary=Path.Combine(Path.GetDirectoryName(primary)!,"Sail.bin");
        var before=File.ReadAllBytes(binary);
        var updated=before.ToArray();
        foreach (var clip in data["animations"]!.AsArray())
        {
            if (clip!["channels"]![0]!["target"]!["path"]!.GetValue<string>()!="weights") continue;
            int accessor=clip["samplers"]![0]!["output"]!.GetValue<int>();
            var samples=data["accessors"]![accessor]!;
            var view=data["bufferViews"]![samples["bufferView"]!.GetValue<int>()]!;
            int start=view["byteOffset"]!.GetValue<int>(),count=samples["count"]!.GetValue<int>();
            for (int i=0;i<count;i+=6)
            {
                int first=start+4*i;
                before.AsSpan(first+20,4).CopyTo(updated.AsSpan(first));
                before.AsSpan(first,4).CopyTo(updated.AsSpan(first+20));
            }
        }
        File.WriteAllBytes(binary,updated);
        Reload(data.ToJsonString());
        foreach (int split in new[]{1,3,4,6,9,12})
        {
            p.Play(Now(),saves[split]);
            for (int tick=split;tick<steps;++tick)
            {
                if (tick>split)
                {
                    p.Advance(Now(),1);
                    var values=Sample();
                    var reference=traces[tick];
                    for (int i=0;i<values.Length;i+=4)
                        Require(values[i].Number==reference[i+3].Number && values[i+3].Number==reference[i].Number &&
                            values[i+1]==reference[i+1] && values[i+2]==reference[i+2],
                            $"A reordered target resumed on the wrong shape at {tick} after {split}.");
                }
                Require(p.CaptureState(Now()).ExportArchive().SequenceEqual(saves[tick].ExportArchive()),
                    $"A compatible target permutation changed the checkpoint at tick {tick}.");
                Require(p.WorldDigest(Now())==worlds[tick],
                    $"A compatible target permutation changed the replay digest at tick {tick}.");
            }
            p.Stop(Now());
        }
        File.WriteAllBytes(binary,before);
        Reload(original);
        Replay(6);
        Replay(1);
        var renamed=JsonNode.Parse(original)!;
        renamed["meshes"]![0]!["extras"]!["targetNames"]![4]="Replacement";
        Reload(renamed.ToJsonString());
        Reject(6);
        Reject(1);
        // The faded actor reached rest three ticks ago. An expired
        // transition must not keep an unrelated shape group alive forever.
        Replay(19,false);
        foreach (bool duplicate in new[]{false,true})
        {
            var other=JsonNode.Parse(original)!;
            var revised=other["meshes"]![0]!;
            if (duplicate) revised["extras"]!["targetNames"]![0]="Width";
            else revised.AsObject().Remove("extras");
            string prior=other.ToJsonString();
            Reload(prior);
            Capture();
            Replay(1);
            Replay(6);
            // Same labels, keys, rest pose and target count. The deltas
            // alone distinguish these two anonymous or namesake targets.
            var targets=revised["primitives"]![0]!["targets"]!.AsArray();
            var first=targets[0]!.DeepClone();
            targets[0]=targets[^1]!.DeepClone();
            targets[^1]=first;
            Reload(other.ToJsonString());
            Reject(1);
            Reject(6);
            Reload(prior);
            Replay(1);
            Replay(6);
        }
        Console.WriteLine("Passed reordered, renamed, duplicate and anonymous shape checks for live and frozen poses.");
    }
}
