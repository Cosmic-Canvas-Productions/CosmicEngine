using System.Numerics;
using System.Runtime.InteropServices;

namespace Cosmic.Studio;

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct Pose(Vector3 Eye, Vector3 Target, Vector3 Up, float Fov);

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct DisplayRequest(uint Width, uint Height, uint Flags, uint Samples,
    Pose Orbit = default, Vector2 Pointer = default)
{
    internal const uint Free = 1, Pick = 2, Cut = 4, Snapshot = 8, SettleLighting=16, Reference=32,
        LightGroupShift=6, Orthographic=256;
}

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct CameraExposure(float Ev100,float Target,float Compensation,uint Automatic);

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct ViewReadings(CameraExposure Exposure,uint CanPathTrace,uint PathSamples);

internal enum LightingPath : uint { RasterSky, RasterVoxels, RaySky, RayCache, Diagnostic, RayVoxels, PathTracing }

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct GpuTimes(double GeometryMs,double CaptureMs,double BounceMs,double GatherMs,
    double ShadingMs,double FilterMs,double AtmosphereMs,double LensMs,double OtherMs)
{
    internal double IndirectMs=>CaptureMs+BounceMs+GatherMs;
    internal double TotalMs=>GeometryMs+IndirectMs+ShadingMs+FilterMs+AtmosphereMs+LensMs+OtherMs;
}

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct ViewStatistics(ulong Submission,ulong Allocated,ulong TransientBytes,
    double GpuMs,double FenceMs,double CaptureMs,uint UploadCount,uint PickDraws,uint SkinnedVertices,uint ViewPhase,
    uint RasterWidth,uint RasterHeight,LightingPath LightingMode,uint Timestamps,GpuTimes Passes,
    double PreparationMs=0,double DisplayCopyMs=0)
{
    internal double CompletionMs=>Math.Max(0,CaptureMs-DisplayCopyMs);
    public string Lighting=>LightingMode switch
    {
        LightingPath.RasterSky=>"Raster · sky",
        LightingPath.RasterVoxels=>"Raster · voxel GI",
        LightingPath.RaySky=>"Ray tracing · sky",
        LightingPath.RayCache=>"Ray tracing · surface GI",
        LightingPath.RayVoxels=>"Ray tracing · voxel GI",
        LightingPath.PathTracing=>"Path tracing · full resolution",
        _=>"Diagnostic"
    };
    internal string GpuTime=>Timestamps==0 ? "unavailable" : GpuMs>=0 ? $"{GpuMs:0.00} ms" : "pending";
    internal string Resolution(int width,int height)=>RasterWidth!=0 && (RasterWidth!=width || RasterHeight!=height)
        ? $"{RasterWidth}×{RasterHeight} → {width}×{height}" : $"{width}×{height}";
}

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct DragPose(Revision Expected, ulong Object, Matrix4x4 Local);

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct DisplayFrame(Revision Stamp, ulong Picked, uint HasCamera, uint Errors, Pose Camera);

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct Batch(ulong Dropped, uint Count, uint WaitNanoseconds, TickInput Sample);

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct ControllerState(uint Device, uint Buttons, short X, short Y, short LeftTrigger, short RightTrigger);

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct ViewMotion(nint Scripts,nint Frames,uint TypeCount,uint Count,
    uint Slots,uint SolverMiB,uint UploadMiB,uint GpuMiB);

internal static unsafe partial class Host
{
    private const string Library = "CosmicNative";
    internal static void Verify()
    {
        if (sizeof(Pose) != 40 || sizeof(DisplayRequest) != 64 || sizeof(DisplayFrame) != 80 || sizeof(ViewStatistics)!=168 ||
            sizeof(CameraExposure)!=16 || sizeof(ViewReadings)!=24 ||
            sizeof(ViewMotion)!=40 || sizeof(CharacterFrame)!=48 || sizeof(UiCommand)!=64 ||
            sizeof(Batch) != 40 || sizeof(ControlBinding) != 4 || sizeof(TickInput) != 24 || sizeof(DragPose)!=96 ||
            sizeof(ControllerState)!=16)
            throw new InvalidOperationException("Mismatched Studio ABI");
    }

    [LibraryImport(Library,StringMarshalling=StringMarshalling.Utf8)]
    internal static partial int cosmic_view_create(uint flags, string? cache, string application, out nint view);
    [LibraryImport(Library)] internal static partial int cosmic_view_sync_game(RuntimeHandle owner,nint view,
        in DragPose gesture,ViewMotion* animation,ulong gameOrigin,out nint source);
    [LibraryImport(Library)] internal static partial int cosmic_view_sync_pose(RuntimeHandle owner,nint view,
        in DragPose pose,ViewMotion* animation,out nint source);
    [LibraryImport(Library)] internal static partial int cosmic_view_ui(nint view,UiCommand* commands,
        uint count,char* text,uint units);
    [LibraryImport(Library)] internal static partial int cosmic_view_build(nint view, nint source, uint width, uint height);
    [LibraryImport(Library)] internal static partial void cosmic_view_release(nint source);
    [LibraryImport(Library)] internal static partial int cosmic_view_draw(nint view, in DisplayRequest request, uint* pixels,
        uint count, out DisplayFrame frame);
    [LibraryImport(Library)] internal static partial int cosmic_view_draw_mapped(nint view,in DisplayRequest request,
        out nint pixels,uint count,out DisplayFrame frame);
    [LibraryImport(Library)] internal static partial int cosmic_view_retain_display(nint view,out uint retained);
    [LibraryImport(Library)] internal static partial void cosmic_view_close(nint view);
    [LibraryImport(Library)] internal static partial uint cosmic_view_errors();
    [LibraryImport(Library,StringMarshalling=StringMarshalling.Utf8)]
    internal static partial int cosmic_view_save_reference(nint view,string filename,uint samples);
    [LibraryImport(Library)] internal static partial int cosmic_view_readings(nint view,out ViewReadings reading,uint bytes);
    [LibraryImport(Library)] internal static partial int cosmic_view_profile(nint view,out ViewStatistics statistics,uint bytes);
    [LibraryImport(Library)] internal static partial int cosmic_view_timings(nint view,uint enabled);
    [LibraryImport(Library)] internal static partial int cosmic_view_blackbody(float kelvin,out Vector3 rgb);
    [LibraryImport(Library)] internal static partial int cosmic_view_quality(nint view,uint quality,out uint applied);

    [LibraryImport(Library)] internal static partial int cosmic_studio_clock(ControlBinding* keys, uint count, out nint clock);
    [LibraryImport(Library)] internal static partial void cosmic_studio_key(nint clock, uint source, int down);
    [LibraryImport(Library)] internal static partial int cosmic_studio_controllers(out nint controllers);
    [LibraryImport(Library)] internal static partial void cosmic_studio_read_pad(nint controllers, out ControllerState state);
    [LibraryImport(Library)] internal static partial void cosmic_studio_close_controllers(nint controllers);
    [LibraryImport(Library)] internal static partial void cosmic_studio_pad(nint clock, ControllerState state);
    [LibraryImport(Library)] internal static partial void cosmic_studio_cancel(nint clock);
    [LibraryImport(Library)] internal static partial int cosmic_studio_plan(nint clock, long nanoseconds, out Batch batch);
    [LibraryImport(Library)] internal static partial void cosmic_studio_destroy(nint clock);
}

// Thread-confined. Neither GPU setup nor readback can block an edit by
// keeping the project gate. A reload that wins during preparation causes
// another sync with fresh immutable assets.
internal sealed unsafe partial class Display : IDisposable
{
    private nint view;
    private DisplayPixels.Storage storage=new(), alternate=new();
    private (uint Width,uint Height) mappedSize;
    private DragPose preview;
    private readonly GameAnimation? limits;
    private readonly Func<RuntimeHandle,Cosmic.Dispatcher,ulong,nint> publish;
    private UiTarget[] targets=[];
    private bool hasUI,showUI;
    private int uiWidth,uiHeight;
    internal ReadOnlyMemory<UiTarget> Targets { get; private set; }
    private CharacterFrame[] frames=[];

    internal Display(Options options,uint inspectionFlags=0)
    {
        Host.Verify();
        publish=PublishFrame;
        limits=options.Workspace?.Animation;
        Native.Check(Host.cosmic_view_create(inspectionFlags | (options.Validation ? 1u : 0u) | (options.Raster ? 2u : 0u),
            options.Cache,AppContext.BaseDirectory,out view));
    }

    private nint PublishFrame(RuntimeHandle owner,Cosmic.Dispatcher scripts,ulong tick)
    {
        var frame=showUI ? scripts.ActiveUI : null;
        if (showUI && design!=null) frame=design;
        Targets=default;
        if (frame!=null)
        {
            var display=frame.Present(uiWidth,uiHeight);
            fixed (UiCommand* commands=display.Commands)
            fixed (char* text=frame.Text)
                Native.Check(Host.cosmic_view_ui(view,commands,(uint)display.Commands.Length,text,(uint)frame.Text.Length));
            var buttons=display.Targets;
            if (targets.Length<buttons.Length) targets=new UiTarget[GameUI.CommandLimit];
            buttons.CopyTo(targets);
            Targets=targets.AsMemory(0,buttons.Length);
            hasUI=true;
        }
        else if (hasUI)
        {
            Native.Check(Host.cosmic_view_ui(view,null,0,null,0));
            hasUI=false;
        }
        // WithAnimationHandle holds the project gate here. The animation
        // tick can be absent, even while the world clock is running.
        return limits==null ? Publish(owner,null,scripts.GameTime(0)) : PublishMotion(owner,scripts,tick);
    }

    private nint Publish(RuntimeHandle owner,ViewMotion* motion,ulong gameOrigin)
    {
        nint source;
        if (PreviewCurrent)
            Native.Check(Host.cosmic_view_sync_pose(owner,view,in preview,motion,out source));
        else
            Native.Check(Host.cosmic_view_sync_game(owner,view,in preview,motion,gameOrigin,out source));
        return source;
    }

    private nint PublishMotion(RuntimeHandle owner,Cosmic.Dispatcher scripts,ulong tick)
    {
        int count=scripts.AnimationCount;
        if (count==0 && Audition(owner,out var sourcePreview)) return sourcePreview;
        if (count>4096 || (limits!.Slots!=0 && count>limits.Slots))
            throw new InvalidOperationException("The level needs more reserved animation slots");
        if (frames.Length<count) frames=new CharacterFrame[count];
        var types=count==0 ? Array.Empty<ulong>() : scripts.AnimationTypes;
        if (count!=0) scripts.ReadFrames(tick,frames);
        fixed (ulong* ids=types)
        fixed (CharacterFrame* data=frames)
        {
            ViewMotion request=new((nint)ids,(nint)data,(uint)types.Length,(uint)count,limits.Slots,
                                   limits.SolverMiB,limits.UploadMiB,limits.GpuMiB);
            return Publish(owner,&request,scripts.GameTime(0));
        }
    }

    // The UI can still be copying the current buffer. Rotate only on
    // worker acceptance. Otherwise Sync waits for that reader to finish.
    internal bool TryRetainDisplay(DisplayRequest next)
    {
        // Resizing releases native readbacks. Keep the existing reader
        // on storage so Sync finishes it before changing dimensions.
        if (mappedSize!=(next.Width,next.Height)) return false;
        alternate.Invalidate();
        Native.Check(Host.cosmic_view_retain_display(view,out uint retained));
        if (retained==0) return false;
        (storage,alternate)=(alternate,storage);
        return true;
    }

    private void InvalidateBoth()
    {
        storage.Invalidate();
        alternate.Invalidate();
    }

    internal void Sync(Project project, DisplayRequest request, CancellationToken stop = default,
                       DragPose gesture = default,bool gameView=true)
    {
        ObjectDisposedException.ThrowIf(view == 0,this);
        storage.Invalidate();
        preview=gesture;
        uiWidth=(int)request.Width;
        uiHeight=(int)request.Height;
        showUI=gameView && (request.Flags&DisplayRequest.Free)==0;
        for (int attempt = 0; attempt < 4; ++attempt)
        {
            stop.ThrowIfCancellationRequested();
            nint source=project.WithAnimationHandle(publish);
            if (source == 0) return;
            // A rebuild can replace the whole native renderer.
            alternate.Invalidate();
            try { Native.Check(Host.cosmic_view_build(view,source,request.Width,request.Height)); }
            finally { Host.cosmic_view_release(source); }
        }
        throw new InvalidOperationException("Assets changed repeatedly during viewport preparation");
    }

    internal DisplayFrame Draw(DisplayRequest request, Span<uint> pixels)
    {
        ObjectDisposedException.ThrowIf(view == 0,this);
        InvalidateBoth();
        fixed (uint* data = pixels)
        {
            Native.Check(Host.cosmic_view_draw(view,in request,data,(uint)pixels.Length,out var result));
            return result;
        }
    }

    internal DisplayFrame DrawMapped(DisplayRequest request,out DisplayPixels pixels)
    {
        ObjectDisposedException.ThrowIf(view==0,this);
        storage.Invalidate();
        var size=(request.Width,request.Height);
        if (mappedSize!=size) alternate.Invalidate();
        int count=checked((int)(request.Width*request.Height));
        Native.Check(Host.cosmic_view_draw_mapped(view,in request,out var data,(uint)count,out var result));
        // The extra lifetime expires with this draw. Invalidate the
        // older token even if the next frame is a resize or an Edit view.
        alternate.Invalidate();
        mappedSize=size;
        pixels=storage.Publish(data,count);
        return result;
    }

    internal void Timings(bool enabled)=>Native.Check(Host.cosmic_view_timings(view,enabled ? 1u : 0u));
    internal bool TryQuality(uint style)
    {
        InvalidateBoth();
        uint profile=((style>>2)&3u) | ((style>>17)<<16);
        Native.Check(Host.cosmic_view_quality(view,profile,out var applied));
        return applied!=0;
    }
    internal void SaveReference(string filename,uint samples)
    {
        ObjectDisposedException.ThrowIf(view==0,this);
        InvalidateBoth();
        Native.Check(Host.cosmic_view_save_reference(view,filename,samples));
    }
    internal ViewReadings Readings()
    {
        Native.Check(Host.cosmic_view_readings(view,out var reading,(uint)sizeof(ViewReadings)));
        return reading;
    }
    internal ViewStatistics Statistics()
    {
        ObjectDisposedException.ThrowIf(view==0,this);
        Native.Check(Host.cosmic_view_profile(view,out var stats,(uint)sizeof(ViewStatistics)));
        return stats;
    }

    public void Dispose()
    {
        InvalidateBoth();
        Host.cosmic_view_close(view);
        view = 0;
    }
}

internal sealed unsafe class PlayClock : IDisposable
{
    private nint instance;

    internal PlayClock(GameActions actions)
    {
        Host.Verify();
        var bindings = actions.Compile();
        fixed (ControlBinding* data = bindings)
            Native.Check(Host.cosmic_studio_clock(data,(uint)bindings.Length,out instance));
    }

    internal Batch Plan(long nanoseconds)
    {
        Native.Check(Host.cosmic_studio_plan(instance,nanoseconds,out var result));
        return result;
    }

    internal void Key(uint source, bool down) => Host.cosmic_studio_key(instance,source,down ? 1 : 0);
    internal void Controller(ControllerState state) => Host.cosmic_studio_pad(instance,state);
    internal void Cancel() => Host.cosmic_studio_cancel(instance);

    public void Dispose()
    {
        Host.cosmic_studio_destroy(instance);
        instance = 0;
    }
}
