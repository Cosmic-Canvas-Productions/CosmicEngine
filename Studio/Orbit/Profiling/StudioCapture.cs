using Cosmic.Tools;
using System.Diagnostics;
using System.Text.Json;

namespace Cosmic.Studio;
internal readonly record struct BitmapTransfer(double LockMs,double CopyMs,double UnlockMs);

// RequestTick and ArrivalTick bracket the publication tick in RenderSample.
// Paint counters describe earlier images at the time this one was accepted.
internal readonly record struct FrameDelivery(ulong RequestTick,ulong ArrivalTick,int Limit,
    double QueueMs,double PublishMs,double DispatchMs,long Paints,long Replaced,double LastPaintMs,bool Retained,BitmapTransfer Bitmap);

internal readonly record struct RenderSample(long Sequence,string View,int Width,int Height,ulong Tick,ulong Generation,
    bool Running,bool Shared,double AtMs,double IntervalMs,double DrawMs,double TransferMs,double TotalMs,
    ViewStatistics Renderer,CanvasStatistics UI,FrameDelivery Delivery);
internal sealed record Distribution(int Count,double MedianMs,double P99Ms,double WorstMs)
{
    internal static Distribution Measure(Span<double> samples)
    {
        if (samples.Length==0) return new(0,0,0,0);
        samples.Sort();
        return new(samples.Length,(samples[(samples.Length-1)/2]+samples[samples.Length/2])*.5,
            samples[(int)Math.Ceiling(samples.Length*.99)-1],samples[^1]);
    }
}
internal sealed record FrameSummary(Distribution Interval,Distribution Worker,Distribution Transfer,Distribution Gpu,
    Distribution UiCpu,Distribution UiGpu,int Samples,long Dropped);
internal sealed record SessionCapture(string Id,bool Recording,string Mode,double DurationMs,long WorkingSet,long ManagedHeap,
    long GrossAllocation,long TicksMissed,FrameSummary Scene,FrameSummary Game,TimingReport FixedTicks);
internal sealed record ProfileCapture(int Format,SessionCapture Summary,RenderSample[] Frames,TickCost[] Ticks);
internal sealed record FramePage(string Capture,bool Recording,long Next,long Missed,bool More,RenderSample[] Frames);

internal sealed partial class WorldView
{
    internal event Action<WorldView,RenderQueue.Presentation>? Sample;
    private bool profiling;
    internal void Profile(bool enable)
    {
        if (profiling==enable) return;
        profiling=enable;
        if (Settings.Statistics || disposed) return;
        dirty=true;
        Schedule();
    }
}

internal sealed class StudioCapture(StudioWindow host) : IDisposable
{
    private readonly Session s=host.Session;
    private const int Capacity=2048;
    private string? latest;
    private string mode="off";
    private long began,end,allocation,allocated,heap,memory;
    private string original="off";
    private string? settings;
    private ProfileCapture? complete;
    private readonly Track scene=new(),game=new();
    private sealed class Track
    {
        internal readonly RenderSample[] Frames=new RenderSample[Capacity];
        internal long Length,Previous;
        internal void Reset()=>Previous=Length=0;
        internal void Record(WorldView view,RenderQueue.Presentation frame,bool running,long start)
        {
            long now=view.LastPresented;
            double gap=Previous==0 || !running ? 0 : Stopwatch.GetElapsedTime(Previous,now).TotalMilliseconds;
            Previous=running ? now : 0;
            var draw=frame.Request.Draw;
            Frames[Length%Capacity]=new(Length+1,view.Id,(int)draw.Width,(int)draw.Height,view.Shown.Stamp.Tick,
                view.Shown.Stamp.Generation,running,frame.Shared,Stopwatch.GetElapsedTime(start,now).TotalMilliseconds,
                gap,frame.DrawMs,view.LastTransferMs,view.LastTotalMs,frame.Stats,frame.Canvas,view.Delivery);
            Length++;
        }
        internal int Count=>(int)Math.Min(Capacity,Length);
        internal RenderSample Get(int index)=>Frames[(Length-Count+index)%Capacity];
        internal FrameSummary Summary()
        {
            Distribution Metric(int key)
            {
                Span<double> values=stackalloc double[Capacity];
                int n=0;
                for (int i=0;i<Count;i++)
                {
                    var value=Get(i);
                    var ms=key switch
                    {
                        0=>value.IntervalMs==0 ? -1 : value.IntervalMs,
                        1=>value.DrawMs,2=>value.TransferMs,3=>value.Renderer.GpuMs,
                        4=>value.UI.Instances==0 ? -1 : value.UI.PrepareMs,
                        _=>value.UI.Instances==0 ? -1 : value.UI.GpuMs
                    };
                    if (double.IsFinite(ms) && ms>=0) values[n++]=ms;
                }
                return Distribution.Measure(values[..n]);
            }
            return new(Metric(0),Metric(1),Metric(2),Metric(3),Metric(4),Metric(5),Count,Length-Count);
        }
        internal RenderSample[] Copy(int last)
        {
            var result=new RenderSample[Math.Min(Count,last)];
            for (int i=0;i<result.Length;i++) result[i]=Get(Count-result.Length+i);
            return result;
        }
    }

    internal bool Recording {get;private set;}
    internal string Id {get;private set;}="";
    internal ProfileCapture? Saved=>complete;
    internal RenderSample[] Recent(bool inGame,int last)=>(inGame ? game : scene).Copy(last);
    internal FramePage Page(string which,string? capture,long after,int limit)
    {
        if (after<0 || limit is <1 or >64 || after>0 && capture==null || capture!=null && capture!=Id)
            throw new InvalidOperationException("Use the current capture ID, a nonnegative cursor and 1–64 frames.");
        var track=which switch
        {
            "scene"=>scene,"game"=>game,_=>throw new ArgumentException("Choose scene or game.")
        };
        if (after>track.Length) throw new InvalidOperationException("Frame cursor exceeds retained history.");
        long first=Math.Max(after,track.Length-track.Count);
        int start=(int)(first-(track.Length-track.Count));
        var samples=new RenderSample[Math.Min(limit,track.Count-start)];
        for (int i=0;i<samples.Length;i++) samples[i]=track.Get(start+i);
        return new(Id,Recording,first+samples.Length,first-after,first+samples.Length<track.Length,samples);
    }
    private void Arrived(WorldView view,RenderQueue.Presentation result)
    {
        if (Recording) (view.Game ? game : scene).Record(view,result,s.Player.Stream.Running,began);
    }

    internal void Begin(string choice)
    {
        if (Recording || !s.Ready || choice is not ("phases" or "scripts"))
            throw new InvalidOperationException("Choose Phases or Scripts in a ready project.");
        var capture=s.Tools.TimingSummary(1).Capture;
        original=capture.Mode;
        var active=s.Tools.SetProfiling(capture.Version,choice);
        latest=active.Latest;
        settings=active.Version;
        scene.Reset();game.Reset();
        mode=choice;
        complete=null;
        Id=Guid.NewGuid().ToString("N");
        allocation=GC.GetTotalAllocatedBytes();
        began=Stopwatch.GetTimestamp();
        Recording=true;
        host.Game.Sample+=Arrived;
        host.Scene.Sample+=Arrived;
        host.Scene.Profile(true);
        host.Game.Profile(true);
    }
    private void Detach()
    {
        Recording=false;
        host.Game.Sample-=Arrived;
        host.Scene.Sample-=Arrived;
        host.Scene.Profile(false);
        host.Game.Profile(false);
    }
    private void Counters()
    {
        end=Stopwatch.GetTimestamp();
        allocated=GC.GetTotalAllocatedBytes()-allocation;
        memory=Environment.WorkingSet;
        heap=GC.GetTotalMemory(false);
    }
    internal SessionCapture Read()
    {
        if (complete!=null) return complete.Summary;
        if (Recording) Counters();
        if (latest==null) throw new InvalidOperationException("No capture yet. Use Record in the Profiler panel.");
        var window=s.Tools.CaptureWindow(latest,false);
        return Summarize(window.Report,window.Missed);
    }
    private SessionCapture Summarize(TimingReport report,long missed)=>
        new(Id,Recording,mode,Stopwatch.GetElapsedTime(began,end).TotalMilliseconds,memory,heap,allocated,
            missed,scene.Summary(),game.Summary(),report);

    internal ProfileCapture Stop()
    {
        if (!Recording) throw new InvalidOperationException("Start a capture first.");
        Counters();
        Detach();
        (TimingReport Report,long Missed,TickCost[] Rows) window;
        lock(s.Tools.Commands)
        {
            var current=s.Tools.TimingSummary(1).Capture;
            // Do not undo a change another profiling client made during this session.
            if (current.Version==settings) s.Tools.SetProfiling(current.Version,original);
            window=s.Tools.CaptureWindow(latest!,true);
        }
        return complete=new(1,Summarize(window.Report,window.Missed),
            scene.Copy(Capacity).Concat(game.Copy(Capacity)).OrderBy(v=>v.AtMs).ToArray(),window.Rows);
    }
    internal async Task Save(string file,CancellationToken cancel)
    {
        var data=complete ?? throw new InvalidOperationException("Stop a capture before saving it.");
        await s.Activity.Run("Save profile capture",job=>Task.Run(()=>
        {
            var json=JsonSerializer.SerializeToUtf8Bytes(data,new JsonSerializerOptions(JsonSerializerDefaults.Web));
            job.Token.ThrowIfCancellationRequested();
            return SceneStorage.Create(file,stream=>stream.Write(json),job.Token);
        },job.Token),cancel,target:file,estimate:8<<20);
    }
    public void Dispose()
    {
        if (Recording) Detach();
    }
}
