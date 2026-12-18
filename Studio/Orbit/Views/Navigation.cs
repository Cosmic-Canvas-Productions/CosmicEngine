using System.Diagnostics;
using System.Numerics;
using Avalonia.Platform;
using Avalonia.VisualTree;

namespace Cosmic.Studio;

internal sealed partial class Session
{
    internal WorldView? InputOwner {get;set;}
}

internal sealed partial class WorldView
{
    private readonly HashSet<Key> motion=[];
    private readonly DispatcherTimer navigation=new(){Interval=TimeSpan.FromMilliseconds(8)};
    private readonly DispatcherTimer release=new(){Interval=TimeSpan.FromSeconds(4)};
    private long movement;
    internal bool Flying=>motion.Count>0;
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

    private void InputSetup()
    {
        Overlays();
        navigation.Tick+=(_,_)=>Fly();
        release.Tick+=(_,_)=>
        {
            release.Stop();
            if (disposed || Area.IsAttachedToVisualTree()) return;
            // Keep the last presentation, retire GPU allocations and the
            // pinned staging buffer after a tab has stayed hidden.
            queue.Release(channel);
            channel=new(Present,Fail);
            cut=dirty=true;
        };
        Root.DetachedFromVisualTree+=(_,_)=>
        {
            queue.Detach(channel);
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
    private void StopMotion()
    {
        motion.Clear();
        navigation.Stop();
        if (PreviewId==0 && !Game) modeBox.IsVisible=false;
    }
    private bool FlyKey(Key key,bool down)
    {
        if (drag!=1 || key is not (Key.W or Key.A or Key.S or Key.D or Key.Q or Key.E or Key.LeftShift or Key.RightShift))
            return false;
        if (!down) motion.Remove(key);
        else if (motion.Add(key) && !navigation.IsEnabled)
        {
            movement=Stopwatch.GetTimestamp();
            navigation.Start();
        }
        if (motion.Count==0) StopMotion();
        return true;
    }
    private void Fly()
    {
        if (Camera() is not Pose pose || drag!=1 || !Area.IsFocused) {StopMotion();return;}
        long now=Stopwatch.GetTimestamp();
        float elapsed=Math.Min(.05f,(float)Stopwatch.GetElapsedTime(movement,now).TotalSeconds);
        movement=now;
        int KeyAxis(Key plus,Key minus)=>(motion.Contains(plus) ? 1 : 0)-(motion.Contains(minus) ? 1 : 0);
        var forward=Vector3.Normalize(pose.Target-pose.Eye);
        var right=Vector3.Normalize(Vector3.Cross(forward,pose.Up));
        var up=Vector3.Cross(right,forward);
        var direction=forward*KeyAxis(Key.W,Key.S)+right*KeyAxis(Key.D,Key.A)+up*KeyAxis(Key.E,Key.Q);
        if (direction.LengthSquared()<.1f) return;
        float speed=Settings.Speed*(motion.Contains(Key.LeftShift) || motion.Contains(Key.RightShift) ? 4 : 1);
        var shift=Vector3.Normalize(direction)*(elapsed*speed);
        SetCamera(pose with {Eye=pose.Eye+shift,Target=pose.Target+shift},false);
        modeText.Text=$"Fly     {speed:g} m/s";
        modeBox.IsVisible=true;
    }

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

    private void Record(RenderQueue.Presentation result)
    {
        if (result.Shared) ++SharedFrames;
        LastTotalMs=result.TotalMs+LastTransferMs;
        Statistics=result.Stats;
        if (rateStart==0) rateStart=LastPresented;
        ++rateFrames;
        double seconds=Stopwatch.GetElapsedTime(rateStart,LastPresented).TotalSeconds;
        if (seconds>=.5)
        {
            Rate=rateFrames/seconds;
            rateStart=LastPresented;
            rateFrames=0;
        }
        if (session.Player.Stream.Running && Stopwatch.GetElapsedTime(statsTime).TotalMilliseconds<250) return;
        statsTime=LastPresented;
        string size=$"{renderWidth} × {renderHeight}";
        info.Text=Game ? size+"     "+(session.Player.Stream.Running ? $"{Rate:0} fps" : $"{LastDrawMs:0.0} ms") :
            size;
        if (Settings.Statistics)
        {
            var p=Statistics;
            var gpu=p.GpuMs>=0 ? $"{p.GpuMs:0.00} ms" : "pending";
            string pace=session.Player.Stream.Running ? $"{Rate:0} fps" : session.State.Playing ? "Paused" : "Edit";
            stats.Text=$"{size}     {Settings.Shading}     {pace}\nGPU     {gpu}      VRAM allocated     {p.Allocated/1048576d:0} MiB\n"+
                $"Worker     {LastDrawMs:0.00} ms     Copy     {LastTransferMs:0.00} ms\n"+
                $"Wait     {p.FenceMs:0.00} ms     Capture     {p.CaptureMs:0.00} ms\n"+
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
