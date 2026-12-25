using System.Globalization;
using System.Numerics;
using Cosmic.Studio.Motion;

namespace Cosmic.Studio;

internal sealed partial class TimelinePane
{
    internal void SelectJoint(int id)
    {
        var rig=Sampler(SelectedSource());
        if (id< -2 || id>=rig.Names.Length) throw new ArgumentOutOfRangeException(nameof(id));
        highlight=id;
        joint.Content=id<0 ? "Skeleton" : rig.Names[id];
        if (id>=0 && Value.Skinned) Select(Track.Joint);
        Preview();
    }

    private int JointNode=>highlight<0 || skeleton==null ? -1 : skeleton.Node(highlight);
    internal string JointLabel=>JointNode<0 ? "Joint…" : skeleton!.Names[highlight];
    internal BoneKey[] JointKeys=>Value.Pose?.Channels.FirstOrDefault(c=>c.Node==JointNode)?.Keys ?? [];

    internal Take WithJoint(BoneKey[] keys)
    {
        var source=SelectedSource();
        if (skeleton==null || !ReferenceEquals(Rig,skeleton.Rig) || !source.ContainsNode(JointNode))
            throw new InvalidOperationException("Choose a joint on a character take first.");
        int node=JointNode;
        var channels=(Value.Pose?.Channels ?? []).Where(c=>c.Node!=node).ToList();
        if (keys.Length>0) channels.Add(new(node,keys));
        return Value with
        {
            Pose=channels.Count==0 ? null : new(source.SkeletonDigest,[..channels.OrderBy(c=>c.Node)])
        };
    }

    private async Task EditJoint(int at,TextBox tick,Grid when)
    {
        if (Rig?.Identities is not {} directory || !Value.Skinned)
            throw new InvalidOperationException("Create a take on a character first.");
        if (JointNode<0) { PickJoint();return; }
        int node=JointNode;
        if (directory.Bones[node].MatrixOnly) throw new InvalidOperationException("Choose an editable joint with local TRS.");
        BoneLocal Base(int time)
        {
            lock (s.Tools.Commands)
            {
                if (directory!=Rig?.Identities) throw new InvalidOperationException("The selected skeleton changed.");
                return default(AnimationLayers).ReadBone(directory,Value.Cursor(time),node).Components ??
                    throw new InvalidOperationException("The selected joint has no local transform.");
            }
        }
        var channel=Value.Pose?.Channels.SingleOrDefault(c=>c.Node==node);
        var pose=channel?.Sample(at) ?? Base(at);
        var style=channel?.Keys.LastOrDefault(k=>k.Tick<=at).Ease ?? Ease.Linear;
        var curve=new ComboBox{ItemsSource=Enum.GetValues<Ease>(),SelectedItem=style};
        (Grid,Func<Vector3>) Vector(string label,Vector3 value)
        {
            var fields=new[]{value.X,value.Y,value.Z}.Select((x,i)=>
            {
                var field=Entry(x.ToString("R",CultureInfo.InvariantCulture),label+" "+"XYZ"[i]);
                field.Foreground=AxisColors[i];
                field.Margin=new(0,0,4,0);
                return field;
            }).ToArray();
            float Read(int i)=>float.Parse(fields[i].Text!,NumberStyles.Float,CultureInfo.InvariantCulture);
            return (Field(label,Across("*,*,*",fields)),()=>new(Read(0),Read(1),Read(2)));
        }
        var (position,p)=Vector("Position · m",pose.Translation);
        var original=Angles(pose.Rotation);
        var (rotation,r)=Vector("Rotation · °",original);
        var (scale,z)=Vector("Scale",pose.Scale);
        await Dialog("Joint · "+JointLabel,Column(when,position,rotation,scale,Field("To next key",curve),
            Label("Local pose in the parent joint’s space.",12,Muted)),()=>
        {
            if (node!=JointNode) throw new InvalidOperationException("The selected joint changed.");
            var angles=r();
            var radians=angles*(MathF.PI/180);
            var q=angles==original ? pose.Rotation :
                Quaternion.Normalize(Quaternion.CreateFromYawPitchRoll(radians.Y,radians.X,radians.Z));
            int time=Integer(tick);
            BoneKey[] keys=channel?.Keys ?? (time==0 ? [] : [new(0,Base(0),Ease.Linear)]);
            return WithJoint(Set(keys,channel==null ? -1 : at,new(time,new(p(),q,z()),(Ease)curve.SelectedItem!)));
        });
    }

    // Invert CreateFromYawPitchRoll. At a pole yaw absorbs the roll.
    internal static Vector3 Angles(Quaternion rotation)
    {
        var m=Matrix4x4.CreateFromQuaternion(Quaternion.Normalize(rotation));
        float cos=MathF.Sqrt(m.M31*m.M31+m.M33*m.M33);
        float pitch=MathF.Atan2(-m.M32,cos);
        float yaw=cos>1e-5f ? MathF.Atan2(m.M31,m.M33) : MathF.Atan2(-m.M13,m.M11);
        float roll=cos>1e-5f ? MathF.Atan2(m.M12,m.M22) : 0;
        return new Vector3(pitch,yaw,roll)*(180/MathF.PI);
    }
}
