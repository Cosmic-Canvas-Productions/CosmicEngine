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
    private TickInput[]? buffer;
    private int captured;
    private bool armed,following;
    private string? bound;
    private string? failure;
    internal InputReplay? Trace {get;private set;}
    internal string? ReplayResult {get;private set;}
    internal string? RecordingError=>failure;
    internal bool Recording=>buffer!=null;
    internal bool Replaying=>stream.Playback!=null;
    internal int RecordedTicks=>captured;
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
        if (s.Game!=null && source?.Current is {} image && image.Digest!=bound)
        {
            source.BindTuning(Sample);
            bound=image.Digest;
        }
        tunes.Clear();
    }
    private void Started()
    {
        ResetStream();
        Capture=null;
        ReplayResult=failure=null;
        if (armed)
        {
            buffer=new TickInput[InputReplay.MaximumTicks];
            captured=0;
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
    private void Record(SceneState before,uint ticks,TickInput input)
    {
        if (buffer==null || ticks==0) return;
        if (before.RunTick!=(ulong)captured || captured+ticks>InputReplay.MaximumTicks)
        {
            failure=before.RunTick!=(ulong)captured ? "Input discontinuity. Record from a fresh run." :
                "Recording exceeded 65,536 ticks. Finish a shorter recording.";
            buffer=null;
            stream.Advanced=tools.Stepped=null;
            tools.ClockStopped();
            return;
        }
        buffer[captured++]=input;
        if (ticks<=1) return;
        int extra=(int)ticks-1;
        buffer.AsSpan(captured,extra).Fill(input with {Buttons=input.Buttons with {Pulses=0}});
        captured+=extra;
    }
    private InputReplay Finish(SceneState state)
    {
        if (state.EnteringLevel.HasValue || captured<1 || state.RunTick!=(ulong)captured || buffer==null)
            throw new InvalidOperationException("Wait for a complete recorded tick and any level transition.");
        var item=InputReplay.Capture(tools.Controls,buffer.AsSpan(0,captured),s.Project.WorldDigest(state.Revision));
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
            tools.CheckpointFrozen=null;
            ResetStream();
            tunes.Clear();
        }
    }
}
