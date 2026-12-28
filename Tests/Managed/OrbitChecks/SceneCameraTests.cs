using System.Numerics;
using System.Text.Json;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.VisualTree;
using Cosmic.Studio;
namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static void SelectionBranches()
    {
        (ulong Id,int Depth,bool Mesh)[] tree=[
            (1,0,false),(2,1,false),(3,2,true),(4,1,false),(5,2,false),(6,2,true),
            (7,1,false),(8,0,true),(9,1,false),(10,2,true)];
        List<ulong> empty=[];
        var roots=WorldView.FrameBranches([9,7,6,5,4,3,1,0],tree.Length,i=>tree[i],empty.Add,id=>id!=6);
        Require(roots.SequenceEqual([1ul,8ul]) && empty.Order().SequenceEqual([4ul,5ul,6ul,7ul]),
            "Nested framing missed empty origins, hidden geometry or an unselected mesh.");

        const int depth=8192;
        int visited=0;
        empty.Clear();
        roots=WorldView.FrameBranches(Enumerable.Range(0,depth).Reverse().ToArray(),depth,i=>
        {
            ++visited;
            return ((ulong)i+1,i,i==depth-1);
        },empty.Add);
        Require(roots.SequenceEqual([1ul]) && empty.Count==0 && visited==depth,
            "A deep selection must measure its geometry through one root.");
    }

    private static void SelectionFrustum()
    {
        var front=new Pose(new(0,0,9),Vector3.Zero,Vector3.UnitY,.8f,.025f,30);
        const float wide=16f/9;
        // A wide distant facade and a small near object. Combining the
        // nearest depth with the farthest corner would back up too far.
        Vector3[] points=[new(-40,-1,-12),new(40,1,-12),new(-.04f,.04f,12),new(.04f,-.04f,12)];
        (Vector3 Min,Vector3 Max) Measure(Matrix4x4 frame)
        {
            Require(Math.Abs(frame.GetDeterminant()-1)<5e-6f &&
                Vector3.Abs(frame.Translation)==Vector3.Clamp(Vector3.Abs(frame.Translation),Vector3.Zero,new(PhysicsLimits.Position)),
                "Selection measurement requires a valid rigid frame.");
            var min=new Vector3(float.MaxValue);
            var max=new Vector3(float.MinValue);
            foreach (var point in points)
            {
                var p=Vector3.TransformNormal(point-frame.Translation,Matrix4x4.Transpose(frame));
                min=Vector3.Min(min,p);
                max=Vector3.Max(max,p);
            }
            return (min,max);
        }
        Pose Check(Pose lens,float aspect,bool parallel=false)
        {
            var shot=WorldView.FitSelection(lens,aspect,parallel,Measure) ??
                throw new InvalidOperationException("Failed to fit a representable selection.");
            var pose=shot.Camera with {NearClip=Math.Min(lens.NearClip,shot.Clips.Near),
                FarClip=Math.Max(lens.FarClip,shot.Clips.Far)};
            var (min,max)=Measure(Matrix4x4.Identity);
            Require(ViewState.CanStore(pose) && pose.Target==min*.5f+max*.5f &&
                pose.AspectRatio==lens.AspectRatio && pose.Fov==lens.Fov,"Framing changed the lens or pivot.");
            var plane=new CameraPlane(pose,Vector2.Zero,2,parallel,2*aspect);
            float coverage=0;
            foreach (var p in points)
            {
                var clip=Vector2.Abs(plane.Project(p));
                Require(plane.InRange(p),"Framing clipped a selected depth.");
                coverage=Math.Max(coverage,Math.Max(clip.X/aspect,clip.Y));
            }
            Require(coverage<=.94f && (min==max || coverage>=.88f),
                $"Framing missed the projection margin ({coverage}).");
            return pose;
        }
        var fitted=Check(front,wide);
        Require(fitted.Eye.Z<46 && fitted.FarClip>front.FarClip,"Framing ignored per-object depth or the far plane.");
        Check(front with {Eye=new(-4,2,7),Up=new(.1f,1,-.3f)},1/wide);
        Check(front with {Fov=.04f,AspectRatio=2.39f},1/wide);
        Check(front,1/wide,true);
        var top=Check(front with {Eye=new(0,9,0),Up=-Vector3.UnitZ,OrthographicHeight=2,NearClip=0,
            AspectRatio=2.39f,Fov=1e-8f},1/wide,true);
        Require(top.NearClip==0 && top.OrthographicHeight>0,"Framing lost the orthographic lens.");
        points=[new(-.001f,-.002f,0),new(.001f,.002f,0)];
        Require(Check(front,wide).NearClip<front.NearClip,"A small model was clipped by the original near plane.");
        points=[new(200000,1000000,200000),new(200800,1000100,200300)];
        Check(front with {Eye=new(4,4,6)},wide);
        points=[new(-80000000,-1,0),new(80000000,1,0)];
        Check(front,1/wide,true);
        Require(WorldView.FitSelection(front,1/wide,false,Measure)==null,
            "An impossibly narrow perspective framing silently cropped the selection.");
        points=[new(2,3,4)];
        Check(front,wide);
        points=[new(0,0,ViewState.CoordinateLimit)];
        Require(WorldView.FitSelection(front,wide,false,Measure)==null,"Accepted an out-of-range eye.");
    }

    private static async Task FrameBeforeFirstScene(StudioWindow host,Vector3 expected)
    {
        var dock=host.Dock;
        var stamp=host.Session.Project.State.Revision;
        var tabs=new List<WorldView>();
        WorldView Hidden()
        {
            var tab=(WorldView)host.Workspaces.Add("scene","scene",edge:"center").Owner!;
            tabs.Add(tab);
            dock.Show("scene");
            Require(!tab.Loaded && tab.Orbit==null,"The hidden Scene already had a camera.");
            return tab;
        }
        async Task Reveal(WorldView tab)
        {
            dock.Show(tab.Id);
            await Until(()=>tab.Failed || tab.Loaded && tab.Displayed==tab.CameraVersion && tab.Shown.Stamp==stamp,
                "The newly visible Scene did not finish drawing.",90);
            Require(!tab.Failed,"The newly visible Scene failed.");
        }
        try
        {
            var first=Hidden();
            ulong version=first.CameraVersion;
            first.FrameSelected();
            first.FrameSelected();
            await Reveal(first);
            Require(first.Orbit?.Target==expected && first.CameraVersion==version+1,
                "Repeated framing before the first Scene frame must focus the selection exactly once.");

            var second=Hidden();
            second.FrameSelected();
            var manual=new Pose(new(1,2,9),Vector3.Zero,Vector3.UnitY,.8f,.025f,860);
            second.SetCamera(manual);
            await Reveal(second);
            Require(second.Orbit==manual,"Deferred framing replaced a later explicit camera.");
        }
        finally
        {
            dock.Show("scene");
            foreach (var tab in tabs) dock.Close(tab.Id);
        }
    }

    private static async Task SceneCameraRange(StudioWindow host,ulong id)
    {
        SelectionBranches();
        SelectionFrustum();
        var scene=host.Scene;
        var s=host.Session;
        var initial=scene.Snapshot();
        s.Select(id);
        var revision=s.Project.State.Revision;
        string folder=s.Options.Check!;
        var events=new List<object>();
        async Task Rendered()
        {
            await Until(()=>scene.Failed || scene.Loaded && scene.Displayed==scene.CameraVersion,
                "No Scene frame after camera movement.",90);
            Require(!scene.Failed,"Scene failed while navigating at a scale boundary.");
        }
        Pose Checkpoint(string step)
        {
            Pose pose=scene.ActiveCamera!.Value;
            var state=scene.Snapshot();
            events.Add(new{step,state,radius=Vector3.Distance(pose.Target,pose.Eye)});
            File.WriteAllText(Path.Combine(folder,"CameraRange.json"),JsonSerializer.Serialize(events,Json));
            var saved=JsonSerializer.Deserialize<ViewState>(JsonSerializer.Serialize(state,Json),Json)!;
            Require(saved.Unpack()==pose && s.Project.State.Revision==revision,"Viewpoint failed its round trip.");
            return pose;
        }
        await Rendered();
        var pointer=new Mouse(scene.Area,MouseButton.Middle);
        var center=scene.Region().Center;
        scene.FrameSelected();
        await Rendered();
        var framed=Checkpoint("Selection");
        pointer.Wheel(center,-120);
        var far=Checkpoint("Large wheel delta");
        Require(far.Target==framed.Target && Vector3.Distance(far.Eye,far.Target)>Vector3.Distance(framed.Eye,framed.Target),
            "Zoom lost its pivot or did not respond.");
        await Rendered();
        scene.Bookmark();
        var snapshot=scene.Snapshot();
        scene.SetCamera(null);
        scene.Restore(snapshot);
        scene.Recall();
        Require(Checkpoint("Bookmark")==far,"Distant bookmark did not reopen.");
        await Rendered();
        scene.FrameSelected();
        await Rendered();
        var reset=Checkpoint("Refocus");
        Require(reset.Target==framed.Target && reset.NearClip==framed.NearClip && reset.FarClip==framed.FarClip,
            "Framing lost the pivot or retained the temporary clipping range.");

        var malformed=scene.Snapshot() with { Bookmark=ViewState.Pack(framed with {Eye=framed.Target}) };
        try { scene.Restore(malformed); throw new Exception("Accepted a collapsed bookmark."); }
        catch (InvalidDataException) {}
        try { scene.SetCamera(framed with {Up=(framed.Eye-framed.Target)*32}); throw new Exception("Accepted parallel up."); }
        catch (InvalidOperationException) {}
        Require(Checkpoint("Rejected bad views")==reset,"Invalid viewpoint changed the live camera.");

        var origin=new Pose(new(0,0,9),Vector3.Zero,Vector3.UnitY,.8f,.025f,860);
        scene.SetCamera(origin);
        for (int i=0;i<140;i++) pointer.Wheel(center,-1);
        var end=Checkpoint("Repeated wheel");
        pointer.Wheel(center,-1e6);
        Require(Checkpoint("Wheel saturation")==end,"Zoom drifted at the boundary.");
        pointer.Wheel(center,1);
        var returned=Checkpoint("Reverse wheel");
        Require(returned.Eye.Z<end.Eye.Z && returned.Target==origin.Target,"Zoom got stuck at the boundary.");
        pointer.Down(center);
        pointer.Move(center+new Avalonia.Point(1e6,1e6));
        pointer.Up(center);
        Require(Checkpoint("Pan limit")==returned,"Out-of-range pan escaped the camera limit.");
        scene.SetCamera(origin with {OrthographicHeight=4,NearClip=0});
        scene.Projection(true);
        var drag=new Mouse(scene.Area,MouseButton.Right);
        drag.Down(center,KeyModifiers.Alt);
        drag.Move(center+new Avalonia.Point(0,5000));
        drag.Up(center);
        var wide=Checkpoint("Orthographic drag");
        Require(wide.Eye.Z>origin.Eye.Z && wide.OrthographicHeight>4 && wide.NearClip==0,"Orthographic zoom lost its lens.");
        await Rendered();
        pointer.Wheel(center,1e6);
        var close=Checkpoint("Close orthographic limit");
        Require(close.OrthographicHeight>0 && close.Eye.Z<origin.Eye.Z && close.FarClip==origin.FarClip,
            "Orthographic zoom did not recover its original clip planes.");
        await Rendered();
        scene.Projection(false);
        var tiny=Checkpoint("Perspective conversion");
        Require(tiny.NearClip>0 && tiny.OrthographicHeight==0,"Perspective conversion retained an orthographic lens.");
        await Rendered();
        // An authored lens can precede the free-camera projection setting.
        // The new orbit, toolbar and saved state must agree on the first frame.
        scene.SetCamera(origin with {OrthographicHeight=4,NearClip=0});
        Require(!scene.Settings.Parallel,"Expected a perspective free-camera setting before framing.");
        scene.FrameSelected();
        await Rendered();
        await Flush();
        Require(scene.Settings.Parallel && scene.Snapshot().Settings?.Parallel==true &&
            Checkpoint("Authored orthographic framing").OrthographicHeight>0 &&
            scene.Root.GetVisualDescendants().OfType<TextBlock>().Any(label=>label.Text=="Orthographic"),
            "The framed orthographic lens and projection toolbar disagree.");
        scene.SetCamera(origin);
        scene.FrameSelected();
        await Rendered();
        Require(scene.Settings.Parallel && scene.Orbit?.OrthographicHeight>0,
            "Framing a parallel view with implicit height switched to perspective.");
        scene.Restore(initial);
        await Rendered();
        await FrameBeforeFirstScene(host,framed.Target);
        await Rendered();
        Console.WriteLine("Passed Scene camera range and stored viewpoint checks.");
    }
}
