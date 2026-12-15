using System.Globalization;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;

namespace Cosmic.Studio;

public sealed class HierarchyList : ListBox
{
    protected override DependencyObject GetContainerForItemOverride()=>new HierarchyCell();

    // A data reset can recycle the item container before WPF handles
    // BringIntoView. Scroll by the selected rank after layout, using only
    // the latest selection if several commands arrive in one UI turn.
    private ScrollViewer? host;
    private bool pending;

    public override void OnApplyTemplate()
    {
        host=null;
        base.OnApplyTemplate();
    }

    private static ScrollViewer? FindHost(DependencyObject node)
    {
        for (int i=0;i<VisualTreeHelper.GetChildrenCount(node);++i)
        {
            var child=VisualTreeHelper.GetChild(node,i);
            if (child is ScrollViewer result) return result;
            if (child is not (ItemsPresenter or ItemsControl) && FindHost(child) is { } nested) return nested;
        }
        return null;
    }

    internal void RevealSelection()
    {
        if (pending || SelectedIndex<0) return;
        pending=true;
        Dispatcher.InvokeAsync(ScrollSelection,System.Windows.Threading.DispatcherPriority.Loaded);
    }

    private void ScrollSelection()
    {
        pending=false;
        int row=SelectedIndex;
        if (row<0 || row>=Items.Count) return;
        var scroll=host??=FindHost(this);
        if (scroll is not { CanContentScroll:true, ViewportHeight:>=1 } ||
            VirtualizingPanel.GetScrollUnit(this)!=ScrollUnit.Item)
        {
            ScrollIntoView(SelectedItem);
            return;
        }

        double first=scroll.VerticalOffset;
        double visible=Math.Floor(scroll.ViewportHeight);
        // Leave one neighbour in view when space permits. A new
        // parent and the first child can then be checked together.
        int padding=visible>=3 ? 1 : 0;
        if (row<first) scroll.ScrollToVerticalOffset(Math.Max(0,row-padding));
        else if (row>=first+visible) scroll.ScrollToVerticalOffset(row-visible+1+padding);
    }
}

// Let the ListBox own focus, selection, scrolling and keyboard navigation.
// A row has one visual and one accessible name. Draw its disclosure arrow,
// icon and shaped text without creating a WPF control for each glyph.
internal sealed class HierarchyCell : ListBoxItem
{
    private static readonly Typeface Symbols=new("Segoe MDL2 Assets");
    private static readonly Typeface Body=new("Segoe UI");
    private static readonly Brush Soft=Solid(0xA8B3C2),Camera=Solid(0xBD9CFF),Light=Solid(0xEFC67F),
        Rigid=Solid(0xFFBA81),Script=Solid(0x78E3C8),Mesh=Solid(0x93B6EF),Transform=Solid(0xAFBAC7);
    private static readonly Brush Hover=Solid(0x303844),Active=Solid(0x24483F),SelectedInk=Solid(0xCCFFF1);

    private static Brush Solid(int rgb)
    {
        var brush=new SolidColorBrush(Color.FromRgb((byte)(rgb>>16),(byte)(rgb>>8),(byte)rgb));
        brush.Freeze();
        return brush;
    }

    public HierarchyCell()
    {
        OverridesDefaultStyle=true;
        Template=null;
        Height=27;
        ClipToBounds=true;
    }

    protected override void OnContentChanged(object oldContent,object newContent)
    {
        base.OnContentChanged(oldContent,newContent);
        string? hint=(newContent as TreeRow)?.Tip;
        ToolTip=hint;
        AutomationProperties.SetName(this,hint ?? "");
        InvalidateVisual();
    }

    protected override void OnMouseEnter(MouseEventArgs e) { base.OnMouseEnter(e); InvalidateVisual(); }
    protected override void OnMouseLeave(MouseEventArgs e) { base.OnMouseLeave(e); InvalidateVisual(); }
    protected override void OnSelected(RoutedEventArgs e) { base.OnSelected(e); InvalidateVisual(); }
    protected override void OnUnselected(RoutedEventArgs e) { base.OnUnselected(e); InvalidateVisual(); }

    internal bool Disclosure(Point mouse)=>Content is TreeRow { Arrow.Length:>0 } item &&
        mouse.X-item.Indent.Left-6 is >=0 and <16;

    protected override void OnRender(DrawingContext dc)
    {
        if (Content is not TreeRow item || ActualWidth<=0) return;
        var backdrop=IsSelected ? Active : IsMouseOver ? Hover : Brushes.Transparent;
        dc.DrawRoundedRectangle(backdrop,null,new Rect(RenderSize),3,3);
        double inset=6+item.Indent.Left;
        var dpi=VisualTreeHelper.GetDpi(this);
        void Draw(string value,Typeface face,double size,Brush ink,double x,double width)
        {
            if (width<1 || value.Length==0) return;
            var text=new FormattedText(value,CultureInfo.CurrentUICulture,FlowDirection.LeftToRight,
                face,size,ink,dpi.PixelsPerDip);
            if (face==Body)
            {
                text.MaxTextWidth=width;
                text.MaxLineCount=1;
                text.Trimming=TextTrimming.CharacterEllipsis;
            }
            double y=Math.Round((ActualHeight-text.Height)*dpi.DpiScaleY*.5)/dpi.DpiScaleY;
            dc.DrawText(text,new Point(inset+x,y));
        }
        var color=item.Color switch
        {
            "#FFBA81"=>Rigid, "#BD9CFF"=>Camera, "#EFC67F"=>Light, "#78E3C8"=>Script, "#93B6EF"=>Mesh, _=>Transform
        };
        Draw(item.Arrow,Symbols,10,Soft,0,16);
        Draw(item.Glyph,Symbols,13,color,16,23);
        Draw(item.Label,Body,12.5,IsSelected ? SelectedInk : Foreground,39,ActualWidth-inset-45);
    }
}
