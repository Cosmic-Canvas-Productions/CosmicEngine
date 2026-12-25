using System.Buffers;
using System.Numerics;

namespace Cosmic.Studio;

internal readonly record struct ContactMark(Revision Stamp,Contact Hit);
internal readonly record struct BodyOutline(ulong Id,Matrix4x4 World,BodyDefinition? Definition,Vector3 Velocity,
    bool Awake,bool Suspended,bool Pending=false);
internal sealed record BodyVisuals(Revision Stamp,BodyOutline[] Outlines,ContactMark[] Events);

// One visible page is sampled per observed tick. Keep the memory bound
// explicit and independent of simulation settings and scene population.
internal readonly record struct TraceLimits(int Page,int Frames,int History)
{
    internal static readonly TraceLimits Default=new(32,96,512);
    internal void Validate()
    {
        if (Page is <1 or >1024 || Frames is <1 or >4096 || History is <1 or >65536)
            throw new ArgumentOutOfRangeException(nameof(TraceLimits),
                "Use 1–1,024 bodies per page, 1–4,096 snapshots and 1–65,536 transitions.");
        if (Page*Frames>262144)
            throw new ArgumentOutOfRangeException(nameof(TraceLimits),
                "The page size times the snapshot count must be at most 262,144 body poses.");
    }
}

internal readonly record struct TraceCoverage(ulong Observed,ulong Skipped,ulong Transitions,int Retained,
    ulong BurstOmissions,ulong Evictions,int Poses,ulong PoseEvictions,int Offset,int BodiesOnPage,int Bodies,
    ulong? OldestTransition,ulong? MostRecentGap,string? Error)
{
    internal string Status =>
        $"{Observed:N0} ticks observed · {Skipped:N0} unobserved\n"+
        $"{Retained:N0} of {Transitions:N0} transitions kept · {BurstOmissions:N0} omitted in bursts · {Evictions:N0} overwritten";
    internal bool Incomplete=>Error!=null || Skipped!=0 || BurstOmissions!=0 || Evictions!=0;
}

internal readonly record struct TickCoverage(int Transitions,int Retained,ulong SkippedBefore,int Offset,
    int BodiesOnPage,int TotalBodies);

// Held under SceneTools.Commands. Contact history and the page of body
// poses used by a delayed renderer have independent retention windows.
// Observed ticks with zero transitions differ from skipped ticks and from
// transitions that have fallen outside the configured recording capacity.
internal sealed class PhysicsTrace(Session s)
{
    private sealed class Sample(int page)
    {
        internal readonly BodyPose[] Poses=new BodyPose[page];
        internal Revision Stamp;
        internal int Offset,Count,TotalBodies,Transitions;
        internal ulong TransitionEnd,SkippedBefore;
    }

    private static Sample[] Allocate(TraceLimits limits) =>
        Enumerable.Range(0,limits.Frames).Select(_=>new Sample(limits.Page)).ToArray();
    private Sample[] samples=Allocate(TraceLimits.Default);
    private Contact[] scratch=new Contact[TraceLimits.Default.History];
    private ContactMark[] contacts=new ContactMark[TraceLimits.Default.History];
    private int head,size,firstFrame,frames;
    private ulong observed,skipped,transitions,omitted,evicted,poseEvictions;
    private ulong? lastGap;
    internal TraceLimits Limits {get;private set;}=TraceLimits.Default;
    internal int Offset {get;private set;}
    internal int Count=>size;
    internal ulong Lost=>evicted+omitted;
    internal string? Error {get;private set;}
    internal PhysicsStats? Stats {get;private set;}
    internal Revision Last {get;private set;}
    internal TraceCoverage Coverage=>new(observed,skipped,transitions,size,omitted,evicted,frames,poseEvictions,
        Offset,frames==0 ? 0 : Frame(frames-1).Count,checked((int)(Stats?.Bodies ?? 0)),
        size==0 ? null : contacts[ContactIndex(0)].Stamp.Tick,lastGap,Error);

    private int ContactIndex(int index)=>(head+contacts.Length-size+index)%contacts.Length;
    private Sample Frame(int index)=>samples[(firstFrame+index)%samples.Length];

    internal void Reset()
    {
        head=size=firstFrame=frames=Offset=0;
        observed=skipped=transitions=omitted=evicted=poseEvictions=0;
        lastGap=null;
        Error=null;
        Stats=null;
        Last=default;
    }

    // Resize under the command gate. Keep the newest records and report
    // everything retired by shrinking either ring. Do not duplicate the
    // current tick's contacts when a page or its size changes.
    internal void Configure(TraceLimits next)
    {
        next.Validate();
        if (next==Limits) return;
        var resized=Allocate(next);
        var events=new ContactMark[next.History];
        var staging=new Contact[Math.Min(next.History,1024)];
        int keepFrames=Math.Min(frames,resized.Length);
        for (int i=0;i<keepFrames;i++)
        {
            var old=Frame(frames-keepFrames+i);
            var frame=resized[i];
            frame.Stamp=old.Stamp;
            frame.TransitionEnd=old.TransitionEnd;
            frame.Transitions=old.Transitions;
            frame.SkippedBefore=old.SkippedBefore;
            frame.Offset=old.Offset;
            frame.TotalBodies=old.TotalBodies;
            frame.Count=Math.Min(next.Page,old.Count);
            old.Poses.AsSpan(0,frame.Count).CopyTo(frame.Poses);
        }
        int keepEvents=Math.Min(size,events.Length);
        for (int i=0;i<keepEvents;i++) events[i]=contacts[ContactIndex(size-keepEvents+i)];
        evicted+=(ulong)(size-keepEvents);
        poseEvictions+=(ulong)(frames-keepFrames);
        Limits=next;
        samples=resized;
        scratch=staging;
        contacts=events;
        frames=keepFrames;
        firstFrame=0;
        size=keepEvents;
        head=size%contacts.Length;
        Offset=Offset/next.Page*next.Page;
        if (s.Project.State is { Playing:true } state) Capture(state.Revision);
    }

    internal void PageBy(int delta)
    {
        if (Stats is not {} status) return;
        int maximum=Math.Max(0,((int)status.Bodies-1)/Limits.Page);
        var page=Math.Clamp((long)Offset/Limits.Page+delta,0,maximum);
        Offset=(int)page*Limits.Page;
        Capture(s.Project.State.Revision);
    }

    internal void Capture(Revision stamp)
    {
        try
        {
            if (stamp.Generation!=Last.Generation || stamp.Tick<Last.Tick) Reset();
            var project=s.Project;
            var stats=project.PhysicsStatus(stamp);
            bool same=frames!=0 && stamp.Tick==Last.Tick;
            var frame=Frame(same ? frames-1 : frames);
            frame.Stamp=stamp;
            frame.Offset=Offset;
            frame.TotalBodies=checked((int)(stats?.Bodies ?? 0));
            frame.Count=project.CopyBodyPoses(stamp,Offset,frame.Poses);
            Stats=stats;
            if (same) { Last=stamp; return; }
            if (frames==samples.Length)
            {
                firstFrame=(firstFrame+1)%samples.Length;
                poseEvictions++;
            }
            else frames++;
            frame.SkippedBefore=stamp.Tick>Last.Tick ? stamp.Tick-Last.Tick-1 : 0;
            skipped+=frame.SkippedBefore;
            if (frame.SkippedBefore>0) lastGap=stamp.Tick-1;
            if (stamp.Tick>0) observed++;
            Last=stamp;

            int total=checked((int)(stats?.ContactEvents ?? 0));
            int start=Math.Max(0,total-contacts.Length);
            transitions+=(ulong)total;
            omitted+=(ulong)start;
            frame.TransitionEnd=transitions;
            frame.Transitions=total;
            // Keep the newest transitions, including the end of a burst
            // that is itself larger than the entire contact ring.
            for (int at=start;at<total;)
            {
                int n=project.CopyContacts(stamp,at,scratch.AsSpan(0,Math.Min(total-at,scratch.Length)));
                if (n==0) throw new InvalidOperationException("The contact capture ended early.");
                for (int i=0;i<n;i++)
                {
                    contacts[head]=new(stamp,scratch[i]);
                    head=(head+1)%contacts.Length;
                    if (size==contacts.Length) evicted++;
                    else size++;
                }
                at+=n;
            }
        }
        catch (Exception ex)
        {
            // Diagnostics must not interrupt a successfully committed tick.
            Error=$"Could not capture tick {stamp.Tick}. {ex.Message}";
            s.Tools.InspectTick=null;
        }
    }

    internal ContactMark[] Recent(int max,Revision stamp,ulong lifetime=ulong.MaxValue)
    {
        var result=new List<ContactMark>(Math.Min(size,max));
        for (int i=size-1;i>=0 && result.Count<max;i--)
        {
            var next=contacts[ContactIndex(i)];
            if (next.Stamp.Generation!=stamp.Generation || next.Stamp.Tick>stamp.Tick) continue;
            if (stamp.Tick-next.Stamp.Tick>lifetime) break;
            result.Add(next);
        }
        return result.ToArray();
    }

    private Sample? Find(Revision stamp)
    {
        if (stamp.Generation!=Last.Generation) return null;
        int low=0,high=frames;
        while (low<high)
        {
            int mid=(low+high)/2;
            var frame=Frame(mid);
            if (frame.Stamp.Tick<stamp.Tick) low=mid+1;
            else if (frame.Stamp.Tick>stamp.Tick) high=mid;
            else return stamp==frame.Stamp ? frame : null;
        }
        return null;
    }

    internal TickCoverage? At(Revision stamp)
    {
        if (Find(stamp) is not {} sample) return null;
        ulong oldest=transitions-(ulong)size;
        int kept=sample.TransitionEnd<=oldest ? 0 :
            (int)Math.Min((ulong)sample.Transitions,sample.TransitionEnd-oldest);
        return new(sample.Transitions,kept,sample.SkippedBefore,sample.Offset,sample.Count,sample.TotalBodies);
    }

    internal ReadOnlySpan<BodyPose> Poses(Revision stamp) =>
        Find(stamp) is {} frame ? frame.Poses.AsSpan(0,frame.Count) : [];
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
                    DrawCollider(dc,body.Shape,world,color,Math.Clamp(12000/frame.Outlines.Length,128,4096));
                    foreach (var joint in body.Joints)
                    {
                        var pivot=Vector3.Transform(joint.Pivot,world);
                        if (!Camera.InRange(pivot)) continue;
                        dc.DrawEllipse(Black,ForcePen,P(Camera.Project(pivot)),4,4);
                        var direction=Vector3.TransformNormal(joint.Axis,world);
                        if (joint.Kind==JointKind.Hinge) Line(dc,ForcePen,pivot-direction*.4f,pivot+direction*.4f);
                        if (joint.Kind==JointKind.Slider)
                            Line(dc,ForcePen,pivot+direction*joint.Minimum,pivot+direction*joint.Maximum);
                    }
                }
                else if (Camera.InRange(world.Translation))
                    dc.DrawEllipse(Fore,null,P(Camera.Project(world.Translation)),3,3);
                if (item.Velocity!=Vector3.Zero)
                    Line(dc,VelocityPen,world.Translation,world.Translation+item.Velocity*.15f);
            }
            foreach (var e in frame.Events)
            {
                var contact=e.Hit;
                if (contact.Transition!=ContactTransition.Added || !Camera.InRange(contact.Point)) continue;
                var point=P(Camera.Project(contact.Point));
                dc.DrawEllipse(Black,contact.Sensor ? SensorPen : ForcePen,point,4,4);
                Line(dc,ForcePen,contact.Point,contact.Point+contact.Normal*.36f);
            }
        }

        // A projected convex hull shows the silhouette without inventing
        // triangle edges. Limit the preview sample on dense source assets.
        private void Hull(DrawingContext dc,Collider shape,Matrix4x4 world,Pen pen,int detail)
        {
            var points=ArrayPool<Vector2>.Shared.Rent(detail);
            var path=ArrayPool<Vector2>.Shared.Rent(2*detail+1);
            try
            {
                int count=0;
                var vertices=shape.Vertices;
                int stride=Math.Max(1,(vertices.Length+detail-1)/detail);
                for (int i=0;i<vertices.Length;i+=stride)
                {
                    var p=Vector3.Transform(vertices[i],world);
                    if (Camera.InRange(p)) points[count++]=Camera.Project(p);
                }
                if (count<2) return;
                points.AsSpan(0,count).Sort(static (a,b)=>a.X==b.X ? a.Y.CompareTo(b.Y) : a.X.CompareTo(b.X));
                int end=0;
                void Extend(Vector2 point,int start)
                {
                    while (end-start>=2)
                    {
                        var a=path[end-1]-path[end-2];
                        var b=point-path[end-1];
                        if (a.X*b.Y-a.Y*b.X>0) break;
                        --end;
                    }
                    path[end++]=point;
                }
                for (int i=0;i<count;++i) Extend(points[i],0);
                int top=end-1;
                for (int i=count-2;i>=0;--i) Extend(points[i],top);
                for (int i=1;i<end;++i) dc.DrawLine(pen,P(path[i-1]),P(path[i]));
            }
            finally
            {
                ArrayPool<Vector2>.Shared.Return(points);
                ArrayPool<Vector2>.Shared.Return(path);
            }
        }

        private void DrawCollider(DrawingContext dc,Collider collider,Matrix4x4 world,Pen color,int detail=4096)
        {
            void Segment(Vector3 a,Vector3 b)=>Line(dc,color,Vector3.Transform(a,world),Vector3.Transform(b,world));
            if (collider.Type==ColliderKind.Compound)
            {
                int budget=Math.Max(8,detail/collider.Parts.Length);
                foreach (var part in collider.Parts)
                {
                    var local=Matrix4x4.CreateFromQuaternion(Quaternion.Normalize(part.Rotation));
                    local.Translation=part.Position;
                    DrawCollider(dc,part.Shape,local*world,color,budget);
                }
                return;
            }
            if (collider.Type==ColliderKind.ConvexHull) { Hull(dc,collider,world,color,detail);return; }
            if (collider.Type==ColliderKind.TriangleMesh)
            {
                var indices=collider.Indices;
                var points=collider.Vertices;
                int stride=3*Math.Max(1,(indices.Length/3+detail-1)/detail);
                for (int i=0;i<indices.Length;i+=stride)
                {
                    var a=points[(int)indices[i]];
                    var b=points[(int)indices[i+1]];
                    var c=points[(int)indices[i+2]];
                    Segment(a,b);Segment(b,c);Segment(c,a);
                }
                return;
            }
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
