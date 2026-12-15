using System.Runtime.InteropServices;

namespace Cosmic.Studio;

internal sealed unsafe partial class Outline
{
    // A single reparent replaces one row. A creation, duplication or
    // adjacent subtree undo changes membership in a contiguous slot range.
    // Always collect every new name while holding the native document.
    internal bool RefreshRange(Project project,Versions version)
    {
        if (!project.WithSceneHandle(CollectRange)) return false;
        Version=version;
        ++Structure;
        modifiedCount=0;
        return true;
    }

    private bool CollectRange(RuntimeHandle owner)
    {
        Native.Check(Host.cosmic_studio_outline_range(owner,Version.Outline,out var range));
        int at=range.First,removed=range.Removed,added=range.Inserted;
        int n=Objects.Count;
        if (at<0 || at>n || removed<0 || removed>n-at || added<0 || added>4096 ||
            n-removed+added>traversal.Length || removed+added==0) return false;
        Native.Check(Native.cosmic_status(owner,out var status));
        if (n-removed+added!=status.Count) return false;
        if (removed!=0 && added!=0)
        {
            if (removed!=1 || added!=1) return false;
            OutlineItem row;
            Native.Check(Host.cosmic_studio_outline(owner,(uint)at,&row,1));
            if (row.Id!=At(at).Id) return false;
            Reparent(at,row.Parent);
        }
        else if (added!=0)
        {
            const int pageSize=256;
            var rows=stackalloc OutlineItem[pageSize];
            var incoming=new Node[added];
            for (int i=0;i<added;)
            {
                int count=Math.Min(pageSize,added-i);
                Native.Check(Host.cosmic_studio_outline(owner,(uint)(at+i),rows,(uint)count));
                for (int j=0;j<count;++j)
                {
                    ref readonly var row=ref rows[j];
                    string name=Marshal.PtrToStringUTF8(row.Name,row.Bytes);
                    incoming[i+j]=new(row.Id,row.Parent,name,row.Flags,at+i+j);
                }
                i+=count;
            }
            Objects.Insert(at,incoming);
            if (!Insert(at,added)) BuildOrder();
        }
        else
        {
            bool complete=Remove(at,removed);
            Objects.Remove(at,removed);
            if (!complete) BuildOrder();
            Array.Clear(Labels,n-removed,removed);
        }
        GC.KeepAlive(owner);
        return true;
    }

    private int End(int index,int length)
    {
        int depth=traversal[index++].Depth;
        while (index<length && traversal[index].Depth>depth) ++index;
        return index;
    }

    private void Move(int from,int to,int length)
    {
        if (length==0 || from==to) return;
        Array.Copy(traversal,from,traversal,to,length);
        Array.Copy(Labels,from,Labels,to,length);
        for (int i=to;i<to+length;i++) ordinals[traversal[i].Slot]=i;
    }

    // A contiguous group of rows under the same retained parent forms
    // a contiguous span in depth-first order, even with forward links.
    private bool Anchor(int start,int count,out int anchor)
    {
        anchor=-2;
        for (int i=start;i<start+count;i++)
        {
            var parent=At(i).Parent;
            int slot=parent==0 ? -1 : Objects[parent].Slot;
            if (slot>=start && slot<start+count) continue;
            if (anchor!=-2 && anchor!=slot) return false;
            anchor=slot;
        }
        return anchor!=-2;
    }

    private int BeforeSibling(int parent,int slot,int n,bool last)
    {
        int end=parent<0 ? n : End(parent,n);
        if (!last)
            for (int i=parent+1;i<end;i=End(i,n))
                if (Order(i).Slot>slot) return i;
        return end;
    }

    // Only the suffix of native slots is renumbered on a middle edit.
    // The logical order of every retained row is unchanged. For the
    // common append or tail undo no retained slot needs to be touched.
    private void Shift(int start,int count,int offset)
    {
        if (start==count) return;
        Array.Copy(ordinals,start,ordinals,start+offset,count-start);
        int length=offset<0 ? count+offset : count;
        for (int i=0;i<length;++i)
        {
            ref var row=ref traversal[i];
            if (row.Slot>=start) row=new(row.Slot+offset,row.Depth);
        }
    }

    private bool Insert(int start,int count)
    {
        if (!Anchor(start,count,out int anchor)) return false;
        int n=Objects.Count-count;
        Shift(start,n,count);
        int parent=anchor<0 ? -1 : Rank(anchor);
        int depth=parent<0 ? 0 : Order(parent).Depth+1;
        int position=BeforeSibling(parent,start,n,start==n);
        if (parent>=0 && End(parent,n)==parent+1) ++GroupCount;
        Move(position,position+count,n-position);
        BuildRange(start,count,position,depth);
        return true;
    }

    private bool Remove(int start,int count)
    {
        if (!Anchor(start,count,out int anchor)) return false;
        int n=Objects.Count,lo=n,hi=0;
        for (int i=start;i<start+count;i++)
        {
            lo=Math.Min(lo,Rank(i));
            hi=Math.Max(hi,Rank(i)+1);
        }
        if (hi-lo!=count) return false;
        for (int i=lo;i<hi;i++)
        {
            if (Group(i)) --GroupCount;
            if (Order(i).Depth==0) --RootCount;
        }
        if (anchor>=0 && Rank(anchor)+1==lo &&
            (hi==n || Order(hi).Depth<Order(lo).Depth)) --GroupCount;
        Move(hi,lo,n-hi);
        Shift(start+count,n,-count);
        return true;
    }

    private void Reparent(int slot,ulong parent)
    {
        var old=At(slot);
        if (parent==old.Parent) return;
        int n=Objects.Count,from=Rank(slot),end=End(from,n),width=end-from;
        var item=old with { Parent=parent };
        if (width>4096)
        {
            Objects.Replace(item);
            BuildOrder();
            return;
        }
        int prior=old.Parent==0 ? -1 : Rank(Objects[old.Parent].Slot);
        int target=parent==0 ? -1 : Rank(Objects[parent].Slot);
        int depth=target<0 ? 0 : Order(target).Depth+1;
        int next=BeforeSibling(target,slot,n,slot+1==n);
        if (from<next && next<end) throw new InvalidOperationException("Reparent cycle");
        if (prior<0) --RootCount;
        else if (prior+1==from && (end==n || Order(end).Depth<Order(from).Depth)) --GroupCount;
        if (target<0) ++RootCount;
        else if (!Group(target)) ++GroupCount;
        if (next>=end) next-=width;
        int delta=depth-Order(from).Depth;
        Span<Visit> branch=width<=128 ? stackalloc Visit[width] : new Visit[width];
        traversal.AsSpan(from,width).CopyTo(branch);
        if (next<from) Move(next,next+width,from-next);
        else if (next>from) Move(end,from,next-from);
        Objects.Replace(item);
        for (int i=0;i<width;i++)
        {
            var visit=branch[i];
            traversal[next+i]=new(visit.Slot,visit.Depth+delta);
            ordinals[visit.Slot]=next+i;
            Labels[next+i]=At(visit.Slot).Label;
        }
    }
}
