using System.Collections.Specialized;
using Avalonia.VisualTree;

namespace Cosmic.Studio;

// Scene rows have one height. Keep the small set of row visuals attached to
// this panel across scrolls, including jumps over thousands of items. Avalonia
// still owns the item containers, selection, tab traversal and scroll bars.
internal sealed class HierarchyPanel : VirtualizingPanel
{
    internal const double RowHeight=27;
    private readonly Dictionary<int,Control> realized=[];
    private readonly Stack<Control> spare=[];
    private readonly List<int> retired=[];
    private ScrollViewer? scroll;
    private int first,last;

    protected override void OnAttachedToVisualTree(VisualTreeAttachmentEventArgs e)
    {
        base.OnAttachedToVisualTree(e);
        scroll=this.FindAncestorOfType<ScrollViewer>();
        if (scroll!=null) scroll.PropertyChanged+=Track;
        InvalidateMeasure();
    }
    protected override void OnDetachedFromVisualTree(VisualTreeAttachmentEventArgs e)
    {
        if (scroll!=null) scroll.PropertyChanged-=Track;
        scroll=null;
        base.OnDetachedFromVisualTree(e);
    }

    private void Track(object? sender,AvaloniaPropertyChangedEventArgs e)
    {
        if (e.Property==ScrollViewer.ViewportProperty || e.Property==ScrollViewer.OffsetProperty) InvalidateMeasure();
    }

    protected override void OnItemsChanged(IReadOnlyList<object?> items,NotifyCollectionChangedEventArgs e)
    {
        Recycle(0,0);
        base.OnItemsChanged(items,e);
        InvalidateMeasure();
    }

    private void Recycle(int start,int end)
    {
        retired.Clear();
        foreach (var index in realized.Keys)
            if (index<start || index>=end) retired.Add(index);
        foreach (int index in retired)
        {
            var container=realized[index];
            if (container.IsKeyboardFocusWithin) ItemsControl?.Focus();
            realized.Remove(index);
            ItemContainerGenerator!.ClearItemContainer(container);
            spare.Push(container);
        }
        (first,last)=(start,end);
    }

    private double HeightAvailable=>scroll?.Viewport.Height is >0 and var height ? height :
        ItemsControl?.Bounds.Height is >0 and var bounds ? bounds : 320;

    private void Realize(double offset,double viewport)
    {
        int start=Math.Max(0,(int)(offset/RowHeight)-1);
        int end=Math.Min(Items.Count,(int)Math.Ceiling((offset+viewport)/RowHeight)+1);
        start=Math.Min(start,end);
        if (first==start && last==end && realized.Count==end-start && spare.Count==0) return;
        Recycle(start,end);
        for (int i=start;i<end;i++)
        {
            if (realized.ContainsKey(i)) continue;
            var generator=ItemContainerGenerator!;
            var data=Items[i];
            bool create=!spare.TryPop(out var cell);
            if (cell==null)
            {
                if (!generator.NeedsContainer(data,i,out var key)) throw new InvalidDataException("Expected a scene row.");
                cell=generator.CreateContainer(data,i,key);
            }
            generator.PrepareItemContainer(cell,data,i);
            if (create) AddInternalChild(cell);
            else cell.IsVisible=true;
            realized.Add(i,cell);
            generator.ItemContainerPrepared(cell,data,i);
        }
        // Shrinking a window or filtering the list can leave extra cells.
        // Release large surpluses and retain a pair for partially visible rows.
        while (spare.Count>2) RemoveInternalChild(spare.Pop());
        foreach (var unused in spare) unused.IsVisible=false;
    }

    protected override Size MeasureOverride(Size availableSize)
    {
        Realize(scroll?.Offset.Y ?? 0,HeightAvailable);
        var width=double.IsFinite(availableSize.Width) ? availableSize.Width : 0;
        var size=new Size(availableSize.Width,RowHeight);
        foreach (var cell in realized.Values)
        {
            cell.Measure(size);
            width=Math.Max(width,cell.DesiredSize.Width);
        }
        return new Size(width,Items.Count*RowHeight);
    }

    protected override Size ArrangeOverride(Size finalSize)
    {
        foreach (var (index,cell) in realized)
            cell.Arrange(new Rect(0,index*RowHeight,finalSize.Width,RowHeight));
        return finalSize;
    }

    protected override Control? ContainerFromIndex(int index)=>realized.GetValueOrDefault(index);
    protected override int IndexFromContainer(Control container)
    {
        foreach (var (index,cell) in realized)
            if (cell==container) return index;
        return -1;
    }
    protected override IEnumerable<Control> GetRealizedContainers()
    {
        for (int i=first;i<last;i++)
            if (realized.TryGetValue(i,out var cell)) yield return cell;
    }

    protected override Control? ScrollIntoView(int index)
    {
        if ((uint)index>=Items.Count || scroll==null) return null;
        double top=index*RowHeight,h=HeightAvailable,y=scroll.Offset.Y;
        var target=top<y ? top : top+RowHeight>y+h ? Math.Max(0,top+RowHeight-h) : y;
        if (target!=y) scroll.Offset=new(0,target);
        Realize(scroll.Offset.Y,h);
        return ContainerFromIndex(index);
    }

    protected override IInputElement? GetControl(NavigationDirection direction,IInputElement? from,bool wrap)
    {
        if (Items.Count==0) return null;
        int index=from is Control cell ? IndexFromContainer(cell) : -1;
        if (index<0 && ItemsControl is ListBox list) index=list.SelectedIndex;
        int page=Math.Max(1,(int)(HeightAvailable/RowHeight)-1);
        int next=direction switch
        {
            NavigationDirection.First=>0,
            NavigationDirection.Last=>Items.Count-1,
            NavigationDirection.Up or NavigationDirection.Previous=>index<0 ? Items.Count-1 : index-1,
            NavigationDirection.Down or NavigationDirection.Next=>index+1,
            NavigationDirection.PageDown=>Math.Min(index+page,Items.Count-1),
            NavigationDirection.PageUp=>Math.Max(0,index-page),
            _=>-2
        };
        if (next==-2) return null;
        if (wrap && next<0) next=Items.Count-1;
        if (wrap && next>=Items.Count) next=0;
        return ScrollIntoView(next);
    }
}
