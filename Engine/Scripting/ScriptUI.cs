using System.Runtime.CompilerServices;

namespace Cosmic;

internal sealed unsafe partial class Dispatcher
{
    private readonly bool hasUiTypes;
    private UiSession? ui;
    internal UiFrame? ActiveUI=>ui?.Current;
    internal bool HasUI=>hasUiTypes;
    internal UiSummary? ExitUI { get; private set; }

    private sealed class UiSession(int[] indices,GameActions actions)
    {
        internal readonly int[] Indices=indices;
        internal UiFrame Current=new(actions),Next=new(actions);
        internal void Commit() => (Current,Next)=(Next,Current);
    }

    private void BindUI()
    {
        int count=0;
        foreach (var script in instances) if (script is IGameUI) ++count;
        if (count==0) return;
        var indices=new int[count];
        int slot=0;
        for (int i=0;i<instances.Length;++i)
            if (instances[i] is IGameUI) indices[slot++]=i;
        ui=new(indices,Actions);
    }

    // Only the simulation thread executes game code. The display gets a
    // complete immutable frame after native validation accepts the tick.
    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    private void DrawUI(Native.Call* call)
    {
        var session=ui!;
        var frame=session.Next;
        frame.Begin(GameTime(call->Tick));
        bool profile=call->ProfileMode==ProfileMode.Scripts;
        var spawns=scope.Spawns;
        foreach (int i in session.Indices)
        {
            if (spawns!=null && spawns.Next(i)!=i) continue;
            ref readonly var link=ref call->Bindings[i];
            ulong id=call->Rows[link.Row].Id;
            frame.Select(id,link.Script);
            var timer=profile ? new ScriptTimer() : default;
            try
            {
                ((IGameUI)instances[i]).DrawUI(new GameUI(frame,frame.Tick,id));
                frame.Finish();
            }
            catch (Exception error)
            {
                call->Journal.Failure((uint)i,LogPhase.GameUI,error);
                throw;
            }
            finally
            {
                if (profile) timer.Record(ref *call->Metrics,id,link.Script,LogPhase.GameUI);
            }
        }
    }

    private void ProfileUI(Native.Call* call)
    {
        long start=System.Diagnostics.Stopwatch.GetTimestamp();
        try { DrawUI(call); }
        finally { call->Metrics->fixedNs+=ScriptTimer.Elapsed(start); }
    }
}
