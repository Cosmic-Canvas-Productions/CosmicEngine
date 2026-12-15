using System.Runtime.CompilerServices;

namespace Cosmic;

// No lookup is sized by an untrusted ID. A local range uses four bytes
// per cell. All other IDs use a bounded, independently hashed table.
// A scene has at most 262,144 rows and never assigns object ID zero.
internal sealed class ObjectSlots
{
    private readonly int capacity;
    private readonly ulong origin;
    private readonly bool editable;
    private readonly int[] direct;
    private Sparse? other;

    internal ObjectSlots(int capacity) : this(capacity,1,capacity,true) { }

    private ObjectSlots(int capacity,ulong first,int width,bool editable=false)
    {
        this.capacity=capacity;
        origin=first;
        direct=width==0 ? [] : new int[width];
        this.editable=editable;
    }

    // Live components have a known ID range. Allow for e.g. every
    // second object carrying a component, including near ulong.MaxValue.
    internal static ObjectSlots ForRange(int count,ulong first,ulong last)
    {
        ulong spread=last-first;
        int length=spread<(ulong)count*2 ? (int)spread+1 : 0;
        return new(count,first,length);
    }

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    internal void Add(ulong id,int value)
    {
        if (id==0) throw new ArgumentOutOfRangeException(nameof(id));
        ulong index=unchecked(id-origin);
        if (index>=(ulong)direct.Length)
        {
            other ??= new(capacity,editable);
            other.Add(id,value);
            return;
        }
        ref int cell=ref direct[(int)index];
        if (cell!=0) throw new ArgumentException("Repeated object ID",nameof(id));
        cell=value+1;
    }

    internal void Remove(ulong id)
    {
        ulong index=unchecked(id-origin);
        if (index<(ulong)direct.Length) direct[(int)index]=0;
        else other?.Remove(id);
    }

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    internal bool TryGetValue(ulong id,out int value)
    {
        ulong index=unchecked(id-origin);
        if (index<(ulong)direct.Length)
        {
            value=direct[(int)index]-1;
            return value>=0;
        }
        if (other!=null) return other.TryGetValue(id,out value);
        value=default;
        return false;
    }

    internal bool ContainsKey(ulong id)=>TryGetValue(id,out _);

    internal int this[ulong id]=>TryGetValue(id,out int result) ? result : throw new KeyNotFoundException();

    // A structural edit already knows both slots. Preserve that information
    // to avoid a new hash lookup for every node following the edit.
    internal void Move(ulong id,int from,int to)
    {
        ulong index=unchecked(id-origin);
        if (index<(ulong)direct.Length)
        {
            ref int cell=ref direct[(int)index];
            if (cell!=from+1) throw new KeyNotFoundException();
            cell=to+1;
            return;
        }
        if (other==null) throw new KeyNotFoundException();
        other.Move(id,from,to);
    }

    // Linear probing at up to two thirds occupancy. Parallel arrays
    // keep the hot key search contiguous without 64-bit struct padding.
    // Always retain a spare cell, even at the scene limit. Shifts in
    // either direction cannot allocate, grow the table or change an ID.
    private sealed class Sparse
    {
        private readonly ulong[] keys;
        private readonly int[] values;
        private readonly int[] bySlot;
        private readonly int capacity;
        private int count;

        internal Sparse(int capacity,bool editable)
        {
            this.capacity=capacity;
            int length=checked(capacity+capacity/2+1);
            keys=new ulong[length];
            values=new int[length];
            // Only outlines move. Observation indexes store binding offsets
            // in a shared array and never allocate a reverse lookup.
            bySlot=editable ? new int[capacity] : [];
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private int Home(ulong id)
        {
            // Keep both halves of a 64-bit ID independent. Map a uniformly
            // mixed 32-bit hash to the exact table length by multiplication.
            uint hash=unchecked((uint)HashCode.Combine((uint)id,(uint)(id>>32)));
            return (int)(((ulong)hash*(uint)keys.Length)>>32);
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private int Next(int cell)=>cell+1==keys.Length ? 0 : cell+1;

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private int Find(ulong id)
        {
            int i=Home(id);
            while (keys[i]!=0 && keys[i]!=id) i=Next(i);
            return i;
        }

        internal void Add(ulong id,int value)
        {
            int i=Find(id);
            if (keys[i]!=0) throw new ArgumentException("Repeated object ID",nameof(id));
            if (count>=capacity || (bySlot.Length!=0 && (uint)value>=(uint)capacity))
                throw new InvalidOperationException("Object index capacity exceeded");
            keys[i]=id;
            values[i]=value;
            if (bySlot.Length!=0) bySlot[value]=i;
            ++count;
        }

        internal bool TryGetValue(ulong id,out int value)
        {
            int i=Find(id);
            value=values[i];
            return keys[i]!=0;
        }

        internal void Move(ulong id,int from,int to)
        {
            int i=bySlot[from];
            if (keys[i]!=id || values[i]!=from) throw new KeyNotFoundException();
            values[i]=to;
            bySlot[to]=i;
        }

        internal void Remove(ulong id)
        {
            int hole=Find(id);
            if (keys[hole]==0) return;

            // Fill the gap only with a key that would cross that gap
            // when probing from home. This also handles a wrapped run.
            for (int i=Next(hole);keys[i]!=0;i=Next(i))
            {
                int home=Home(keys[i]);
                bool crosses=hole<i ? home<=hole || home>i : home<=hole && home>i;
                if (!crosses) continue;
                keys[hole]=keys[i];
                values[hole]=values[i];
                if (bySlot.Length!=0) bySlot[values[i]]=hole;
                hole=i;
            }
            keys[hole]=0;
            values[hole]=0;
            --count;
        }
    }
}
