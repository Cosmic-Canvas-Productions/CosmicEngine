using System.Collections;
using System.Collections.Specialized;
using System.Globalization;
#if COSMIC_ORBIT
using Thickness = Avalonia.Thickness;
#else
using System.Windows;
#endif

namespace Cosmic.Studio;

internal interface IRow
{
    int Row { get; }
}

// WPF uses the non-generic IList when mapping selections back to row
// numbers. Keep identity stable within a view, including when a filter
// changes, and avoid constructing a control's entire list on first use.
internal sealed class IndexedItems<T>(int count,Func<int,T> create) : IList,IReadOnlyList<T>,INotifyCollectionChanged where T:class,IRow
{
    // Allocate rows a page at a time. Filtering and clearing a large
    // scene should not allocate an entry for every unrelated object.
    private const int Page=128;
    private T?[]?[] pages=new T?[(count+Page-1)/Page][];
    private static readonly NotifyCollectionChangedEventArgs reset=new(NotifyCollectionChangedAction.Reset);

    public event NotifyCollectionChangedEventHandler? CollectionChanged;
    public int Count { get; private set; }=count;
    internal int Realized { get; private set; }
    public T this[int index]
    {
        get
        {
            if ((uint)index>=Count) throw new ArgumentOutOfRangeException(nameof(index));
            ref var page=ref pages[index/Page];
            page??=new T?[Page];
            if (page[index%Page] is { } item) return item;
            var result=create(index);
            if (result.Row!=index) throw new InvalidOperationException("Inconsistent row number");
            ++Realized;
            return page[index%Page]=result;
        }
    }

    internal void Reset(int total,Func<int,T> factory)
    {
        int size=(total+Page-1)/Page;
        if (pages.Length<size) pages=new T?[size][];
        else Array.Clear(pages);
        Count=total;
        Realized=0;
        create=factory;
        CollectionChanged?.Invoke(this,reset);
    }

    // CollectionView only supports one row per Add/Remove. For small
    // changes retain realized controls at the same ranks, even when the
    // objects now occupying those ranks differ. Cache disappearing rows
    // before applying the document edit so old items remain readable.
    internal bool Prepare(int total)
    {
        if (total<0 || Math.Abs(Count-total)>16 || Realized>768) return false;
        for (int i=total;i<Count;i++) _=this[i];
        return true;
    }

    internal void Reconcile(int total,Func<int,T,bool> unchanged)
    {
        int retained=Math.Min(total,Count);
        if (pages.Length*Page<total) Array.Resize(ref pages,(total+Page-1)/Page);
        while (Count>total)
        {
            int row=Count-1;
            var old=this[row];
            pages[row/Page]![row%Page]=null;
            --Count;
            --Realized;
            CollectionChanged?.Invoke(this,new(NotifyCollectionChangedAction.Remove,old,row));
        }
        for (int start=0;start<retained;start+=Page)
        {
            if (pages[start/Page] is not { } page) continue;
            for (int j=0;j<Page && start+j<retained;++j)
                if (page[j] is { } item && !unchanged(start+j,item)) Update(start+j);
        }
        while (Count<total)
        {
            int row=Count++;
            CollectionChanged?.Invoke(this,new(NotifyCollectionChangedAction.Add,this[row],row));
        }
    }

    internal void Update(int index)
    {
        if ((uint)index>=Count || pages[index/Page] is not { } page || page[index%Page] is not { } old) return;
        var item=create(index);
        if (item.Equals(old)) return;
        page[index%Page]=item;
        CollectionChanged?.Invoke(this,new(NotifyCollectionChangedAction.Replace,item,old,index));
    }

    public int IndexOf(object? value) =>
        value is T item && (uint)item.Row<Count && ReferenceEquals(pages[item.Row/Page]?[item.Row%Page],item) ? item.Row : -1;
    public bool Contains(object? value) => IndexOf(value)>=0;
    public IEnumerator<T> GetEnumerator()
    {
        for (int i=0;i<Count;i++) yield return this[i];
    }
    IEnumerator IEnumerable.GetEnumerator() => GetEnumerator();
    void ICollection.CopyTo(Array target,int first)
    {
        if (target.Rank!=1 || target.GetLowerBound(0)!=0 || first<0 || first>target.Length-Count)
            throw new ArgumentException("Expected room for every row",nameof(target));
        for (int i=0;i<Count;i++) target.SetValue(this[i],first+i);
    }
    object ICollection.SyncRoot => this;
    bool ICollection.IsSynchronized => false;
    bool IList.IsFixedSize => true;
    bool IList.IsReadOnly => true;
    object? IList.this[int index] { get=>this[index]; set=>throw new NotSupportedException(); }
    int IList.Add(object? value) => throw new NotSupportedException();
    void IList.Remove(object? value) => throw new NotSupportedException();
    void IList.RemoveAt(int index) => throw new NotSupportedException();
    void IList.Insert(int index,object? value) => throw new NotSupportedException();
    void IList.Clear() => throw new NotSupportedException();
}

internal sealed record TreeRow(ulong Id,string Label,string Glyph,string Color,string Arrow,Thickness Indent,string Tip,
    int Row) : IRow
{
    public override string ToString()=>Label;
}

// An unfiltered view points directly at the existing traversal. A search
// or collapsed view only needs the increasing ranks of visible rows.
internal sealed class Hierarchy
{
    private readonly VisibleRanks? ranks;
    private readonly int? exact;
    private readonly Outline outline;
    private ulong structure;
    private readonly bool filtered;
    private readonly HashSet<ulong> collapsed;
    internal readonly IndexedItems<TreeRow> Items;

    internal static bool IsExact(string query,out ulong id)
    {
        id=0;
        return query.StartsWith('#') && ulong.TryParse(query.AsSpan(1),NumberStyles.None,CultureInfo.InvariantCulture,out id);
    }

    internal bool Uses(Outline index)=>ReferenceEquals(outline,index) && structure==index.Structure;

    internal bool Prepare(int total)=>!filtered && ranks==null && collapsed.Count==0 && Items.Prepare(total);

    internal void Reconcile(bool metadata)
    {
        // A combined patch can also change the text or icon of a retained
        // row. Re-evaluate the bounded set of realized rows in that case.
        structure=outline.Structure;
        Items.Reconcile(outline.Objects.Count,(rank,old)=>
        {
            if (metadata) return false;
            var visit=outline.Order(rank);
            return old.Id==outline.At(visit.Slot).Id && old.Indent.Left==Math.Min(6,visit.Depth)*14 &&
                (old.Arrow.Length!=0)==outline.Group(rank);
        });
    }

    internal Hierarchy(Outline index,HashSet<ulong> collapsed,string query,IndexedItems<TreeRow>? existing=null,
        VisibleRanks? results=null)
    {
        outline=index;
        structure=index.Structure;
        this.collapsed=collapsed;
        int n=index.Objects.Count;
        filtered=query.Length!=0;
        if (filtered)
        {
            if (IsExact(query,out ulong id))
                exact=index.Objects.TryGetValue(id,out var match) ? index.Rank(match.Slot) : -1;
            else ranks=results ?? new NameSearch(index,query).Run()!;
        }
        else if (collapsed.Count!=0)
        {
            ranks=new(n);
            int i=0;
            while (i<n)
            {
                ranks.Include(i);
                var visit=index.Order(i);
                bool fold=index.Group(i) && collapsed.Contains(index.At(visit.Slot).Id);
                ++i;
                if (fold) while (i<n && index.Order(i).Depth>visit.Depth) ++i;
            }
            ranks.Complete();
        }
        int count=exact is int single ? (single<0 ? 0 : 1) : ranks?.Count ?? n;
        Items=existing ?? new(count,Materialize);
        existing?.Reset(count,Materialize);
    }

    internal int Find(ulong id)
    {
        if (!outline.Objects.TryGetValue(id,out var node)) return -1;
        int rank=outline.Rank(node.Slot);
        if (exact is int single) return rank==single ? 0 : -1;
        return ranks?.IndexOf(rank) ?? rank;
    }

    private TreeRow Materialize(int row)
    {
        int position=exact ?? ranks?.At(row) ?? row;
        var visit=outline.Order(position);
        var item=outline.At(visit.Slot);
        int depth=filtered ? 0 : Math.Min(visit.Depth,6);
        int fold=filtered || !outline.Group(position) ? 0 : collapsed.Contains(item.Id) ? 1 : 2;
        var (glyph,tint,kind)=item.Camera ? ("\uE722","#BD9CFF","Camera") :
            item.Light ? ("\uEA80","#EFC67F","Light") :
            item.Body ? ("\uE916","#FFBA81","Rigid body") :
            item.Scripts ? ("\uE943","#78E3C8","Script") :
            item.Mesh ? ("\uF158","#93B6EF","Mesh") : ("\uE8B7","#AFBAC7","Transform");
        string arrow=fold switch { 1=>"\uE76C",2=>"\uE70D",_=>"" };
        string name=outline.Labels[position];
        return new(item.Id,name,glyph,tint,arrow,new Thickness(depth*14,0,0,0),
            $"{name}   ·   {kind}   ·   #{item.Id}",row);
    }
}
