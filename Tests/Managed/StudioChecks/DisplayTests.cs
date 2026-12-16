using Cosmic.Tools;
using Cosmic.Studio;
using System.IO;
using System.Numerics;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static void View(string root, string bin, string output)
    {
        Directory.CreateDirectory(output);
        var scene = Path.Combine(root,"Samples","Games","Relay","Assets","Game.scene.json");
        var catalog = Path.Combine(root,"Samples","Games","Orbit","Orbit.assets.json");
        var dll = Path.Combine(bin,"Relay",Cosmic.Tools.GameWorkspace.HostConfiguration,"Relay.dll");
        using var source = new ScriptSource(dll);
        using var project = source.Open(scene,catalog,null);
        var tools = new SceneTools(project,null,null,project.Actions,null,source);
        var options = new Options(scene,catalog,null,dll,true,null,null,Path.Combine(output,"Cache"),null,false,true,false);
        using (var display = new Display(options))
        {
            var request = new DisplayRequest(1280,720,DisplayRequest.Cut | DisplayRequest.Pick,8,
                default,new Vector2(.5f,.5f));
            var buffer = new uint[request.Width*request.Height];
            var before = project.State.Revision;
            Reject(() => display.Draw(request,buffer),"publish");
            display.Sync(project,request);
            tools.Rename(tools.Status().Revision,"1","Spin");
            var frame = display.Draw(request,buffer);
            Require(frame.Stamp == before && frame.Stamp != project.State.Revision && frame.HasCamera==1 &&
                frame.Errors==0 && frame.Picked != 0,"Invalid image, stamp or pick");
            var bitmap = BitmapSource.Create(1280,720,96,96,PixelFormats.Bgr32,null,buffer,1280*4);
            var encoder = new PngBitmapEncoder();
            encoder.Frames.Add(BitmapFrame.Create(bitmap));
            using (var file = File.Open(Path.Combine(output,"Frame.png"),FileMode.CreateNew))
                encoder.Save(file);
            Console.Error.WriteLine($"Studio display picked {frame.Picked} at the center");
            Reject(() => display.Draw(request,buffer.AsSpan(1)),"display request");
            Reject(() => display.Draw(request with { Pointer=Vector2.One },buffer),"outside");
            Reject(() => display.Draw(request with { Flags=DisplayRequest.Free },buffer),"camera");
            var current = tools.Undo(tools.Status().Revision);
            current = tools.ReloadAssets(current.Revision,default).GetAwaiter().GetResult();
            current = tools.Step(tools.Play(current.Revision).Revision,12,1);
            request = new DisplayRequest(640,360,0,1);
            display.Sync(project,request);
            frame = display.Draw(request,buffer.AsSpan(0,640*360));
            Require(frame.Stamp.Tick == 12 && frame.Stamp == project.State.Revision &&
                frame.Errors==0 && frame.Picked == 0,"Play frame missed");
            tools.Stop(current.Revision);
        }
        Require(Host.cosmic_view_errors() == 0,"Vulkan validation failed at shutdown");
        Console.Error.WriteLine("Studio display, pick, stale stamp, catalog reload, resize and play passed");
    }
}
