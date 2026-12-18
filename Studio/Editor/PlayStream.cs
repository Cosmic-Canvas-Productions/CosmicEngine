using Cosmic.Tools;
using System.Diagnostics;

namespace Cosmic.Studio;

// Continuous play is an explicit Studio operation. An agent's play_begin
// stays at tick zero until stepped or resumed. Any external clock change
// yields control immediately, including stop and play in the same interval.
internal sealed class PlayStream(Project project, SceneTools tools) : IDisposable
{
    private readonly object input = new();
    private PlayClock? clock;
    private ulong taps,tapGeneration;
    private Revision expected;
    private string? run;
    private volatile bool running;
    internal bool Running => running;
    internal Action<SceneState,uint,TickInput>? Advanced {get;set;}
    internal InputReplay? Playback {get;set;}
    internal bool Held { get; private set; }
    internal ulong Dropped { get; private set; }
    internal bool AllowOutput { get; set; }
    internal bool OutputEnabled { get; private set; }
    internal string? OutputError { get; private set; }

    internal void EnableOutput(bool enabled)
    {
        lock (tools.Commands)
        {
            OutputEnabled=AllowOutput && enabled && project.Sounds!=null;
            OutputError=null;
            if (!OutputEnabled) { project.CloseSoundOutput(); return; }
            if (!running) return;
            try { project.StartSoundOutput(); }
            catch (System.IO.IOException error) { OutputEnabled=false; OutputError=error.Message; }
        }
    }

    // A tick revision is too short-lived for a remote pause. Bind the
    // token to one uninterrupted run, even across a pause at the same tick.
    internal string? RunFor(Revision stamp)
    {
        lock (tools.Commands) return running && expected==stamp ? run : null;
    }

    internal ulong DroppedFor(Revision stamp)
    {
        lock (tools.Commands) return expected.Generation==stamp.Generation ? Dropped : 0;
    }

    internal void Resume(string revision)
    {
        lock (tools.Commands)
        {
            if (running) throw new InvalidOperationException("The game clock is already running");
            var status = tools.Status();
            if (status.Revision != revision || !status.Playing)
                throw new InvalidOperationException("Play changed. Inspect the scene before resuming.");
            if (Playback!=null && project.State.RunTick>=(ulong)Playback.Ticks)
                throw new InvalidOperationException("End of recording. Stop to return to the edit scene.");
            expected = project.State.Revision;
            run = Guid.NewGuid().ToString("N");
            lock (input) clock = new(tools.Controls);
            Dropped = 0;
            running = true;
            if (OutputEnabled)
            {
                try { EnableOutput(true); }
                catch { Pause(); throw; }
            }
        }
    }

    internal void Pause()
    {
        lock (tools.Commands)
        {
            running = false;
            if (OutputEnabled) project.CloseSoundOutput();
            Held=false;
            run = null;
            lock (input)
            {
                taps=0;
                clock?.Dispose();
                clock = null;
            }
        }
    }

    internal void Key(uint source, bool down) { lock (input) clock?.Key(source,down); }
    internal void Controller(ControllerState state) { lock (input) clock?.Controller(state); }
    internal void Tap(ulong generation,int action)
    {
        lock (input)
        {
            if (clock==null) return;
            if (tapGeneration!=generation) taps=0;
            tapGeneration=generation;
            taps|=ButtonState.Mask(action);
        }
    }

    internal void Cancel() { lock (input) { taps=0; clock?.Cancel(); } }

    internal Batch Advance(long nanoseconds)
    {
        lock (tools.Commands)
        {
            if (!running) return default;
            try
            {
                Held=false;
                var state=project.State;
                if (state.Revision != expected)
                {
                    Pause();
                    return default;
                }
                if (state.EnteringLevel.HasValue)
                {
                    // Poll once per simulation period. Do not drain input
                    // or advance the fractional clock during loading.
                    var progress=project.AdvanceLive(expected,0);
                    expected=progress.Revision;
                    Held=true;
                    return new(0,0,8_333_334,default);
                }
                Batch batch;
                lock (input)
                {
                    batch=clock!.Plan(nanoseconds);
                    if (batch.Count!=0 && taps!=0)
                    {
                        if (state.Revision.Generation==tapGeneration)
                        {
                            var sample=batch.Sample;
                            var pressed=sample.Buttons with { Pulses=sample.Buttons.Pulses|taps };
                            batch=batch with { Sample=sample with { Buttons=pressed } };
                        }
                        taps=0;
                    }
                }
                if (batch.Count == 0) return batch;
                if (Playback!=null)
                {
                    int remaining=Playback.Ticks-checked((int)state.RunTick);
                    int count=Math.Min(remaining,(int)batch.Count);
                    if (count>0) tools.Follow(expected,Playback,count);
                    expected=project.State.Revision;
                    Dropped+=batch.Dropped;
                    if (count==remaining)
                    {
                        Pause();
                        // Force the last render even for an odd number of ticks.
                        Held=true;
                        tools.ClockStopped();
                    }
                    return batch with {Count=(uint)count};
                }
                if (tools.InspectTick is {} inspect)
                {
                    var sample=batch.Sample;
                    uint advanced=0;
                    for (uint i=0;i<batch.Count;i++)
                    {
                        var prefix=project.AdvanceLive(expected,1,sample);
                        expected=prefix.Revision;
                        advanced+=prefix.Ticks;
                        if (prefix.Ticks!=0) inspect(expected);
                        if (prefix.Waiting)
                        {
                            Held=true;
                            batch=batch with {Count=advanced,WaitNanoseconds=8_333_334};
                            break;
                        }
                        sample=sample with {Buttons=sample.Buttons with {Pulses=0}};
                    }
                }
                else if (project.GameLevels.Count!=0)
                {
                    var prefix=project.AdvanceLive(expected,batch.Count,batch.Sample);
                    expected=prefix.Revision;
                    Held=prefix.Waiting;
                    if (Held) batch=batch with { Count=prefix.Ticks,WaitNanoseconds=8_333_334 };
                }
                else
                {
                    project.Advance(expected,batch.Count,batch.Sample.Move,batch.Sample.Buttons);
                    expected=expected with { Tick=checked(expected.Tick+batch.Count) };
                }
                Dropped += batch.Dropped;
                if (batch.Count!=0) Advanced?.Invoke(state,batch.Count,batch.Sample);
                return batch;
            }
            catch
            {
                Pause();
                throw;
            }
        }
    }
    public void Dispose() => Pause();
}

internal sealed class RealTimePlayer : IDisposable
{
    internal PlayStream Stream { get; }
    private readonly AutoResetEvent changed = new(false);
    private readonly Thread worker;
    private readonly object control;
    private readonly Action<Exception> onFailure;
    private readonly Action? requestFrame;
    private volatile bool closing;
    private volatile bool everyTick;
    internal bool RequestEveryTick { get=>everyTick; set=>everyTick=value; }
    private long started, consumed;
    private ulong elapsedTicks;

    internal RealTimePlayer(Project project, SceneTools tools, Action<Exception> onFailure, Action? requestFrame=null)
    {
        control = tools.Commands;
        Stream = new(project,tools);
        this.onFailure = onFailure;
        this.requestFrame = requestFrame;
        worker = new Thread(Run) { Name = "Cosmic fixed updates", IsBackground = true };
        worker.Start();
    }

    internal void Resume(string revision)
    {
        lock (control)
        {
            Stream.Resume(revision);
            started = Stopwatch.GetTimestamp();
            consumed = 0;
            elapsedTicks = 0;
        }
        changed.Set();
    }

    internal void Pause()
    {
        lock (control) Stream.Pause();
        changed.Set();
    }

    private void Run()
    {
        using var deadline=new PlayDeadline(changed);
        while (!closing)
        {
            if (!Stream.Running) changed.WaitOne();
            if (closing) break;
            try
            {
                long remaining;
                bool draw;
                lock (control)
                {
                    if (!Stream.Running) continue;
                    // Accumulate against one origin. Repeated conversions
                    // of individual intervals would lose fractional time.
                    long elapsed = checked(Stopwatch.GetElapsedTime(started).Ticks * 100);
                    Batch batch=Stream.Advance(elapsed-consumed);
                    consumed = elapsed;
                    // Coalesce missed frames. The native clock owns the
                    // fractional phase, including any bounded catch-up.
                    ulong next=elapsedTicks+batch.Count+batch.Dropped;
                    draw=everyTick ? next!=elapsedTicks : next/2!=elapsedTicks/2;
                    elapsedTicks=next;
                    if (Stream.Held)
                    {
                        // Exclude the hold and owner activation from the next
                        // real-time interval. Still allow viewport updates.
                        started=Stopwatch.GetTimestamp();
                        consumed=0;
                        remaining=batch.WaitNanoseconds;
                        draw=true;
                    }
                    else remaining=elapsed+batch.WaitNanoseconds-Stopwatch.GetElapsedTime(started).Ticks*100;
                }
                if (draw) requestFrame?.Invoke();
                if (Stream.Running) deadline.Wait(remaining);
            }
            catch (Exception error) { Stream.Pause(); onFailure(error); }
        }
    }

    public void Dispose()
    {
        closing = true;
        changed.Set();
        worker.Join();
        changed.Dispose();
        Stream.Dispose();
    }
}
