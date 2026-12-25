using System.Runtime.CompilerServices;

namespace Cosmic;

/// <summary>
/// A second pass after all ordinary and batched fixed updates and before
/// the physics step, including in worlds without physics. Use for sockets,
/// cameras and followers reading a controller updated earlier this tick.
/// The same fixed tick, command buffers and write tracking apply.
/// </summary>
public interface IAfterFixedUpdate
{
    void AfterFixedUpdate(ScriptContext context);
}

internal sealed unsafe partial class Dispatcher
{
    private int[] lateBindings=[];

    private void PrepareLateUpdates()
    {
        List<int>? list=null;
        for (int i=0;i<instances.Length;++i)
            if (instances[i] is IAfterFixedUpdate) (list??=[]).Add(i);
        lateBindings=list?.ToArray() ?? [];
    }

    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    private void InvokeLateUpdates(Native.Call* call,FixedTime time,Span<Native.Row> rows,
                                   uint writable,ulong* mask,SpawnBook? book,ref int current)
    {
        foreach (int i in lateBindings)
        {
            if (book!=null && !book.Invoked(i)) continue;
            current=i;
            var listener=(IAfterFixedUpdate)instances[i];
            var binding=call->Bindings[i];
            if (binding.Row>=writable) throw new InvalidOperationException("Invalid late update slot");
            var context=new ScriptContext(ref call->Rows[binding.Row],call->Visibility,binding.Row,generation,
                time,call->Move,scope,rows,binding.Script,in call->Journal,(uint)i,LogPhase.FixedUpdate,mask);
            if (call->ProfileMode==ProfileMode.Scripts)
            {
                var timer=new ScriptTimer();
                try { listener.AfterFixedUpdate(context); }
                finally { timer.Record(ref *call->Metrics,context.ObjectId,binding.Script,LogPhase.FixedUpdate); }
            }
            else listener.AfterFixedUpdate(context);
        }
    }
}
