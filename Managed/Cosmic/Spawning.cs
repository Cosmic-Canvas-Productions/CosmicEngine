using System.Numerics;

namespace Cosmic;

// A handle identifies one use of one root. Retaining it cannot keep a
// component, an assembly or a native scene alive. ObjectId may be reused.
public readonly record struct SpawnHandle
{
    internal object? Identity { get; }
    internal int Index { get; }
    public ulong ObjectId { get; }
    public ulong Serial { get; }
    internal SpawnHandle(object identity,int index,ulong id,ulong serial)
        => (Identity,Index,ObjectId,Serial)=(identity,index,id,serial);
}

// Dormant describes an unused instance in the inspector. A handle to
// such an instance has expired and reports Invalid.
public enum SpawnStatus { Invalid, Queued, Active, Retiring, Dormant }

public readonly record struct SpawnStats(ulong TemplateId,int Capacity,int Queued,int Active,int Retiring)
{
    public int Available => Capacity-Queued-Active-Retiring;
}

// A component is constructed once per play. Restore any script-owned
// values in OnSpawn. Retiring a single use calls OnDespawn. Ending Play
// calls OnStop once on all started components, even those still active.
public interface ISpawnListener
{
    void OnSpawn(ScriptContext item);
    void OnDespawn(ScriptContext item);
}

// Requests come from OnReady, FixedUpdate or AfterPhysics and take effect
// at the start of the next simulation tick. The callbacks for that change
// cannot enqueue additional spawns or retirements. Use FixedUpdate for that.
public readonly ref struct SpawnContext
{
    private readonly SpawnBook? book;
    private readonly int row;
    private readonly LogPhase phase;
    private readonly ulong tick;
    private readonly ReadOnlySpan<Native.Row> rows;

    internal SpawnContext(SpawnBook? book,int row,LogPhase phase,ulong tick,ReadOnlySpan<Native.Row> rows)
    {
        this.book=book;
        this.row=row;
        this.phase=phase;
        this.tick=tick;
        this.rows=rows;
    }

    // Children share their root's handle, birth tick, tag and initial pose.
    // These are empty outside an active lifetime. Age is zero on activation.
    public SpawnHandle Current => book?.Current(row) ?? default;
    public ulong AgeTicks => book?.Age(row,tick) ?? 0;
    public uint Tag => book?.Tag(row) ?? 0;
    public Vector3 StartPosition => book?.StartPosition(row) ?? default;
    public Quaternion StartRotation => book?.StartRotation(row) ?? Quaternion.Identity;

    public SpawnStatus Status(SpawnHandle handle) => book?.Status(handle) ?? SpawnStatus.Invalid;

    public bool TryGetStats(ObjectReference template,out SpawnStats stats)
    {
        stats=default;
        return book!=null && book.TryGetStats(template,out stats);
    }

    // Like WorldOf, this is a single immutable sample for the whole tick.
    // A newly activated instance has no committed sample until the next tick.
    public bool TryGetWorld(SpawnHandle handle,out Matrix4x4 world)
    {
        world=default;
        if (book==null || !book.TryRead(handle,tick,out int source)) return false;
        world=rows[source].World;
        return true;
    }

    private void CheckPhase()
    {
        if (phase is not (LogPhase.Ready or LogPhase.FixedUpdate or LogPhase.AfterPhysics) ||
            book is { Committing:true })
            throw new InvalidOperationException("Request spawns and retirements only in OnReady, FixedUpdate or AfterPhysics");
    }

    // The position and rotation replace the root's world pose. Author
    // mesh scale and visual offsets on children. A full pool returns false.
    public bool TrySpawn(ObjectReference template,Vector3 position,Quaternion rotation,
                         out SpawnHandle handle,uint tag=0)
    {
        CheckPhase();
        handle=default;
        return book!=null && book.TrySpawn(template,position,rotation,tag,out handle);
    }

    // Only an active handle can retire. It remains active for the rest
    // of this tick. The next lifetime receives a different serial.
    public bool TryRetire(SpawnHandle handle)
    {
        CheckPhase();
        return book!=null && book.TryRetire(handle);
    }
}
