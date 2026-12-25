using Cosmic.UI;
using Avalonia.Automation;
using Component=Cosmic.UI.Component;
using FlowLayout=Cosmic.UI.Layout;

namespace Cosmic.Studio;

// Avalonia owns sizing, controls, focus cues and input on desktop. The
// native game backend consumes the identical immutable component description.
internal sealed class ComponentPanel : Panel
{
    internal Component Component {get;}
    internal event Action<string,int>? Activate;
    private readonly Region[] regions;
    private readonly Appearance[] values;
    private readonly float safe;
    private Box root;
    internal int LayoutPasses {get; private set;}
    internal Region this[int index]=>regions[index];

    internal ComponentPanel(Component component,float safe=0)
    {
        Component=component;
        this.safe=safe;
        regions=new Region[component.Count];
        values=new Appearance[component.Count];
        ClipToBounds=true;
        UseLayoutRounding=false;
        for (int i=0;i<component.Count;i++)
        {
            values[i]=component.Style(i);
            Control control;
            switch (component.Control(i))
            {
                case Kind.Button: case Kind.AssetPicker:
                    var button=new Button {HorizontalContentAlignment=HorizontalAlignment.Center,
                        VerticalContentAlignment=VerticalAlignment.Center,BorderThickness=new(0),
                        Padding=new(0),MinWidth=0,MinHeight=0};
                    int index=i;
                    button.Click+=(_,_)=>Activate?.Invoke(component.Id(index),values[index].Action);
                    control=button;
                    break;
                case Kind.Progress: control=new Border{Child=new Border{HorizontalAlignment=HorizontalAlignment.Left}};break;
                case Kind.TextInput: control=new TextBox{AcceptsReturn=false,MaxLength=GameUI.LabelLimit,
                    MinHeight=0,MinWidth=0,Padding=new(4)};break;
                case Kind.Label: control=new TextBlock{VerticalAlignment=VerticalAlignment.Stretch,TextTrimming=TextTrimming.CharacterEllipsis};break;
                default: control=new Border();break;
            }
            control.UseLayoutRounding=false;
            control.HorizontalAlignment=HorizontalAlignment.Stretch;
            control.VerticalAlignment=VerticalAlignment.Stretch;
            control.IsHitTestVisible=(component.Rule(i).Flags&Placement.Focus)!=0;
            control.Focusable=control.IsHitTestVisible;
            control.TabIndex=i;
            AutomationProperties.SetAutomationId(control,component.Id(i));
            Children.Add(control);
            Apply(i);
        }
    }

    private static IBrush ColorBrush(uint rgba)=>new SolidColorBrush(Color.FromUInt32((rgba<<24)|(rgba>>8))).ToImmutable();
    private void Apply(int i)
    {
        var p=values[i];
        switch (Children[i])
        {
            case Button b:
                b.Content=p.Text;
                b.FontWeight=Weight(p.Font);
                b.FontFamily=TypefaceFor(p.Font);
                b.FontSize=p.Size;
                b.Background=ColorBrush(p.Fill);
                b.Foreground=ColorBrush(p.Ink);
                b.CornerRadius=new(p.Radius);
                break;
            case TextBox field:
                field.Text=p.Text;
                field.FontWeight=Weight(p.Font);
                field.FontFamily=TypefaceFor(p.Font);
                field.FontSize=p.Size;
                field.Background=ColorBrush(p.Fill);
                field.Foreground=ColorBrush(p.Ink);
                field.FlowDirection=p.RightToLeft ? FlowDirection.RightToLeft : FlowDirection.LeftToRight;
                break;
            case TextBlock t:
                t.Text=p.Text;
                t.FontSize=p.Size;
                t.FontWeight=Weight(p.Font);
                t.FontFamily=TypefaceFor(p.Font);
                t.Foreground=ColorBrush(p.Ink);
                t.TextWrapping=p.Wrap ? TextWrapping.Wrap : TextWrapping.NoWrap;
                t.FlowDirection=p.RightToLeft ? FlowDirection.RightToLeft : FlowDirection.LeftToRight;
                t.TextAlignment=p.Align switch {UiAlign.Right=>TextAlignment.Right,UiAlign.Center=>TextAlignment.Center,_=>TextAlignment.Left};
                break;
            case Border box:
                box.Background=ColorBrush(p.Fill);
                box.CornerRadius=new(p.Radius);
                if (box.Child is Border fill)
                {
                    fill.Background=ColorBrush(p.Ink);
                    fill.CornerRadius=box.CornerRadius;
                    fill.Width=regions[i].Area.Width*p.Value;
                }
                break;
        }
        static FontWeight Weight(UiFont font)=>font switch
        {UiFont.Medium=>FontWeight.Medium,UiFont.Bold=>FontWeight.Bold,_=>FontWeight.Normal};
        static FontFamily TypefaceFor(UiFont font)=>font==UiFont.Mono ? new("Consolas") : FontFamily.Default;
    }
    internal void Set(string id,Appearance style)
    {
        int i=Component.Index(id);
        if (style==values[i]) return;
        values[i]=style;
        Apply(i);
    }
    internal int Hit(float x,float y)
    {
        for (int i=regions.Length-1;i>=0;i--)
            if (Children[i].Focusable && regions[i].Visible.Contains(x,y)) return i;
        return -1;
    }
    internal int Next(int current=-1,bool reverse=false)
    {
        int n=regions.Length;
        int index=reverse && current<0 ? 0 : current;
        for (int i=0;i<n;i++)
        {
            index=(index+(reverse ? -1 : 1)+n)%n;
            if (Children[index].Focusable && regions[index].Visible is {Width:>0,Height:>0}) return index;
        }
        return -1;
    }
    protected override void OnKeyDown(KeyEventArgs e)
    {
        if (e.Key==Key.Tab && Children.IndexOf(e.Source as Control ?? this) is int index)
        {
            int target=Next(index,e.KeyModifiers.HasFlag(KeyModifiers.Shift));
            if (target>=0) e.Handled=Children[target].Focus(NavigationMethod.Tab);
        }
        if (!e.Handled) base.OnKeyDown(e);
    }
    protected override Size MeasureOverride(Size availableSize)
    {
        var size=new Size(double.IsFinite(availableSize.Width) ? availableSize.Width : GameUI.Width,
            double.IsFinite(availableSize.Height) ? availableSize.Height : GameUI.Height);
        LayoutFor(size);
        for (int i=0;i<regions.Length;i++)
        {
            var a=regions[i].Area;
            Children[i].Measure(new(a.Width,a.Height));
        }
        return size;
    }
    protected override Size ArrangeOverride(Size finalSize)
    {
        LayoutFor(finalSize);
        for (int i=0;i<regions.Length;i++)
        {
            var a=regions[i].Area;
            var control=Children[i];
            var v=regions[i].Visible;
            control.Clip=v==a ? null : new RectangleGeometry(new(v.X-a.X,v.Y-a.Y,v.Width,v.Height));
            control.IsTabStop=control.Focusable && v.Width>0 && v.Height>0;
            control.Arrange(new Rect(a.X,a.Y,a.Width,a.Height));
        }
        return finalSize;
    }
    private void LayoutFor(Size size)
    {
        var bounds=new Box(0,0,(float)size.Width,(float)size.Height).Inset(safe);
        if (root==bounds) return;
        ++LayoutPasses;
        root=bounds;
        regions[0]=new(bounds,bounds);
        ArrangeChildren(0);
        for (int i=0;i<regions.Length;i++)
            if (Children[i] is Border{Child:Border fill}) fill.Width=regions[i].Area.Width*values[i].Value;
    }

    private void ArrangeChildren(int parent)
    {
        FlowLayout item=Component.Rule(parent);
        int limit=Component.After(parent);
        var region=regions[parent];
        var area=region.Area.Inset(item.Padding);
        var clip=(item.Flags&Placement.Clip)!=0 ? region.Visible : region.Clip;
        bool row=item.Flow==Flow.Row;
        bool linear=row || item.Flow==Flow.Column;
        int count=0;
        float reserved=0,total=0;
        static float Width(FlowLayout n,Box a)=>Math.Clamp(n.Width>0 ? n.Width : n.WidthRatio>0 ? n.WidthRatio*a.Width : a.Width,n.MinWidth,n.MaxWidth);
        static float Height(FlowLayout n,Box a)=>Math.Clamp(n.Height>0 ? n.Height : n.HeightRatio>0 ? n.HeightRatio*a.Height : a.Height,n.MinHeight,n.MaxHeight);
        for (int i=parent+1;i<limit;i=Component.After(i))
        {
            var n=Component.Rule(i);
            if ((n.Flags&Placement.Overlay)!=0) continue;
            count++;
            if (!linear) continue;
            if (n.Grow>0) total+=n.Grow;
            else reserved+=row ? Width(n,area.Inset(n.Margin)) : Height(n,area.Inset(n.Margin));
            reserved+=2*n.Margin;
        }
        float unit=total>0 ? Math.Max(0,(row ? area.Width : area.Height)-reserved-item.Gap*Math.Max(0,count-1))/total : 0;
        int cols=item.Columns,rows=Math.Max(1,(count+cols-1)/cols);
        float cw=Math.Max(0,area.Width-item.Gap*(cols-1))/cols;
        float ch=Math.Max(0,area.Height-item.Gap*(rows-1))/rows;
        int number=0;
        float cursor=0;
        for (int i=parent+1;i<limit;i=Component.After(i))
        {
            var n=Component.Rule(i);
            var slot=area;
            bool flow=(n.Flags&Placement.Overlay)==0;
            if (flow && item.Flow==Flow.Grid)
            {
                slot=new(area.X+(number%cols)*(cw+item.Gap),area.Y+(number/cols)*(ch+item.Gap),cw,ch);
                ++number;
            }
            slot=slot.Inset(n.Margin);
            float w=Width(n,slot),h=Height(n,slot);
            if (flow && linear)
            {
                if (row)
                {
                    if (n.Grow>0) w=Math.Clamp(n.Grow*unit,n.MinWidth,n.MaxWidth);
                    slot=slot with {X=slot.X+cursor,Width=w};
                    cursor+=w+2*n.Margin+item.Gap;
                }
                else
                {
                    if (n.Grow>0) h=Math.Clamp(n.Grow*unit,n.MinHeight,n.MaxHeight);
                    slot=slot with {Y=slot.Y+cursor,Height=h};
                    cursor+=h+2*n.Margin+item.Gap;
                }
            }
            if (n.Aspect>0) {w=Math.Min(w,h*n.Aspect); h=w/n.Aspect;}
            regions[i]=new(new(slot.X+n.X+slot.Width*n.AnchorX-w*n.PivotX,
                slot.Y+n.Y+slot.Height*n.AnchorY-h*n.PivotY,w,h),clip);
            if (Component.After(i)>i+1) ArrangeChildren(i);
        }
    }
}
