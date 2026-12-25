namespace Cosmic;

/// <summary>Compose a read-only view of the game at startup and after each fixed step.
/// Store game state in the script. Drawing never runs on the render thread.</summary>
public interface IGameUI
{
    void DrawUI(GameUI ui);
}

public enum UiAnchor : uint
{
    TopLeft,Top,TopRight,Left,Center,Right,BottomLeft,Bottom,BottomRight
}
public enum UiShape : uint { Panel,Arc,Label,Clip,EndClip,Counter }
public enum UiAlign : uint { Left,Center,Right }
public enum UiFont : uint { Regular,Medium,Bold,Mono }

/// <summary>Scoped controls deliver addressed UI input. Shared controls also drive
/// the player's game action. The frontmost Modal surface captures gameplay input.</summary>
public enum UiInputMode { Shared,Scoped,Modal }

/// <summary>Stable identity of a control on one script attachment in a committed frame.</summary>
public readonly record struct UiControl(ulong Owner,ulong Script,string Element,int Action,UiInputMode Mode)
{
    public bool OwnsKeyboard {get;init;}
    public UiInteraction Interact(bool down=false,bool pressed=true,bool released=true)
        =>new(Owner,Script,Element,Action,down,pressed,released);

    /// <summary>A single press and release for simulation, tools and replay.</summary>
    public TickInput Tap(TickInput sample=default)
    {
        if (Mode==UiInputMode.Shared) sample=sample with {Buttons=sample.Buttons.WithPulse(Action)};
        return sample.WithInteractions([..sample.Interactions,Interact()]);
    }
}

/// <summary>Offset from the chosen anchor. The same point on the child and
/// display coincides at zero offset. TopRight takes negative X to move left.</summary>
public readonly record struct UiRect(float X,float Y,float Width,float Height,UiAnchor Anchor=UiAnchor.TopLeft);

/// <summary>Display RGB with straight alpha. Pack bytes as 0xRRGGBBAA.</summary>
public readonly record struct UiColor(uint Rgba)
{
    public static UiColor White => new(0xffffffff);
    public static UiColor Black => new(0x000000ff);
    public static UiColor Rgb(uint rgb,byte opacity=255)
    {
        if (rgb>0xffffff) throw new ArgumentOutOfRangeException(nameof(rgb));
        return new((rgb<<8)|opacity);
    }
    public UiColor WithAlpha(byte opacity)=>new((Rgba&0xffffff00)|opacity);
}

/// <summary>Canvas coordinates use a 1280 by 720 reference area. The shorter
/// scale preserves aspect ratio. Anchors use the entire visible display.</summary>
public readonly ref struct GameUI
{
    public const float Width=1280,Height=720;
    public const int CommandLimit=2048,TextLimit=32768,LabelLimit=4096,ClipLimit=16,CounterLimit=64;
    public ulong GameTick { get; }
    public ulong ObjectId { get; }
    private readonly UiFrame frame;
    internal UiFrame Frame=>frame;

    internal GameUI(UiFrame frame,ulong tick,ulong id)
    {
        this.frame=frame;
        GameTick=tick;
        ObjectId=id;
    }

    public void Panel(UiRect area,UiColor fill,float radius=0,float stroke=0,
                      UiColor edge=default,UiColor? bottom=null) =>
        frame.Shape(area,UiShape.Panel,fill,bottom ?? fill,edge,radius,stroke,0);

    /// <summary>A clockwise arc starting at the top. Progress ranges from zero to one.</summary>
    public void Arc(UiRect area,float progress,float thickness,UiColor color,UiColor? bottom=null) =>
        frame.Shape(area,UiShape.Arc,color,bottom ?? color,default,0,thickness,progress);

    public void Label(UiRect area,scoped ReadOnlySpan<char> text,float size,UiColor ink,
                      UiFont font=UiFont.Regular,UiAlign align=UiAlign.Left,
                      bool wrap=false,bool rightToLeft=false) =>
        frame.Label(area,text,size,ink,font,align,wrap,rightToLeft);

    /// <summary>A changing number or timer. Fixed-pitch digits share a cached
    /// texture. Each character uses one slot of the frame command budget.</summary>
    public void Counter(UiRect area,scoped ReadOnlySpan<char> text,float size,UiColor ink,
                        UiAlign align=UiAlign.Right)=>frame.Counter(area,text,size,ink,align);

    public void Counter(UiRect area,long value,float size,UiColor ink,UiAlign align=UiAlign.Right)
    {
        Span<char> text=stackalloc char[20];
        // Invariant ASCII without initializing the runtime's negative number
        // formatting tables in a fixed update. Include long.MinValue exactly.
        ulong magnitude=value<0 ? unchecked(0UL-(ulong)value) : (ulong)value;
        int first=text.Length;
        do
        {
            text[--first]=(char)('0'+(int)(magnitude%10));
            magnitude/=10;
        } while (magnitude!=0);
        if (value<0) text[--first]='-';
        frame.Counter(area,text[first..],size,ink,align);
    }

    /// <summary>Show a named game action. Keyboard, controller and replay use
    /// the same action ID. Handle it in FixedUpdate with item.Buttons.Pressed.</summary>
    public void Button(UiRect area,int action,scoped ReadOnlySpan<char> caption,float size,
                       UiColor ink,UiColor fill,float radius=8,UiFont font=UiFont.Medium,
                       float stroke=0,UiColor edge=default)
    {
        frame.Button(area,action,caption,size,ink,fill,radius,font,stroke,edge);
    }

    /// <summary>Address one button by a stable element name. Read its press, hold and
    /// release in item.Input.Interactions, including when several buttons share an ID.</summary>
    public void Button(string element,UiRect area,int action,scoped ReadOnlySpan<char> caption,float size,
                       UiColor ink,UiColor fill,float radius=8,UiFont font=UiFont.Medium,
                       float stroke=0,UiColor edge=default,UiInputMode mode=UiInputMode.Scoped)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(element);
        frame.Button(area,action,caption,size,ink,fill,radius,font,stroke,edge,element,mode);
    }

    public void PushClip(UiRect area)=>frame.Push(area);
    public void PopClip()=>frame.Pop();
}

public readonly record struct UiSummary(ulong Tick,ulong Hash,int Commands,int TextUnits,int Buttons);

/// <summary>One command from a committed frame. Each button label carries its game action.</summary>
public readonly record struct UiElement(ulong ObjectId,ulong ScriptId,int Action,
    UiShape Shape,UiRect Area,UiColor Top,UiColor Bottom,UiColor Edge,float Radius,float Stroke,
    float Value,UiFont Font,UiAlign Align,bool Wrap,bool RightToLeft,string Text)
{
    public string Element {get;init;}="";
    public UiInputMode Mode {get;init;}
    public bool OwnsKeyboard {get;init;}
}
