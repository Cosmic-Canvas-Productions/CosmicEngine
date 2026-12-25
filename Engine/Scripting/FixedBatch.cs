using System.Numerics;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Cosmic;

/// <summary>
/// Opt into one fixed callback per consecutive run of live attachments of
/// this script type. The first instance receives the call. Use the batch
/// to visit each instance in order. Never also override Behaviour.FixedUpdate.
/// Start, ready, physics, save, stop and pool callbacks stay per instance.
/// </summary>
public interface IFixedBatch
{
    void FixedUpdateBatch(FixedBatch batch);
}

/// <summary>
/// A borrowed view of the current run. Index zero is the first active
/// attachment. A different script or a dormant attachment ends the run.
/// Indices are local to this callback and may change between ticks.
/// </summary>
public readonly unsafe ref struct FixedBatch
{
    private readonly Native.Call* call;
    private readonly Behaviour[] instances;
    private readonly PlayScope scope;
    private readonly ulong* writes;
    private readonly uint writable;
    private readonly int first;
    private readonly ref int current;

    public int Count { get; }
    public FixedTime Time { get; }
    public ulong GameTick => checked((scope.RestoredTick ?? 0) + (scope.Levels?.Origin ?? 0) + Time.Tick);

    internal FixedBatch(Native.Call* call, FixedTime time, Behaviour[] instances, PlayScope scope,
                        ulong* writes, uint writable, int first, int end, ref int current)
    {
        this.call=call;
        this.instances=instances;
        this.scope=scope;
        this.writes=writes;
        this.writable=writable;
        this.first=first;
        this.current=ref current;
        Count=end-first;
        Time=time;
    }

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    private int Binding(int index)
    {
        if ((uint)index >= (uint)Count) throw new ArgumentOutOfRangeException(nameof(index));
        // Attribute a game exception to the last member it accessed.
        current=first+index;
        return current;
    }

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    private uint Row(int index)
    {
        int binding=Binding(index);
        uint row=call->Bindings[binding].Row;
        if (row>=writable) throw new InvalidOperationException("Invalid batch row");
        return row;
    }

    /// <summary>Retrieve an existing instance without reflection or an ID lookup.</summary>
    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public T Component<T>(int index) where T : Behaviour => (T)instances[Binding(index)];

    public ulong ObjectId(int index)
    {
        uint row=Row(index);
        return call->Rows[row].Id;
    }

    /// <summary>World transform sampled before any callback in this phase.</summary>
    public ref readonly Matrix4x4 World(int index)
    {
        uint row=Row(index);
        return ref call->Rows[row].World;
    }

    /// <summary>Access to the staged local pose marks this row as potentially changed.</summary>
    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public ref Matrix4x4 Local(int index)
    {
        uint row=Row(index);
        if (writes!=null) writes[row>>6]|=1UL<<(int)(row&63);
        return ref call->Rows[row].Local;
    }

    /// <summary>Obtain the ordinary callback view for a member, including input and diagnostics.</summary>
    public ScriptContext Context(int index)
    {
        uint row=Row(index);
        return new ScriptContext(ref call->Rows[row],call->Visibility,row,call->Generation,Time,call->Move,
                                 scope,new Span<Native.Row>(call->Rows,checked((int)call->RowCount)),
                                 call->Bindings[first+index].Script,in call->Journal,(uint)(first+index),LogPhase.FixedUpdate,writes);
    }
}

internal static unsafe partial class Native
{
    internal const uint IdleFixed=8;
    // Older v50 hosts support all ordinary callbacks. New flags require
    // an explicit capability, without changing any borrowed struct. Keep
    // this optional entry point outside the required Native prelink set.
    internal static partial class ScriptOptions
    {
        [LibraryImport(Library)]
        private static partial uint cosmic_script_options();

        internal static readonly uint Supported=Read();
        private static uint Read()
        {
            try { return cosmic_script_options(); }
            catch (EntryPointNotFoundException) { return 0; }
        }
    }
}

internal sealed unsafe partial class Dispatcher
{
    private enum UpdateKind { Passive, Scalar, Batch }

    // Null is the ordinary scalar path. An empty table is entirely
    // passive. Otherwise a nonzero entry gives the exclusive end of a
    // passive or batched run, including for a start after a dormant slot.
    private int[]? updateEnds;

    private void PlanUpdates(Native.Call* call, bool scalarOnly, bool passiveOnly)
    {
        if (passiveOnly) { updateEnds=[]; return; }
        if (scalarOnly) { updateEnds=null; return; }
        var ends=new int[call->BindingCount];
        int i=0;
        while (i<ends.Length)
        {
            ulong script=call->Bindings[i].Script;
            int first=i++;
            while (i<ends.Length && call->Bindings[i].Script==script) ++i;
            if (types[script].Update!=UpdateKind.Scalar)
                ends.AsSpan(first,i-first).Fill(i);
        }
        updateEnds=ends;
    }

    // The full script profiler must not change run boundaries. It charges
    // the whole group to its leader. Failures still use the member cursor.
    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    private void InvokeBatch(IFixedBatch handler, Native.Call* call, FixedTime time,
                             uint writable, ulong* mask, int first, int end, ref int current)
    {
        var batch=new FixedBatch(call,time,instances,scope,mask,writable,first,end,ref current);
        if (call->ProfileMode!=ProfileMode.Scripts)
        {
            handler.FixedUpdateBatch(batch);
            return;
        }
        ulong id=batch.ObjectId(0);
        var timer=new ScriptTimer();
        try { handler.FixedUpdateBatch(batch); }
        finally { timer.Record(ref *call->Metrics,id,call->Bindings[first].Script,LogPhase.FixedUpdate); }
    }

    private void OfferIdleTicks(Native.Call* call)
    {
        if (call->Start==null || updateEnds is not { Length:0 } || instances.Length==0 ||
            scope.Spawns!=null || scope.Physics!=null || ui!=null || soundEngine!=null ||
            scope.RestoredTick.HasValue || scope.Writer!=null || actors.Length!=0) return;
        call->Start->Flags|=Native.ScriptOptions.Supported & Native.IdleFixed;
    }
}
