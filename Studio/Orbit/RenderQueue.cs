using System.Collections.Concurrent;
using System.Diagnostics;
using System.Numerics;
using Avalonia.Media.Imaging;
using Avalonia.Platform;

namespace Cosmic.Studio;

// Serialize GPU work and keep each camera's native lighting, visibility and
// accumulation history separate. Each view owns one buffer until presented.
internal sealed class RenderQueue : IDisposable
{
    internal sealed class Channel(Action<Presentation> presented,Action<Exception> failed)
    {
        internal readonly Action<Presentation> Presented=presented;
        internal readonly Action<Exception> Failed=failed;
        internal Display? Display;
        internal DisplayPixels Pixels;
        internal ReadOnlyMemory<UiTarget> Targets;
        internal DisplayFrame Frame;
        // The native publication is immutable between Sync operations.
        // An idle owner can accept a selection-only UI revision without
        // discarding the sample sequence. Retain the source stamp to
        // check every subsequent refinement of this exact publication.
        private Revision? selectedSource;
        internal bool AcceptSelection(Revision before,Revision after,ulong camera)
        {
            if (Busy || Retired || !OwnsDisplay || Waiting!=null || Request.Camera!=camera ||
                Frame.Stamp!=before || Request.World!=before || Request.PrepareOnly ||
                Request.Gesture.Object!=0 || Request.Pose!=null || Request.Lighting!=null ||
                Request.Design!=null || Request.Probe!=null && !Request.InspectOnly) return false;
            selectedSource??=before;
            Frame=Frame with {Stamp=after};
            Request=Request with {World=after};
            return true;
        }

        internal void CompleteDraw(DisplayFrame drawn,bool reuse)
        {
            if (!reuse) selectedSource=null;
            if (selectedSource==drawn.Stamp && Frame.Stamp==Request.World)
                drawn=drawn with {Stamp=Frame.Stamp};
            Frame=drawn;
        }
        // Worker-only. RebuildFilter replaces its immutable array on
        // every change. The displayed stamp identifies the actual
        // publication, even if a newer edit won while Sync was queued.
        internal ulong[]? Filter;
        internal Submission Request;
        internal double DrawMs;
        internal uint Style;
        internal ViewStatistics Stats;
        internal ViewReadings Readings;
        internal CanvasStatistics Canvas;
        internal SurfacePoint Point;
        internal long Submitted,Started,Published,Ready;
        internal bool Busy,RetainDisplay,Retained;
        // Reservations are made on the UI thread, in submission order.
        // Only the graphics worker ever touches the native handles.
        internal bool OwnsDisplay;
        internal Channel? TakeFrom;
        internal Channel? Waiting;
        internal volatile bool Retired;
        internal readonly List<Channel> Sharing=[];
    }
    internal readonly record struct Submission(DisplayRequest Draw,Revision World,ulong Camera,bool Game,DragPose Gesture,
        uint Style=0,bool Extend=false,ulong Sequence=0,ViewProbe? Probe=null,ulong[]? Excluded=null,
        PosePreview? Pose=null,UiFrame? Design=null,bool PrepareOnly=false,LightingPreview? Lighting=null,bool Accumulate=false,
        bool RefreshComparison=false,bool InspectOnly=false,DragPose[]? GestureRoots=null,ParticlePreview? Particles=null)
    {
        internal ulong[]? StableFilter => !Game && !PrepareOnly && Gesture.Object==0 &&
            Pose==null && Design==null && Lighting==null && Particles==null && Excluded is {Length:>0} ? Excluded : null;
    }
    internal readonly record struct Presentation(Submission Request,DisplayFrame Frame,DisplayPixels Pixels,
        ReadOnlyMemory<UiTarget> Targets,double DrawMs,double TotalMs,ViewStatistics Stats,bool Shared,SurfacePoint Point,
        CanvasStatistics Canvas,ViewReadings Readings,double WaitMs,double PublishMs,double DispatchMs,bool Retained,
        FrameImage.Delivery? Images=null)
    {
        internal CameraExposure Exposure=>Readings.Exposure;
    }
    // Only these options can be changed on an existing native display.
    // Debug shaders and visibility/GI backends still require their own device.
    private const uint QualityMask=(3u<<2) | (0x7fffu<<17);
    private const uint TimingMask=1u<<16;
    private const uint MutableStyle=QualityMask | TimingMask;

    private readonly List<Channel> games=[];
    private readonly List<Channel> hidden=[];
    internal int Transfers { get; private set; }
    internal int DelayedTransfers { get; private set; }
    internal int Allocations { get; private set; }
    private sealed record Export(string Path,uint Samples,TaskCompletionSource Done);
    private readonly BlockingCollection<(Channel Channel,Export? Export)> pending=new();
    private readonly HashSet<Channel> active=[];
    private readonly Session session;
    private readonly CancellationTokenSource stop=new();
    private readonly Thread thread;

    internal RenderQueue(Session session)
    {
        this.session=session;
        thread=new(Run){Name="Cosmic Studio graphics",IsBackground=true};
        thread.Start();
    }
    internal void Detach(Channel view)
    {
        if (!view.Retired && !hidden.Contains(view)) hidden.Add(view);
    }
    internal void Attach(Channel view)=>hidden.Remove(view);

    internal void Submit(Channel target,Submission request,bool reuseHidden=false,bool retainDisplay=false)
    {
        if (target.Retired || target.Busy) throw new InvalidOperationException("The view already owns a pending frame.");
        target.Busy=true;
        target.RetainDisplay=retainDisplay && request.Game && target.OwnsDisplay;
        target.Request=request;
        target.Submitted=Stopwatch.GetTimestamp();
        // Two path-traced views can have identical cameras but different
        // sample histories. Keep each progressive sequence on its owner.
        if (!request.InspectOnly && request.Game && (request.Draw.Flags&DisplayRequest.Reference)==0)
        {
            // Share only identical requests, including cut/snapshot state, UI
            // dimensions and diagnostic flags. No sharing across world ticks.
            foreach (var other in games)
            {
                var match=other.Request;
                if (!other.Retired && match.Draw==request.Draw && match.World==request.World && match.Style==request.Style &&
                    match.Gesture==request.Gesture && match.GestureRoots==request.GestureRoots &&
                    match.Design==request.Design && match.Lighting==request.Lighting)
                {
                    other.Sharing.Add(target);
                    return;
                }
            }
            games.Add(target);
        }
        // Prefer an idle, detached viewport. During a quick Play/Stop the
        // outgoing frame can still be in use. Queue the new tab behind its
        // final reader rather than opening a second Vulkan renderer.
        Channel? retiring=null,retune=null;
        if (reuseHidden && !target.OwnsDisplay)
            for (int i=hidden.Count-1;i>=0;i--)
            {
                var previous=hidden[i];
                // A paused Game tab can render on demand while detached.
                // Submit has already marked the target busy, so treating it
                // as a donor would queue the draw behind its own completion.
                if (previous==target) continue;
                // A tab can be hidden again before its first draw on a
                // borrowed display completes. Deliver checks ownership
                // before transferring the display back to the waiting tab.
                if ((!previous.OwnsDisplay && !previous.Busy) || previous.Retired || previous.Waiting!=null ||
                    previous.Request.Draw.Width!=request.Draw.Width || previous.Request.Draw.Height!=request.Draw.Height)
                    continue;
                uint changed=(previous.Busy ? previous.Request.Style : previous.Style)^request.Style;
                if ((changed&~MutableStyle)!=0) continue;
                if (previous.Busy) {retiring??=previous;continue;}
                // Prefer a display with the same sample budget and scale.
                // A compatible idle display is cheaper than loading a second
                // device, pipeline set, scene and texture library.
                if ((changed&QualityMask)!=0) {retune??=previous;continue;}
                Reserve(previous,target);
                pending.Add((target,null));
                return;
            }
        if (retune!=null) Reserve(retune,target);
        else if (retiring!=null)
        {
            retiring.Waiting=target;
            return;
        }
        pending.Add((target,null));
    }
    private void Reserve(Channel previous,Channel next)
    {
        previous.OwnsDisplay=false;
        next.TakeFrom=previous;
        ++Transfers;
    }
    internal void Release(Channel target)
    {
        hidden.Remove(target);
        target.Retired=true;
        if (!target.Busy) pending.Add((target,null));
    }
    // The UI can request only an idle, completed still. Put its readback
    // before any further draws, transfers or release on this same worker.
    internal Task SaveReference(Channel view,string path,uint samples)
    {
        if (view.Retired || view.Busy || !view.OwnsDisplay || samples==0 ||
            view.Readings.PathSamples!=samples || (view.Request.Draw.Flags&DisplayRequest.Reference)==0)
            throw new InvalidOperationException("Wait for the path-traced still to finish.");
        var done=new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        pending.Add((view,new(path,samples,done)));
        return done.Task;
    }

    private void Run()
    {
        try
        {
            foreach (var (channel,export) in pending.GetConsumingEnumerable())
            {
                if (stop.IsCancellationRequested)
                {
                    export?.Done.TrySetCanceled();
                    continue;
                }
                if (export!=null)
                {
                    try
                    {
                        var display=channel.Display ?? throw new InvalidOperationException("The view has closed.");
                        display.SaveReference(export.Path,export.Samples);
                        export.Done.TrySetResult();
                    }
                    catch (Exception e) {export.Done.TrySetException(e);}
                    continue;
                }
                if (channel.Retired && !channel.Busy)
                {
                    if (active.Remove(channel)) channel.Display?.Dispose();
                    continue;
                }
                try
                {
                    var start=channel.Started=Stopwatch.GetTimestamp();
                    active.Add(channel);
                    var request=channel.Request;
                    var draw=request.Draw;
                    if (request.InspectOnly)
                    {
                        var owner=channel.Display ?? throw new InvalidOperationException("The view has closed.");
                        channel.Published=start;
                        ulong id=request.Probe?.Box==null ? owner.PickDisplay(draw.Pointer) : 0;
                        channel.Frame=channel.Frame with {Picked=id,Errors=Host.cosmic_view_errors()};
                        ReadSelection(channel,owner,request);
                        channel.Ready=Stopwatch.GetTimestamp();
                        Dispatch.UIThread.Post(()=>Complete(channel,null),DispatcherPriority.Render);
                        continue;
                    }
                    if (channel.TakeFrom is {} previous)
                    {
                        channel.TakeFrom=null;
                        channel.Filter=previous.Filter=null;
                        channel.Display=previous.Display;
                        channel.Style=previous.Style;
                        previous.Display=null;
                        previous.Pixels=default;
                        previous.Targets=default;
                        // Force both a camera cut and transport reset even
                        // when the next tab shows the same world generation.
                        draw=draw with {Flags=draw.Flags|DisplayRequest.Snapshot};
                    }
                    if (channel.Style!=request.Style)
                    {
                        channel.Filter=null;
                        uint changed=channel.Style^request.Style;
                        if (channel.Display is {} current && (changed&~MutableStyle)==0 &&
                            ((changed&QualityMask)==0 || current.TryQuality(request.Style)))
                        {
                            if ((changed&TimingMask)!=0) current.Timings((request.Style&TimingMask)!=0);
                        }
                        else
                        {
                            channel.Display?.Dispose();
                            channel.Display=null;
                        }
                        channel.Style=request.Style;
                    }
                    // A hidden channel can lose its display between presentations.
                    // A replacement always needs a new native publication.
                    bool refine=request.Accumulate && channel.Display!=null;
                    if (channel.Display==null) ++Allocations;
                    var display=channel.Display ??= new(session.Options,channel.Style);
                    channel.Retained=channel.RetainDisplay && display.TryRetainDisplay(draw);
                    channel.Pixels=default;
                    // An orbit or pick on the same isolated scene can use
                    // its existing publication. Republish on any edit or
                    // mask change so genuine visibility edits survive.
                    var filter=request.StableFilter;
                    bool reuse=refine || filter!=null && ReferenceEquals(filter,channel.Filter) &&
                        channel.Frame.Stamp==request.World;
                    channel.Filter=null;
                    if (!reuse) display.Sync(session.Project,request,stop.Token);
                    if (stop.IsCancellationRequested) break;
                    channel.Published=Stopwatch.GetTimestamp();
                    if (request.PrepareOnly)
                    {
                        Dispatch.UIThread.Post(()=>Complete(channel,null),DispatcherPriority.Render);
                        continue;
                    }
                    if (request.Lighting is {} preview) display.PreviewLighting(preview);
                    if (request.Particles is {} particles) display.PreviewParticles(particles);
                    if (!reuse && request.Excluded is {Length:>0} mask && !request.Game) display.Exclude(mask);
                    channel.CompleteDraw(display.DrawMapped(draw,out channel.Pixels),reuse);
                    if (!refine && channel.Frame.Errors==0 && channel.Frame.Stamp==request.World)
                        channel.Filter=filter;
                    ReadSelection(channel,display,request);
                    channel.Readings=display.Readings();
                    channel.Stats=(request.Style&TimingMask)!=0 ? display.Statistics() : default;
                    channel.Canvas=(request.Style&TimingMask)!=0 && request.Game ? display.CanvasStats() : default;
                    channel.Targets=display.Targets;
                    channel.Ready=Stopwatch.GetTimestamp();
                    channel.DrawMs=Stopwatch.GetElapsedTime(start,channel.Ready).TotalMilliseconds;
                    Dispatch.UIThread.Post(()=>Complete(channel,null),DispatcherPriority.Render);
                }
                catch (Exception e)
                {
                    channel.Display?.Dispose();
                    channel.Display=null;
                    channel.Filter=null;
                    Dispatch.UIThread.Post(()=>Complete(channel,e));
                }
            }
        }
        finally
        {
            foreach (var item in active) item.Display?.Dispose();
        }
    }
    private static void ReadSelection(Channel channel,Display display,Submission request)
    {
        channel.Point=channel.Frame.Picked==0 ? default : display.Hit(request.Probe?.Nearest==true);
        if (request.Probe?.Box is {} box)
        {
            try {request.Probe.Objects=display.InBox(box);}
            catch (InvalidOperationException e) {request.Probe.Done.TrySetException(e);}
        }
    }

    private void Complete(Channel channel,Exception? failure)
    {
        if (stop.IsCancellationRequested) return;
        channel.OwnsDisplay=failure==null;
        if (channel.Request.Game) games.Remove(channel);
        // Do not retain native pixels in the shared image. A view may
        // close during delivery or start rendering the next tick.
        using var images=channel.Sharing.Count==0 ? null : new FrameImage.Delivery();
        // Shared readers consume the frame first. The owner may enqueue
        // the next tick during its final bitmap copy under a pixel lock.
        void Deliver(Channel reader)
        {
            // Presented may submit again on this channel before it
            // returns. Keep errors attached to the request being delivered.
            var request=reader.Request;
            var next=reader.Waiting;
            reader.Waiting=null;
            reader.Busy=false;
            try
            {
                if (reader.Retired) {request.Probe?.Stale();pending.Add((reader,null));return;}
                if (failure!=null) throw failure;
                if (channel.Frame.Errors!=0) throw new InvalidOperationException("Vulkan validation failed.");
                var now=Stopwatch.GetTimestamp();
                // A shared reader can join a job already on the GPU. Its
                // wait starts at its own request and never goes negative.
                long queued=reader.Submitted;
                reader.Presented(new(request,channel.Frame,channel.Pixels,channel.Targets,channel.DrawMs,
                    Stopwatch.GetElapsedTime(queued,now).TotalMilliseconds,channel.Stats,reader!=channel,
                    channel.Point,channel.Canvas,channel.Readings,
                    Stopwatch.GetElapsedTime(queued,Math.Max(queued,channel.Started)).TotalMilliseconds,
                    Stopwatch.GetElapsedTime(channel.Started,channel.Published).TotalMilliseconds,
                    Stopwatch.GetElapsedTime(Math.Max(queued,channel.Ready),now).TotalMilliseconds,channel.Retained,images));
            }
            catch (Exception e) {request.Probe?.Done.TrySetException(e);reader.Failed(e);}
            finally
            {
                // The old tab may have become visible, closed or submitted
                // another frame during delivery. In that case leave it alone.
                if (next!=null && !stop.IsCancellationRequested)
                {
                    if (failure==null && reader.OwnsDisplay && !reader.Retired && !reader.Busy && hidden.Contains(reader) &&
                        ((reader.Style^next.Request.Style)&~MutableStyle)==0)
                    {
                        Reserve(reader,next);
                        ++DelayedTransfers;
                    }
                    pending.Add((next,null));
                }
            }
        }
        foreach (var reader in channel.Sharing) Deliver(reader);
        channel.Sharing.Clear();
        Deliver(channel);
    }

    internal static BitmapTransfer Copy(WriteableBitmap bitmap,DisplayPixels pixels)
    {
        var start=Stopwatch.GetTimestamp();
        long locked,copied;
        using (var buffer=bitmap.Lock())
        {
            locked=Stopwatch.GetTimestamp();
            pixels.Read(buffer,static (source,destination)=>Copy(destination,source));
            copied=Stopwatch.GetTimestamp();
        }
        var released=Stopwatch.GetTimestamp();
        return new(Stopwatch.GetElapsedTime(start,locked).TotalMilliseconds,
            Stopwatch.GetElapsedTime(locked,copied).TotalMilliseconds,
            Stopwatch.GetElapsedTime(copied,released).TotalMilliseconds);
    }

    internal static void Copy(WriteableBitmap bitmap,ReadOnlySpan<uint> pixels)
    {
        using var buffer=bitmap.Lock();
        Copy(buffer,pixels);
    }

    private static unsafe void Copy(ILockedFramebuffer buffer,ReadOnlySpan<uint> pixels)
    {
        int row=checked(buffer.Size.Width*4);
        if (pixels.Length!=buffer.Size.Width*buffer.Size.Height || buffer.RowBytes<row)
            throw new InvalidOperationException("The viewport changed size during presentation.");
        fixed (uint* src=pixels)
        {
            if (buffer.RowBytes==row) Buffer.MemoryCopy(src,(void*)buffer.Address,pixels.Length*4,pixels.Length*4);
            else for (int y=0;y<buffer.Size.Height;y++)
                Buffer.MemoryCopy(src+y*buffer.Size.Width,(void*)(buffer.Address+y*buffer.RowBytes),row,row);
        }
    }

    public void Dispose()
    {
        stop.Cancel();
        pending.CompleteAdding();
        thread.Join();
        pending.Dispose();
        stop.Dispose();
    }
}
