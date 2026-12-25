using System.Runtime.InteropServices;

namespace Cosmic.Studio;

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct Versions(ulong Content,ulong LastId,ulong Outline,ulong Assets)
{
    internal (ulong Content,ulong LastId) SavedState => (Content, LastId);
}

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct OutlineItem(ulong Id,ulong Parent,nint Name,int Bytes,uint Flags);

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct OutlineRange(int First,int Removed,int Inserted);

internal readonly record struct Node(ulong Id,ulong Parent,string Name,uint Flags,int Slot)
{
    internal bool Camera => (Flags&1)!=0;
    internal bool Light => (Flags&2)!=0;
    internal bool Mesh => (Flags&4)!=0;
    internal bool TransformController => (Flags&32)!=0;
    internal bool Scripts => (Flags&8)!=0;
    internal bool Body => (Flags&16)!=0;
    internal string Label => Name.Length==0 ? $"Object {Id}" : Name;
}

internal static unsafe partial class Host
{
    [LibraryImport(Library)] internal static partial int cosmic_studio_versions(RuntimeHandle owner,out Versions versions);
    [LibraryImport(Library)] internal static partial int cosmic_studio_outline(RuntimeHandle owner,uint offset,
        OutlineItem* items,uint count);
    [LibraryImport(Library)] internal static partial int cosmic_studio_outline_candidate(SceneLoadHandle source,uint offset,
        OutlineItem* items,uint count);
    [LibraryImport(Library)] internal static partial int cosmic_studio_outline_level(LevelHandle source,uint offset,
        OutlineItem* items,uint count);
    [LibraryImport(Library)] internal static partial int cosmic_studio_outline_range(RuntimeHandle owner,ulong since,
        out OutlineRange range);
    [LibraryImport(Library)] internal static partial int cosmic_studio_outline_changes(RuntimeHandle owner,ulong since,
        OutlineItem* items,uint capacity,out uint count);
}

// IDs are stable across edits, slots match the native document, and the
// visible hierarchy follows depth-first order. Keep all three independent.
internal sealed partial class NodeMap(int count,int capacity)
{
    private readonly ObjectSlots slots=new(capacity);
    private readonly Node[] nodes=new Node[capacity];
    internal int Count { get; private set; }=count;

    internal void Insert(int at,ReadOnlySpan<Node> incoming)
    {
        int width=incoming.Length;
        for (int i=Count-1;i>=at;--i) Shift(i,i+width);
        foreach (var node in incoming) Add(node);
        Count+=width;
    }

    internal void Remove(int at,int count)
    {
        for (int i=at;i<at+count;++i) slots.Remove(nodes[i].Id);
        for (int i=at+count;i<Count;++i) Shift(i,i-count);
        Count-=count;
        Array.Clear(nodes,Count,count);
    }

    private void Shift(int from,int to)
    {
        var node=nodes[from];
        nodes[to]=node with { Slot=to };
        slots.Move(node.Id,from,to);
    }

    internal void Add(Node data)
    {
        slots.Add(data.Id,data.Slot);
        nodes[data.Slot]=data;
    }
    internal Node At(int slot)=>nodes[slot];
    internal ref readonly Node Row(int slot)=>ref nodes[slot];
    internal int Slot(ulong id)=>slots[id];
    internal void Replace(Node data)=>nodes[data.Slot]=data;
    internal Node this[ulong id]=>At(slots[id]);
    internal bool ContainsKey(ulong id)=>slots.ContainsKey(id);
    internal bool TryGetValue(ulong id,out Node result)
    {
        if (slots.TryGetValue(id,out int slot)) { result=nodes[slot]; return true; }
        result=default;
        return false;
    }
}

internal readonly record struct Visit(int Slot,int Depth);

// The structural arrays change only on a different document, membership
// change or reparent. A small sequence of edits to individual rows can
// update labels and component icons in place without invalidating slots.
internal sealed unsafe partial class Outline
{
    internal readonly NodeMap Objects;
    internal readonly string[] Labels;
    internal Versions Version { get; private set; }
    private readonly Visit[] traversal;
    private readonly int[] ordinals;
    private readonly int[] first,next;
    internal ulong Structure { get; private set; }
    private readonly int[] modified=new int[64];
    private int modifiedCount;
    internal int RootCount { get; private set; }
    internal int GroupCount { get; private set; }
    internal Node At(int slot)=>Objects.At(slot);
    internal Visit Order(int index)=>traversal[index];
    internal int Rank(int slot)=>ordinals[slot];
    internal bool Group(int index)=>index+1<Objects.Count && traversal[index+1].Depth>traversal[index].Depth;
    internal bool HasChildren(ulong id)=>Objects.TryGetValue(id,out var node) && Group(Rank(node.Slot));
    internal void Consumed()=>modifiedCount=0;
    internal ReadOnlySpan<int> Modified=>modified.AsSpan(0,modifiedCount);

    internal static Versions Read(Project project) => project.WithSceneHandle(Read);

    private static Versions Read(RuntimeHandle owner)
    {
        Native.Check(Host.cosmic_studio_versions(owner,out var current));
        return current;
    }

    internal static Outline Load(Project project)
    {
        var index=project.WithSceneHandle(static owner=>
        {
            Native.Check(Native.cosmic_status(owner,out var state));
            return new Outline(state.Count,owner,null,default) { Version=Read(owner) };
        });
        index.BuildOrder();
        return index;
    }

    internal static Outline Prepare(PreparedScene source,CancellationToken cancel)
    {
        var result=new Outline(source.ObjectCount,null,source.Handle,cancel);
        result.BuildOrder();
        cancel.ThrowIfCancellationRequested();
        return result;
    }

    internal static Outline Prepare(PreparedLevel source,CancellationToken cancel)
    {
        var result=new Outline(source.Usage.Objects,null,null,cancel,source.Handle);
        result.BuildOrder();
        cancel.ThrowIfCancellationRequested();
        return result;
    }

    internal void Adopt(Versions version)=>Version=version;

    private Outline(uint total,RuntimeHandle? owner,SceneLoadHandle? staged,CancellationToken cancel,
                    LevelHandle? level=null)
    {
        if (sizeof(OutlineItem)!=32 || sizeof(Versions)!=32 || sizeof(OutlineRange)!=12)
            throw new InvalidOperationException("Outline ABI mismatch");
        int size=checked((int)total);
        int capacity=Math.Min(262144,size+Math.Clamp(size/16,64,8192));
        Objects=new(size,capacity);
        Labels=new string[capacity];
        traversal=new Visit[capacity];
        ordinals=new int[capacity];
        first=new int[capacity+1];
        next=new int[capacity];
        const int pageSize=256;
        var rows=stackalloc OutlineItem[pageSize];
        for (uint offset=0;offset<total;)
        {
            cancel.ThrowIfCancellationRequested();
            var count=Math.Min(pageSize,total-offset);
            Native.Check(owner!=null ? Host.cosmic_studio_outline(owner,offset,rows,count) :
                level!=null ? Host.cosmic_studio_outline_level(level,offset,rows,count) :
                Host.cosmic_studio_outline_candidate(staged!,offset,rows,count));
            for (int i=0;i<count;i++)
            {
                ref readonly var row=ref rows[i];
                string name=Marshal.PtrToStringUTF8(row.Name,row.Bytes);
                Objects.Add(new(row.Id,row.Parent,name,row.Flags,(int)offset+i));
            }
            offset+=count;
        }
        GC.KeepAlive(owner);
        GC.KeepAlive(staged);
        GC.KeepAlive(level);
    }

    private void BuildOrder()
    {
        RootCount=GroupCount=0;
        BuildRange(0,Objects.Count,0,0);
    }

    private void BuildRange(int start,int count,int position,int initialDepth)
    {
        // Link siblings in reverse slot order. Use the extra slot as a
        // synthetic root. Zero terminates a list. A chain of 262,144
        // objects consumes the same working arrays as a flat scene.
        int n=start+count;
        Array.Clear(first,start,count+1);
        ulong previous=0;
        int target=n;
        for (int i=n-1;i>=start;--i)
        {
            // Siblings often share a parent. Look it up once per run.
            ulong parent=Objects.Row(i).Parent;
            if (previous!=parent)
            {
                previous=parent;
                target=parent==0 ? n : Objects.Slot(parent);
                if (target<start || target>=n) target=n;
            }
            if (target==n && initialDepth==0) ++RootCount;
            next[i]=first[target];
            first[target]=i+1;
        }
        int used=position,depth=initialDepth,cursor=first[n],branch=n;
        while (cursor!=0)
        {
            int slot=cursor-1;
            ordinals[slot]=used;
            Labels[used]=Objects.Row(slot).Label;
            traversal[used++]=new(slot,depth);
            int child=first[slot];
            if (child!=0)
            {
                // Once we visit a branch, its first child is known.
                // Reuse the consumed link to return to the branch above
                // without resolving another persistent object ID.
                first[slot]=branch;
                branch=slot;
                ++GroupCount;
                ++depth;
                cursor=child;
                continue;
            }
            cursor=next[slot];
            while (cursor==0 && branch!=n)
            {
                cursor=next[branch];
                branch=first[branch];
                --depth;
            }
        }
        if (used-position!=n-start) throw new InvalidOperationException("Incomplete scene hierarchy");
    }

    internal bool Refresh(Project project,Versions version)
    {
        if (!project.WithSceneHandle(Collect)) return false;
        Version=version;
        return true;
    }

    private bool Collect(RuntimeHandle owner)
    {
        var rows=stackalloc OutlineItem[modified.Length];
        Native.Check(Host.cosmic_studio_outline_changes(owner,Version.Outline,rows,(uint)modified.Length,out uint count));
        modifiedCount=0;
        for(int i=0;i<count;i++)
        {
            ref readonly var row=ref rows[i];
            if (!Objects.TryGetValue(row.Id,out var prior) || prior.Parent!=row.Parent)
                throw new InvalidOperationException("Incompatible outline delta");
            string name=Marshal.PtrToStringUTF8(row.Name,row.Bytes);
            if (name==prior.Name && row.Flags==prior.Flags) continue;
            var current=prior with { Name=name,Flags=row.Flags };
            Objects.Replace(current);
            if (prior.Name!=name) Volatile.Write(ref Labels[Rank(prior.Slot)],current.Label);
            modified[modifiedCount++]=prior.Slot;
        }
        GC.KeepAlive(owner);
        return count!=0;
    }
}
