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
// a Game has keyboard focus. The timer drains events, including both halves
// of short presses, before reconciling all current controller states.
internal sealed class ControllerInput : IDisposable
{
    private readonly Session session;
    private readonly DispatcherTimer timer=new(){Interval=TimeSpan.FromMilliseconds(8)};
    private nint controllers;
    private readonly PhysicalEvent[] events=new PhysicalEvent[4096];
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
        try { Read(); }
        catch (Exception error)
        {
            Release();
            session.InputOwner?.ReleaseInput();
            session.Error(error);
        }
    }

    private unsafe void Read()
    {
        var stream=session.Player.Stream;
        if (session.InputOwner is not {} owner) {Release();return;}
        if (!owner.Area.IsFocused || !stream.Running || stream.Playback!=null)
        {
            owner.ReleaseInput();
            return;
        }
        if (stream.Held) return;
        uint count,devices;
        fixed (PhysicalEvent* target=events)
            Native.Check(Host.cosmic_studio_inputs(controllers,target,(uint)events.Length,
                connected.HasValue ? 0 : 1,out count,out devices));
        if (count!=0) stream.Controllers(events.AsSpan(0,checked((int)count)));
        if (connected==devices) return;
        connected=devices;
        owner.ShowCapture(devices!=0);
    }

    public void Dispose()
    {
        if (controllers==0) return;
        Release();
        timer.Tick-=Poll;
        session.Player.Stream.DropControllers();
        Host.cosmic_studio_close_controllers(controllers);
        controllers=0;
    }
}
