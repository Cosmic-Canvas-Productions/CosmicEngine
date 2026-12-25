using System.Buffers.Binary;
using System.Numerics;
using System.Text.Json.Nodes;
using Cosmic.TestAssets;
using Cosmic.Tools;

namespace Cosmic.OrbitChecks;

[Script(44129)]
public sealed class PoseExtensionProbe : AnimatedBehaviour
{
    [Observe(1)] public float Offset;
    public override void OnStart(ScriptContext item)
    {
        if (item.IsRestoring) return;
        var control=item.Animation;
        control.Play(0,false,60);
        control.CrossFade(1,20);
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var control=item.Animation;
        if (item.GameTick==2)
        {
            var tip=control.Bone(1).Components!.Value;
            control.SetBone(1,tip with { Translation=new(0,2,0) });
        }
        if (item.GameTick==4) control.CrossFade(2,20,false);
        var pose=control.Bone(1).Model;
        Offset=pose.Translation.X;
        if (item.GameTick>=2 && pose.Translation.Y!=2)
            throw new InvalidOperationException("The saved tip edit was lost.");
        var sources=control.Character!.Sources;
        for (int i=1;i<sources.Count;++i)
            if (control.Bone(sources[i].FirstNode).Model.Translation!=new Vector3(16,0,0))
                throw new InvalidOperationException("An appended actor did not start at rest.");
    }
}

internal static partial class Checks
{
    private static int ExtendedPose(string output)
    {
        if (Path.Exists(output)) throw new IOException("Choose a new test directory.");
        Directory.CreateDirectory(output);
        var game=GameStarter.Find("empty").Create(Path.Combine(output,"Project"),"Retained pose",default).GetAwaiter().GetResult();
        using var p=Project.OpenEditable(game.Id,game.Scene,game.Assets,game.Cache,typeof(PoseExtensionProbe).Assembly);
        var tools=new SceneTools(p,game.Saves,null,p.Actions,null);
        void Append(string name)
        {
            string model=CharacterFixture.Write(Path.Combine(output,name));
            if (name=="Lime")
            {
                // A legal near-unit rest quaternion on an unrelated source
                // must not change the digest of a resumed transition.
                var data=JsonNode.Parse(File.ReadAllText(model))!;
                data["nodes"]![1]!["rotation"]=new JsonArray(0,0,0,.99999994f);
                File.WriteAllText(model,data.ToJsonString());
            }
            using var draft=game.PrepareModel(tools,tools.Status().Revision,name,new(model,0)).GetAwaiter().GetResult();
            draft.Accept(draft.Review.Digest).GetAwaiter().GetResult();
        }
        Append("Amber");
        var actor=p.CreateBatch(p.State.Revision,[new("Probe",ImportedMesh:p.Character!.Mesh,Scripts:[44129])]);
        p.Play(p.State.Revision);
        p.Advance(p.State.Revision,2);
        var edit=p.CaptureState(p.State.Revision);
        p.Advance(p.State.Revision,3);
        var frozen=p.CaptureState(p.State.Revision);
        Require(frozen.Count==1 && frozen[0].Payload[0]==3 &&
            p.TryReadAnimation(p.State.Revision,actor,out var clock) && clock.Animation.FrozenFrom,
            "Expected one legacy edited, interrupted pose.");
        ScriptField[] Advance()
        {
            var samples=new ScriptField[24];
            for (int i=0;i<samples.Length;++i)
            {
                p.Advance(p.State.Revision,1);
                samples[i]=p.Observe(p.State.Revision,actor,44129).Single();
            }
            p.Stop(p.State.Revision);
            return samples;
        }
        var original=Advance();
        Require(original.Distinct().Count()>3,"The reference fade did not move.");
        SaveSnapshot Replay(SaveSnapshot snapshot)
        {
            p.Play(p.State.Revision,snapshot);
            if (snapshot.Tick<5) p.Advance(p.State.Revision,checked((uint)(5-snapshot.Tick)));
            var live=p.CaptureState(p.State.Revision);
            Require(original.SequenceEqual(Advance()),"Appending an actor changed the saved animation.");
            return live;
        }
        Replay(edit);
        Replay(frozen);
        Append("Azure");
        Replay(edit);
        var pair=Replay(frozen);
        Require(pair[0].Payload[0]==4,"Combined rigs need a source-aware pose.");
        Append("Lime");
        Replay(edit);
        Replay(frozen);
        Replay(pair);
        void Damage(SaveSnapshot snapshot,Action<byte[]> change,string expected)
        {
            var record=snapshot[0];
            var data=record.Payload.ToArray();
            change(data);
            var build=new SaveBuilder(game.Id,snapshot.Tick,1);
            build.Add(record.Key,record.Version,w=>w.WriteBytes(data));
            try { p.Play(p.State.Revision,build.Finish()); }
            catch (Exception ex) when (ex.ToString().Contains(expected))
            {
                Require(!p.State.Playing,"A damaged skeleton replaced the edit session.");
                return;
            }
            throw new Exception("Damaged pose accepted.");
        }
        // Interrupted pose has one motion identity and no outgoing clip.
        const int signature=40+32+1,firstEdit=signature+32+4;
        Damage(frozen,data=>data[signature]^=1,"different skeleton");
        const int mesh=40+8+32+1+8,modelSignature=mesh+8,localEdit=modelSignature+32+4+1;
        Damage(pair,data=>data[modelSignature]^=1,"different skeleton");
        Damage(pair,data=>BinaryPrimitives.WriteUInt64LittleEndian(data.AsSpan(mesh),0),"missing animated model");
        Damage(pair,data=>BinaryPrimitives.WriteInt32LittleEndian(data.AsSpan(localEdit),p.Character!.Sources[0].Nodes),
            "Invalid saved bone index");
        Damage(pair,data=>BinaryPrimitives.WriteInt32LittleEndian(data.AsSpan(mesh-4),int.MaxValue),"Invalid saved pose length");
        Damage(pair,data=>data[^1]^=1,"Invalid captured weight count");
        Damage(frozen,data=>BinaryPrimitives.WriteInt32LittleEndian(data.AsSpan(firstEdit),p.Character!.Sources[1].FirstNode),
            "Invalid saved bone index");
        Replay(pair);
        p.Play(p.State.Revision);
        p.Advance(p.State.Revision,5);
        var exact=p.CaptureState(p.State.Revision);
        var digest=p.WorldDigest(p.State.Revision);
        p.Stop(p.State.Revision);
        p.Play(p.State.Revision,exact);
        Require(p.WorldDigest(p.State.Revision)==digest,"Resuming a scoped frozen pose changed its exact digest.");
        p.Stop(p.State.Revision);
        Console.WriteLine("Pose edits and interrupted fades survived two appends, resave, rejection and replay.");
        return 0;
    }
}
