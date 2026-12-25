using System.Runtime.InteropServices;
using Avalonia.Platform;

namespace Cosmic.Studio;

internal readonly record struct ViewCadence(string? Device,int? DisplayHz,bool Automatic,int SamplesPerSecond,
    ulong LimitedTicks,ulong MissedSamples,ulong DroppedTicks,bool ReusedBitmap);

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

    internal readonly record struct Output(string? Device,int? Hertz)
    {
        internal int Automatic=>Hertz ?? 60;
        internal string Description=>Hertz is {} rate ? $"{rate} Hz" : "60 Hz fallback · mode unavailable";
    }

    internal static int Automatic(Screen? screen)=>Query(screen).Automatic;
    internal static Output Query(Screen? screen)
    {
        if (screen==null || !OperatingSystem.IsWindows()) return default;
        var center=screen.Bounds.Center;
        nint handle=MonitorFromPoint(((long)center.Y<<32) | (uint)center.X,0);
        Monitor info=new(){Size=(uint)sizeof(Monitor)};
        Mode mode=new(){Size=(ushort)sizeof(Mode)};
        if (handle==0 || GetMonitorInfoW(handle,&info)==0 ||
            EnumDisplaySettingsW(info.Device,uint.MaxValue,&mode)==0 || mode.Hz is <2 or >int.MaxValue) return default;
        return new(new ReadOnlySpan<char>(info.Device,32).TrimEnd('\0').ToString(),(int)mode.Hz);
    }

    // Play exposes one new state per fixed tick. Keep the requested output
    // rate intact even on a faster screen, without counting duplicate frames.
    internal const int TickRate=InputReplay.Hertz;
    internal static int Samples(int target)=>Math.Min(target,TickRate);
    internal static bool EveryTick(int target)=>(TickRate/2)%Samples(target)!=0;
    internal static ulong Bucket(ulong tick,int target)
    {
        ulong samples=(ulong)Samples(target);
        return tick/TickRate*samples+tick%TickRate*samples/TickRate;
    }
    internal static (ulong Limited,ulong Missed) Gap(ulong previous,ulong current,int target)
    {
        if (current<=previous) return default;
        ulong opportunities=Bucket(current,target)-Bucket(previous,target);
        ulong skipped=opportunities>0 ? opportunities-1 : 0;
        return (current-previous-1-skipped,skipped);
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
    internal DisplayCadence.Output Display {get;private set;}
    internal int FrameLimit=>Settings.Limit==0 ? Display.Automatic : Settings.Limit;
    internal int SampleLimit=>DisplayCadence.Samples(FrameLimit);
    private ulong? lastBucket;
    private ulong? lastDelivered;
    private ulong deliveredGeneration;
    internal long InputBaseline {get;private set;}

    private ViewCadence CadenceFor(SceneState current,Revision frame,bool running)
    {
        ulong limited=0,missed=0;
        ulong lag=current.Revision.Tick>=frame.Tick ? current.Revision.Tick-frame.Tick : 0;
        if (running && current.Playing && frame.Generation==current.Revision.Generation && current.RunTick>=lag)
        {
            ulong tick=current.RunTick-lag;
            if (frame.Generation==deliveredGeneration && lastDelivered is {} previous)
                (limited,missed)=DisplayCadence.Gap(previous,tick,FrameLimit);
            deliveredGeneration=frame.Generation;
            lastDelivered=tick;
        }
        else lastDelivered=null;
        return new(Display.Device,Display.Hertz,Settings.Limit==0,SampleLimit,limited,missed,
            running ? session.Player.Stream.Dropped : 0,image.Reused);
    }

    private void AttachCadence()
    {
        DetachCadence();
        if (disposed || TopLevel.GetTopLevel(Area) is not Window window) return;
        displayWindow=window;
        window.PositionChanged+=WindowMoved;
        window.Screens.Changed+=ModeChanged;
        window.PropertyChanged+=WindowProperty;
        MonitorRate(true);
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
    private void ModeChanged(object? sender,EventArgs args)=>MonitorRate(true);
    private void MonitorRate(bool query=false)
    {
        if (displayWindow==null) return;
        var screen=displayWindow.Screens.ScreenFromVisual(Area) ?? displayWindow.Screens.ScreenFromWindow(displayWindow);
        if (!query && displayBounds==screen?.Bounds) return;
        var output=DisplayCadence.Query(screen);
        // A display notification can concern a different window. Preserve
        // this view's sample and rate history if its mode did not change.
        if (displayBounds==screen?.Bounds && output==Display && screen!=null) return;
        displayBounds=screen?.Bounds;
        Display=output;
        UpdateCadence();
    }
    private void UpdateCadence()
    {
        ResetRate();
        lastBucket=null;
        bool fast=!disposed && displayWindow is {WindowState:not WindowState.Minimized} && Area.IsEffectivelyVisible &&
            DisplayCadence.EveryTick(FrameLimit);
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
        ulong bucket=DisplayCadence.Bucket(state.RunTick,FrameLimit);
        if (!dirty && pick==null && lastBucket==bucket) return true;
        lastBucket=bucket;
        return false;
    }
}
