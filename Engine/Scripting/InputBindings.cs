namespace Cosmic;

/// <summary>The result of a control capture. A null control indicates cancellation.</summary>
public readonly record struct BindingResult(string Action,string? Control);

public readonly ref partial struct GameInput
{
    /// <summary>Available on the first tick after a capture succeeds or is cancelled.</summary>
    public BindingResult? Binding=>Captured ? null : state.Sample.Binding;

    /// <summary>Change live controls at the next host input boundary. Empty controls unbind.
    /// This changes the current play session only. Replay always uses its recorded samples.</summary>
    public void Rebind(string action,params string[] controls)
    {
        if (Captured) return;
        _=state.Actions!.Rebind(action,controls);
        state.Request(new(action,(string[])controls.Clone(),0,0));
    }

    /// <summary>Listen for the next physical control and replace the action's binding.
    /// Escape or loss of focus cancels. Read Binding in a later fixed update.</summary>
    public void CaptureBinding(string action)
    {
        if (Captured) return;
        state.Actions!.CheckName(action);
        state.Request(new(action,null,0,0));
    }

    /// <summary>Move a session gamepad connection to another player slot. An occupied
    /// destination swaps with the source. A device removed before delivery is ignored.</summary>
    public void AssignGamepad(uint connection,int slot)
    {
        if (Captured) return;
        if ((uint)slot>=TickInput.MaximumPlayers) throw new ArgumentOutOfRangeException(nameof(slot));
        if (connection==0) throw new ArgumentOutOfRangeException(nameof(connection));
        state.Request(new(null,null,connection,slot));
    }
}

internal readonly record struct InputRequest(string? Action,string[]? Controls,uint Connection,int Slot);

internal sealed partial class InputState
{
    private List<InputRequest>? changes;
    internal void Request(InputRequest change)
    {
        changes??=[];
        // Coalesce updates while simulation runs without an input host (replay,
        // inspection, catch-up). Keep one assignment per seat and one map per action.
        for (int i=0;i<changes.Count;i++)
        {
            var pending=changes[i];
            if (change.Connection!=0 ? pending.Connection!=0 && pending.Slot==change.Slot :
                change.Controls==null ? pending.Connection==0 && pending.Controls==null :
                pending.Action==change.Action && pending.Controls!=null)
            {
                changes.RemoveAt(i);
                break;
            }
        }
        changes.Add(change);
    }
    internal void Apply(GameInputRouter router)
    {
        if (changes is not {Count:>0}) return;
        foreach (var request in changes)
        {
            if (request.Connection!=0) router.AssignConnection(request.Connection,request.Slot);
            else if (request.Controls!=null) router.Rebind(request.Action!,request.Controls);
            else router.CaptureBinding(request.Action!);
        }
        changes.Clear();
    }
}

internal sealed unsafe partial class Dispatcher
{
    internal void ApplyInputRequests(GameInputRouter router)=>scope.Input.Apply(router);
}

public sealed unsafe partial class Project
{
    /// <summary>Deliver live script requests after advancing the project and before
    /// dispatching new physical events in a custom host. Studio and Player do this automatically.</summary>
    public void ApplyInputRequests(GameInputRouter router)
    {
        ArgumentNullException.ThrowIfNull(router);
        lock (ScriptGate) dispatcher.ApplyInputRequests(router);
    }
}
