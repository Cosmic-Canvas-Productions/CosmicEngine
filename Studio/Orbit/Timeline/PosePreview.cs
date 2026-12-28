using System.Numerics;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

namespace Cosmic.Studio;

// Submission snapshots carry the same two fixed cursors for skinning and
// bone drawing. Never draw the next playhead above an earlier GPU frame.
internal sealed record PosePreview(DragPose Root,AnimationSample? Clip,Vector3[] Points,int[] Parents,
    Vector3[] Trail,int Highlight=-1,AnimationLayers Layers=default);

internal sealed unsafe partial class Display
{
    private UiFrame? design;
    private PosePreview? posePreview;
    private DragPose[]? gestureRoots;
    internal bool Sync(Project project,RenderQueue.Channel job,CancellationToken cancel)
    {
        var request=job.Request;
        posePreview=request.Pose;
        gestureRoots=request.GestureRoots;
        design=request.Design;
        try
        {
            return Sync(project,request.Draw,cancel,request.Gesture,request.Game,
                request.Refresh==RenderQueue.RefreshPolicy.Edit ? request.World : null,
                request.Refresh==RenderQueue.RefreshPolicy.Live,job);
        }
        finally {posePreview=null;gestureRoots=null;design=null;}
    }

    // WithAnimationHandle holds the project gate. A queued pose can
    // outlive its edit revision. Root-only takes have no clip sample.
    private bool PreviewCurrent=>posePreview!=null && preview.Object!=0 &&
        timeline!.State is {Playing:false} state && preview.Expected==state.Revision;

    private bool Audition(RuntimeHandle owner,uint slots,out nint result)
    {
        result=0;
        if (posePreview?.Clip is not {} cursor || !PreviewCurrent) return false;
        CharacterFrame data=new(new(preview.Object,0,cursor),posePreview.Layers);
        ViewMotion motion=new(0,(nint)(&data),0,1,slots,limits.SolverMiB,limits.UploadMiB ?? 0,limits.GpuMiB ?? 0);
        result=Publish(owner,&motion,0);
        GC.KeepAlive(posePreview);
        return true;
    }
}

internal sealed unsafe partial class SkeletonSampler:SafeHandleZeroOrMinusOneIsInvalid
{
    [StructLayout(LayoutKind.Sequential)]
    private struct Bone
    {
        internal Vector3 Point;
        internal uint Parent;
        internal nint Name;
        internal uint Bytes,Joint;
    }

    [LibraryImport("CosmicNative")] private static partial int cosmic_studio_pose(nint source,
        in CharacterFrame frame,Bone* points,uint length);

    private readonly Bone[] rows;
    private readonly int[] nodes;
    internal int Node(int joint)=>nodes[joint];
    internal readonly string[] Names;
    internal readonly int[] Parents;

    internal CharacterInfo Rig { get; }
    internal CharacterSource? Source { get; }

    internal SkeletonSampler(Project project,CharacterSource? source=null):base(true)
    {
        var rig=project.Character ?? throw new InvalidOperationException("Open a character project.");
        Rig=rig;
        Source=source;
        if (source!=null && !rig.Sources.Any(s=>ReferenceEquals(s,source)))
            throw new InvalidOperationException("The selected animation source changed.");
        if (sizeof(Bone)!=32 || rig.Nodes>65536) throw new InvalidDataException("Mismatched rig layout.");
        SetHandle(project.WithSceneHandle(owner=>
        {
            if (!ReferenceEquals(rig,project.Character)) throw new InvalidOperationException("The rig changed.");
            Native.Check(Host.cosmic_studio_assets(owner,out var view));
            return view;
        }));
        rows=new Bone[rig.Nodes];
        Read(default);
        // Keep authored controllers visible even on a camera or light
        // source without a skin. They remain distinct from true joints.
        var controls=rig.TransformTracks.Select(t=>(int)t.RigNode).ToHashSet();
        nodes=Enumerable.Range(source?.FirstNode ?? 0,source?.Nodes ?? rows.Length)
            .Where(i=>rows[i].Joint!=0 || controls.Contains(i)).ToArray();
        Names=new string[nodes.Length];
        Parents=new int[nodes.Length];
        var index=nodes.Select((node,i)=>(node,i)).ToDictionary(x=>x.node,x=>x.i);
        // Trace through unweighted control nodes, retaining the solved model
        // transforms. Memoize long, shared ancestry paths.
        var path=new List<uint>();
        for (int i=0;i<nodes.Length;i++)
        {
            var row=rows[nodes[i]];
            Names[i]=row.Bytes==0 ? (row.Joint==0 ? "Transform " : "Joint ")+nodes[i] : Marshal.PtrToStringUTF8(row.Name,(int)row.Bytes)!;
            int parent=-1;
            var at=row.Parent;
            path.Clear();
            while (at!=uint.MaxValue)
            {
                if (index.TryGetValue((int)at,out parent)) break;
                path.Add(at);
                parent=-1;
                at=rows[at].Parent;
            }
            foreach (var node in path) index[(int)node]=parent;
            Parents[i]=parent;
        }
    }

    private void Read(AnimationSample sample,AnimationLayers layers=default)
    {
        ObjectDisposedException.ThrowIf(IsClosed,this);
        var cursor=new CharacterFrame(new(0,0,sample),layers);
        fixed (Bone* data=rows)
            Native.Check(cosmic_studio_pose(handle,in cursor,data,(uint)rows.Length));
        if (layers.Count!=0) GC.KeepAlive(layers);
        GC.KeepAlive(this);
    }

    internal Vector3[] Sample(AnimationSample sample,Matrix4x4 world,AnimationLayers layers=default)
    {
        Read(sample,layers);
        var result=new Vector3[nodes.Length];
        for (int i=0;i<nodes.Length;i++) result[i]=Vector3.Transform(rows[nodes[i]].Point,world);
        return result;
    }

    protected override bool ReleaseHandle() {Host.cosmic_view_release(handle);return true;}
}

internal sealed partial class WorldView
{
    internal PosePreview? Audition {get; private set;}
    internal PosePreview? DisplayedPose {get; private set;}
    internal void ShowPose(PosePreview? value)
    {
        if (Game || Audition==null && value==null) return;
        Audition=value;
        ++CameraVersion;
        ResetPicks();
        dirty=true;
        Schedule();
    }

    private sealed partial class Gizmo
    {
        private static readonly Pen trailPen=new(Brush("#e6ffa95c"),1.8);
        private static readonly Pen bonePen=new(Brush("#c145d5ff"),2.6);
        private void DrawPose(DrawingContext dc,PosePreview frame)
        {
            void Bone(Vector3 a,Vector3 b,Pen color)
            {
                Line(dc,color,a,b);
            }
            for (int i=1;i<frame.Trail.Length;i++) Bone(frame.Trail[i-1],frame.Trail[i],trailPen);
            for (int i=0;i<Math.Min(4096,frame.Points.Length);i++)
            {
                int parent=frame.Parents[i];
                var point=frame.Points[i];
                if (parent>=0) Bone(point,frame.Points[parent],bonePen);
                if (Camera.InRange(point)) dc.DrawEllipse(Fore,null,P(Camera.Project(point)),2.3,2.3);
            }
            if ((uint)frame.Highlight<frame.Points.Length)
            {
                var joint=frame.Points[frame.Highlight];
                if (Camera.InRange(joint))
                    dc.DrawEllipse(Warn,new Pen(Black),P(Camera.Project(joint)),5,5);
            }
        }
    }
}
