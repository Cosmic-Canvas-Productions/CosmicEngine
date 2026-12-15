using System.Runtime.InteropServices;

namespace Cosmic.Studio;

internal static unsafe partial class Host
{
    [LibraryImport(Library)] internal static partial int cosmic_studio_outline_patch(RuntimeHandle owner,ulong since,
        OutlineRange* changes,uint capacity,out uint count);
}

internal sealed partial class NodeMap
{
    // Each range starts at its final slot. Compact retained rows toward
    // the front, then expand backward into the final positions. Neither
    // an intermediate larger scene nor a second full map is required.
    internal void Merge(ReadOnlySpan<OutlineRange> changes,ReadOnlySpan<Node> incoming,int total)
    {
        // A shift must move the key and its reverse slot together. Finish
        // every removal before adding anything, so the same ID can move
        // between two ranges and the index never needs extra capacity.
        int read=changes[0].First,write=read,at=read;
        foreach (var part in changes)
        {
            int kept=part.First-at;
            if (read!=write)
                for (int i=0;i<kept;++i) Shift(read+i,write+i);
            write+=kept;
            read+=kept;
            for (int i=0;i<part.Removed;i++) slots.Remove(nodes[read++].Id);
            at=part.First+part.Inserted;
        }
        if (read!=write)
            for (;read<Count;++read) Shift(read,write++);

        read=total-incoming.Length;
        write=total;
        int fresh=incoming.Length;
        for (int i=changes.Length-1;i>=0;i--)
        {
            var part=changes[i];
            int kept=write-part.First-part.Inserted;
            write-=kept;
            read-=kept;
            if (read!=write)
                for (int j=kept-1;j>=0;--j) Shift(read+j,write+j);
            write-=part.Inserted;
            fresh-=part.Inserted;
            foreach (var node in incoming.Slice(fresh,part.Inserted)) Add(node);
        }
        if (Count>total) Array.Clear(nodes,total,Count-total);
        Count=total;
    }
}

internal sealed unsafe partial class Outline
{
    // Try the coalesced log only when the cheaper single-operation and
    // metadata-only paths cannot describe all edits since the last frame.
    internal bool RefreshPatch(Project project,Versions version)
    {
        if (!project.WithSceneHandle(CollectPatch)) return false;
        Version=version;
        ++Structure;
        modifiedCount=0;
        return true;
    }

    private bool CollectPatch(RuntimeHandle owner)
    {
        const int limit=128;
        var buffer=stackalloc OutlineRange[limit];
        Native.Check(Host.cosmic_studio_outline_patch(owner,Version.Outline,buffer,limit,out uint count));
        if (count>limit) return false;
        Native.Check(Native.cosmic_status(owner,out var status));
        if (status.Count>traversal.Length) return false;
        var changes=new ReadOnlySpan<OutlineRange>(buffer,(int)count);
        int n=Objects.Count;
        if (changes.IsEmpty) return status.Count==n;
        int total=checked((int)status.Count);
        int read=0,at=0,fresh=0;
        bool sameSlots=true;
        foreach (var part in changes)
        {
            if (part.First<at || part.First>total || part.First-at>n-read) return false;
            read+=part.First-at;
            if (part.Removed<0 || part.Removed>n-read || part.Inserted<0 || part.Inserted>total-part.First ||
                part.Inserted>4096-fresh || (part.Inserted==0 && part.Removed==0)) return false;
            read+=part.Removed;
            at=part.First+part.Inserted;
            fresh+=part.Inserted;
            sameSlots&=part.Removed==part.Inserted;
        }
        if (n-read!=total-at) return false;

        // Validate and copy all borrowed data before the first mutation.
        const int pageSize=256;
        var rows=stackalloc OutlineItem[pageSize];
        var incoming=fresh==0 ? Array.Empty<Node>() : new Node[fresh];
        int used=0;
        foreach (var part in changes)
        {
            for (int offset=0;offset<part.Inserted;)
            {
                int first=part.First+offset;
                int take=Math.Min(pageSize,part.Inserted-offset);
                Native.Check(Host.cosmic_studio_outline(owner,(uint)first,rows,(uint)take));
                for (int i=0;i<take;i++)
                {
                    ref readonly var row=ref rows[i];
                    int slot=first+i;
                    if (sameSlots && At(slot).Id!=row.Id) sameSlots=false;
                    string name=Marshal.PtrToStringUTF8(row.Name,row.Bytes);
                    incoming[used++]=new(row.Id,row.Parent,name,row.Flags,slot);
                }
                offset+=take;
            }
        }
        GC.KeepAlive(owner);

        var firstPart=changes[0];
        if (sameSlots)
        {
            bool moved=false;
            foreach (var item in incoming)
            {
                var old=At(item.Slot);
                moved|=old.Parent!=item.Parent;
                if (old.Name!=item.Name) Volatile.Write(ref Labels[Rank(item.Slot)],item.Label);
                Objects.Replace(item);
            }
            if (moved) BuildOrder();
        }
        else if (count==1 && firstPart.Removed==0)
        {
            Objects.Insert(firstPart.First,incoming);
            if (!Insert(firstPart.First,fresh)) BuildOrder();
        }
        else if (count==1 && firstPart.Inserted==0)
        {
            bool complete=Remove(firstPart.First,firstPart.Removed);
            Objects.Remove(firstPart.First,firstPart.Removed);
            if (!complete) BuildOrder();
        }
        else
        {
            Objects.Merge(changes,incoming,total);
            BuildOrder();
        }
        if (total<n) Array.Clear(Labels,total,n-total);
        return true;
    }
}
