using Cosmic;
using System.Numerics;
using System.Runtime.InteropServices;

[assembly: DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]

namespace Yard;

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct Packet(ulong Id,float X,float Z);

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct Stages(long Change,long Update,long Publish,long Flecs,ulong Calls,ulong Allocated);

internal static unsafe partial class Native
{
    private const string Module="CosmicYardStudy";
    [LibraryImport(Module)]
    internal static partial int yard_open(uint mode,uint backend,uint count,ulong tick,byte* snapshot,uint length,
                                          Packet* output,out nint session);
    [LibraryImport(Module)]
    internal static partial int yard_step(Session session,ulong tick,Packet* output,uint count,out Stages result);
    [LibraryImport(Module)]
    internal static partial void yard_close(nint session);
    [LibraryImport(Module)]
    internal static partial int yard_capture(Session session,out byte* data,out uint length);
    [LibraryImport(Module)]
    internal static partial int yard_reference(uint mode,uint count,uint tick,Packet* result,byte* snapshot,uint length);
}

internal sealed class Session : SafeHandle
{
    internal unsafe Session(Plan plan,ulong first,byte[]? saved,Packet[] rows) : base(0,true)
    {
        NativeBindings.Prepare(typeof(Native));
        fixed (byte* bytes=saved)
        fixed (Packet* output=rows)
        {
            if (sizeof(Packet)!=16 || sizeof(Stages)!=48 ||
                Native.yard_open(plan.Mode,plan.Variant,(uint)rows.Length,first,bytes,(uint)(saved?.Length ?? 0),
                                 output,out var result)!=0 || result==0)
                throw new InvalidDataException("Cannot create gameplay session");
            SetHandle(result);
        }
    }

    public override bool IsInvalid=>handle==0;
    protected override bool ReleaseHandle() { Native.yard_close(handle); return true; }
}

// The harness supplies a plan per process. All gameplay state is owned by
// the play scope, so a failed load and a second play cannot share a session.
internal sealed class Simulation : IDisposable
{
    private Session? owner;
    private Packet[] rows=[];
    private ulong current;
    public Simulation() {}

    internal void Open(ulong first,byte[]? saved)
    {
        if (owner!=null) throw new InvalidOperationException("Duplicate controller");
        var plan=Program.Current;
        current=first;
        rows=new Packet[plan.Count];
        owner=new Session(plan,first,saved,rows);
    }

    internal unsafe void Advance(ulong tick)
    {
        if (tick==current) return;
        fixed (Packet* output=rows)
        {
            if (owner==null || tick!=current+1 ||
                Native.yard_step(owner,tick,output,(uint)rows.Length,out var timing)!=0)
                throw new InvalidOperationException("Missed or repeated native tick");
            Program.LastTick=timing;
            current=tick;
        }
    }

    internal ref readonly Packet Get(int slot,ulong tick)
    {
        if (tick!=current) Advance(tick);
        return ref rows[slot];
    }

    internal unsafe void Write(StateWriter writer)
    {
        if (owner==null || Native.yard_capture(owner,out byte* data,out uint length)!=0 ||
            data==null || length>writer.Remaining) throw new InvalidOperationException("Failed to capture game");
        writer.WriteBytes(new ReadOnlySpan<byte>(data,(int)length));
        GC.KeepAlive(owner);
    }

    public void Dispose() => owner?.Dispose();
}

[Script(8001)]
public sealed class YardClock : Behaviour,ISaveState
{
    private Simulation game=null!;
    private byte[]? pending;
    public uint StateVersion=>1;
    public void ReadState(ref StateReader reader,uint version,ulong savedTick)
    {
        if (version!=1 || reader.Remaining==0 || reader.Remaining>2<<20)
            throw new InvalidDataException("Unsupported checkpoint");
        pending=reader.ReadBytes(reader.Remaining).ToArray();
    }
    public void WriteState(StateWriter writer)=>game.Write(writer);
    public override void OnStart(ScriptContext item)
    {
        game=item.Shared<Simulation>();
        game.Open(item.GameTick,pending);
        pending=null;
    }
    public override void FixedUpdate(ScriptContext item)=>game.Advance(item.GameTick);
}

// A component is attached only to a mobile root. Every root has one
// rotated child whose world pose is managed by Cosmic's own hierarchy.
[Script(8002)]
public sealed class Carrier : Behaviour,IPlayReady
#if COSMIC_COMPONENT_BATCH
    ,IFixedBatch
#endif
{
    private Simulation game=null!;
    private int slot;
    private Packet accepted;

    public override void OnStart(ScriptContext item)
    {
        game=item.Shared<Simulation>();
        slot=checked((int)((item.ObjectId-2)/2));
    }

    public void OnReady(ScriptContext item)=>Publish(item);
#if COSMIC_COMPONENT_BATCH
    public void FixedUpdateBatch(FixedBatch batch)
    {
        ulong tick=batch.GameTick;
        for (int i=0;i<batch.Count;++i)
        {
            var carrier=batch.Component<Carrier>(i);
            ref readonly var row=ref game.Get(carrier.slot,tick);
            if (carrier.accepted==row) continue;
            if (row.Id<=1ul<<53) throw new InvalidDataException("Truncated gameplay ID");
            batch.Local(i)=Matrix4x4.CreateTranslation(row.X,0,row.Z);
            carrier.accepted=row;
        }
    }
#else
    public override void FixedUpdate(ScriptContext item)=>Publish(item);
#endif

    private void Publish(ScriptContext item)
    {
        ref readonly var row=ref game.Get(slot,item.GameTick);
        if (accepted==row) return;
        if (row.Id<=1ul<<53) throw new InvalidDataException("Truncated gameplay ID");
        item.Local=Matrix4x4.CreateTranslation(row.X,0,row.Z);
        accepted=row;
    }
}
