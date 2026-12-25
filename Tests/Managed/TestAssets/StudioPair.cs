using System.Diagnostics;
using System.IO;
using System.Text.Json;

namespace Cosmic.TestAssets;

// Measure on the UI dispatcher. Selection completes when the overlay for
// the chosen object is recorded. Edit and Play require a viewport bitmap.
// Neither event measures scan-out by the monitor.
internal sealed class StudioPair(string host,string directory,Action<int> select,Action<float> edit,
    Action layout,Action play,Action stop,Action<uint,bool> key,Action cancel,Func<ulong> dropped)
{
    internal readonly record struct Sample(double Median,double P99,double Max);
    private sealed record Observation(double UiMs,double ArrivalMs,long Bytes);
    private static Sample Percentiles(IEnumerable<double> observations)
    {
        var sorted=observations.Order().ToArray();
        return new((sorted[(sorted.Length-1)/2]+sorted[sorted.Length/2])/2,sorted[(int)Math.Ceiling(sorted.Length*.99)-1],sorted[^1]);
    }
    private TaskCompletionSource? signal;
    private readonly double[] intervals=new double[270],workers=new double[270],copies=new double[270];
    private long last;
    private int count,arrivals;
    private bool playing;
    private long first;
    internal void Arrived(double worker,double transfer=0)
    {
        long now=Stopwatch.GetTimestamp();
        arrivals++;
        if (playing && count<intervals.Length)
        {
            if (count==0) first=now;
            intervals[count]=Stopwatch.GetElapsedTime(last,now).TotalMilliseconds;
            workers[count]=worker;
            copies[count]=transfer;
            last=now;
            ++count;
            if (count==2) key(44,false);
            if (count%30==0)
            {
                cancel();
                key((count/30%4) switch{0=>4u,1=>26u,2=>7u,_=>22u},true);
            }
            if (count<intervals.Length) return;
        }
        signal?.TrySetResult();
    }

    private async Task<Observation> Time(Action operation)
    {
        signal=new(TaskCreationOptions.RunContinuationsAsynchronously);
        long bytes=GC.GetAllocatedBytesForCurrentThread();
        var start=Stopwatch.GetTimestamp();
        operation();
        layout();
        var ui=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
        long allocated=GC.GetAllocatedBytesForCurrentThread()-bytes;
        await signal.Task.WaitAsync(TimeSpan.FromSeconds(15));
        return new(ui,Stopwatch.GetElapsedTime(start).TotalMilliseconds,allocated);
    }
    internal async Task Run(double scale)
    {
        const int Warm=20,Trials=120;
        var selections=new List<Observation>();
        var edits=new List<Observation>();
        var process=Process.GetCurrentProcess();
        await Task.Delay(500);
        var resident=process.WorkingSet64;
        long heap=GC.GetTotalMemory(false);
        for (int i=0;i<Trials+Warm;i++)
        {
            var sample=await Time(()=>select(12+i%2));
            if (i>=Warm) selections.Add(sample);
        }
        await Time(()=>select(12));
        for (int i=0;i<Trials+Warm;i++)
        {
            var sample=await Time(()=>edit((i%2==0 ? .125f : 0)));
            if (i>=Warm) edits.Add(sample);
        }
        await Task.Delay(1500);
        int startIdle=arrivals;
        process.Refresh();
        var cpu=process.TotalProcessorTime;
        var start=Stopwatch.GetTimestamp();
        await Task.Delay(4000);
        process.Refresh();
        double idlePercent=(process.TotalProcessorTime-cpu).TotalSeconds*100/
            (Stopwatch.GetElapsedTime(start).TotalSeconds*Environment.ProcessorCount);
        int idleFrames=arrivals-startIdle;
        signal=new(TaskCreationOptions.RunContinuationsAsynchronously);
        playing=true;
        var startPlay=last=Stopwatch.GetTimestamp();
        play();
        key(44,true);
        key(4,true);
        await signal.Task.WaitAsync(TimeSpan.FromSeconds(60));
        playing=false;
        ulong skipped=dropped();
        stop();
        process.Refresh();
        object Summarize(List<Observation> values)=>new{ ui=Percentiles(values.Select(x=>x.UiMs)),
            arrival=Percentiles(values.Select(x=>x.ArrivalMs)),bytes=Percentiles(values.Select(x=>(double)x.Bytes))};
        var report=new
        {
            host,scale,game="Meridian",viewport="1280x720",raster=true,selectionWarmup=Warm,trials=Trials,
            selectionArrival="overlay",editArrival="bitmap",
            selection=Summarize(selections),edit=Summarize(edits),idleFrames,idlePercent,
            playFirstMs=Stopwatch.GetElapsedTime(startPlay,first).TotalMilliseconds,
            frames=count-30,dropped=skipped,interval=Percentiles(intervals.Skip(30)),worker=Percentiles(workers.Skip(30)),
            transfer=Percentiles(copies.Skip(30)),memoryDelta=process.WorkingSet64-resident,
            peakWorkingSet=process.PeakWorkingSet64,heapDelta=GC.GetTotalMemory(false)-heap
        };
        var json=JsonSerializer.Serialize(report,new JsonSerializerOptions{WriteIndented=true});
        File.WriteAllText(Path.Combine(directory,"Pair.json"),json);
        File.WriteAllText(Path.Combine(directory,"Raw.json"),JsonSerializer.Serialize(new{selections,edits,intervals,workers,copies}));
        Console.Error.WriteLine(json);
    }
}
