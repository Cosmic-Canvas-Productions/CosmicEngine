namespace Cosmic.Studio;

internal sealed partial class Session
{
    internal ControllerInput? Controllers {get;private set;}

    internal void ToggleController()
    {
        if (Controllers!=null)
        {
            Controllers.Dispose();
            Controllers=null;
            InputOwner?.ShowCapture(null);
        }
        else
        {
            Controllers=new(this);
            if (InputOwner!=null) Controllers.Capture();
        }
    }
}

// One SDL owner for all of a session's Game panels. Only sample input while
// a Game has keyboard focus. Timer callbacks never hold the simulation lock.
internal sealed class ControllerInput : IDisposable
{
    private readonly Session session;
    private readonly DispatcherTimer timer=new(){Interval=TimeSpan.FromMilliseconds(8)};
    private nint controllers;
    private uint? connected;
    internal bool Polling=>timer.IsEnabled;

    internal ControllerInput(Session session)
    {
        this.session=session;
        Host.Verify();
        Native.Check(Host.cosmic_studio_controllers(out controllers));
        timer.Tick+=Poll;
    }

    internal void Capture()
    {
        timer.Start();
        Poll(null,EventArgs.Empty);
    }

    internal void Release()
    {
        timer.Stop();
        connected=null;
    }

    private void Poll(object? sender,EventArgs e)
    {
        var stream=session.Player.Stream;
        if (session.InputOwner is not {} owner) {Release();return;}
        if (!owner.Area.IsFocused || !stream.Running || stream.Playback!=null)
        {
            owner.ReleaseInput();
            return;
        }
        if (stream.Held) return;
        Host.cosmic_studio_read_pad(controllers,out var state);
        stream.Controller(state);
        if (connected==state.Device) return;
        connected=state.Device;
        owner.ShowCapture(state.Device!=0);
    }

    public void Dispose()
    {
        if (controllers==0) return;
        Release();
        timer.Tick-=Poll;
        session.Player.Stream.Controller(default);
        Host.cosmic_studio_close_controllers(controllers);
        controllers=0;
    }
}
