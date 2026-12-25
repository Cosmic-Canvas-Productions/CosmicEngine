using System.Buffers.Binary;
using System.Text.Json.Nodes;
using Cosmic.TestAssets;
using Cosmic.Tools;

namespace Cosmic.OrbitChecks;

internal static class MorphExamples
{
    internal const int Width=6;
    internal static string Write(string folder,bool skin,float span=.25f,float peak=2,bool collapse=false,bool properties=false)
    {
        string path=CharacterFixture.Write(folder);
        var document=JsonNode.Parse(File.ReadAllText(path))!;
        var node=document["nodes"]![2]!;
        var mesh=document["meshes"]![0]!;
        var primitive=mesh["primitives"]![0]!;
        var targets=new JsonArray();
        primitive["targets"]=targets;
        mesh["weights"]=new JsonArray(1,1,1,1,1,1);
        node["name"]="Canvas";
        node["weights"]=new JsonArray(0,0,0,0,0,-.5f);
        var clips=document["animations"]!.AsArray();
        if (!skin)
        {
            // Animated weights are valid even on an unskinned matrix node.
            node.AsObject().Remove("skin");
            node.AsObject().Remove("translation");
            node["matrix"]=new JsonArray(1,0,0,0,0,1,0,0,0,0,1,0,16,0,0,1);
            document.AsObject().Remove("skins");
            document["scenes"]![0]!["nodes"]=new JsonArray(2);
            var attributes=primitive["attributes"]!.AsObject();
            attributes.Remove("JOINTS_0");
            attributes.Remove("WEIGHTS_0");
            clips.Clear();
        }
        using var buffer=new BinaryWriter(File.Open(Path.Combine(folder,"Sail.bin"),FileMode.Append));
        int Accessor(float[] data,bool positions)
        {
            var views=document["bufferViews"]!.AsArray();
            var accessors=document["accessors"]!.AsArray();
            int start=checked((int)buffer.BaseStream.Position);
            foreach (var value in data) buffer.Write(value);
            views.Add(new JsonObject { ["buffer"]=0,["byteOffset"]=start,["byteLength"]=4*data.Length });
            var accessor=new JsonObject { ["bufferView"]=views.Count-1,["componentType"]=5126,
                ["count"]=positions ? data.Length/3 : data.Length,["type"]=positions ? "VEC3" : "SCALAR" };
            if (positions)
            {
                var min=new JsonArray();
                var max=new JsonArray();
                for (int c=0;c<3;c++)
                {
                    var values=data.Where((x,i)=>i%3==c);
                    min.Add(values.Min());
                    max.Add(values.Max());
                }
                accessor["min"]=min;
                accessor["max"]=max;
            }
            accessors.Add(accessor);
            return accessors.Count-1;
        }
        for (int target=0;target<Width;++target)
        {
            var deltas=new float[15];
            switch (target)
            {
                case 0: for (int v=0;v<5;++v) deltas[3*v]=.25f; break;
                case 1: deltas[7]=.125f; break;
                case 2: deltas[1]=-.125f; break;
                case 3: deltas[14]=.125f; break;
                case 4: deltas[13]=.125f; break;
                case 5: deltas[3]=span; deltas[9]=-span; break;
            }
            targets.Add(new JsonObject { ["POSITION"]=Accessor(deltas,true) });
        }
        void Clip(string name,string interpolation,float[] data)
        {
            var sampler=new JsonObject { ["input"]=5,["output"]=Accessor(data,false),["interpolation"]=interpolation };
            var target=new JsonObject { ["node"]=2,["path"]="weights" };
            var channel=new JsonObject { ["sampler"]=0,["target"]=target };
            clips.Add(new JsonObject { ["name"]=name,["samplers"]=new JsonArray(sampler),
                ["channels"]=new JsonArray(channel) });
        }
        Clip("Spread","LINEAR",[0,0,0,0,0,0, -1,1,1,.5f,-.5f,peak, 0,0,0,0,0,0]);
        if (properties)
        {
            document["extensionsUsed"]=new JsonArray("KHR_animation_pointer","KHR_lights_punctual");
            document["extensionsRequired"]=document["extensionsUsed"]!.DeepClone();
            document["cameras"]=JsonNode.Parse("""
                [{"type":"perspective","perspective":{"yfov":0.85,"znear":0.05,"zfar":200}}]
                """);
            document["extensions"]=JsonNode.Parse("""
                {"KHR_lights_punctual":{"lights":[{"type":"point","intensity":0.25}]}}
                """);
            node["camera"]=0;
            node["extensions"]=JsonNode.Parse("""{"KHR_lights_punctual":{"light":0}}""");
            var samplers=clips[^1]!["samplers"]!.AsArray();
            var channels=clips[^1]!["channels"]!.AsArray();
            void Property(string path,float[] samples)
            {
                var target=new JsonObject { ["path"]="pointer",["extensions"]=new JsonObject {
                    ["KHR_animation_pointer"]=new JsonObject { ["pointer"]=path } } };
                channels.Add(new JsonObject { ["sampler"]=samplers.Count,["target"]=target });
                samplers.Add(new JsonObject { ["input"]=5,["output"]=Accessor(samples,false) });
            }
            Property("/materials/0/pbrMetallicRoughness/roughnessFactor",[.2f,.6f,.5f]);
            Property("/extensions/KHR_lights_punctual/lights/0/intensity",[.4f,1f,.2f]);
            Property("/cameras/0/perspective/yfov",[.7f,1.1f,.9f]);
        }
        if (collapse)
        {
            int scale=Accessor([-1,0,1, -1,0,1, -1,0,1],true);
            clips[^1]!["samplers"]!.AsArray().Add(new JsonObject { ["input"]=5,["output"]=scale });
            clips[^1]!["channels"]!.AsArray().Add(new JsonObject { ["sampler"]=1,
                ["target"]=new JsonObject { ["node"]=1,["path"]="scale" } });
        }
        Clip("Switch","STEP",[1,0,0,0,0,-1, 0,1,1,1,0,.25f, -.5f,0,1,0,1,.5f]);
        float[] cubic=new float[3*3*Width];
        // Nonconstant tangents reveal accidental linear interpolation. At
        // .25 seconds the sixth weight is .5 + (4-(-2))*.5*.125 = .875.
        cubic[2*Width+5]=4;
        cubic[3*Width+5]=-2;
        cubic[4*Width+5]=1;
        Clip("Curve","CUBICSPLINE",cubic);
        document["buffers"]![0]!["byteLength"]=checked((int)buffer.BaseStream.Position);
        File.WriteAllText(path,document.ToJsonString());
        return path;
    }
}

[Script(44141)]
public sealed class MorphReplayProbe : AnimatedBehaviour
{
    [Observe(1)] public float Width;
    [Observe(2)] public float Center;

    public override void OnStart(ScriptContext item)
    {
        if (item.IsRestoring) return;
        var clock=item.Animation;
        var rig=clock.Character!;
        int node=rig.Bone(rig.Mesh,"Canvas");
        if (rig.MorphTargets(node)!=6 || rig.MorphTargets(0)!=0)
            throw new InvalidDataException("Incorrect shape count.");
        clock.ReservePose(1);
        Span<float> values=stackalloc float[8];
        if (clock.ReadMorphWeights(0,values)!=0) throw new InvalidDataException("Unexpected bone weights.");
        bool rejected=false;
        try { clock.ReadMorphWeights(node,values[..5]); }
        catch (ArgumentException) { rejected=true; }
        if (!rejected) throw new InvalidDataException("Accepted five weights for six shapes.");
        values[6]=37;
        if (clock.ReadMorphWeights(node,values)!=6 || values[5]!=-.5f || values[6]!=37)
            throw new InvalidDataException("Lost node-specific rest weights.");
        clock.Play(rig.Clip(rig.Mesh,"Spread"),false,30);
        clock.ReadMorphWeights(node,values);
        ReadOnlySpan<float> halfway=[-.5f,.5f,.5f,.25f,-.25f,1];
        if (!values[..6].SequenceEqual(halfway)) throw new InvalidDataException("Incorrect linear weights.");
        clock.Play(rig.Clip(rig.Mesh,"Switch"),false,59);
        clock.ReadMorphWeights(node,values);
        if (values[0]!=1 || values[5]!=-1) throw new InvalidDataException("Step advanced early.");
        clock.Seek(60);
        clock.ReadMorphWeights(node,values);
        if (values[0]!=0 || values[5]!=.25f) throw new InvalidDataException("Step advanced late.");
        clock.Play(rig.Clip(rig.Mesh,"Curve"),false,30);
        clock.ReadMorphWeights(node,values);
        if (values[5]!=.875f) throw new InvalidDataException("Incorrect cubic tangent scaling.");
        clock.CrossFade(rig.Clip(rig.Mesh,"Spread"),24,false,45);
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var clock=item.Animation;
        var rig=clock.Character!;
        int node=rig.Bone(rig.Mesh,"Canvas");
        Span<float> weights=stackalloc float[6];
        clock.ReadMorphWeights(node,weights);
        if (item.GameTick is 3 or 6)
        {
            if (item.GameTick==3) clock.CrossFade(rig.Clip(rig.Mesh,"Switch"),19,false);
            else clock.FadeOut(13);
            Span<float> interrupted=stackalloc float[6];
            clock.ReadMorphWeights(node,interrupted);
            if (!weights.SequenceEqual(interrupted) || !clock.Current.FrozenFrom)
                throw new InvalidDataException("A transition changed the captured weights.");
        }
        Width=weights[5];
        Center=weights[0];
        if (rig.Sources.Count>1)
        {
            int other=rig.Bone(rig.Parts[rig.Sources[1].FirstPart].Mesh,"Canvas");
            clock.ReadMorphWeights(other,weights);
            if (weights[5]!=-.5f || weights[0]!=0) throw new InvalidDataException("Other actor did not remain at rest.");
        }
    }
}

internal static partial class Checks
{
    private static void MorphSnapshots(string output,bool properties)
    {
        if (Path.Exists(output)) throw new IOException("Choose a new test directory.");
        Directory.CreateDirectory(output);
        var game=GameStarter.Find("empty").Create(Path.Combine(output,"Project"),"Shape weights",default).GetAwaiter().GetResult();
        using var p=Project.OpenEditable(game.Id,game.Scene,game.Assets,game.Cache,typeof(MorphReplayProbe).Assembly);
        var tools=new SceneTools(p,game.Saves,null,p.Actions,null);
        void Append(string name,bool skin)
        {
            string model=MorphExamples.Write(Path.Combine(output,name),skin,properties:properties);
            using var draft=game.PrepareModel(tools,tools.Status().Revision,name,new(model,0)).GetAwaiter().GetResult();
            draft.Accept(draft.Review.Digest).GetAwaiter().GetResult();
        }
        Append("Hinged",true);
        var actor=p.CreateBatch(p.State.Revision,[new("Probe",ImportedMesh:p.Character!.Mesh,Scripts:[44141])]);
        p.Play(p.State.Revision);
        p.Advance(p.State.Revision,4);
        var first=p.CaptureState(p.State.Revision);
        p.Advance(p.State.Revision,3);
        var second=p.CaptureState(p.State.Revision);
        ulong digest=p.WorldDigest(p.State.Revision);
        Require(first.Count==1 && first[0].Payload[0]==4 && second.Count==1 && second[0].Payload[0]==4 &&
            p.TryReadAnimation(p.State.Revision,actor,out var clock) && clock.Animation.FrozenFrom,
            "Expected source-scoped frozen weights.");
        ScriptField[] Steps()
        {
            var results=new List<ScriptField>();
            for (int i=0;i<17;++i)
            {
                p.Advance(p.State.Revision,1);
                results.AddRange(p.Observe(p.State.Revision,actor,44141));
            }
            p.Stop(p.State.Revision);
            return results.ToArray();
        }
        var original=Steps();
        Require(original.Distinct().Count()>12,"Expected a changing morph pose.");
        void Replay(SaveSnapshot snapshot,bool compareDigest)
        {
            p.Play(p.State.Revision,snapshot);
            if (snapshot.Tick<7) p.Advance(p.State.Revision,checked((uint)(7-snapshot.Tick)));
            if (compareDigest) Require(p.WorldDigest(p.State.Revision)==digest,"Resumed state digest differs.");
            Require(original.SequenceEqual(Steps()),"The resumed shape sequence changed.");
        }
        Replay(first,true);
        Replay(second,true);
        Append("Matrix",false);
        Replay(first,false);
        Replay(second,false);
        void Damage(int offset,int bits,string error)
        {
            var row=second[0];
            var bytes=row.Payload.ToArray();
            BinaryPrimitives.WriteInt32LittleEndian(bytes.AsSpan(bytes.Length-offset),bits);
            var build=new SaveBuilder(game.Id,second.Tick,1);
            build.Add(row.Key,row.Version,w=>w.WriteBytes(bytes));
            try { p.Play(p.State.Revision,build.Finish()); }
            catch (Exception ex) when (ex.ToString().Contains(error))
            {
                Require(!p.State.Playing,"A damaged weight snapshot modified the project.");
                return;
            }
            throw new InvalidDataException("A damaged weight snapshot was accepted.");
        }
        int extra=properties ? 3*5*sizeof(float) : 0;
        Damage(28+extra,5,properties ? "Invalid captured animation value count" : "Invalid captured weight count");
        Damage(4+extra,BitConverter.SingleToInt32Bits(float.NaN),"Invalid captured weight");
        if (properties) Damage(4,BitConverter.SingleToInt32Bits(float.NaN),"Invalid captured animation parameter");
        Replay(second,false);
        Console.WriteLine("Passed linear, cubic, step, interrupted poses, exact restore and appended morph weights.");
    }

    private static int MorphPose(string output)
    {
        MorphSnapshots(output,false);
        MorphSnapshots(Path.Combine(output,"PropertySamples"),true);
        MorphLifetime(Path.Combine(output,"Lifetime"));
        InterchangePose(Path.Combine(output,"Interchange"));
        return 0;
    }
}
