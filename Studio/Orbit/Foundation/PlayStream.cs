using Cosmic.Tools;
using System.Diagnostics;

namespace Cosmic.Studio;

// Continuous play is an explicit Studio operation. An agent's play_begin
// stays at tick zero until stepped or resumed. Any external clock change
// yields control immediately, including stop and play in the same interval.
internal sealed partial class PlayStream(Project project, SceneTools tools) : IDisposable
{
    private readonly object input = new();
    private PlayClock? clock;
    private GameInputRouter? router;
    private GameActions? baseline;
    private ulong generation;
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

    // Both accessors take the command gate first, like Resume and Advance.
    // Keep active in-game rebinds visible while paused, but never leak a
    // previous run's input map into the edit scene or a replay.
    internal GameActions Controls()
    {
        lock (tools.Commands)
        {
            var state=project.State;
            lock (input) return state.Playing && generation==state.Revision.Generation &&
                Playback==null && baseline==tools.Controls && router!=null ? router.Actions : tools.Controls;
        }
    }
    internal (int Player,uint Connection)[] Connections()
    {
        lock (tools.Commands)
        {
            var state=project.State;
            lock (input) return state.Playing && generation==state.Revision.Generation &&
                Playback==null && router!=null ? router.Connections() : [];
        }
    }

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
            lock (input)
            {
                var actions=tools.Controls;
                if (router==null || generation!=expected.Generation || baseline!=actions)
                {
                    router=new(actions);
                    baseline=actions;
                }
                generation=expected.Generation;
                ClearTimings();
                if (Playback==null) project.ApplyInputRequests(router);
                clock = new(actions);
            }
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
                router?.Cancel();
                ClearTimings();
                clock?.Dispose();
                clock = null;
            }
        }
    }

    internal void Key(uint source,bool down) { lock (input) if (clock!=null) {Received();router?.Key(source,down);} }
    internal void Pointer(ulong origin,int button,bool down,UiControl? hit)
    {
        lock (input)
            if (clock!=null && (!down || origin==generation)) {Received();router?.MouseButton(button,down,hit);}
    }
    internal void Motion(System.Numerics.Vector2 position,System.Numerics.Vector2 delta)
    {
        lock (input) if (clock!=null) {Received();router?.Motion(position,delta);}
    }
    internal void Wheel(System.Numerics.Vector2 delta) { lock (input) if (clock!=null) {Received();router?.Wheel(delta);} }
    internal void Text(string characters) { lock (input) if (clock!=null) {Received();router?.Text(characters);} }
    internal void Controllers(ReadOnlySpan<PhysicalEvent> events)
    {
        lock (input)
        {
            if (clock==null || router==null) return;
            // Studio only submits gamepad events. A cancellation means its
            // bounded queue overflowed. Reconcile replacements whose removal
            // notifications were dropped without forgetting keyboard holds.
            if (!events.IsEmpty && events[0].Kind==PhysicalKind.Cancel)
            {
                router.RefreshGamepads(events[1..]);
                return;
            }
            foreach (ref readonly var item in events)
            {
                if (item.Kind is PhysicalKind.PadAxis or PhysicalKind.PadButton) Received();
                item.Apply(router);
            }
        }
    }
    internal void DropControllers() { lock (input) router?.DisconnectAll(); }
    internal void Tap(ulong generation,int action)
    {
        lock (input)
        {
            if (clock!=null && this.generation==generation) {Received();router?.Tap(action);}
        }
    }

    internal void Cancel() { lock (input) {firstInput=0;router?.Cancel();} }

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
                InputTiming sampleTime=default;
                lock (input)
                {
                    batch=clock!.Plan(nanoseconds);
                    if (batch.Count!=0 && Playback==null)
                    {
                        if (generation!=state.Revision.Generation)
                        {
                            generation=state.Revision.Generation;
                            ClearTimings();
                            router!.ReleasePointer();
                        }
                        sampleTime=TakeTiming(state.Revision);
                        batch=batch with {Sample=router!.Advance()};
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
                if (tools.RecordingRoom is {} capacity)
                {
                    uint available=checked((uint)capacity());
                    if (available==0)
                    {
                        Pause();
                        tools.ClockStopped();
                        return default;
                    }
                    if (available<batch.Count) batch=batch with {Count=available};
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
                        sample=sample.Continue();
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
                    project.AdvanceInput(expected,batch.Count,batch.Sample);
                    expected=expected with { Tick=checked(expected.Tick+batch.Count) };
                }
                Dropped += batch.Dropped;
                lock (input)
                {
                    if (batch.Count!=0) Applied(sampleTime,expected);
                    project.ApplyInputRequests(router!);
                }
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
