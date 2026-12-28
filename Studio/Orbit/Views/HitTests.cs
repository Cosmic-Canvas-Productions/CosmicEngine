using System.Numerics;
using System.Runtime.InteropServices;
using Avalonia.VisualTree;

namespace Cosmic.Studio;
[StructLayout(LayoutKind.Sequential)]
internal readonly record struct SurfacePoint(Vector3 World,float Depth,Vector3 Vertex,uint HasVertex,uint MaterialSlot);
internal readonly record struct SurfaceHit(ulong Object,SurfacePoint Point,Revision Stamp,ulong Camera);
internal sealed class ViewProbe(bool nearest,Vector4? box=null)
{
    internal readonly TaskCompletionSource<SurfaceHit> Done=new(TaskCreationOptions.RunContinuationsAsynchronously);
    internal readonly bool Nearest=nearest;
    internal readonly Vector4? Box=box;
    internal ulong[] Objects=[];
    internal void Stale()=>Done.TrySetException(new InvalidOperationException("The view or scene changed. Pick again."));
}
internal static unsafe partial class Host
{
    [LibraryImport(Library)] internal static partial int cosmic_view_pick_display(nint view,float u,float v,out ulong id);
    [LibraryImport(Library)] internal static partial int cosmic_view_point(nint view,uint nearest,out SurfacePoint result);
    [LibraryImport(Library)] internal static partial int cosmic_view_exclude(nint view,ulong* ids,uint length);
    [LibraryImport(Library)] internal static partial int cosmic_view_box(nint view,float left,float top,float right,float bottom,
        ulong* ids,uint capacity,out uint count);
}
internal sealed unsafe partial class Display
{
    internal void Exclude(ulong[] ids)
    {
        fixed (ulong* ptr=ids) Native.Check(Host.cosmic_view_exclude(view,ptr,(uint)ids.Length));
    }
    internal ulong PickDisplay(Vector2 uv)
    {
        Native.Check(Host.cosmic_view_pick_display(view,uv.X,uv.Y,out var id));
        return id;
    }
    internal SurfacePoint Hit(bool nearest)
    {
        Native.Check(Host.cosmic_view_point(view,nearest ? 1u : 0u,out var data));
        return data;
    }
    internal ulong[] InBox(Vector4 bounds)
    {
        ulong[] ids=new ulong[256];
        while (true)
        {
            uint count;
            fixed (ulong* ptr=ids)
                Native.Check(Host.cosmic_view_box(view,bounds.X,bounds.Y,bounds.Z,bounds.W,ptr,(uint)ids.Length,out count));
            if (count<=ids.Length) return count==ids.Length ? ids : ids.AsSpan(0,(int)count).ToArray();
            if (count>Project.MaximumSceneObjects) throw new InvalidOperationException("Unexpected box selection size.");
            ids=new ulong[count];
        }
    }
}

internal sealed partial class Session
{
    internal void SelectMany(IEnumerable<ulong> ids,bool extend=false)
    {
        lock (Tools.Commands)
        {
            var next=(extend ? Selection.Concat(ids) : ids).Distinct().Take(Tree.Objects.Count+1).ToArray();
            if (next.Length>Tree.Objects.Count) throw new InvalidOperationException("Selection exceeds the current document.");
            if (next.Any(id=>id==0 || !Tree.Objects.TryGetValue(id,out _))) throw new InvalidOperationException("Selection changed.");
            if (!Project.State.Playing) SelectInEditor(next.LastOrDefault());
            else if (State.Revision.Generation!=Project.State.Revision.Generation)
                throw new InvalidOperationException("Wait for the new play world before selecting a group.");
            Selection.Clear();
            Selection.AddRange(next);
        }
        Refresh();
    }
}

internal sealed partial class WorldView
{
    private ViewProbe? pendingProbe;
    private ulong pickSequence;
    private Vector2? boxStart;
    private Point boxCursor;
    private ulong boxCamera;
    private Revision boxRevision;
    private ulong[]? excluded;
    private HashSet<ulong>? isolated;
    private Outline? isolatedTree;
    private ulong isolatedStructure;
    private bool vertexSnap,surfaceSnap;
    internal bool Isolated=>isolated!=null;
    internal SurfaceHit? LastPick {get;private set;}
    internal void Isolate()
    {
        if (Game || session.State.Playing || isolated==null && session.Selection.Count==0)
            throw new InvalidOperationException("Select objects to isolate in an edit view.");
        isolated=isolated!=null ? null : session.Selection.ToHashSet();
        RebuildFilter();
        InvalidateView();
        Toolbar();
    }
    private void OnVisibility()
    {
        RebuildFilter();
        InvalidateView();
    }
    private void OnSceneReplaced()
    {
        // Object IDs are local to the document. CheckVisibility follows
        // this notification and rebuilds the combined mask for the new one.
        isolated=null;
        isolatedTree=null;
    }
    private void RebuildFilter()
    {
        var tree=session.Tree;
        // Adding a branch also changes the world generation. Keep the
        // surviving roots by ID across edits and undo in the same scene.
        if (session.State.Playing) isolated=null;
        if (isolated!=null)
        {
            isolated.RemoveWhere(id=>!tree.Objects.ContainsKey(id));
            if (isolated.Count==0) isolated=null;
        }
        isolatedTree=isolated==null ? null : tree;
        if (isolated==null)
        {
            excluded=session.Mask.IsEmpty ? null : session.Mask.ToArray();
            return;
        }
        var hide=new List<ulong>();
        int depth=int.MaxValue;
        for (int i=0;i<tree.Objects.Count;i++)
        {
            var visit=tree.Order(i);
            var node=tree.At(visit.Slot);
            if (visit.Depth<=depth) depth=isolated.Contains(node.Id) ? visit.Depth : int.MaxValue;
            if (depth==int.MaxValue && node.Mesh) hide.Add(node.Id);
        }
        isolatedStructure=tree.Structure;
        excluded=hide.Concat(session.Mask.ToArray()).Distinct().Order().ToArray();
    }
    // The renderer only needs mesh IDs. A transform handle can also
    // belong to a group with no mesh, including a placed model's root.
    private bool ShowsSelection(ulong id)
    {
        if (session.Hidden(id)) return false;
        if (isolated==null) return true;
        while (id!=0 && session.Tree.Objects.TryGetValue(id,out var node))
        {
            if (isolated.Contains(id)) return true;
            id=node.Parent;
        }
        return false;
    }
    private void ResetPicks()
    {
        ++pickSequence;
        pendingProbe?.Stale();
        pendingProbe=null;
        pick=null;
        boxStart=null;
        LastPick=null;
    }
    internal Vector2 UV(Point point)
    {
        var region=Region();
        return new((float)((point.X-region.X)/region.Width),(float)((point.Y-region.Y)/region.Height));
    }
    internal Task<SurfaceHit> Probe(Vector2 uv,bool nearest=false)=>Pick(uv,new(nearest));
    private Task<SurfaceHit> Pick(Vector2 uv,ViewProbe probe,bool allowGame=false)
    {
        if ((Game && !allowGame) || Failed || !Loaded || !Area.IsAttachedToVisualTree() || !Area.IsEffectivelyVisible ||
            !(uv.X>=0 && uv.Y>=0 && uv.X<1 && uv.Y<1) || gesture!=null || session.State.Playing ||
            Displayed!=CameraVersion || Shown.Stamp!=session.Project.State.Revision)
            throw new InvalidOperationException("Wait for a current frame and pick inside the image.");
        ResetPicks();
        pendingProbe=probe;
        pickStamp=Shown.Stamp;
        pick=uv;
        Schedule();
        return probe.Done.Task;
    }
    // Inspect the exact displayed frame. A shared Game bitmap can
    // belong to another channel. Path-traced frames always have one owner.
    private bool InspectDisplay()
    {
        if (dirty || cut || Displayed!=CameraVersion || !channel.OwnsDisplay || channel.Frame.Stamp!=Shown.Stamp)
            return false;
        if (PathSamples==0 && (Game || pendingProbe==null)) return false;
        var prior=channel.Request;
        if (prior.Camera!=Displayed || prior.PrepareOnly || prior.Probe!=null && !prior.InspectOnly) return false;
        uint flags=prior.Draw.Flags & ~DisplayRequest.Pick;
        if (pendingProbe?.Box==null) flags|=DisplayRequest.Pick;
        queue.Submit(channel,prior with
        {
            Draw=prior.Draw with {Flags=flags,Pointer=pick.GetValueOrDefault()},Sequence=pickSequence,
            Extend=extendPick,Probe=pendingProbe,InspectOnly=true,Refresh=RenderQueue.RefreshPolicy.Exact
        });
        pendingProbe=null;
        pick=null;
        return true;
    }

    private void ResolvePick(RenderQueue.Presentation result)
    {
        var request=result.Request;
        var frame=result.Frame;
        if (request.Probe==null && (request.Draw.Flags&DisplayRequest.Pick)==0) return;
        lock (session.Tools.Commands)
        {
            if (request.Sequence!=pickSequence || request.Camera!=CameraVersion || frame.Stamp!=request.World ||
                frame.Stamp!=session.Project.State.Revision || session.Project.State.Playing)
            {
                request.Probe?.Stale();
                return;
            }
            var hit=new SurfaceHit(frame.Picked,result.Point,frame.Stamp,request.Camera);
            LastPick=hit;
            if (request.Probe!=null) request.Probe.Done.TrySetResult(hit);
            else session.Select(frame.Picked,request.Extend);
        }
    }
    private void BoxBegin(Point point)
    {
        ResetPicks();
        boxStart=Cursor(point);
        boxCursor=point;
        boxCamera=CameraVersion;
        boxRevision=Shown.Stamp;
    }
    private async Task BoxEnd(Point point,bool extend)
    {
        if (boxStart is not {} start) return;
        boxStart=null;
        overlay.InvalidateVisual();
        if (boxCamera!=CameraVersion || boxRevision!=Shown.Stamp) return;
        var a=UV(new(start.X,start.Y));
        if (Vector2.DistanceSquared(start,Cursor(point))<16)
        {
            extendPick=extend;
            pickStamp=Shown.Stamp;
            pick=a;
            Schedule();
            return;
        }
        var b=Vector2.Clamp(UV(point),Vector2.Zero,Vector2.One);
        var min=Vector2.Min(a,b);
        var max=Vector2.Max(a,b);
        var probe=new ViewProbe(false,new(min.X,min.Y,max.X,max.Y));
        var hit=await Pick(a,probe);
        lock (session.Tools.Commands)
        {
            if (hit.Camera!=CameraVersion || hit.Stamp!=session.Project.State.Revision || disposed) return;
            session.SelectMany(probe.Objects,extend);
        }
    }
    internal async Task SnapTo(Vector2 uv,bool vertex)
    {
        TransformSelection targets;
        lock (session.Tools.Commands) targets=new(session,Tool.Move);
        var hit=await Probe(uv,vertex);
        lock (session.Tools.Commands)
        {
            if (disposed || hit.Camera!=CameraVersion || hit.Stamp!=session.Project.State.Revision ||
                hit.Stamp!=targets.Stamp || !session.Selection.SequenceEqual(targets.Objects))
                throw new InvalidOperationException("The snap target changed.");
            if (hit.Object==0 || targets.Carries(session,hit.Object) || hit.Point.Depth<=0)
                throw new InvalidOperationException("Choose another object's visible surface.");
            if (vertex && hit.Point.HasVertex==0) throw new InvalidOperationException("The picked surface has no vertex data.");
            var delta=(vertex ? hit.Point.Vertex : hit.Point.World)-targets.Active.World.Translation;
            var changes=targets.Changes(targets.Transform(Matrix4x4.CreateTranslation(delta),Tool.Move));
            if (changes.Length!=0) session.Edit((tools,_)=>tools.TransformBatch(targets.Revision,changes));
        }
    }
    private void SnapNext(bool vertex)
    {
        vertexSnap=vertex;
        surfaceSnap=true;
        actionBox.IsVisible=true;
        action.Text=(vertex ? "Vertex" : "Surface")+" snap     Align the active pivot to another mesh     Esc to cancel";
        Area.Focus();
    }
}
