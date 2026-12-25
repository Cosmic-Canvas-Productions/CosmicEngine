using System.Runtime.InteropServices;

namespace Cosmic.UI;

/// <summary>One layout per size change. A retained instance carries per-object
/// bindings separately from the shared, immutable component.</summary>
public sealed unsafe partial class GameSurface
{
    private readonly Region[] regions;
    private readonly Appearance[] values;
    private readonly bool[] overrides;
    private readonly Component component;
    private int textUnits;
    private Box root;
    private UiView view;
    private float textScale=1;
    public float ScrollOffset=>view.Offset;
    public float ScrollLimit=>Math.Max(0,view.Extent-root.Height);
    public float TextScale=>textScale;
    public UiInsets SafeArea=>view.Safe;
    public int LayoutPasses {get; private set;}
    public int TargetQueries {get; private set;}
    public long LayoutBytes=>LayoutPasses*(long)(sizeof(Box)+component.Count*(sizeof(Layout)+sizeof(Region)));
    public Region this[int index]=>ScrollLimit==0 ? regions[index] :
        regions[index] with {Clip=regions[index].Clip.Intersect(root)};
    public Appearance Style(int index)=>values[index];
    public string Locale {get; private set;}="";
    /// <summary>Replaces unbound labels. Explicit text and live bindings survive locale switches.</summary>
    public void Localize(string locale)
    {
        ArgumentNullException.ThrowIfNull(locale);
        ChangeText(locale,null);
        Locale=locale;
    }

    /// <summary>Restore the current translation for all elements with this binding.</summary>
    public void Unbind(string name)
    {
        ArgumentException.ThrowIfNullOrEmpty(name);
        ChangeText(Locale,name);
    }
    private void ChangeText(string locale,string? release)
    {
        bool Replace(int i)=>release==null ? !overrides[i] : values[i].Binding==release;
        int next=textUnits;
        for (int i=0;i<values.Length;i++)
            if (Replace(i)) next+=component.TranslatedText(i,locale).Length-values[i].Text.Length;
        if (next>GameUI.TextLimit) throw new InvalidDataException("Game UI exceeds its frame budget.");
        for (int i=0;i<values.Length;i++)
        {
            if (!Replace(i)) continue;
            values[i]=values[i] with {Text=component.TranslatedText(i,locale)};
            if (focused==i) caret=values[i].Text.Length;
            overrides[i]=false;
        }
        textUnits=next;
    }
    public GameSurface(Component source)
    {
        source.ValidateGame(source.Id(0));
        component=source;
        regions=new Region[source.Count];
        values=(Appearance[])source.Paint.Clone();
        overrides=new bool[source.Count];
        foreach (var value in values) textUnits+=value.Text.Length;
    }
    public bool Resize(float width=GameUI.Width,float height=GameUI.Height,float safe=0)=>
        Resize(width,height,new UiInsets(safe),component.Rule(0).MinHeight,textScale);

    /// <summary>Choose safe margins, a vertical content extent and an accessibility
    /// text scale. A root minHeight larger than the viewport also enables scrolling.</summary>
    public bool Resize(float width,float height,UiInsets safe,float contentHeight=0,float scale=1)
    {
        float extent=Math.Max(contentHeight,component.Rule(0).MinHeight);
        var next=new UiView(safe,extent,0);
        var visible=next.Visible(width,height);
        if (!(visible.Width>0 && visible.Height>0 && width<=32768 && height<=32768 && next.Valid &&
            contentHeight>=0 && scale>=1 && scale<=2))
            throw new ArgumentOutOfRangeException(nameof(width));
        var bounds=new Box(visible.X,visible.Y,visible.Width,visible.Height);
        textScale=scale;
        next=next with {Offset=Math.Min(view.Offset,Math.Max(0,extent-visible.Height))};
        if (bounds==root && next==view) return false;
        Arrange(bounds,next);
        return true;
    }
    private void Arrange(Box bounds,UiView next)
    {
        fixed (Region* target=regions)
        fixed (Layout* rules=component.Rules)
            if (Native.cosmic_ui_layout_v1(rules,regions.Length,
                next.Contents(new(bounds.X,bounds.Y,bounds.Width,bounds.Height)),target)==0)
                throw new InvalidDataException("Invalid placement tree.");
        root=bounds;
        view=next;
        ++LayoutPasses;
    }
    public bool ScrollTo(float offset)
    {
        if (!float.IsFinite(offset)) throw new ArgumentOutOfRangeException(nameof(offset));
        if (LayoutPasses==0) Resize();
        offset=Math.Clamp(offset,0,ScrollLimit);
        if (offset==ScrollOffset) return false;
        Arrange(root,view with {Offset=offset});
        return true;
    }
    private int Target(int direction,int current,float x,float y)
    {
        ++TargetQueries;
        fixed (Region* target=regions)
        fixed (Layout* rules=component.Rules)
            return Native.cosmic_ui_target_v1(rules,target,regions.Length,direction,current,x,y);
    }
    public int Hit(float x,float y)=>ScrollLimit==0 || root.Contains(x,y) ? Target(0,-1,x,y) : -1;
    public int Next(int current=-1,bool reverse=false)=>Target(reverse ? -1 : 1,current,0,0);
    public void Set(int index,Appearance paint)
    {
        paint.Check(component.Control(index));
        int next=textUnits+paint.Text.Length-values[index].Text.Length;
        if (next>GameUI.TextLimit) throw new InvalidDataException("Game UI exceeds its frame budget.");
        if (paint.Text!=values[index].Text) overrides[index]=true;
        if (focused==index && paint.Text!=values[index].Text) caret=paint.Text.Length;
        values[index]=paint;
        textUnits=next;
    }
    public void Bind(string name,string text)
    {
        ArgumentException.ThrowIfNullOrEmpty(name);
        ArgumentNullException.ThrowIfNull(text);
        int total=textUnits;
        for (int i=0;i<values.Length;i++)
        {
            if (values[i].Binding!=name) continue;
            (values[i] with {Text=text}).Check(component.Control(i));
            total+=text.Length-values[i].Text.Length;
        }
        if (total>GameUI.TextLimit) throw new InvalidDataException("Game UI exceeds its frame budget.");
        for (int i=0;i<values.Length;i++)
            if (values[i].Binding==name)
            {
                values[i]=values[i] with {Text=text};
                if (focused==i) caret=text.Length;
                overrides[i]=true;
            }
        textUnits=total;
    }
    public void Draw(GameUI ui)
    {
        if (LayoutPasses==0) Resize();
        ui.Frame.Layout(component.Plan,view);
        bool modal=InputMode==UiInputMode.Modal;
        for (int i=0;i<regions.Length;i++)
        {
            var r=this[i];
            var p=component.Sample(i,values[i],ui.GameTick);
            p=p with {Size=p.Size*textScale};
            var kind=component.Control(i);
            if (kind==Kind.Panel && (p.Fill&255)==0 || kind==Kind.Label && p.Text.Length==0) continue;
            // Reserve a clip even for a visible element. It may become
            // clipped or visible at a different aspect ratio after commit.
            var start=ui.Frame.Cursor;
            var area=new UiRect(r.Area.X,r.Area.Y,r.Area.Width,r.Area.Height);
            ui.Frame.Push(new(r.Clip.X,r.Clip.Y,r.Clip.Width,r.Clip.Height),modal);
            modal=false;
            switch (kind)
            {
                case Kind.Button:
                case Kind.TextInput:
                    bool field=kind==Kind.TextInput,selected=focused==i && HasMenuFocus;
                    string caption=p.Text;
                    if (field && selected && caption.Length<GameUI.LabelLimit && textUnits<GameUI.TextLimit)
                        caption=caption.Insert(caret,"│");
                    ui.Frame.Button(area with {Width=Math.Max(.001f,area.Width),Height=Math.Max(.001f,area.Height)},
                        p.Action,caption,p.Size,new(p.Ink),new(p.Fill),p.Radius,p.Font,
                        selected ? 2 : 0,new(p.Ink),component.Id(i),
                        field && selected ? UiInputMode.Modal :
                        field && InputMode==UiInputMode.Shared ? UiInputMode.Scoped : InputMode,field,p.RightToLeft,
                        selected && navigating && InputMode!=UiInputMode.Shared);
                    break;
                case Kind.Label:
                    if (p.Text.Length>0) ui.Label(area,p.Text,p.Size,new(p.Ink),p.Font,p.Align,p.Wrap,p.RightToLeft);
                    break;
                case Kind.Progress:
                    ui.Panel(area,new(p.Fill),p.Radius);
                    if (p.Value>0) ui.Panel(area with {Width=area.Width*p.Value},new(p.Ink),p.Radius);
                    break;
                default: ui.Panel(area,new(p.Fill),p.Radius); break;
            }
            ui.PopClip();
            ui.Frame.Place(i,start,kind==Kind.Progress ? p.Value : -1);
        }
    }
}
