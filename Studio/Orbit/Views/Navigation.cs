using System.Diagnostics;
using Avalonia.Platform;
using Avalonia.VisualTree;

namespace Cosmic.Studio;

internal sealed partial class Session
{
    internal WorldView? InputOwner {get;set;}
}

internal sealed partial class WorldView
{
    private readonly DispatcherTimer release=new(){Interval=TimeSpan.FromSeconds(4)};
    internal bool Capturing=>session.InputOwner==this;
    internal Window? FullWindow {get;private set;}
    private string? fullDisplay;
    private Control? returnBar;
    private Button? captureButton;
    private long rateStart;
    private int rateFrames;
    internal double Rate {get;private set;}
    internal int SharedFrames {get;private set;}
    internal ViewStatistics Statistics {get;private set;}
    internal double LastTotalMs {get;private set;}

    internal void ReleaseHidden()
    {
        release.Stop();
        if (disposed || Area.IsAttachedToVisualTree()) return;
        // A slow first upload may outlive the hide delay. A waiting tab
        // already needs this display, so let Complete hand it over first.
        if (channel.Waiting!=null) {release.Start();return;}
        // Release the GPU and spare buffer. An unchanged edit view can
        // present its bitmap immediately. A pick or edit still needs a
        // new publication, and traced views must rebuild accumulation.
        bool keepImage=Settled && !session.Project.State.Playing && PathGoal==0;
        queue.Release(channel);
        image.ReleaseSpare();
        channel=new(Present,Fail);
        cut=true;
        dirty=!keepImage;
    }

    private void InputSetup()
    {
        Overlays();
        navigation.Tick+=(_,_)=>Fly();
        release.Tick+=(_,_)=>
        {
            if (!disposed && !Area.IsAttachedToVisualTree() && !session.Project.State.Playing &&
                channel.DeferUnusedTransfer()) return;
            ReleaseHidden();
        };
        Root.DetachedFromVisualTree+=(_,_)=>
        {
            queue.Detach(channel);
            channel.SupersedeEdit();
            ResetPicks();
            ReleaseInput();
            if (FullWindow!=null) ExitFullScreen();
            if (!disposed) release.Start();
        };
        Root.AttachedToVisualTree+=(_,_)=>
        {
            queue.Attach(channel);
            release.Stop();
        };
        Area.GotFocus+=(_,_)=>CaptureGame();
        Area.AttachedToVisualTree+=(_,_)=>
        {
            AttachCadence();
            Dispatch.UIThread.Post(Schedule,DispatcherPriority.Loaded);
        };
        Area.DetachedFromVisualTree+=(_,_)=>DetachCadence();
        Area.PropertyChanged+=(_,e)=>{if (e.Property==Visual.IsVisibleProperty) UpdateCadence();};
    }

    private void CaptureGame()
    {
        if (!Game || !session.Player.Stream.Running || session.Player.Stream.Playback!=null || !Area.IsFocused || Capturing) return;
        session.InputOwner?.ReleaseInput();
        session.InputOwner=this;
        ShowCapture(null);
        modeBox.IsVisible=true;
        session.Controllers?.Capture();
    }
    internal void ShowCapture(bool? connected)=>modeText.Text=connected switch
    {
        true=>"Controller connected     Shift+Esc to release",
        false=>"No controller     Shift+Esc to release",
        _=>"Input captured     Shift+Esc to release"
    };
    internal void FullScreen(Screen display)
    {
        if (!Game || disposed || !Root.IsAttachedToVisualTree()) throw new InvalidOperationException("Open a Game tab first.");
        if (FullWindow!=null) ExitFullScreen();
        var window=new Window
        {
            Title="Cosmic Studio  ·  "+session.Title+"  ·  Game",Background=Black,
            WindowStartupLocation=WindowStartupLocation.Manual,Position=display.Bounds.Position+new PixelPoint(42,42),
            Width=640,Height=360,ShowActivated=session.Options.Check==null
        };
        fullDisplay=display.DisplayName;
        FullWindow=window;
        var grid=(Grid)Root;
        grid.Children.Remove(Area);
        returnBar=ActionButton("Return from full screen     Shift+Esc",ExitFullScreen);
        returnBar.HorizontalAlignment=HorizontalAlignment.Center;
        Grid.SetRow(returnBar,1);
        grid.Children.Add(returnBar);
        window.Content=Area;
        window.Deactivated+=(_,_)=>ReleaseInput();
        window.KeyDown+=(_,e)=>
        {
            if (e.Key==Key.Escape && (!Capturing || e.KeyModifiers.HasFlag(KeyModifiers.Shift)))
            {e.Handled=true;ExitFullScreen();}
        };
        window.Closed+=(_,_)=>ReturnToTab(window);
        try
        {
            window.Show();
            window.WindowState=WindowState.FullScreen;
            Area.Focus();
        }
        catch
        {
            ReturnToTab(window);
            window.Close();
            throw;
        }
    }
    internal void RecoverDisplay(IReadOnlyList<Screen> screens)
    {
        if (FullWindow!=null && !screens.Any(s=>s.DisplayName==fullDisplay && s.Bounds.Contains(FullWindow.Position)))
            ExitFullScreen();
    }
    private void ReturnToTab(Window window)
    {
        if (FullWindow!=window) return;
        ReleaseInput();
        FullWindow=null;
        window.Content=null;
        var grid=(Grid)Root;
        grid.Children.Remove(returnBar!);
        returnBar=null;
        if (!disposed)
        {
            Grid.SetRow(Area,1);
            grid.Children.Add(Area);
        }
    }
    internal void ExitFullScreen()
    {
        if (FullWindow is not {} window) return;
        ReturnToTab(window);
        window.Close();
        // Reparenting into a floating group can restore its last focused
        // element. Leave capture explicitly disarmed until re-entered.
        if (!disposed && Root.IsAttachedToVisualTree()) captureButton?.Focus();
        ReleaseInput();
    }

    private void ResetRate()
    {
        lastDelivered=null;
        InputBaseline=session.Player.Stream.LatestInput;
        rateStart=statsTime=0;
        rateFrames=0;
        Rate=0;
    }

    private void Record(RenderQueue.Presentation result)
    {
        if (result.Shared) ++SharedFrames;
        LastTotalMs=result.TotalMs+LastTransferMs;
        Statistics=result.Stats;
        bool running=session.Player.Stream.Running;
        if (running)
        {
            // Count intervals between live deliveries. Edits, pauses and
            // time spent hidden don't belong to the next half-second.
            if (rateStart==0) rateStart=LastPresented;
            else ++rateFrames;
            double seconds=Stopwatch.GetElapsedTime(rateStart,LastPresented).TotalSeconds;
            if (seconds>=.5)
            {
                Rate=rateFrames/seconds;
                rateStart=LastPresented;
                rateFrames=0;
            }
            if (statsTime!=0 && Stopwatch.GetElapsedTime(statsTime,LastPresented).TotalMilliseconds<250) return;
        }
        statsTime=LastPresented;
        string size=$"{renderWidth} × {renderHeight}";
        string pace=running ? (Rate>0 ? $"{Rate:0} fps" : "Measuring…") : session.State.Playing ? "Paused" : "Edit";
        string camera=Game && !session.State.Playing && result.Frame.HasCamera==0 ? "Default view · No active camera     " : "";
        info.Text=Game ? camera+size+"     "+(running ? pace : $"{LastDrawMs:0.0} ms") : size;
        if (Settings.Statistics)
        {
            var p=Statistics;
            string shading=p.LightingMode==LightingPath.PathTracing ? $"{PathSamples} spp" :
                Settings.Shading==Shading.Lit ? $"Lit · {Settings.Quality}" : Settings.Shading.ToString();
            var cost=p.GpuMs<0 ? "" : $"GI passes     {p.Passes.IndirectMs:0.00} ms     Shading     {p.Passes.ShadingMs:0.00} ms\n";
            var cadence=Delivery.Cadence;
            stats.Text=$"{shading}     {p.Resolution(renderWidth,renderHeight)}     {pace}\n{p.Lighting}\n"+
                $"Output     {Display.Description}     Target     {FrameLimit} fps     Play     {SampleLimit} states/s\n"+
                (running ? $"Limited ticks     {cadence.LimitedTicks}     Missed samples     {cadence.MissedSamples}     Clock drops     {cadence.DroppedTicks}\n" : "")+
                $"GPU     {p.GpuTime}      VRAM allocated     {p.Allocated/1048576d:0} MiB\n"+cost+
                $"Worker     {LastDrawMs:0.00} ms     Bitmap     {LastTransferMs:0.00} ms\n"+
                $"Prepare     {p.PreparationMs:0.00} ms     Fence     {p.FenceMs:0.00} ms\n"+
                $"Completion     {p.CompletionMs:0.00} ms     Readback     {p.DisplayCopyMs:0.00} ms\n"+
                $"Submission     {p.Submission}      Pick draws     {p.PickDraws}\n"+
                $"Tick     {Shown.Stamp.Tick}     {(result.Shared ? "Shared Game frame" : $"Uploads     {p.UploadCount}")}";
            var ui=result.Canvas;
            if (ui.Instances>0)
                stats.Text+=$"\nUI     {ui.Instances} quads     CPU {ui.PrepareMs:0.000} ms     "+
                    (ui.GpuMs<0 ? "GPU pending" : $"GPU {ui.GpuMs:0.000} ms")+
                    $"\nText     {ui.Entries} cached     {ui.Misses} misses     {ui.MaskBytes} B upload";
        }
        statBox.IsVisible=Settings.Statistics;
    }
}
