using Cosmic.Studio;
using System.Diagnostics;
using System.Text.Json;
using Avalonia.VisualTree;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // One session with many real Play/Stop transitions, followed by a long
    // uninterrupted run. All launch, input and rendering go through the host.
    private static async Task Lifetime(StudioWindow host,int cycles,int frames,RenderQuality? preset=null)
    {
        if (cycles is <1 or >2000 || frames is <120 or >216000) throw new ArgumentOutOfRangeException();
        var s=host.Session;
        var scene=host.Scene;
        var game=host.Game;
        var folder=s.Options.Check!;
        var messages=new List<string>();
        s.Feedback+=(m,isError)=>{if(isError) messages.Add(m);};
        var process=Process.GetCurrentProcess();
        var samples=new List<object>();
        var launches=new List<double>();
        var starts=new List<object>();
        var stops=new List<double>();
        using var report=File.CreateText(Path.Combine(folder,"Lifetime.log"));
        report.AutoFlush=true;
        void Memory(string stage,bool collect)
        {
            long managed=GC.GetTotalMemory(collect);
            process.Refresh();
            var row=new{stage,timeSeconds=process.TotalProcessorTime.TotalSeconds,managed,
                working=process.WorkingSet64,peak=process.PeakWorkingSet64,
                privateBytes=process.PrivateMemorySize64,handles=process.HandleCount,threads=process.Threads.Count,
                allocation=GC.GetTotalAllocatedBytes(),gen2=GC.CollectionCount(2),
                host.Queue.Allocations,host.Queue.Transfers,host.Queue.DelayedTransfers,scene=scene.Presentations,game=game.Presentations};
            report.WriteLine(JsonSerializer.Serialize(row));
            samples.Add(row);
        }
        if (preset is {} quality)
        {
            // Keep Scene at High while trying each Game preset. Even a
            // different input scale should reuse the renderer when playing.
            var before=scene.Presentations;
            scene.Configure(scene.Settings with {Size=ViewSize.QHD,Quality=RenderQuality.High,Statistics=true});
            game.Configure(game.Settings with {Size=ViewSize.QHD,Quality=quality,Statistics=true});
            await Until(()=>scene.Failed || scene.Settled && scene.Presentations>before,"No QHD Scene frame",90);
            Require(!scene.Failed && s.Options.Raster==false,"Expected normal device selection at 1440p");
        }
        var original=s.Project.State;
        var selection=s.Selection.ToArray();
        var saved=s.Versions.SavedState;
        var initialDirty=s.Dirty;
        var intervals=new double[frames];
        var worker=new double[frames];
        var transfer=new double[frames];
        var delivery=preset==null ? null : new FrameDelivery[frames];
        var ticksShown=preset==null ? null : new ulong[frames];
        // Preallocate outside the measurement and count a shared bitmap's
        // GPU cost only once. Presentation intervals still include every arrival.
        var gpu=preset==null ? null : new double[frames];
        var passes=preset==null ? null : new GpuTimes[frames];
        var preparation=new double[gpu?.Length??0];
        // An arrival may reuse a display image, and a distinct submission
        // may lack GPU timestamps. Both series refer back to the UI frame.
        var submittedAt=new int[preparation.Length];
        var timedAt=new int[preparation.Length];
        var fence=new double[preparation.Length];
        var completion=new double[preparation.Length];
        var readback=new double[preparation.Length];
        var current=default(ViewStatistics);
        int submissions=0,timed=0;
        ulong peakBytes=0;
        long last=0;
        int n=0;
        bool continuous=false;
        var complete=new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        void Observe(WorldView view)
        {
            if (!continuous || n==frames) return;
            intervals[n]=Stopwatch.GetElapsedTime(last,view.LastPresented).TotalMilliseconds;
            if (gpu!=null && view.Statistics.Submission!=current.Submission)
            {
                current=view.Statistics;
                submittedAt[submissions]=n;
                preparation[submissions]=current.PreparationMs;
                fence[submissions]=current.FenceMs;
                completion[submissions]=current.CompletionMs;
                readback[submissions]=current.DisplayCopyMs;
                submissions++;
                peakBytes=Math.Max(peakBytes,current.Allocated);
                if (current.Timestamps!=0 && current.GpuMs>=0)
                {
                    timedAt[timed]=n;
                    gpu[timed]=current.GpuMs;
                    passes![timed++]=current.Passes;
                }
            }
            if (delivery!=null)
            {
                delivery[n]=view.Delivery;
                ticksShown![n]=view.Shown.Stamp.Tick;
            }
            worker[n]=view.LastDrawMs;
            transfer[n++]=view.LastTransferMs;
            last=view.LastPresented;
            if (n==frames) complete.TrySetResult();
        }
        game.Presented+=Observe;
        ulong lost=0;
        async Task Begin()
        {
            long first=0;
            uint samples=0,phase=0;
            void Measure(WorldView view,RenderQueue.Presentation frame)
            {
                if (first!=0 || frame.Frame.Stamp.Generation!=s.Project.State.Revision.Generation) return;
                samples=frame.Request.Draw.Samples;
                phase=frame.Stats.ViewPhase;
                starts.Add(new{samples,phase,frame.DrawMs,view.Delivery.RequestTick,
                    ShownTick=frame.Frame.Stamp.Tick,view.Delivery.ArrivalTick});
            }
            void Presented(WorldView view)
            {
                if (first==0 && view.Shown.Stamp.Generation==s.Project.State.Revision.Generation)
                    first=view.LastPresented;
            }
            game.Presented+=Presented;
            if (preset!=null) game.Sample+=Measure;
            var stamp=Stopwatch.GetTimestamp();
            try
            {
                host.Invoke("play");
                Require(s.State.Playing && s.Player.Stream.Running,"Play failed. "+string.Join(" / ",messages));
                await Until(()=>game.Failed || first!=0,"Missing game view");
                Require(!game.Failed,"Game failed.");
                if (preset!=null) Require(samples==1 && phase==0,
                    $"First live Play frame accumulated {samples} samples at phase {phase}.");
                launches.Add(Stopwatch.GetElapsedTime(stamp,first).TotalMilliseconds);
            }
            finally {game.Presented-=Presented;game.Sample-=Measure;}
        }
        async Task End()
        {
            lost+=s.Player.Stream.Dropped;
            var before=scene.Presentations;
            var stamp=Stopwatch.GetTimestamp();
            host.Invoke("play");
            Require(!s.State.Playing && !s.Player.Stream.Running,"Stop failed.");
            await Until(()=>scene.Failed || scene.Presentations>before && scene.Shown.Stamp==s.Project.State.Revision,"Stale edit view");
            Require(!scene.Failed && s.Selection.SequenceEqual(selection) && saved==s.Versions.SavedState &&
                original.Count==s.Project.State.Count && initialDirty==s.Dirty,"Play contaminated edit state.");
            stops.Add(Stopwatch.GetElapsedTime(stamp,scene.LastPresented).TotalMilliseconds);
        }
        try
        {
            Memory("Initial",true);
            for (int i=1;i<=cycles;i++)
            {
                await Begin();
                var start=game.Presentations;
                await Until(()=>game.Presentations>=start+3,"Continuous Play stalled.");
                // Every tenth cycle requests a fresh game camera sample
                // immediately before Stop, while its frame is in flight.
                if (i%10==0) game.SetCamera(null);
                await End();
                if (i==1 || i%20==0 || i==cycles) Memory("After "+i,true);
            }
            await Begin();
            int warm=game.Presentations;
            // After the checked bitmap copy, hold only its token and verify
            // that a later submission cannot be mistaken for that image.
            DisplayPixels? previous=null;
            void Remember(WorldView _,RenderQueue.Presentation frame)
            {
                if (previous!=null) return;
                Require(frame.Pixels.Length==2560*1440,"Mapped viewport dimensions changed.");
                previous=frame.Pixels;
            }
            if (preset!=null) game.Sample+=Remember;
            try {await Until(()=>game.Presentations>=warm+120,"Warm-up stalled.");}
            finally {game.Sample-=Remember;}
            if (preset!=null)
            {
                bool expired=false;
                if (previous is {} old)
                {
                    try {old.Read(0,static (_,_)=>{});}
                    catch (InvalidOperationException) {expired=true;}
                }
                Require(expired,"A stale viewport token survived display reuse.");
            }
            Memory("Before sustained Play",false);
            var baseline=GC.GetTotalAllocatedBytes();
            var cpu=process.TotalProcessorTime;
            ulong tick=s.Project.State.RunTick;
            last=game.LastPresented;
            var begin=last;
            continuous=true;
            int measured=0;
            int minute=1;
            while (!complete.Task.IsCompleted)
            {
                try {await complete.Task.WaitAsync(TimeSpan.FromSeconds(5));}
                catch (TimeoutException)
                {
                    if (n==measured || !s.Player.Stream.Running || game.Failed)
                        throw new InvalidOperationException($"No frame progress at {n}/{frames}, game {game.Presentations}, " +
                            $"tick {s.Project.State.RunTick}, window {host.WindowState}, attached {game.Area.IsAttachedToVisualTree()}, " +
                            $"visible {game.Area.IsEffectivelyVisible}, failed {game.Failed}, running {s.Player.Stream.Running}. "+string.Join(" / ",messages));
                    measured=n;
                    // Record trends outside the frame callback without forcing a GC.
                    // The cost of the observation remains in the frame series.
                    if (Stopwatch.GetElapsedTime(begin,last).TotalMinutes>=minute)
                        Memory($"Sustained minute {minute++}",false);
                }
            }
            continuous=false;
            double seconds=Stopwatch.GetElapsedTime(begin,last).TotalSeconds;
            long allocated=GC.GetTotalAllocatedBytes()-baseline;
            ulong ticks=s.Project.State.RunTick-tick;
            process.Refresh();
            double normalized=(process.TotalProcessorTime-cpu).TotalSeconds*100/(seconds*Environment.ProcessorCount);
            Memory("After sustained Play",false);
            await End();
            await Task.Delay(500);
            Memory("Returned to Edit",true);
            File.WriteAllText(Path.Combine(folder,"Samples.json"),JsonSerializer.Serialize(new{launches,starts,stops,intervals,worker,transfer}));
            if (gpu!=null && passes!=null)
            {
                var arrivals=delivery!;
                var paints=arrivals[^1].Paints-arrivals[0].Paints;
                var replaced=arrivals[^1].Replaced-arrivals[0].Replaced;
                Require(paints>=0 && replaced>=0 && paints+replaced==frames-1 &&
                    arrivals.All(f=>f.QueueMs>=0 && f.PublishMs>=0 &&
                    f.DispatchMs>=0 && f.LastPaintMs>=0 && f.Limit>0),"Invalid frame delivery timings.");
                for (int i=0;i<frames;++i)
                {
                    var copy=arrivals[i].Bitmap;
                    double sum=copy.LockMs+copy.CopyMs+copy.UnlockMs;
                    Require(copy.LockMs>=0 && copy.CopyMs>=0 && copy.UnlockMs>=0 &&
                        double.IsFinite(sum) && sum<=transfer[i]+.001,"Invalid bitmap transfer intervals.");
                }
                var totals=gpu.AsSpan(0,timed).ToArray();
                var stages=passes.AsSpan(0,timed).ToArray();
                double[] Submitted(double[] samples)=>samples.AsSpan(0,submissions).ToArray();
                var intervalsByStage=new{preparation=Submitted(preparation),fence=Submitted(fence),
                    completion=Submitted(completion),readback=Submitted(readback)};
                foreach (var values in new[]{intervalsByStage.preparation,intervalsByStage.fence,intervalsByStage.completion,intervalsByStage.readback})
                    Require(values.All(t=>double.IsFinite(t) && t>=0),"Invalid viewport host interval.");
                // Sample wall time once, outside the measured frame loop.
                var intervalOriginUtc=DateTimeOffset.UtcNow-Stopwatch.GetElapsedTime(begin);
                var submissionFrames=submittedAt.AsSpan(0,submissions).ToArray();
                var timestampFrames=timedAt.AsSpan(0,timed).ToArray();
                File.WriteAllText(Path.Combine(folder,"RendererSamples.json"),JsonSerializer.Serialize(new{
                    intervalOriginUtc,submissionFrames,timestampFrames,totals,stages,host=intervalsByStage,delivery,ticksShown}));
                Distribution Stage(Func<GpuTimes,double> read)=>Distribution.Measure(stages.Select(read).ToArray());
                var rendering=new{quality=preset.ToString(),output="2560x1440",current.RasterWidth,current.RasterHeight,
                    current.Lighting,peakBytes,current.Allocated,submissions,timed,gpu=Distribution.Measure(totals),
                    paints,replaced,limit=arrivals[^1].Limit,
                    bitmapLock=Distribution.Measure(arrivals.Select(x=>x.Bitmap.LockMs).ToArray()),
                    bitmapCopy=Distribution.Measure(arrivals.Select(x=>x.Bitmap.CopyMs).ToArray()),
                    bitmapUnlock=Distribution.Measure(arrivals.Select(x=>x.Bitmap.UnlockMs).ToArray()),
                    queue=Distribution.Measure(arrivals.Select(x=>x.QueueMs).ToArray()),
                    publish=Distribution.Measure(arrivals.Select(x=>x.PublishMs).ToArray()),
                    dispatch=Distribution.Measure(arrivals.Select(x=>x.DispatchMs).ToArray()),
                    preparation=Distribution.Measure(intervalsByStage.preparation),fence=Distribution.Measure(intervalsByStage.fence),
                    completion=Distribution.Measure(intervalsByStage.completion),readback=Distribution.Measure(intervalsByStage.readback),
                    geometry=Stage(x=>x.GeometryMs),capture=Stage(x=>x.CaptureMs),bounce=Stage(x=>x.BounceMs),
                    gather=Stage(x=>x.GatherMs),shading=Stage(x=>x.ShadingMs),filter=Stage(x=>x.FilterMs),
                    atmosphere=Stage(x=>x.AtmosphereMs),lens=Stage(x=>x.LensMs),other=Stage(x=>x.OtherMs)};
                File.WriteAllText(Path.Combine(folder,"Renderer.json"),JsonSerializer.Serialize(rendering,Json));
                Require(submissions>0 && (current.Timestamps==0 || timed>0) &&
                    (preset==RenderQuality.High ? current is {RasterWidth:2560,RasterHeight:1440} :
                        current is {RasterWidth:1707,RasterHeight:960}),"Missing GPU data or unexpected internal resolution");
            }
            var summary=new{cycles,frames,ticks,lost,seconds,hz=n/seconds,cpuPercent=normalized,allocated,bytesPerFrame=allocated/(double)n,
                above25ms=intervals.Count(x=>x>25),above40ms=intervals.Count(x=>x>40),launch=Pace.Times(launches),
                stop=Pace.Times(stops),pacing=Distribution.Measure(intervals),draw=Distribution.Measure(worker),
                copy=Distribution.Measure(transfer),samples,messages};
            File.WriteAllText(Path.Combine(folder,"Lifetime.json"),JsonSerializer.Serialize(summary,Json));
            Require(messages.Count==0 && ticks>0 && n==frames,"Sustained Play failed. "+string.Join(" / ",messages));
            Require(host.Queue.Allocations==1 && host.Queue.Transfers==2*(cycles+1),
                $"Repeated tab changes used {host.Queue.Allocations} renderers and {host.Queue.Transfers} transfers.");
        }
        finally {game.Presented-=Observe;process.Dispose();}
    }
}
