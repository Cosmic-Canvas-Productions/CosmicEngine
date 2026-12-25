using Cosmic.Studio;
using Avalonia.Controls;
using System.Diagnostics;
using System.Text.Json;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static async Task Cadence(StudioWindow host)
    {
        var s=host.Session;
        var scene=host.Scene;
        var game=host.Game;
        var results=new List<object>();
        var report=Path.Combine(s.Options.Check!,"Cadence.json");
        var screens=host.Screens.All.Select(screen=>new{screen.DisplayName,hz=Frequency(screen),
            automatic=DisplayCadence.Automatic(screen)}).ToArray();
        foreach (var screen in screens)
            if (screen.hz>1) Require(screen.hz==screen.automatic,"Wrong automatic display rate.");
        host.Invoke("play");
        var generation=s.Project.State.Revision.Generation;
        async Task Sample(int requested,int frames,bool split=false)
        {
            game.Configure(game.Settings with {Limit=requested});
            int warm=game.Presentations;
            Require(game.Rate==0,"Game retained a previous frame rate after a cadence change.");
            // Measure the first complete window independently. The initial
            // presentation is its time origin and contributes no interval.
            long first=0;
            double expected=0,displayed=0;
            void Observe(WorldView view)
            {
                if (first==0) first=view.LastPresented;
                if (displayed!=0 || view.Rate<=0) return;
                displayed=view.Rate;
                expected=(view.Presentations-warm-1)/Stopwatch.GetElapsedTime(first,view.LastPresented).TotalSeconds;
            }
            game.Presented+=Observe;
            try {await Until(()=>displayed>0 && game.Presentations>=warm+15,"Cadence warmup failed.");}
            finally {game.Presented-=Observe;}
            Require(Math.Abs(expected-displayed)<.0001,
                $"FPS indicator counted {displayed:F2} instead of {expected:F2} on the first window.");
            int limit=game.SampleLimit;
            Require(s.Player.RequestEveryTick==DisplayCadence.EveryTick(game.FrameLimit),"A hidden view changed frame demand.");
            var sceneFrames=new List<(long Timestamp,ulong Camera,int Limit,ulong Requested,ulong Drawn)>();
            void SceneFrame(WorldView view)
            {
                sceneFrames.Add((view.LastPresented,view.CameraVersion,view.FrameLimit,
                    view.Delivery.RequestTick,view.Shown.Stamp.Tick));
            }
            var metrics=new Pace();
            ulong start=game.Shown.Stamp.Tick;
            long time=game.LastPresented;
            metrics.Record(game);
            game.Presented+=metrics.Record;
            scene.Presented+=SceneFrame;
            try {await Until(()=>metrics.Count>=frames,"Incomplete frame window.");}
            finally {game.Presented-=metrics.Record;scene.Presented-=SceneFrame;}
            double duration=Stopwatch.GetElapsedTime(time,game.LastPresented).TotalSeconds;
            // Use one time window for both views. The dispatcher can deliver
            // more Scene frames between the final Game draw and this callback.
            var measured=sceneFrames.Where(row=>row.Timestamp>time && row.Timestamp<=game.LastPresented).Select(row=>
                new{row.Camera,row.Limit,row.Requested,row.Drawn}).ToArray();
            double gameHz=metrics.Count/duration,sceneHz=measured.Length/duration;
            double simulation=(game.Shown.Stamp.Tick-start)/duration;
            results.Add(new{requested,target=game.FrameLimit,limit,split,gameHz,sceneHz,simulation,expected,displayed,
                metrics.Data,sceneFrames=measured,dropped=s.Player.Stream.Dropped});
            File.WriteAllText(report,JsonSerializer.Serialize(new{screens,results},Json));
            Require(s.State.Revision.Generation==generation && s.Player.Stream.Running && !scene.Failed && !game.Failed,
                "Frame pacing changed the running game.");
            Require(simulation is >110 and <130 && gameHz<limit*1.12 && gameHz>limit*.64,
                $"Expected {limit} previews per second, measured {gameHz:F2} with a {simulation:F2} Hz clock.");
            Require(split ? sceneHz is >18 and <34 : sceneHz==0,
                $"Scene target {scene.FrameLimit}, received {sceneHz:F2} Hz with Game at {gameHz:F2} Hz. Split={split}.");
        }
        await Sample(0,120);
        s.PauseResume();
        await Until(()=>!s.Player.Stream.Running && game.Shown.Stamp==s.Project.State.Revision,
            "The Game view did not pause.");
        Require(game.Rate==0,"Paused Game retained its live rate.");
        s.Step();
        await Until(()=>game.Shown.Stamp==s.Project.State.Revision,"Game never presented the paused step.");
        Require(game.Rate==0,"A paused step advanced the live FPS window.");
        s.PauseResume();
        await Until(()=>s.Player.Stream.Running && game.Rate>0,"FPS measurement did not resume.");
        Console.WriteLine("Passed FPS reset during pause, step and resume.");
        await Sample(15,35);
        await Sample(30,75);
        await Sample(60,150);
        await Sample(120,360);
        var state=host.WindowState;
        host.WindowState=WindowState.Minimized;
        await Until(()=>host.WindowState==WindowState.Minimized && !s.Player.RequestEveryTick,"High refresh demand while minimized.");
        await Task.Delay(200);
        var before=game.Presentations;
        var tick=s.Project.State.RunTick;
        await Task.Delay(500);
        var advance=s.Project.State.RunTick-tick;
        Require(game.Rate==0,"Hidden Game retained a live FPS reading.");
        Require(game.Presentations==before && advance>20,"Minimizing should stop redraws but preserve Play.");
        host.WindowState=state;
        await Until(()=>s.Player.RequestEveryTick && game.Presentations>=before+30,"Did not resume after restoring the window.");
        Console.WriteLine($"Passed minimized window, {advance} ticks, zero redraws and restoration to 120 fps.");
        scene.Configure(scene.Settings with {Limit=30});
        host.Dock.Show("scene");
        int fresh=scene.Presentations;
        await Until(()=>scene.Presentations>fresh+6,"Scene did not resume.");
        Require(!s.Player.RequestEveryTick,"Hidden Game still requesting 120 Hz.");
        host.Dock.Float("game");
        await Flush();
        await Sample(120,300,true);
        await Sample(60,120,true);
        host.Dock.Dock("game","scene");
        host.Invoke("play");
        await Until(()=>!s.State.Playing && scene.Shown.Stamp==s.Project.State.Revision,"Edit view not restored.");
        Require(game.Rate==0,"Stopping Play retained a live FPS reading.");
        Require(!s.Player.RequestEveryTick,"High refresh demand survived detachment.");

        // Stop from another surface while the owner is minimized. A hidden
        // Scene should defer the revision until its window is visible again.
        host.Dock.Float("game");
        s.PlayStop();
        await Until(()=>s.Player.Stream.Running && scene.Shown.Stamp.Generation==s.Project.State.Revision.Generation &&
            game.Shown.Stamp.Generation==scene.Shown.Stamp.Generation && scene.Shown.Stamp.Tick>0,"Split did not enter Play.");
        host.WindowState=WindowState.Minimized;
        await Until(()=>host.WindowState==WindowState.Minimized,"Owner did not minimize.");
        host.Dock.BringBack();
        await Task.Delay(250);
        int stopped=scene.Presentations;
        s.PlayStop();
        await Task.Delay(250);
        Require(!s.State.Playing && scene.Presentations==stopped && scene.Shown.Stamp!=s.Project.State.Revision,
            "The minimized scene rendered during Stop.");
        host.WindowState=state;
        await Until(()=>scene.Presentations>stopped && scene.Shown.Stamp==s.Project.State.Revision,
            "Scene did not apply the new edit revision after restore.");
        Console.WriteLine("Passed redock and Stop while minimized, deferred edit frame and restore.");
    }
}
