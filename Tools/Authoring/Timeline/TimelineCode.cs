using System.Globalization;
using System.Numerics;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using Cosmic.Studio;

namespace Cosmic.Tools;

// The publisher, read-only comparison and headless export validator share
// one deterministic generator, including the original controller format.
internal static class TimelineCode
{
    internal const string Header=GameWorkspace.TimelineMarker+" ";
    internal static string PathTo(Guid id,string hash)=>$"Assets/Timelines/{id:N}/{hash}.cosanim";
    private static string Hash(byte[] bytes)=>Convert.ToHexString(SHA256.HashData(bytes));

    private static string Resource(string name)
    {
        using var file=typeof(TimelineCode).Assembly.GetManifestResourceStream("Cosmic."+name) ??
            throw new InvalidDataException("This installation is missing the "+name+" timeline template.");
        using var reader=new StreamReader(file);
        return reader.ReadToEnd().ReplaceLineEndings("\n").Trim();
    }
    // The animation cursor and marker history depend on these fields.
    // Display names and re-sampled root curves never own saved state.
    internal static string Schedule(Take take)
    {
        using var buffer=new MemoryStream();
        using (var fields=new BinaryWriter(buffer,Encoding.UTF8,true))
        {
            fields.Write(take.Id.ToByteArray());
            fields.Write(take.Duration);
            fields.Write(take.Loop);
            fields.Write(take.States.Length);
            foreach (var key in take.ControllerStates())
            {
                fields.Write(key.Tick);
                fields.Write(key.Clip);
                fields.Write(key.Start);
                fields.Write(key.Fade);
                fields.Write(key.Loop);
            }
            fields.Write(take.Events.Length);
            foreach (var key in take.Events) { fields.Write(key.Tick); fields.Write(key.Name); }
            if (take.Physics is {} drive)
            {
                // A saved pose keeps the actual solver velocity. A changed drive
                // curve could otherwise launch the body toward an unrelated key.
                fields.Write("Physics");
                fields.Write((uint)drive.Motion);
                fields.Write(drive.ThroughTick);
                fields.Write(take.Roots.Length);
                foreach (var key in take.Roots)
                {
                    fields.Write(key.Tick);
                    fields.Write((int)key.Ease);
                    fields.Write(key.Position.X);
                    fields.Write(key.Position.Y);
                    fields.Write(key.Position.Z);
                    fields.Write(key.Rotation.X);
                    fields.Write(key.Rotation.Y);
                    fields.Write(key.Rotation.Z);
                }
            }
            if (take.SourceMesh!=0)
            {
                fields.Write("SourceMesh");
                fields.Write(take.SourceMesh);
            }
            if (take.Bindings is {} bound)
            {
                fields.Write("ModelActions");
                fields.Write(bound.Clips.Length);
                foreach (var row in bound.Clips)
                {
                    fields.Write(row.Action.Name);
                    fields.Write(row.Action.UniqueName);
                    if (row.Action.UniqueName) continue;
                    fields.Write(row.Action.Digest);
                    fields.Write(row.Action.Occurrence);
                }
            }
            if (take.Pose is {} pose)
            {
                fields.Write(pose.Skeleton);
                foreach (var channel in pose.Channels) fields.Write(channel.Node-(take.Bindings?.FirstNode ?? 0));
            }
        }
        return Hash(buffer.ToArray());
    }

    internal static uint LegacyVersion(string hash)=>Convert.ToUInt32(hash[..8],16) | 1u;
    internal static bool Matches(Take take,string hash,string source)
    {
        string normalized=source.ReplaceLineEndings("\n");
        var current=Code(take,hash);
        // Existing generated takes checked the mesh directly. Accept the
        // exact previous template until the take is published again.
        return normalized==current || take.SourceMesh!=0 && normalized==current.Replace(
            "rig.SourceFor(item.Scene.Get(item.ObjectId).AnimationTarget)",
            "rig.SourceFor(item.Scene.Get(item.ObjectId).Mesh)") ||
            take.SourceMesh==0 && take.Pose==null && take.Physics==null &&
            (normalized==Code(take,hash,prior:true) || take.LegacyStateVersion==0 && normalized==Code(take,hash,true));
    }

    internal static string Code(Take take,string hash,bool legacy=false,bool prior=false)
    {
        static string Number(float n)=>n.ToString("R",CultureInfo.InvariantCulture)+"f";
        static string Vector(Vector3 v)=>$"new({Number(v.X)},{Number(v.Y)},{Number(v.Z)})";
        static string Flag(bool value)=>value ? "true" : "false";
        string ns="Cosmic.Authored.T"+take.Id.ToString("N");
        string curve=Resource("Motion").Replace("namespace Cosmic.Studio.Motion;","namespace "+ns+";");
        string channels="",reserve="",sample="";
        if (take.Pose is {} pose)
        {
            if (legacy || prior) throw new InvalidDataException("This controller format predates joint tracks.");
            const string opening="namespace Cosmic.Studio.Motion;";
            string bone=Resource("BoneMotion");
            curve+="\n"+bone[(bone.IndexOf(opening,StringComparison.Ordinal)+opening.Length)..];
            static string Rotation(Quaternion q)=>$"new({Number(q.X)},{Number(q.Y)},{Number(q.Z)},{Number(q.W)})";
            static string Key(Cosmic.Studio.Motion.BoneKey key)=>FormattableString.Invariant(
                $"new({key.Tick},new({Vector(key.Local.Translation)},{Rotation(key.Local.Rotation)},{Vector(key.Local.Scale)}),Ease.{key.Ease})");
            channels="private static readonly BoneChannel[] joints=[\n        "+
                string.Join(",\n        ",pose.Channels.Select(c=>FormattableString.Invariant(
                    $"new({c.Node-(take.Bindings?.FirstNode ?? 0)},[{string.Join(",\n            ",c.Keys.Select(Key))}])")))+"];";
            reserve="item.Animation.ReservePose(joints.Length,false);";
            string node=take.Bindings==null ? "joint.Node" : "firstNode+joint.Node";
            sample="foreach (var joint in joints) item.Animation.SetBone("+node+",joint.Sample(Frame));";
        }
        string template=Resource(legacy ? "Controller.Legacy" : prior ? "Controller.V2" : "Controller");
        string table="private static readonly ClipKey[] states=[__States__];";
        if (take.Bindings is {} bound)
        {
            if (legacy || prior) throw new InvalidDataException("This controller format predates model-local actions.");
            // These literals enter before the remaining template tokens.
            // A legal clip name can itself contain any such token.
            static string Literal(string value)=>JsonSerializer.Serialize(value).Replace("_","\\u005F");
            static string Action(AnimationClipReference clip)=>FormattableString.Invariant(
                $"new({clip.SourceMesh}UL,{Literal(clip.Name)},{Literal(clip.Digest)},{clip.Occurrence},{Flag(clip.UniqueName)})");
            string resolve="";
            if (take.Pose is {} joints)
                resolve="        if (rig.SourceFor("+take.SourceMesh.ToString(CultureInfo.InvariantCulture)+
                    "UL) is not {} model || model.SkeletonDigest!="+Literal(joints.Skeleton)+")\n"+
                    "            throw new InvalidOperationException(\"The timeline needs its original skeleton.\");\n"+
                    "        firstNode=model.FirstNode;\n";
            table=Resource("Controller.Actions")
                .Replace("__Actions__",string.Join(",\n        ",bound.Clips.Select(row=>Action(row.Action))))
                .Replace("    __JointBase__\n",take.Pose==null ? "" : "    private int firstNode;\n")
                .Replace("        __ResolveJoints__\n",resolve);
            reserve=reserve.Length==0 ? "BindActions(item);" : "BindActions(item);\n        "+reserve;
        }
        bool physics=take.Physics!=null;
        if (take.Physics is {} drive)
        {
            if (legacy || prior) throw new InvalidDataException("This controller format predates physics tracks.");
            template+="\n\n"+Resource("Controller.Physics")
                .Replace("__Motion__",drive.Motion.ToString())
                .Replace("__Through__",drive.ThroughTick.ToString(CultureInfo.InvariantCulture));
        }
        void BodyLine(string token,string active,string ordinary="")
        {
            string line=physics ? active : ordinary;
            template=template.Replace("        __"+token+"__\n",line=="" ? "" : "        "+line+"\n");
        }
        BodyLine("PrepareBody","CheckDriver(item);");
        BodyLine("StartLifetime","StartLifetime(item);\n        if (item.Spawns.IsResuming) return;",
            "if (roots.Length!=0) rest=item.Local;");
        BodyLine("CheckRelease","CheckRelease(item);");
        BodyLine("DriveRoot","ApplyTarget(item,restoring);",
            "if (roots.Length!=0) item.Local=MotionCurve.Root(roots,Frame,rest);");
        BodyLine("WriteBody","savedBody.Write(writer);");
        BodyLine("ReadBody","ReadBody(ref reader,elapsed);");
        // A generated component can also be added through the normal script
        // inspector. Check before the first sample, including pooled spawns.
        string sourceCheck=take.SourceMesh==0 ? "" :
            "        if (item.Animation.Character is not {} rig || rig.SourceFor("+
            take.SourceMesh.ToString(CultureInfo.InvariantCulture)+"UL) is not {} source ||\n"+
            "            rig.SourceFor(item.Scene.Get(item.ObjectId).AnimationTarget)!=source)\n"+
            "            throw new InvalidOperationException(\"This timeline belongs to a different animated model.\");\n";
        string component=template
            .Replace("__ClipTable__",table)
            .Replace("        __CheckSource__\n",sourceCheck)
            .Replace("    __PoseTracks__\n",channels=="" ? "" : "    "+channels+"\n")
            .Replace("        __ReservePose__\n",reserve=="" ? "" : "        "+reserve+"\n")
            .Replace("        __ApplyPose__\n",sample=="" ? "" : "        "+sample+"\n")
            .Replace("__PayloadVersion__",physics ? "3" : "2")
            .Replace("__ControlsTransform__",Flag(take.Roots.Length!=0))
            .Replace("__Name__",take.Type)
            .Replace("__Script__",take.Script.ToString(CultureInfo.InvariantCulture))
            .Replace("__Base__",take.Skinned ? "AnimatedBehaviour" : "Behaviour,ISaveState")
            .Replace("__Save__",take.Skinned ? "protected override" : "public")
            .Replace("__Version__",LegacyVersion(hash).ToString(CultureInfo.InvariantCulture))
            .Replace("__LegacyVersion__",take.LegacyStateVersion.ToString(CultureInfo.InvariantCulture))
            .Replace("__Schedule__",Schedule(take))
            .Replace("__Duration__",take.Duration.ToString(CultureInfo.InvariantCulture))
            .Replace("__Loop__",Flag(take.Loop))
            .Replace("__Roots__",string.Join(",\n        ",take.Roots.Select(k=>FormattableString.Invariant(
                $"new({k.Tick},{Vector(k.Position)},{Vector(k.Rotation)},{Vector(k.Scale)},Ease.{k.Ease})"))))
            .Replace("__States__",string.Join(",\n        ",take.ControllerStates().Select(k=>FormattableString.Invariant(
                $"new({k.Tick},{k.Clip},{k.Start},{k.Fade},{Flag(k.Loop)})"))))
            .Replace("__Events__",string.Join(",\n        ",take.Events.Select(k=>FormattableString.Invariant(
                $"new({k.Tick},{JsonSerializer.Serialize(k.Name)})"))));
        return Header+hash+"\n// Generated from "+PathTo(take.Id,hash)+". Edit the take in Studio.\n"+curve+"\n\n"+component+"\n";
    }

    internal static Guid? Identify(string file)
    {
        const string prefix="Scripts/Timeline_";
        if (!file.StartsWith(prefix,StringComparison.Ordinal) || !file.EndsWith(".cs",StringComparison.Ordinal)
            || !Guid.TryParseExact(file.AsSpan(prefix.Length,file.Length-prefix.Length-3),"N",out var id)) return null;
        return id;
    }
}
