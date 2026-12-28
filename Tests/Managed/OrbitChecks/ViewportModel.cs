using System.Diagnostics;
using System.Numerics;
using System.Text.Json;
using Avalonia;
using Avalonia.Input;
using Avalonia.Threading;
using Avalonia.VisualTree;
using Cosmic.Studio;
using SkiaSharp;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // Reopen a populated copy with Game active. Check actual presentation
    // across the edit/runtime boundary, not just simulation ticks.
    private static async Task ViewportPlayGame(StudioWindow host)
    {
        var session=host.Session;
        var project=session.Project;
        var output=session.Options.Check ?? throw new ArgumentException("Supply --check for viewport evidence.");
        var tools=session.Tools;
        var stopped=tools.SetTrace(tools.ReadTrace(limit:0).Version,false);
        var startup=tools.CopyStoppedTrace(stopped.Version);
        File.WriteAllText(Path.Combine(output,"StartupTrace.json"),JsonSerializer.Serialize(startup,Json));
        var game=host.Game;
        var probe=new PaintProbe(game.Area);
        Require(game.Area.IsAttachedToVisualTree() && game.Area.IsEffectivelyVisible && game.Settled &&
            !project.State.Playing && game.Shown.HasCamera!=0,"Open a saved camera scene with Game active.");
        var edit=game.Shown.Camera;
        var count=project.State.Count;
        async Task Still(string phase)
        {
            await Until(()=>game.Failed || game.Settled,phase+" did not settle.",180);
            Require(!game.Failed && game.Shown.Errors==0 && game.Shown.HasCamera!=0,phase+" lost the Game camera.");
            await Flush();
            await VerifyPaint(game,probe,phase);
            using var image=File.Create(Path.Combine(output,phase+".png"));
            game.SaveImage(image);
        }
        await Still("Edit");
        var before=game.Presentations;
        session.PlayStop();
        await Until(()=>game.Failed || (game.Presentations>before && game.Shown.Stamp.Tick>0 &&
            game.Shown.Stamp.Generation==project.State.Revision.Generation),"Game did not start presenting.",180);
        Require(!game.Failed && project.State.Playing && game.Shown.HasCamera!=0,"Play failed or lost its camera.");
        var first=game.Shown.Stamp.Tick;
        var started=game.LastPresented;
        var pace=new Pace();
        bool lostCamera=false;
        void Observe(WorldView view)
        {
            lostCamera|=view.Shown.HasCamera==0;
            pace.Record(view);
        }
        game.Presented+=Observe;
        try
        {
            await Until(()=>game.Failed || lostCamera || (pace.Count>=4 && game.Shown.Stamp.Tick>first &&
                Stopwatch.GetElapsedTime(started,game.LastPresented).TotalSeconds>=2),
                "Game stopped updating during Play.",60);
            Require(!game.Failed && !lostCamera && game.Shown.Errors==0,"Play lost its camera or failed to render.");
        }
        finally {game.Presented-=Observe;}
        var last=game.Shown.Stamp.Tick;
        var draws=game.DrawRequests;
        var shown=game.Presentations;
        Require(!game.ShownSnapshot,"Continuous Play should present live frames.");
        session.PauseResume();
        var frozen=project.State;
        // Model the race even on hosts where the clock usually advances
        // past the last live frame before the Pause command arrives.
        var live=new RenderQueue.Submission(new(1280,720,0,1),frozen.Revision,game.CameraVersion,true,default,
            Refresh:RenderQueue.RefreshPolicy.Live);
        var sameTick=game.Shown with {Stamp=frozen.Revision};
        Require(WorldView.Accept(live,sameTick,frozen,game.CameraVersion,true) &&
            !WorldView.Accept(live,sameTick,frozen,game.CameraVersion,false) && !game.PausedGameFrame(),
            "Pause accepted a same-tick live sample as a frozen snapshot.");
        session.Refresh();
        await Still("Paused");
        session.Refresh();
        Require(game.Settled && game.ShownSnapshot && game.PausedGameFrame() && game.Shown.Stamp==frozen.Revision &&
            game.DrawRequests==draws+1 && game.Presentations==shown+1,
            "Pause must present exactly one snapshot of the frozen revision across repeated refreshes.");
        var paused=game.Shown.Stamp.Tick;
        session.Step();
        await Still("Stepped");
        Require(game.Shown.Stamp.Tick==paused+1,"The displayed Game did not advance one tick.");
        session.PlayStop();
        host.Dock.Show("game");
        await Still("Stopped");
        Require(!project.State.Playing && project.State.Count==count && game.Shown.Camera==edit,
            "Stop did not restore the authored Game camera and scene.");
        File.WriteAllText(Path.Combine(output,"Play.json"),
            JsonSerializer.Serialize(new{count,first,last,paused,pace=pace.Data},Json));
        Console.WriteLine($"Passed Game preview, Play, Pause, Step and Stop for {count} objects.");
    }

    // Run on a disposable project and profile with an installed model. Exercise the
    // real editor and its saved starting tab, without an importer or a replay camera.
    private static async Task ViewportModel(StudioWindow host,uint index,bool gameFirst,bool reimport)
    {
        var session=host.Session;
        var output=session.Options.Check ?? throw new ArgumentException("Supply --check for viewport evidence.");
        var project=session.Project;
        var scene=host.Scene;
        var game=host.Game;
        var model=project.ModelAt(index);
        var sceneProbe=new PaintProbe(scene.Area);
        var gameProbe=new PaintProbe(game.Area);
        var start=host.OpenedAt;
        var last=Stopwatch.GetTimestamp();
        Vector2 surface=default;
        double longest=0;
        var timer=new DispatcherTimer {Interval=TimeSpan.FromMilliseconds(16)};
        timer.Tick+=(_,_)=>{
            long now=Stopwatch.GetTimestamp();
            longest=Math.Max(longest,Stopwatch.GetElapsedTime(last,now).TotalMilliseconds);
            last=now;
        };
        timer.Start();
        async Task Frame(WorldView view,string phase,bool image=true)
        {
            await Until(()=>view.Failed || view.Settled,$"{phase} never settled",180);
            Require(!view.Failed && view.Shown.Errors==0,$"{phase} failed to render");
            long now=Stopwatch.GetTimestamp();
            bool fresh=view.LastPresented>=start;
            var camera=view.Shown.Camera;
            var sample=new { phase,view.Id,view.Presentations,view.DrawRequests,fresh,
                eye=camera.Eye.ToString(),target=camera.Target.ToString(),camera.NearClip,camera.FarClip,camera.Fov,
                frameMs=fresh ? Stopwatch.GetElapsedTime(start,view.LastPresented).TotalMilliseconds : (double?)null,
                drawMs=fresh ? view.LastDrawMs : (double?)null,transferMs=fresh ? view.LastTransferMs : (double?)null,
                elapsedMs=Stopwatch.GetElapsedTime(start,now).TotalMilliseconds,
                firstMs=Stopwatch.GetElapsedTime(host.OpenedAt,view.FirstPresented).TotalMilliseconds,
                dispatchGapMs=phase=="GameBefore" ? (double?)null :
                    Math.Max(longest,Stopwatch.GetElapsedTime(last,now).TotalMilliseconds),
                queueMs=fresh ? view.Delivery.QueueMs : (double?)null,
                publishMs=fresh ? view.Delivery.PublishMs : (double?)null,dispatchMs=fresh ? view.Delivery.DispatchMs : (double?)null,
                gpu=fresh && view.Settings.Statistics ? view.Statistics : (ViewStatistics?)null,
                view.Shown.HasCamera,project.State.Count,host.Queue.Allocations,host.Queue.Transfers };
            string record=JsonSerializer.Serialize(sample);
            Console.Error.WriteLine(record);
            File.AppendAllText(Path.Combine(output,"Frames.jsonl"),record+Environment.NewLine);
            if (image)
            {
                await Flush();
                await VerifyPaint(view,view.Game ? gameProbe : sceneProbe,phase);
                string path=Path.Combine(output,phase+".png");
                using (var file=File.Create(path)) view.SaveImage(file);
                if (phase is "Placed" or "Lit" or "GameReturn" or "Detail")
                    StudioWindow.Capture(host.Shell,Path.Combine(output,phase+".Studio.png"));
                if (phase is "Depth" or "DepthReturn")
                {
                    // A stale sky image has color. A missed model has no depth.
                    using var bitmap=SKBitmap.Decode(path);
                    var pixels=bitmap.Pixels;
                    Require(pixels.All(p=>p.Red==p.Blue && p.Red==p.Green) &&
                        pixels.Any(p=>p.Red!=pixels[0].Red),"Depth did not show the framed model");
                    if (phase=="DepthReturn")
                    {
                        // Pick inside the longest covered scanline. A fixed
                        // center ray misses widely separated model parts.
                        int longestRun=0;
                        for (int y=0;y<bitmap.Height;++y)
                            for (int x=0,run=0;x<bitmap.Width;++x)
                            {
                                run=pixels[y*bitmap.Width+x].Red==0 ? 0 : run+1;
                                if (run<=longestRun) continue;
                                longestRun=run;
                                surface=new((x-run/2+.5f)/bitmap.Width,(y+.5f)/bitmap.Height);
                            }
                    }
                }
            }
            start=last=Stopwatch.GetTimestamp();
            longest=0;
        }
        try
        {
            if (gameFirst)
                Require(game.Area.IsAttachedToVisualTree() && game.Area.IsEffectivelyVisible && game.Settled &&
                    !scene.Loaded && scene.PrepareRequests==0 && game.PrepareRequests==1 &&
                    game.Shown.Stamp==project.State.Revision && game.Presentations==1 &&
                    host.Queue.Allocations==1,"Game did not restore as the sole initial viewport");
            else host.Dock.Show("game");
            await Frame(game,"GameBefore");
            host.Dock.Show("scene");
            await Frame(scene,"SceneBefore");
            int count=checked((int)project.State.Count);
            var browser=host.ProjectPane;
            browser.Browse(Shelf.Models);
            if (reimport)
            {
                await browser.ReimportOriginal(browser.Matches.Single(x=>x.Model?.Id==model.Id));
                Require(project.ModelAt(index).Id==model.Id && project.State.Count==count,
                    "Reimport changed the installed identity or placed scene objects");
                model=project.ModelAt(index);
                await Frame(scene,"Reimport",false);
            }
            int beforePlacement=scene.DrawRequests;
            await browser.Activate(browser.Matches.Single(x=>x.Model?.Id==model.Id));
            Require(project.State.Count==count+model.Objects,"Placement lost hierarchy nodes");
            await Frame(scene,"Placed");
            Require(scene.DrawRequests==beforePlacement+1,
                $"Placement submitted {scene.DrawRequests-beforePlacement} draws for one framed edit.");
            scene.Configure(scene.Settings with {Shading=Shading.Depth});
            await Frame(scene,"Depth");
            host.Dock.Show("game");
            await Frame(game,"GameAfter");
            int depthFrames=scene.Presentations;
            scene.ReleaseHidden();
            host.Dock.Show("scene");
            await Frame(scene,"Resume");
            Require(scene.Presentations==depthFrames,"An unchanged Scene re-uploaded after releasing the hidden viewport");
            scene.Configure(scene.Settings with {Shading=Shading.Lit});
            await Frame(scene,"Lit");
            var pose=scene.Orbit ?? throw new InvalidOperationException("Placement did not frame the model");
            // Exercise the interactive path continuously. Spacing discrete
            // edits by their completion measures the settled path instead.
            var pan=new Mouse(scene.Area,MouseButton.Middle);
            var center=scene.Region().Center;
            var pace=new Pace();
            int allocations=host.Queue.Allocations;
            pan.Down(center);
            scene.Presented+=pace.Record;
            try
            {
                var motion=Stopwatch.StartNew();
                for (int i=0;motion.Elapsed.TotalSeconds<2 || pace.Count<4;++i)
                {
                    Require(!scene.Failed && motion.Elapsed.TotalSeconds<30,"Scene stopped presenting during a pan");
                    pan.Move(center+new Point(24*Math.Sin(i*.09),8*Math.Sin(i*.14)));
                    await Task.Delay(8);
                }
                Require(scene.Orbit!=pose && allocations==host.Queue.Allocations,
                    "Panning failed to move the camera or recreated a viewport");
                pan.Move(center);
            }
            finally
            {
                scene.Presented-=pace.Record;
                pan.Up(center);
            }
            File.WriteAllText(Path.Combine(output,"Pan.json"),JsonSerializer.Serialize(pace.Data,Json));
            await Frame(scene,"PanEnd");
            var offset=(pose.Eye-pose.Target)*.01f;
            for (int i=1;i<=8;++i)
            {
                scene.SetCamera(pose with {Eye=pose.Eye+offset*i},false);
                await Frame(scene,$"Move{i}",i==8);
            }
            bool create=game.Shown.HasCamera==0;
            var shot=scene.Shown.Camera;
            if (create)
            {
                host.Invoke("scene.camera");
                await Frame(scene,"AddedCamera",false);
            }
            // Switch tabs before the new mode is visible. The idle Lit
            // renderer must remain available until the Game camera asks
            // for it. The hidden viewport is still subject to expiry.
            int previous=game.Presentations;
            int original=scene.DrawRequests;
            int priorTransfers=host.Queue.Transfers;
            ulong litSubmission=scene.Statistics.Submission;
            scene.Configure(scene.Settings with {Shading=Shading.Depth});
            Require(scene.DrawRequests==original && !scene.Settled,
                "Changing shading submitted an unseen frame or left a stale image current.");
            host.Dock.Show("game");
            game.SetCamera(null);
            host.Dock.Show("scene");
            await Frame(scene,"DepthReturn");
            Require(scene.DrawRequests==original+1,"The returning Scene duplicated its depth draw.");
            int depthAllocations=host.Queue.Allocations;
            var hit=await scene.Probe(surface);
            Require(hit.Object!=0 && hit.Stamp==project.State.Revision && project.Find(hit.Object).Mesh!=null,
                "The depth image did not pick its visible geometry");
            host.Dock.Show("game");
            await Frame(game,"GameReturn");
            Require(game.Presentations>previous && game.Shown.HasCamera!=0,
                "The returning Game tab did not render the world camera");
            // If Game retained Scene's renderer, the intermediate tab was
            // withdrawn before its draw. Only the final settled batch can
            // have advanced this renderer's submission counter.
            if (create && scene.Settings.Statistics && game.Settings.Statistics && litSubmission!=0 &&
                host.Queue.Transfers==priorTransfers+1 && host.Queue.Allocations==depthAllocations &&
                game.Statistics.Submission>litSubmission)
                Require(game.Statistics.Submission-litSubmission<=8,
                    "The withdrawn Game edit still submitted a lighting batch.");
            if (create)
            {
                var lens=game.Shown.Camera;
                static Vector3 Direction(Pose p)=>Vector3.Normalize(p.Target-p.Eye);
                Require(lens.Eye==shot.Eye && Vector3.Dot(Direction(lens),Direction(shot))>.9999f &&
                    lens.Fov==shot.Fov && lens.NearClip==shot.NearClip && lens.FarClip==shot.FarClip &&
                    lens.AspectRatio==shot.AspectRatio,"Game did not reproduce the framed Scene camera");
                using var bitmap=SKBitmap.Decode(Path.Combine(output,"GameReturn.png"));
                var pixels=bitmap.Pixels;
                Require(pixels.Any(p=>Math.Abs(p.Red-pixels[0].Red)>16 || Math.Abs(p.Green-pixels[0].Green)>16 ||
                    Math.Abs(p.Blue-pixels[0].Blue)>16),"Game rendered a near-uniform image after placement");
            }
            // A standalone scene for cold-start replay against this exact
            // library. Keep the project's authored scene and metadata intact.
            using (var document=File.Create(Path.Combine(output,"Framed.scene.json")))
                project.WriteAuthored(project.State.Revision,document);
            scene.Configure(scene.Settings with {Shading=Shading.Lit});
            int gameRequests=game.DrawRequests;
            session.Select(hit.Object);
            Require(game.Settled && game.DrawRequests==gameRequests,
                "Selecting a mesh invalidated the settled Game camera before the tab switch.");
            scene.FrameSelected();
            host.Dock.Show("scene");
            await Frame(scene,"Detail");
        }
        finally {timer.Stop();}
    }
}
