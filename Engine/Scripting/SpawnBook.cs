using System.Numerics;
using System.Reflection;
using System.Runtime.CompilerServices;

namespace Cosmic;

// Fixed storage for one play. Only the launch callback can add bindings.
// The hot path needs no search by object ID or scan of inactive instances.
internal sealed unsafe partial class SpawnBook
{
    private struct Pool
    {
        public ulong Id;
        public int First, Size, Head, Tail, Queued, Active, Retiring;
        public readonly SpawnStats Stats => new(Id,Size,Queued,Active,Retiring);
    }

    private struct Slot
    {
        public int Pool, Row, Next;
        public int First, Count, Marker, Body, ChildFirst, ChildCount;
        public ulong Id, Serial, Born;
        public Vector3 Position;
        public Quaternion Rotation;
        public uint Tag;
        public SpawnStatus State;
        public readonly bool Live => State is SpawnStatus.Active or SpawnStatus.Retiring;
    }

    private readonly record struct Child(int Row,Matrix4x4 Local,byte Visible);

    private readonly object identity;
    private readonly Pool[] pools;
    private readonly Slot[] slots;
    private readonly int[] membership;  // Callback row to slot, -1 outside a pool.
    private readonly int[] pending;     // At most one transition per slot per tick.
    private int count;
    private int[] bindings=[];
    private Child[] children=[];
    private readonly ulong[] active;
    internal bool Committing { get; private set; }

    // The first call to Commit can compile the listener dispatch, including
    // its interface checks, on a measured tick. Bind it once when a game
    // actually has pools. No gameplay or physics is run during preparation.
    static SpawnBook()
    {
        if (RuntimeFeature.IsDynamicCodeCompiled)
        {
            const BindingFlags flags=BindingFlags.Instance | BindingFlags.NonPublic;
            RuntimeHelpers.PrepareMethod(typeof(SpawnBook).GetMethod(nameof(Commit),flags)!.MethodHandle);
        }
    }

    internal SpawnBook(object identity,Native.Call* call)
    {
        this.identity=identity;
        var table=call->Spawns;
        if (table==null || table->Entries==null || table->Membership==null || table->Reserved!=0 ||
            table->Count==0 || table->Count>call->RowCount || call->RowCount>262144)
            throw new InvalidOperationException("Invalid spawn table");
        int capacity=(int)table->Count;
        membership=new int[call->RowCount];
        for (int i=0;i<membership.Length;++i)
        {
            uint value=table->Membership[i];
            if (value!=uint.MaxValue && value>=capacity)
                throw new InvalidOperationException("Invalid spawn membership");
            membership[i]=unchecked((int)value);
        }
        active=new ulong[checked((call->BindingCount+63)/64)];
        pending=new int[capacity];
        slots=new Slot[capacity];
        int roots=0;
        for (int i=0;i<capacity;++i)
            if (table->Entries[i].Ordinal==0) ++roots;
        pools=new Pool[roots];
        int index=-1;
        for (int i=0;i<capacity;++i)
        {
            ref readonly var entry=ref table->Entries[i];
            if (entry.RootRow>=membership.Length || membership[entry.RootRow]!=i ||
                call->Visibility[entry.RootRow].LocalVisible!=0)
                throw new InvalidOperationException("Invalid spawn root");
            ulong id=call->Rows[entry.RootRow].Id;
            if (entry.Ordinal==0)
            {
                if (id==0 || id!=entry.Prototype || (index>=0 && id<=pools[index].Id))
                    throw new InvalidOperationException("Unordered spawn template");
                pools[++index]=new Pool { Id=id,First=i,Head=i,Tail=i };
            }
            if (index<0 || entry.Prototype!=pools[index].Id || entry.Ordinal!=pools[index].Size)
                throw new InvalidOperationException("Invalid spawn ordinal");
            ref var pool=ref pools[index];
            if (pool.Size++!=0) slots[pool.Tail].Next=i;
            pool.Tail=i;
            slots[i]=new Slot { Row=(int)entry.RootRow,Pool=index,Id=id,Next=-1,Body=-1,Marker=-1 };
        }
    }

    internal void Bind(int binding,uint row,int size,bool persistent)
    {
        int index=membership[row];
        if (index<0)
        {
            if (size!=0) throw new InvalidOperationException("Missing spawn template");
            active[binding>>6]|=1UL<<(binding&63);
            return;
        }
        if (persistent)
            throw new InvalidOperationException("Pooled scripts cannot implement ISaveState. Save game state from a persistent owner");
        ref var slot=ref slots[index];
        ++slot.Count;
        if (size==0) return;
        if (slot.Marker>=0 || slot.Row!=row || pools[slot.Pool].Size!=size)
            throw new InvalidOperationException("Inconsistent spawn template size or root");
        slot.Marker=binding;
    }

    // One contiguous run per instance in binding order. Referenced-only
    // targets have no behaviours and require no transform restoration.
    internal void Complete(Native.Call* call)
    {
        int total=0;
        foreach (ref var slot in slots.AsSpan())
        {
            if (slot.Marker<0) throw new InvalidOperationException("Missing pool script on a spawn root");
            slot.First=total;
            total=checked(total+slot.Count);
            slot.Count=0;
        }
        bindings=new int[total];
        int last=-1,childRows=0;
        for (int i=0;i<call->BindingCount;++i)
        {
            int row=(int)call->Bindings[i].Row;
            int index=membership[row];
            if (index<0) continue;
            ref var slot=ref slots[index];
            bindings[slot.First+slot.Count++]=i;
            if (row!=last && row!=slot.Row) ++childRows;
            last=row;
        }
        children=new Child[childRows];
    }

    internal void CaptureChildren(Native.Call* call)
    {
        if (children.Length==0) return;
        int next=0;
        foreach (ref var slot in slots.AsSpan())
        {
            slot.ChildFirst=next;
            int last=-1;
            foreach (int i in bindings.AsSpan(slot.First,slot.Count))
            {
                int row=(int)call->Bindings[i].Row;
                if (row==slot.Row || row==last) continue;
                children[next++]=new(row,call->Rows[row].Local,call->Visibility[row].LocalVisible);
                last=row;
            }
            slot.ChildCount=next-slot.ChildFirst;
        }
        if (next!=children.Length) throw new InvalidOperationException("Unordered spawn bindings");
    }

    internal bool SetBody(uint row,int body,BodyFlags flags)
    {
        int index=membership[row];
        if (index<0) return false;
        ref var slot=ref slots[index];
        if (slot.Row!=row || slot.Body!=-1 || (flags&BodyFlags.StartSuspended)==0)
            throw new InvalidOperationException("A pooled physics body must be a suspended root");
        slot.Body=body;
        return true;
    }

    // The mask handed to native code must include both sides of each
    // transition. Copy the old active set before any retirement and add
    // every newly active row. A child can inherit world and display state
    // without writing its own Local. Releasing it must refresh it once too.
    private ulong[]? activeRows;
    private uint trackedRows;

    internal void Track(Native.Call* call)
    {
        var offer=call->Updates;
        if (offer==null) return;
        if (offer->Rows==0 || offer->Rows>call->RowCount || offer->Words!=null ||
            offer->Enabled>Native.TrackBodies)
            throw new InvalidOperationException("Invalid pool tracking offer");
        if (activeRows!=null)
        {
            if (trackedRows!=offer->Rows) throw new InvalidOperationException("Stale pool tracking range");
            offer->Enabled=Native.TrackPools;
            return;
        }
        trackedRows=offer->Rows;
        activeRows=new ulong[(trackedRows+63)/64];
        for (int i=0;i<call->BindingCount;++i)
        {
            uint row=call->Bindings[i].Row;
            if (row>=trackedRows) throw new InvalidOperationException("Pooled script outside the writable range");
            if (membership[row]<0) activeRows[row>>6]|=1UL<<(int)(row&63);
        }
        offer->Enabled=Native.TrackPools;
    }

    private void PublishActive(Native.Call* call)
    {
        var updates=call->Updates;
        if (updates==null || updates->Words==null || updates->Rows!=trackedRows ||
            updates->Enabled!=Native.TrackPools || trackedRows>call->RowCount)
            throw new InvalidOperationException("Pool tracking range changed during play");
        activeRows.AsSpan().CopyTo(new Span<ulong>(updates->Words,activeRows!.Length));
    }

    internal bool IsRoot(int row)
    {
        int index=membership[row];
        return index>=0 && slots[index].Row==row;
    }

    // Skip full words of dormant scripts. A scan still visits the remaining
    // bindings in their normal order, independent of activation history.
    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    internal int Next(int first)
    {
        int word=first>>6;
        if (word>=active.Length) return int.MaxValue;
        ulong mask=active[word] & (ulong.MaxValue<<(first&63));
        while (mask==0)
        {
            if (++word>=active.Length) return int.MaxValue;
            mask=active[word];
        }
        return (word<<6)+BitOperations.TrailingZeroCount(mask);
    }

    internal ulong ActiveWord(int word) => active[word];
    internal bool Invoked(int binding) => (active[binding>>6] & (1UL<<(binding&63)))!=0;

    private int LiveSlot(int row)
    {
        int index=membership[row];
        return index>=0 && slots[index].Live ? index : -1;
    }

    private SpawnHandle Handle(int index)
    {
        ref readonly var slot=ref slots[index];
        return new(identity,index,slot.Id,slot.Serial);
    }

    internal SpawnHandle Current(int row)
    {
        int index=LiveSlot(row);
        return index>=0 ? Handle(index) : default;
    }

    internal ulong Age(int row,ulong tick)
    {
        int index=LiveSlot(row);
        return index>=0 ? tick-slots[index].Born : 0;
    }

    internal uint Tag(int row)
    {
        int index=LiveSlot(row);
        return index>=0 ? slots[index].Tag : 0;
    }

    internal Vector3 StartPosition(int row)
    {
        int index=LiveSlot(row);
        return index>=0 ? slots[index].Position : default;
    }

    internal Quaternion StartRotation(int row)
    {
        int index=LiveSlot(row);
        return index>=0 ? slots[index].Rotation : Quaternion.Identity;
    }

    internal SpawnStatus Status(SpawnHandle handle)
    {
        if (!ReferenceEquals(identity,handle.Identity) || (uint)handle.Index>=slots.Length)
            return SpawnStatus.Invalid;
        ref readonly var slot=ref slots[handle.Index];
        return handle.Serial==slot.Serial && handle.ObjectId==slot.Id ? slot.State : SpawnStatus.Invalid;
    }

    internal bool TryRead(SpawnHandle handle,ulong tick,out int row)
    {
        row=-1;
        if (Status(handle) is not (SpawnStatus.Active or SpawnStatus.Retiring)) return false;
        ref readonly var slot=ref slots[handle.Index];
        if (slot.Born>=tick) return false;
        row=slot.Row;
        return true;
    }

    private int Find(ObjectReference template)
    {
        if (!ReferenceEquals(identity,template.Identity) || template.Row>=membership.Length) return -1;
        int index=membership[template.Row];
        if (index<0) return -1;
        ref readonly var root=ref slots[index];
        return root.Row==template.Row && root.Id==template.Id ? root.Pool : -1;
    }

    internal bool TryGetStats(ObjectReference template,out SpawnStats stats)
    {
        int pool=Find(template);
        stats=pool>=0 ? pools[pool].Stats : default;
        return pool>=0;
    }

    internal bool TrySpawn(ObjectReference template,Vector3 position,Quaternion rotation,uint tag,
                           out SpawnHandle handle)
    {
        handle=default;
        int group=Find(template);
        if (group<0) return false;
        if (!(MathF.Abs(position.X)<=100000 && MathF.Abs(position.Y)<=100000 && MathF.Abs(position.Z)<=100000) ||
            rotation.LengthSquared() is not (>=0.999f and <=1.001f))
            throw new ArgumentException("Supply a finite spawn position within 100 km and a unit rotation");
        ref var pool=ref pools[group];
        int index=pool.Head;
        if (index<0) return false;
        ref var slot=ref slots[index];
        slot.Serial=checked(slot.Serial+1);
        pool.Head=slot.Next;
        if (slot.Next<0) pool.Tail=-1;
        ++pool.Queued;
        slot.State=SpawnStatus.Queued;
        slot.Next=-1;
        slot.Tag=tag;
        slot.Position=position;
        slot.Rotation=Quaternion.Normalize(rotation);
        pending[count++]=index;
        handle=Handle(index);
        return true;
    }

    internal bool TryRetire(SpawnHandle handle)
    {
        if (Status(handle)!=SpawnStatus.Active) return false;
        ref var slot=ref slots[handle.Index];
        ref var pool=ref pools[slot.Pool];
        slot.State=SpawnStatus.Retiring;
        --pool.Active;
        ++pool.Retiring;
        pending[count++]=handle.Index;
        return true;
    }

    private void Release(int index)
    {
        ref var slot=ref slots[index];
        ref var pool=ref pools[slot.Pool];
        slot.State=SpawnStatus.Invalid;
        --pool.Retiring;
        if (pool.Tail<0) pool.Head=index;
        else slots[pool.Tail].Next=index;
        pool.Tail=index;
    }

    private void Apply(int index,Native.Call* call,PlayScope scope)
    {
        ref var slot=ref slots[index];
        bool spawn=slot.State==SpawnStatus.Queued;
        if (slot.Body>=0)
        {
            // The solver is the only writer of physical root transforms.
            // Every membership command precedes every gameplay command.
            var body=new BodyHandle(identity,slot.Body,slot.Id);
            var physics=scope.Physics!;
            if (spawn)
                physics.Queue((uint)slot.Marker,body,PhysicsOp.Resume,slot.Position,slot.Rotation,true);
            else
            {
                var old=physics.Pose(body);
                physics.Queue((uint)slot.Marker,body,PhysicsOp.Suspend,old.Position,old.Rotation,true);
            }
        }
        if (spawn)
        {
            ref var pool=ref pools[slot.Pool];
            --pool.Queued;
            ++pool.Active;
            slot.State=SpawnStatus.Active;
            slot.Born=call->Tick;
            if (slot.Body<0)
            {
                ref var local=ref call->Rows[slot.Row].Local;
                local=Matrix4x4.CreateFromQuaternion(slot.Rotation);
                local.Translation=slot.Position;
            }
            foreach (ref readonly var child in children.AsSpan(slot.ChildFirst,slot.ChildCount))
            {
                call->Rows[child.Row].Local=child.Local;
                call->Visibility[child.Row].LocalVisible=child.Visible;
            }
        }
        call->Visibility[slot.Row].LocalVisible=spawn ? (byte)1 : (byte)0;
        foreach (int i in bindings.AsSpan(slot.First,slot.Count))
        {
            ref ulong word=ref active[i>>6];
            ulong bit=1UL<<(i&63);
            if (spawn) word|=bit;
            else word&=~bit;
            if (activeRows==null) continue;
            uint row=call->Bindings[i].Row;
            bit=1UL<<(int)(row&63);
            if (spawn)
            {
                activeRows[row>>6]|=bit;
                call->Updates->Words[row>>6]|=bit;
            }
            else activeRows[row>>6]&=~bit;
        }
    }

    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    internal void Commit(Native.Call* call,PlayScope scope,Behaviour[] scripts,FixedTime time)
    {
        if (activeRows!=null) PublishActive(call);
        if (count==0) return;
        Committing=true;
        var rows=new Span<Native.Row>(call->Rows,membership.Length);
        int binding=-1;
        try
        {
            for (int i=0;i<count;++i)
            {
                int index=pending[i];
                binding=slots[index].Marker;
                Apply(index,call,scope);
            }
            for (int i=0;i<count;++i)
            {
                int index=pending[i];
                ref readonly var slot=ref slots[index];
                bool spawn=slot.State==SpawnStatus.Active;
                for (int j=0;j<slot.Count;++j)
                {
                    binding=bindings[slot.First+(spawn ? j : slot.Count-1-j)];
                    if (scripts[binding] is not ISpawnListener listener) continue;
                    ref readonly var link=ref call->Bindings[binding];
                    var item=new ScriptContext(ref call->Rows[link.Row],call->Visibility,link.Row,
                        call->Generation,time,call->Move,scope,rows,call->Buttons,in call->Journal,
                        (uint)binding,LogPhase.FixedUpdate);
                    bool profile=call->ProfileMode==ProfileMode.Scripts;
                    var timer=profile ? new ScriptTimer() : default;
                    try
                    {
                        if (spawn) listener.OnSpawn(item);
                        else listener.OnDespawn(item);
                    }
                    finally
                    {
                        if (profile) timer.Record(ref *call->Metrics,item.ObjectId,link.Script,LogPhase.FixedUpdate);
                    }
                }
                if (!spawn) Release(index);
            }
            count=0;
        }
        catch (Exception error)
        {
            call->Journal.Failure(unchecked((uint)binding),LogPhase.FixedUpdate,error);
            throw;
        }
        finally { Committing=false; }
    }
}
