namespace Cosmic;

public sealed unsafe partial class Project
{
    internal bool HasUI { get { lock (gate) return dispatcher.HasUI; } }
    internal UiSummary? ExitUI { get { lock (gate) return dispatcher.ExitUI; } }

    private UiFrame? CurrentUI(Revision expected)
    {
        var state=State;
        if (!state.Playing || state.Revision!=expected)
            throw new InvalidOperationException("UI inspection requires the current play revision");
        return dispatcher.ActiveUI;
    }

    /// <summary>Null when this level has no UI scripts. The hash describes
    /// drawing and interaction data independently of display size and time.</summary>
    public UiSummary? ReadUI(Revision expected)
    {
        lock (ScriptGate) return CurrentUI(expected)?.Describe();
    }

    /// <summary>Read a page of committed drawing commands in painter order.
    /// This inspection API creates strings for the returned labels.</summary>
    public int ReadUIElements(Revision expected,int offset,Span<UiElement> destination)
    {
        lock (ScriptGate)
        {
            var frame=CurrentUI(expected);
            if (frame!=null) return frame.Read(offset,destination);
            if (offset!=0) throw new ArgumentOutOfRangeException(nameof(offset));
            return 0;
        }
    }

    /// <summary>Return the topmost button's action at a viewport pixel,
    /// or zero. A hit can be submitted as a pulse on the next fixed step.</summary>
    public int HitTestUI(Revision expected,int width,int height,float x,float y)
    {
        lock (ScriptGate) return CurrentUI(expected)?.Hit(width,height,x,y) ?? 0;
    }
}
