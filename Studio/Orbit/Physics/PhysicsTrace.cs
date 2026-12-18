using System.Numerics;

namespace Cosmic.Studio;

internal readonly record struct ContactMark(Revision Stamp,Contact Hit);
internal readonly record struct BodyOutline(ulong Id,Matrix4x4 World,BodyDefinition? Definition,Vector3 Velocity,
    bool Awake,bool Suspended,bool Pending=false);
internal sealed record BodyVisuals(Revision Stamp,BodyOutline[] Outlines,ContactMark[] Events);

// Held under SceneTools.Commands. Pose snapshots use a short ring so the
// overlay can follow the precise tick of a delayed render. History holds
// contact transitions separately and exposes drops rather than inventing
// a missing manifold from a static pair of transforms.
internal sealed class PhysicsTrace(Session s)
{
    internal const int Page=32;
    private const int Frames=96,History=512;
    private sealed class Sample
    {
        internal readonly BodyPose[] Poses=new BodyPose[Page];
        internal Revision Stamp;
        internal int Count;
    }
    private readonly Sample[] samples=Enumerable.Range(0,Frames).Select(_=>new Sample()).ToArray();
    private readonly Contact[] scratch=new Contact[History];
    private readonly ContactMark[] contacts=new ContactMark[History];
    private int head,size;
    private ulong generation;
    internal int Offset {get;private set;}
    internal int Count=>size;
    internal long Lost {get;private set;}
    internal string? Error {get;private set;}
    internal PhysicsStats? Stats {get;private set;}
    internal Revision Last {get;private set;}

    internal void Reset()
    {
        head=size=Offset=0;
        generation=0;
        Error=null;
        Stats=null;
        Lost=0;
        Last=default;
        foreach (var frame in samples) frame.Stamp=default;
    }

    internal void PageBy(int delta)
    {
        if (Stats is not {} status) return;
        Offset=Math.Clamp(Offset+delta*Page,0,Math.Max(0,((int)status.Bodies-1)/Page*Page));
        Capture(s.Project.State.Revision);
    }

    internal void Capture(Revision stamp)
    {
        try
        {
            if (stamp.Generation!=generation)
            {
                Reset();
                generation=stamp.Generation;
            }
            var p=s.Project;
            var frame=samples[stamp.Tick%Frames];
            Stats=p.PhysicsStatus(stamp);
            frame.Stamp=stamp;
            frame.Count=p.CopyBodyPoses(stamp,Offset,frame.Poses);
            if (Last==stamp) return;
            Last=stamp;
            if (Stats is not {ContactEvents:>0} stats) return;
            int n=p.CopyContacts(stamp,0,scratch);
            Lost+=stats.ContactEvents-n;
            for (int i=0;i<n;i++)
            {
                contacts[head]=new(stamp,scratch[i]);
                head=(head+1)%History;
                if (size==History) Lost++;
                else size++;
            }
        }
        catch (Exception ex)
        {
            // Diagnostics must not interrupt a successful simulation step.
            Error=ex.Message;
            s.Tools.InspectTick=null;
        }
    }

    internal ContactMark[] Recent(int max,Revision stamp,ulong lifetime=ulong.MaxValue)
    {
        var result=new List<ContactMark>(Math.Min(size,max));
        for (int i=0;i<size && result.Count<max;i++)
        {
            var next=contacts[(head+History-1-i)%History];
            if (next.Stamp.Generation!=stamp.Generation || next.Stamp.Tick>stamp.Tick) continue;
            if (stamp.Tick-next.Stamp.Tick>lifetime) break;
            result.Add(next);
        }
        return result.ToArray();
    }

    internal ReadOnlySpan<BodyPose> Poses(Revision stamp)
    {
        var frame=samples[stamp.Tick%Frames];
        return frame.Stamp==stamp ? frame.Poses.AsSpan(0,frame.Count) : [];
    }
}

internal sealed partial class WorldView
{
    internal BodyVisuals? Physics {get;private set;}
    internal void ShowBodies(BodyVisuals? data)
    {
        Physics=data;
        overlay.InvalidateVisual();
    }

    private sealed partial class Gizmo
    {
        private static readonly Pen DynamicPen=new(Brush("#76f2c3"),1.5),QuietPen=new(Brush("#8395b8"),1.15),
            SensorPen=new(Brush("#cda7ff"),1.55),DraftPen=new(Brush("#ffb160"),1.8),ForcePen=new(Brush("#ffdc7f"),2),
            FloorPen=new(Brush("#83c8ff"),1.3),VelocityPen=new(Brush("#fd8da0"),1.65);

        private void DrawPhysics(DrawingContext dc,BodyVisuals frame)
        {
            foreach (var item in frame.Outlines)
            {
                var world=item.World;
                if (item.Id==view.preview.Object && view.gesture!=null) world=view.preview.Local;
                if (item.Definition is {} body)
                {
                    var color=item.Pending ? DraftPen : item.Suspended ? QuietPen :
                        (body.Flags&BodyFlags.Sensor)!=0 ? SensorPen : body.Motion==BodyMotion.Static ?
                        FloorPen : item.Awake ? DynamicPen : QuietPen;
                    DrawCollider(dc,body.Shape,world,color);
                }
                else if (Camera.Depth(world.Translation)>.05f)
                    dc.DrawEllipse(Fore,null,P(Camera.Project(world.Translation)),3,3);
                if (item.Velocity!=Vector3.Zero)
                    Line(dc,VelocityPen,world.Translation,world.Translation+item.Velocity*.15f);
            }
            foreach (var e in frame.Events)
            {
                var contact=e.Hit;
                if (contact.Transition!=ContactTransition.Added || Camera.Depth(contact.Point)<.05f) continue;
                var point=P(Camera.Project(contact.Point));
                dc.DrawEllipse(Black,contact.Sensor ? SensorPen : ForcePen,point,4,4);
                Line(dc,ForcePen,contact.Point,contact.Point+contact.Normal*.36f);
            }
        }

        private void DrawCollider(DrawingContext dc,Collider collider,Matrix4x4 world,Pen color)
        {
            void Segment(Vector3 a,Vector3 b)=>Line(dc,color,Vector3.Transform(a,world),Vector3.Transform(b,world));
            var d=collider.Size;
            if (!(d.X is >=.01f and <=10000) || !float.IsFinite(d.Y+d.Z)) return;
            if (collider.Type==ColliderKind.Box)
            {
                if (d.Y is <.01f or >10000 || d.Z is <.01f or >10000) return;
                for (int i=0;i<8;i++)
                {
                    var a=new Vector3((i&1)==0 ? -d.X : d.X,(i&2)==0 ? -d.Y : d.Y,(i&4)==0 ? -d.Z : d.Z);
                    if ((i&1)==0) Segment(a,a with {X=d.X});
                    if ((i&2)==0) Segment(a,a with {Y=d.Y});
                    if ((i&4)==0) Segment(a,a with {Z=d.Z});
                }
                return;
            }
            void Arc(Vector3 center,Vector3 u,Vector3 v,int steps=32)
            {
                var a=center+u;
                for (int i=1;i<=steps;i++)
                {
                    var (sin,cos)=MathF.SinCos(i*(MathF.Tau/32));
                    var b=center+u*cos+v*sin;
                    Segment(a,b);
                    a=b;
                }
            }
            var x=Vector3.UnitX*d.X;
            var y=Vector3.UnitY*d.X;
            var z=Vector3.UnitZ*d.X;
            if (collider.Type==ColliderKind.Sphere)
            {
                Arc(default,x,z);Arc(default,x,y);Arc(default,z,y);
            }
            else if (collider.Type==ColliderKind.Capsule && d.Y is >=.01f and <=10000)
            {
                var top=Vector3.UnitY*d.Y;
                Arc(top,x,z);Arc(-top,x,z);
                Arc(top,x,y,16);Arc(-top,x,-y,16);Arc(top,z,y,16);Arc(-top,z,-y,16);
                Segment(top+x,-top+x);Segment(top-x,-top-x);Segment(top+z,-top+z);Segment(top-z,-top-z);
            }
        }
    }
}
