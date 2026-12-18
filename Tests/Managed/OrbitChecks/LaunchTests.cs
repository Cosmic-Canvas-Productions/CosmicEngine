using System.Diagnostics;
using System.Text.Json;
using Avalonia.Threading;
using Cosmic.Studio;
using Dispatch=Avalonia.Threading.Dispatcher;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // Calibrate once against the Windows process creation time to include
    // CLR/desktop setup. Use the monotonic counter for every later interval.
    private static Func<long,double> ProcessClock()
    {
        using var process=Process.GetCurrentProcess();
        var started=process.StartTime.ToUniversalTime();
        long origin=Stopwatch.GetTimestamp();
        double age=(DateTime.UtcNow-started).TotalMilliseconds;
        return at=>age+Stopwatch.GetElapsedTime(origin,at).TotalMilliseconds;
    }

    private static int LaunchHome(string folder)
    {
        if (Directory.EnumerateFileSystemEntries(folder).Any()) throw new IOException("Choose a fresh launch folder.");
        var ms=ProcessClock();
        int result=Program.Start(["--start","--profile",Path.Combine(folder,"Profile")],async start=>
        {
            await Dispatch.UIThread.InvokeAsync(()=>{},DispatcherPriority.Background);
            var report=new{homeMs=ms(Stopwatch.GetTimestamp()),start.RenderScaling,start.ClientSize.Width,start.ClientSize.Height};
            Require(start.IsVisible && !start.Busy && start.Report==null,"Project home unavailable.");
            StudioWindow.Capture(start.Shell,Path.Combine(folder,"Home.png"));
            File.WriteAllText(Path.Combine(folder,"Home.json"),JsonSerializer.Serialize(report,Json));
        });
        if (result==0) NewMeridian(Directory.GetCurrentDirectory(),folder);
        return result;
    }

    private static int LaunchProject(string folder,int pass)
    {
        var ms=ProcessClock();
        string output=Path.Combine(folder,"Session-"+pass);
        return Program.Launch(["--project",Path.Combine(folder,"Meridian"),"--trust-project","--raster",
            "--cache",Path.Combine(folder,"Cache"),"--profile",Path.Combine(folder,"Profile"),"--check",output],async host=>
        {
            var s=host.Session;
            var build=s.Game!.Last!;
            Require(s.Ready && s.Project.State.Count==22 && host.Scene.FirstPresented>0 &&
                build.Succeeded && s.ActiveCode!=null,"Missing scene or gameplay code on launch. "+s.CompilerOutput);
            double services=ms(host.ServicesAt),arrival=ms(host.Scene.FirstPresented);
            bool initial=s.Dirty;
            long play=Stopwatch.GetTimestamp();
            host.Invoke("play");
            Require(s.State.Playing && s.Player.Stream.Running,"Play was unavailable on launch.");
            await Until(()=>host.Game.Failed || host.Game.Shown.Stamp.Generation==s.State.Revision.Generation &&
                host.Game.LastPresented>=play,"Missing initial Play frame");
            Require(!host.Game.Failed,"First Game view failed.");
            double firstPlay=Stopwatch.GetElapsedTime(play,host.Game.FirstPresented).TotalMilliseconds;
            host.Invoke("play");
            Require(firstPlay>0 && !s.State.Playing && s.Dirty==initial,"Play changed the edit document or startup preview.");
            using var process=Process.GetCurrentProcess();
            var data=new{pass,objects=s.Project.State.Count,panels=host.Dock.Panels.Count(),host.RenderScaling,
                build.Cached,build.Active,buildMs=build.Milliseconds,creatingMs=ms(host.CreatingAt),
                openedMs=ms(host.OpenedAt),servicesMs=services,sceneMs=arrival,readyMs=Math.Max(services,arrival),
                firstPlayMs=firstPlay,peakBytes=process.PeakWorkingSet64};
            File.WriteAllText(Path.Combine(output,"Arrival.json"),JsonSerializer.Serialize(data,Json));
        });
    }
}
