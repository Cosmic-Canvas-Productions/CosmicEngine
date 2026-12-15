using System.Globalization;
using System.Numerics;

namespace Cosmic.Studio;

// Match masks are indexed by depth-first rank, with the cumulative count
// after each word. Even a search matching all 262,144 rows uses two small
// arrays totalling 48 KiB. Only visible rows need the inverse lookup.
internal sealed class VisibleRanks(int length)
{
    private readonly ulong[] bits=new ulong[(length+63)/64];
    private readonly int[] ends=new int[(length+63)/64];
    internal int Count => ends.Length==0 ? 0 : ends[^1];

    internal void Include(int rank)=>bits[rank>>6]|=1UL<<(rank&63);

    internal VisibleRanks Complete()
    {
        int n=0;
        for (int i=0;i<bits.Length;++i)
            ends[i]=n+=BitOperations.PopCount(bits[i]);
        return this;
    }

    internal int IndexOf(int rank)
    {
        int i=rank>>6;
        ulong bit=1UL<<(rank&63);
        if ((bits[i]&bit)==0) return -1;
        return (i==0 ? 0 : ends[i-1])+BitOperations.PopCount(bits[i]&(bit-1));
    }

    internal int At(int row)
    {
        if ((uint)row>=Count) throw new ArgumentOutOfRangeException(nameof(row));
        int lo=0,hi=ends.Length-1;
        while (lo<hi)
        {
            int mid=lo+(hi-lo)/2;
            if (ends[mid]<=row) lo=mid+1;
            else hi=mid;
        }
        ulong word=bits[lo];
        int skip=row-(lo==0 ? 0 : ends[lo-1]);
        while (skip-- > 0) word&=word-1;
        return (lo<<6)+BitOperations.TrailingZeroCount(word);
    }
}

// Capture the numeric match on the UI thread. A background search only
// reads the rank-ordered string references. An edit that can change the
// answer invalidates the request before another result can be presented.
internal sealed class NameSearch
{
    internal string Query { get; }
    private readonly string[] labels;
    private readonly int numeric,length;
    private volatile bool canceled;

    internal NameSearch(Outline index,string query)
    {
        Query=query;
        labels=index.Labels;
        length=index.Objects.Count;
        numeric=ulong.TryParse(query,NumberStyles.None,CultureInfo.InvariantCulture,out ulong id) &&
            index.Objects.TryGetValue(id,out var node) ? index.Rank(node.Slot) : -1;
    }

    internal void Cancel()=>canceled=true;

    internal VisibleRanks? Run()
    {
        var list=new VisibleRanks(length);
        for (int i=0;i<length;++i)
        {
            if ((i&255)==0 && canceled) return null;
            if (i==numeric || Volatile.Read(ref labels[i])?.Contains(Query,StringComparison.OrdinalIgnoreCase)==true)
                list.Include(i);
        }
        return canceled ? null : list.Complete();
    }
}
