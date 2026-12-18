using System.Runtime.InteropServices;

namespace Cosmic.UI;

/// <summary>One layout per size change. A retained instance carries per-object
/// bindings separately from the shared, immutable component.</summary>
public sealed unsafe class GameSurface
{
    private readonly Region[] regions;
    private readonly Appearance[] values;
    private readonly Component component;
    private int textUnits;
    private Box root;
    public int LayoutPasses {get; private set;}
    public int TargetQueries {get; private set;}
    public long LayoutBytes=>LayoutPasses*(long)(sizeof(Box)+component.Count*(sizeof(Layout)+sizeof(Region)));
    public Region this[int index]=>regions[index];
    public Appearance Style(int index)=>values[index];
    /// <summary>Restores authored text (or its translation) before per-instance binding.</summary>
    public void Localize(string locale)
    {
        ArgumentNullException.ThrowIfNull(locale);
        textUnits=0;
        for (int i=0;i<values.Length;i++)
        {
            values[i]=values[i] with {Text=component.TranslatedText(i,locale)};
            textUnits+=values[i].Text.Length;
        }
    }
    public GameSurface(Component source)
    {
        source.ValidateGame(source.Id(0));
        component=source;
        regions=new Region[source.Count];
        values=(Appearance[])source.Paint.Clone();
        foreach (var value in values) textUnits+=value.Text.Length;
    }
    public bool Resize(float width=GameUI.Width,float height=GameUI.Height,float safe=0)
    {
        if (!(width>2*safe && height>2*safe && safe>=0 && safe<360 && width<=32768 && height<=32768))
            throw new ArgumentOutOfRangeException(nameof(width));
        var bounds=new Box(0,0,width,height).Inset(safe);
        if (bounds==root) return false;
        fixed (Region* target=regions)
        fixed (Layout* rules=component.Rules)
            if (Native.cosmic_ui_layout_v1(rules,regions.Length,
                new(bounds.X,bounds.Y,bounds.Width,bounds.Height),target)==0)
                throw new InvalidDataException("Invalid placement tree.");
        root=bounds;
        ++LayoutPasses;
        return true;
    }
    private int Target(int direction,int current,float x,float y)
    {
        ++TargetQueries;
        fixed (Region* target=regions)
        fixed (Layout* rules=component.Rules)
            return Native.cosmic_ui_target_v1(rules,target,regions.Length,direction,current,x,y);
    }
    public int Hit(float x,float y)=>Target(0,-1,x,y);
    public int Next(int current=-1,bool reverse=false)=>Target(reverse ? -1 : 1,current,0,0);
    public void Set(int index,Appearance paint)
    {
        paint.Check(component.Control(index));
        int next=textUnits+paint.Text.Length-values[index].Text.Length;
        if (next>GameUI.TextLimit) throw new InvalidDataException("Game UI exceeds its frame budget.");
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
            if (values[i].Binding==name) values[i]=values[i] with {Text=text};
        textUnits=total;
    }
    public void Draw(GameUI ui)
    {
        if (LayoutPasses==0) Resize();
        ui.Frame.Layout(component.Plan,root.X);
        for (int i=0;i<regions.Length;i++)
        {
            var r=regions[i];
            var p=component.Sample(i,values[i],ui.GameTick);
            var kind=component.Control(i);
            if (kind==Kind.Panel && (p.Fill&255)==0 || kind==Kind.Label && p.Text.Length==0) continue;
            // Reserve a clip even for a visible element. It may become
            // clipped or visible at a different aspect ratio after commit.
            var start=ui.Frame.Cursor;
            var area=new UiRect(r.Area.X,r.Area.Y,r.Area.Width,r.Area.Height);
            ui.PushClip(new(r.Clip.X,r.Clip.Y,r.Clip.Width,r.Clip.Height));
            switch (kind)
            {
                case Kind.Button:
                    ui.Button(area with {Width=Math.Max(.001f,area.Width),Height=Math.Max(.001f,area.Height)},
                        p.Action,p.Text,p.Size,new(p.Ink),new(p.Fill),p.Radius,p.Font);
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
