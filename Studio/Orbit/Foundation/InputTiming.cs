using System.Diagnostics;

namespace Cosmic.Studio;

// Timestamps only. A capture never retains the key, pointer position,
// controller state, inserted text or any other input payload here.
internal readonly record struct InputTiming(long Sequence,long Epoch,ulong Generation,ulong Tick,long Received,long Sampled)
{
    internal double WaitMs=>Stopwatch.GetElapsedTime(Received,Sampled).TotalMilliseconds;
    internal double Until(long timestamp)=>Stopwatch.GetElapsedTime(Received,timestamp).TotalMilliseconds;
}

internal sealed partial class PlayStream
{
    // One timing per batch with input, shared by all observing views. Do not
    // take the project command gate on the graphics or dispatcher path.
    private readonly InputTiming[] timings=new InputTiming[DisplayCadence.TickRate*4];
    private long firstInput,timingSequence,timingEpoch;
    private int timed;
    private bool timing;

    internal void TimeInput(bool active)
    {
        lock (input)
        {
            timing=active;
            ClearTimings();
        }
    }

    private void ClearTimings()
    {
        ++timingEpoch;
        firstInput=0;
        timed=0;
    }

    private void Received()
    {
        if (timing && firstInput==0 && Playback==null) firstInput=Stopwatch.GetTimestamp();
    }

    private InputTiming TakeTiming(Revision before)
    {
        if (firstInput==0) return default;
        long received=firstInput;
        firstInput=0;
        return new(0,timingEpoch,before.Generation,before.Tick+1,received,Stopwatch.GetTimestamp());
    }

    private void Applied(InputTiming sample,Revision after)
    {
        if (!timing || sample.Received==0 || sample.Epoch!=timingEpoch ||
            sample.Generation!=after.Generation || sample.Tick>after.Tick) return;
        timings[timingSequence%timings.Length]=sample with {Sequence=timingSequence+1};
        ++timingSequence;
        if (timed<timings.Length) ++timed;
    }

    internal long LatestInput {get {lock (input) return timingSequence;}}

    // A view consumes a timing only after recording the bitmap draw. When
    // several batches reach that image, measure from the oldest event in
    // the group and retire them together. Slower views keep separate cursors.
    internal InputTiming InputFor(Revision frame,long seen)
    {
        lock (input)
        {
            InputTiming oldest=default;
            for (long i=Math.Max(seen,timingSequence-timed);i<timingSequence;i++)
            {
                var sample=timings[i%timings.Length];
                if (sample.Generation!=frame.Generation || sample.Tick>frame.Tick) continue;
                oldest=oldest.Sequence==0 ? sample : oldest with {Sequence=sample.Sequence};
            }
            return oldest;
        }
    }
}
