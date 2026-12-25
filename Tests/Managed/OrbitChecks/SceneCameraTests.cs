using System.Numerics;
using System.Text.Json;
using Avalonia.Input;
using Cosmic.Studio;
namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static async Task SceneCameraRange(StudioWindow host,ulong id)
    {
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
        scene.Restore(initial);
        await Rendered();
        Console.WriteLine("Passed Scene camera range and stored viewpoint checks.");
    }
}
