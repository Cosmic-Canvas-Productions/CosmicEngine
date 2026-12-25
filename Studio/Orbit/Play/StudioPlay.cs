using Cosmic.Tools;

namespace Cosmic.Studio;

// Observe the very same batches consumed by the fixed clock and by manual
// steps. Only the scene command gate touches the mutable recording buffer.
// No access to controls, hashing or disk I/O in the hot path.
internal sealed partial class StudioPlay : IDisposable
{
    private readonly Session s;
    private readonly SceneTools tools;
    private readonly PlayStream stream;
    private readonly ScriptSource? source;
    private InputReplay.Recorder? buffer;
    private int captured=>buffer?.Count ?? 0;
    private bool armed,following;
    private string? failure;
    internal InputReplay? Trace {get;private set;}
    internal string? ReplayResult {get;private set;}
    internal string? RecordingError=>failure;
    internal bool Recording=>buffer!=null;
    internal bool Replaying=>stream.Playback!=null;
    internal int RecordedTicks=>captured;
    internal long StoredInputBytes=>buffer?.SealedBytes ?? 0;
    internal bool Frozen=>Recording || Replaying || Reference || armed || following;
    internal bool Reference {get;private set;}

    internal StudioPlay(Session session,ScriptSource? scripts)
    {
        s=session;
        tools=s.Tools;
        stream=s.Player.Stream;
        source=scripts;
        tools.BeforePlay=BeforeStart;
        tools.Started=Started;
        tools.Stopping=Stopping;
        tools.Stopped=Stopped;
        tools.ReplayMismatch=Mismatch;
        tools.CheckpointFrozen=()=>Frozen;
        s.SceneReplaced+=ClearDocument;
    }
    private void ClearDocument()
    {
        lock (tools.Commands)
        {
            Capture=null;
            Trace=null;
            tools.UseRecording(null);
            ReplayResult=failure=null;
        }
    }
    private void BeforeStart()
    {
        if (s.Project.State.Playing) throw new InvalidOperationException("Stop the current session first.");
        if (!s.Ready || !s.Activation.IsCompleted || s.Compiling || s.PendingCode?.Succeeded==true)
            throw new InvalidOperationException("Waiting for gameplay activation.");
        PrepareTuning();
        if (following)
        {
            try {s.Project.PrepareReplay(Trace!);}
            catch (InvalidOperationException error)
            {
                ReplayResult=error.Message+" The recording is still available. Restore the original build and starting state to replay.";
                throw new InvalidOperationException(ReplayResult,error);
            }
        }
    }
    private void Started()
    {
        ResetStream();
        Capture=null;
        ReplayResult=failure=null;
        if (armed)
        {
            buffer=new(tools.Controls);
            buffer.Observe(s.Project);
            tools.RecordingRoom=()=>InputReplay.MaximumTicks-captured;
            stream.Advanced=tools.Stepped=Record;
        }
        if (following)
        {
            stream.Playback=Trace!;
            tools.FollowingRecording=true;
        }
    }
    private void ResetStream()
    {
        stream.Playback=null;
        tools.FollowingRecording=false;
        tools.RecordingRoom=null;
        stream.Advanced=tools.Stepped=null;
        buffer=null;
        Reference=false;
    }
    private void Stopping(SceneState state)
    {
        s.Player.Pause();
        if (Recording)
        {
            try { Finish(state); }
            catch (Exception ex) { failure=ex.Message; }
        }
        if (Replaying && state.RunTick==(ulong)Trace!.Ticks && ReplayResult==null)
        {
            try { Compare(state); }
            catch (Exception ex) { ReplayResult=ex.Message; }
        }
    }
    private void Stopped()
    {
        ResetStream();
        tunes.Clear();
        tuningSchemas.Clear();
        if (Capture!=null) Capture=Capture with { Edit=tools.Status().Revision };
    }
    internal void Sync(SceneState state)
    {
        if (!state.Playing)
        {
            if (stream.Running) s.Player.Pause();
            if (Recording || Replaying || Reference || tunes.Count>0)
            {
                if (Recording) failure="The run ended before a complete recording was available.";
                ResetStream();
                tunes.Clear();
            }
        }
        else if (Replaying && state.RunTick==(ulong)Trace!.Ticks && ReplayResult==null) Compare(state);
    }
    private void Compare(SceneState state)
    {
        ulong digest=s.Project.WorldDigest(state.Revision);
        ReplayResult=digest==Trace!.ExpectedWorld ? $"Matched  ·  {digest:x16}" :
            $"Diverged  ·  expected {Trace.ExpectedWorld:x16}, got {digest:x16}";
    }
    private void Mismatch(ReplayMismatchException error)
    {
        // Verification can stop at an intermediate tick during manual steps
        // as well as continuous playback. Keep that world and trace intact.
        ReplayResult=$"Diverged at tick {error.Actual.Tick:N0}  ·  "+
            $"World {error.Expected.World:x16} → {error.Actual.World:x16}  ·  "+
            $"Gameplay {error.Expected.Gameplay:x16} → {error.Actual.Gameplay:x16}  ·  "+
            $"Contributors {error.Expected.Contributors} → {error.Actual.Contributors}";
        s.Invalidate();
    }
    private void Record(SceneState before,uint ticks,TickInput input)
    {
        if (buffer==null || ticks==0) return;
        if (before.RunTick!=(ulong)captured)
            throw new InvalidOperationException("Input discontinuity. Stop to inspect the recorded prefix.");
        buffer.Add(input);
        if (ticks>1)
        {
            var held=input.Continue();
            for (int i=1;i<ticks;i++) buffer.Add(held);
        }
        if (!s.Project.State.EnteringLevel.HasValue)
        {
            buffer.Observe(s.Project);
            if (captured==InputReplay.MaximumTicks)
            {
                Finish(s.Project.State);
                s.Player.Pause();
                tools.ClockStopped();
            }
        }
    }
    private InputReplay Finish(SceneState state)
    {
        if (state.EnteringLevel.HasValue || captured<1 || state.RunTick!=(ulong)captured || buffer==null)
            throw new InvalidOperationException("Wait for a complete recorded tick and any level transition.");
        var item=buffer.Finish(s.Project);
        tools.RecordingRoom=null;
        tools.UseRecording(Trace=item);
        stream.Advanced=tools.Stepped=null;
        buffer=null;
        return item;
    }
    internal InputReplay Finish()
    {
        InputReplay result;
        lock (tools.Commands)
        {
            if (!Recording) throw new InvalidOperationException("Start a recording first.");
            s.Player.Pause();
            result=Finish(s.Project.State);
        }
        s.Refresh();
        return result;
    }
    internal void Begin(bool replay=false,bool continuous=true,bool reference=false)
    {
        lock (tools.Commands)
        {
            if (s.Project.State.Playing) throw new InvalidOperationException("Stop the current session first.");
            if (replay && (Trace==null || !Trace.Compatible(tools.Controls)))
                throw new InvalidOperationException("Choose a recording with matching game actions.");
            armed=!replay && !reference;
            following=replay;
            try
            {
                var state=tools.Play(tools.Status().Revision);
                Reference=reference;
                try { if (continuous) s.Player.Resume(state.Revision); }
                catch { tools.Stop(tools.Status().Revision); throw; }
            }
            finally { armed=following=false; }
        }
        s.Refresh();
    }
    internal Task Save(string path)
    {
        var item=Trace ?? throw new InvalidOperationException("Finish recording first.");
        return Task.Run(()=>item.SaveNew(path),s.Token);
    }
    internal async Task Load(string path)
    {
        GameActions controls;
        Revision revision;
        lock (tools.Commands)
        {
            if (s.Project.State.Playing) throw new InvalidOperationException("Stop Play first.");
            revision=s.Project.State.Revision;
            controls=tools.Controls;
        }
        var item=await Task.Run(()=>InputReplay.Load(path,controls),s.Token);
        lock (tools.Commands)
        {
            if (s.Closed || s.Project.State.Revision!=revision || !item.Compatible(tools.Controls))
                throw new InvalidOperationException("The scene changed during load.");
            tools.UseRecording(Trace=item);
            ReplayResult=failure=null;
        }
        s.Refresh();
    }
    internal async Task Restart()
    {
        if (s.Compiling || s.CompileIssue!=null)
            throw new InvalidOperationException("Wait for a successful build before restarting.");
        if (s.State.Playing) s.PlayStop();
        var stopped=s.Project.State.Revision;
        await s.Activation;
        if (s.Closed || s.CompileIssue!=null || s.PendingCode!=null || s.Project.State.Playing ||
            s.Project.State.Revision!=stopped && s.Game?.Last?.State.Revision!=tools.Status().Revision)
            throw new InvalidOperationException("Restart cancelled. Inspect the active build and scene.");
        s.PlayStop();
    }
    public void Dispose()
    {
        s.SceneReplaced-=ClearDocument;
        lock (tools.Commands)
        {
            tools.BeforePlay=tools.Started=tools.Stopped=null;
            tools.Stopping=null;
            tools.ReplayMismatch=null;
            tools.CheckpointFrozen=null;
            ResetStream();
            tunes.Clear();
        }
    }
}
