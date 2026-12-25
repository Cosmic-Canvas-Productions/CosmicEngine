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
        public int Cursor;
        public bool Planning;
        private ulong exhaustions,lastExhaustion;
        public void RecordExhaustion(ulong tick)
        {
            if (exhaustions<ulong.MaxValue) ++exhaustions;
            lastExhaustion=tick;
        }
        public readonly SpawnStats Stats => new(Id,Size,Queued,Active,Retiring)
        {
            Exhaustions=exhaustions,LastExhaustionTick=lastExhaustion
        };
    }

    private struct Slot
    {
        public int Pool, Row, Next;
        public int First, Count, Marker, Body, ChildFirst, ChildCount;
        public ulong Id, Serial, Born, AgeAtSpawn;
        public readonly ulong Age(ulong tick)=>checked(tick-Born+AgeAtSpawn);
        public Vector3 Position;
        public Quaternion Rotation;
        public uint Tag;
        public SpawnStatus State;
        public bool Planning;
        public bool Restored;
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
    internal int ScriptedRows=>slots.Length+children.Length;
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

    internal static void RequireTransient(bool persistent,ulong root=0,ulong member=0,ulong script=0)
    {
        if (!persistent) return;
        var context=root==0 ? "" : $"Pool root {root}, object {member}, script {script}. ";
        throw new InvalidOperationException(context+
            "Pooled scripts cannot implement ISaveState alone. Use ISpawnState with a persistent owner or ITransientWhenPooled");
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
        RequireTransient(persistent);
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

    // Only templates with nonzero motion need this storage.
    private Dictionary<int,(Vector3 Linear,Vector3 Angular)>? initialMotion;

    internal bool SetBody(uint row,int body,in BodyDefinition definition)
    {
        int index=membership[row];
        if (index<0) return false;
        ref var slot=ref slots[index];
        if (slot.Row!=row || slot.Body!=-1)
            throw new InvalidOperationException("A pooled physics body must be the instance root");
        var linear=definition.LinearVelocity;
        var angular=definition.AngularVelocity;
        if (linear!=default || angular!=default)
        {
            // The solver receives the dormant form, so check the original
            // launch velocities here against the live command limits.
            if ((definition.Flags&BodyFlags.StartSuspended)!=0)
                throw new InvalidOperationException("A suspended root must start at rest");
            if (definition.Motion!=BodyMotion.Dynamic || !PhysicsWorld.WithinSpeed(linear,1000) ||
                !PhysicsWorld.WithinSpeed(angular,200) || angular!=default && (definition.Flags&BodyFlags.LockRotation)!=0)
                throw new InvalidOperationException("Invalid initial velocity on a pooled physics body");
            (initialMotion??=[]).Add(index,(linear,angular));
        }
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

    internal bool Contains(uint row)=>membership[row]>=0;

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
        return index>=0 ? slots[index].Age(tick) : 0;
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
                           out SpawnHandle handle,ulong tick=0)
    {
        handle=default;
        int group=Find(template);
        if (group<0) return false;
        if (!ValidPose(position,rotation))
            throw new ArgumentException("Supply a finite spawn position within 100 km and a unit rotation");
        ref var pool=ref pools[group];
        int index=pool.Head;
        if (index<0)
        {
            pool.RecordExhaustion(tick);
            return false;
        }
        ref var slot=ref slots[index];
        slot.Serial=checked(slot.Serial+1);
        pool.Head=slot.Next;
        if (slot.Next<0) pool.Tail=-1;
        ++pool.Queued;
        slot.State=SpawnStatus.Queued;
        slot.Next=-1;
        slot.Tag=tag;
        slot.AgeAtSpawn=0;
        slot.Restored=false;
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
        SpawnContinuation prior=default;
        bool continuing=spawn && slot.AgeAtSpawn!=0;
        if (continuing && (resumptions==null || !resumptions.Remove(index,out prior)))
            throw new InvalidOperationException("Missing saved actor pose");
        var position=continuing ? prior.Position : slot.Position;
        var rotation=continuing ? prior.Rotation : slot.Rotation;
        if (slot.Body>=0)
        {
            // The solver is the only writer of physical root transforms.
            // Every membership command precedes every gameplay command.
            var body=new BodyHandle(identity,slot.Body,slot.Id);
            var physics=scope.Physics!;
            if (spawn)
            {
                physics.Queue((uint)slot.Marker,body,PhysicsOp.Resume,position,rotation,true);
                var (linear,angular)=continuing ? (prior.LinearVelocity,prior.AngularVelocity)
                    : initialMotion?.GetValueOrDefault(index) ?? default;
                if (continuing && prior.Driven)
                    physics.Queue((uint)slot.Marker,body,PhysicsOp.RestoreDrive,linear,new Quaternion(angular,0),true);
                else if (linear!=default || angular!=default)
                    physics.Queue((uint)slot.Marker,body,PhysicsOp.RestoreMotion,linear,new Quaternion(angular,0),true);
            }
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
                local=Matrix4x4.CreateFromQuaternion(rotation);
                local.Translation=position;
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

    private void ResetAnimation(int index,Behaviour[] scripts,PlayScope scope,bool activate)
    {
        ref readonly var slot=ref slots[index];
        foreach (int i in bindings.AsSpan(slot.First,slot.Count))
            if (scripts[i] is AnimatedBehaviour actor)
            {
                actor.Track=default;
                actor.Layers.Reset();
                // Discard any final mesh written by OnDespawn. Rebind the
                // next lifetime after OnSpawn has chosen its appearance.
                if (scope.Targets?.Find((uint)i,1) is {} listener)
                {
                    listener.PendingTarget=null;
                    listener.InitialTarget=activate;
                    scope.Targets.Dirty|=activate;
                }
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
                if (scope.ActorRows!=null && slots[index].State==SpawnStatus.Active)
                    ResetAnimation(index,scripts,scope,true);
                if (savedActors!=null && slots[index].State==SpawnStatus.Active)
                    RestoreComponents(index,scope,call->Tick,ref binding);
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
                        call->Generation,time,call->Move,scope,rows,link.Script,in call->Journal,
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
                if (!spawn)
                {
                    if (scope.Sounds is { } sound)
                    {
                        sound.Retire(slot.Id);
                        foreach (ref readonly var child in children.AsSpan(slot.ChildFirst,slot.ChildCount))
                            sound.Retire(call->Rows[child.Row].Id);
                    }
                    if (scope.ResetPooledScene) Native.Check(Native.Gameplay.cosmic_gameplay_restore(call->Generation,(uint)index));
                    if (scope.ActorRows!=null) ResetAnimation(index,scripts,scope,false);
                    Release(index);
                }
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
