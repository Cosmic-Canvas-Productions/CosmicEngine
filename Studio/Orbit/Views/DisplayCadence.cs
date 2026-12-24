using System.Runtime.InteropServices;
using Avalonia.Platform;

namespace Cosmic.Studio;

// Monitor names can be identical. Query the actual output under this view.
// The driver reports a nominal mode, not the current variable refresh rate.
internal static unsafe partial class DisplayCadence
{
    [StructLayout(LayoutKind.Explicit,Size=104)]
    private struct Monitor
    {
        [FieldOffset(0)] internal uint Size;
        [FieldOffset(40)] internal fixed char Device[32];
    }
    [StructLayout(LayoutKind.Explicit,Size=220)]
    private struct Mode
    {
        [FieldOffset(68)] internal ushort Size;
        [FieldOffset(184)] internal uint Hz;
    }
    [LibraryImport("user32.dll")] private static partial nint MonitorFromPoint(long point,uint flags);
    [LibraryImport("user32.dll")] private static partial int GetMonitorInfoW(nint monitor,Monitor* data);
    [LibraryImport("user32.dll")] private static partial int EnumDisplaySettingsW(char* name,uint index,Mode* output);

    internal static int Automatic(Screen? screen)
    {
        if (screen==null || !OperatingSystem.IsWindows()) return 60;
        var center=screen.Bounds.Center;
        nint handle=MonitorFromPoint(((long)center.Y<<32) | (uint)center.X,0);
        Monitor info=new(){Size=(uint)sizeof(Monitor)};
        Mode mode=new(){Size=(ushort)sizeof(Mode)};
        if (handle==0 || GetMonitorInfoW(handle,&info)==0 ||
            EnumDisplaySettingsW(info.Device,uint.MaxValue,&mode)==0 || mode.Hz is <15 or >1000) return 60;
        // Treat nominal 59.94 and 119.88 modes as 60 and 120 respectively.
        return mode.Hz switch {59=>60,119=>120,_=>(int)Math.Min(mode.Hz,120)};
    }
}

internal sealed partial class Session
{
    private readonly HashSet<WorldView> fastViews=[];
    internal void RequestFullRate(WorldView view,bool enabled)
    {
        if (enabled) fastViews.Add(view);
        else fastViews.Remove(view);
        Player.RequestEveryTick=fastViews.Count!=0;
    }
}

internal sealed partial class WorldView
{
    private Window? displayWindow;
    private PixelRect? displayBounds;
    private bool requestedFast;
    private int automaticRate=60;
    internal int FrameLimit=>Settings.Limit==0 ? automaticRate : Settings.Limit;
    private ulong? lastBucket;

    private void AttachCadence()
    {
        DetachCadence();
        if (disposed || TopLevel.GetTopLevel(Area) is not Window window) return;
        displayWindow=window;
        window.PositionChanged+=WindowMoved;
        window.Screens.Changed+=ModeChanged;
        window.PropertyChanged+=WindowProperty;
        MonitorRate();
    }

    private void DetachCadence()
    {
        if (displayWindow!=null)
        {
            displayWindow.PositionChanged-=WindowMoved;
            displayWindow.Screens.Changed-=ModeChanged;
            displayWindow.PropertyChanged-=WindowProperty;
            displayWindow=null;
        }
        displayBounds=null;
        UpdateCadence();
    }

    private void WindowProperty(object? sender,AvaloniaPropertyChangedEventArgs args)
    {
        if (args.Property!=Window.WindowStateProperty) return;
        UpdateCadence();
        if (!disposed && displayWindow is {WindowState:not WindowState.Minimized})
            Dispatch.UIThread.Post(Schedule,DispatcherPriority.Loaded);
    }
    private void WindowMoved(object? sender,PixelPointEventArgs args)=>MonitorRate();
    private void ModeChanged(object? sender,EventArgs args)
    {
        displayBounds=null;
        MonitorRate();
    }
    private void MonitorRate()
    {
        if (displayWindow==null) return;
        var screen=displayWindow.Screens.ScreenFromVisual(Area) ?? displayWindow.Screens.ScreenFromWindow(displayWindow);
        if (screen!=null && displayBounds==screen.Bounds) return;
        displayBounds=screen?.Bounds;
        automaticRate=DisplayCadence.Automatic(screen);
        UpdateCadence();
    }
    private void UpdateCadence()
    {
        ResetRate();
        lastBucket=null;
        bool fast=!disposed && displayWindow is {WindowState:not WindowState.Minimized} && Area.IsEffectivelyVisible && FrameLimit>60;
        if (fast==requestedFast) return;
        requestedFast=fast;
        session.RequestFullRate(this,fast);
    }

    // Select fixed-tick buckets. A late render skips to the newest sample,
    // with no second simulation or accumulated per-view timer drift.
    private bool SkipFrame(SceneState state)
    {
        if (!session.Player.Stream.Running)
        {
            lastBucket=null;
            return false;
        }
        ulong bucket=state.RunTick*(ulong)FrameLimit/120;
        if (!dirty && pick==null && lastBucket==bucket) return true;
        lastBucket=bucket;
        return false;
    }
}
