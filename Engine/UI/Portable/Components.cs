using System.Runtime.InteropServices;
using System.Text;

namespace Cosmic.UI;

/// <summary>Portable v1. A panel decides how children flow. Overlay children
/// use the same anchored coordinates in any container. Values are logical units.</summary>
public enum Flow { Anchor, Row, Column, Grid }
public enum Kind { Panel, Label, Button, Progress, AssetPicker, TextInput }

[Flags]
public enum Placement { Default=0, Overlay=1, Clip=2, Focus=4 }

[StructLayout(LayoutKind.Sequential)]
public struct Layout()
{
    internal int End;
    public Flow Flow;
    public int Columns=1;
    public Placement Flags;
    public float X,Y,Width,Height,WidthRatio,HeightRatio,AnchorX,AnchorY,PivotX,PivotY;
    public float MinWidth,MinHeight,MaxWidth=32768,MaxHeight=32768,Padding,Margin,Gap,Grow,Aspect;

    internal readonly void Check()
    {
        static bool Unit(float value)=>value>=0 && value<=1;
        static bool Size(float value)=>value>=0 && value<=32768;
        if (Columns is <1 or >2048 || !Enum.IsDefined(Flow) || ((int)Flags & ~7)!=0 ||
            !(Math.Abs(X)<=32768 && Math.Abs(Y)<=32768) || !Size(Width) || !Size(Height) ||
            !Unit(WidthRatio) || !Unit(HeightRatio) || !Unit(AnchorX) || !Unit(AnchorY) ||
            !Unit(PivotX) || !Unit(PivotY) || !Size(MinWidth) || !Size(MinHeight) ||
            !Size(MaxWidth) || !Size(MaxHeight) || MinWidth>MaxWidth || MinHeight>MaxHeight ||
            !Size(Padding) || !Size(Margin) || !Size(Gap) || !Size(Grow) || !Size(Aspect) ||
            (Width>0 && WidthRatio>0) || (Height>0 && HeightRatio>0))
            throw new InvalidDataException("Invalid placement, limits or container settings.");
    }
}

public readonly record struct Appearance(string Text="",uint Fill=0,uint Ink=0xffffffff,
    float Size=18,float Radius=0,float Value=0,int Action=0,string Binding="")
{
    public UiFont Font {get;init;}
    public UiAlign Align {get;init;}
    public bool Wrap {get;init;}
    public bool RightToLeft {get;init;}
    /// <summary>Optional action name to match, in addition to the numeric button ID.</summary>
    public string Shortcut {get;init;}="";
    public Appearance() : this("") { }
    internal void Check(Kind kind)
    {
        if (Text==null || Text.Length>GameUI.LabelLimit || Text.Contains('\0') || Binding==null ||
            Binding.Length>256 || !(Size>=1 && Size<=256 && Radius>=0 && Radius<=32768 && Value>=0 && Value<=1) ||
            !Enum.IsDefined(Font) || !Enum.IsDefined(Align) ||
            Action is <0 or >GameActions.MaximumId || (kind==Kind.Button && (Action==0 || string.IsNullOrWhiteSpace(Text) || (Ink&255)==0)))
            throw new InvalidDataException("Invalid text, paint, binding or button action.");
        if (kind!=Kind.Button && Action!=0 || kind!=Kind.Label && (Wrap || Align!=UiAlign.Left) ||
            kind is not (Kind.Label or Kind.TextInput) && RightToLeft)
            throw new InvalidDataException("Use actions on buttons, alignment and wrap on labels, and RTL on labels or fields.");
        if (Shortcut==null || Shortcut.Length>0 && (kind!=Kind.Button || Shortcut.Length>48 ||
            !char.IsAsciiLetter(Shortcut[0]) || !Shortcut.All(c=>char.IsAsciiLetterOrDigit(c) || c=='_')))
            throw new InvalidDataException("Use a declared action name as a button shortcut.");
        if (kind==Kind.TextInput && ((Ink&255)==0 || Text.Any(char.IsControl)))
            throw new InvalidDataException("Text fields require visible ink and single-line text.");
        for (int i=0;i<Text.Length;i++)
        {
            if (char.IsControl(Text[i]) && Text[i] is not ('\t' or '\r' or '\n'))
                throw new InvalidDataException("Invalid control character in UI text.");
            if (!char.IsSurrogate(Text[i])) continue;
            if (!char.IsSurrogatePair(Text,i)) throw new InvalidDataException("Invalid Unicode text.");
            ++i;
        }
    }
}

public sealed record Element(string Id,Kind Kind,Layout Layout,Appearance Style,params Element[] Children);

[StructLayout(LayoutKind.Sequential)]
public readonly record struct Box(float X,float Y,float Width,float Height)
{
    public float Right=>X+Width;
    public float Bottom=>Y+Height;
    public bool Contains(float x,float y)=>x>=X && x<Right && y>=Y && y<Bottom;
    public Box Intersect(Box b)
    {
        var x=Math.Max(X,b.X);
        var y=Math.Max(Y,b.Y);
        return new(x,y,Math.Max(0,Math.Min(Right,b.Right)-x),Math.Max(0,Math.Min(Bottom,b.Bottom)-y));
    }
    public Box Inset(float v)=>new(X+v,Y+v,Math.Max(0,Width-2*v),Math.Max(0,Height-2*v));
}

[StructLayout(LayoutKind.Sequential)]
public readonly record struct Region(Box Area, Box Clip)
{
    public Box Visible=>Area.Intersect(Clip);
}

public sealed partial class Component
{
    private readonly Dictionary<string,int> ids=new(StringComparer.Ordinal);
    private readonly string[] names;
    private readonly Kind[] kinds;
    internal readonly Layout[] Rules;
    internal readonly UiPlan Plan;
    internal readonly Appearance[] Paint;
    public int Count=>Rules.Length;
    public string Id(int index)=>names[index];
    public int Index(string id)=>ids[id];
    public bool TryIndex(string id,out int index)=>ids.TryGetValue(id,out index);
    public Kind Control(int index)=>kinds[index];
    public Layout Rule(int index)=>Rules[index];
    public int After(int index)=>Rules[index].End;
    public Appearance Style(int index)=>Paint[index];

    public Component(Element root) : this(root,[],[]) { }
    public Component(Element root,IEnumerable<Translation> translations,IEnumerable<Transition> transitions)
    {
        var controls=new List<Element>();
        var rules=new List<Layout>();
        void Visit(Element element,int level)
        {
            if (level>32 || controls.Count>=2048) throw new InvalidDataException("Component exceeds the tree limit.");
            int index=controls.Count;
            if (string.IsNullOrWhiteSpace(element.Id) || element.Id.Length>256 ||
                !element.Id.All(c=>char.IsAsciiLetterOrDigit(c) || c is '.' or '-' or '_') ||
                !ids.TryAdd(element.Id,index)) throw new InvalidDataException($"Invalid or duplicate ID '{element.Id}'.");
            try
            {
                if (!Enum.IsDefined(element.Kind)) throw new InvalidDataException("Unknown control.");
                element.Layout.Check();
                element.Style.Check(element.Kind);
            }
            catch (InvalidDataException e) { throw new InvalidDataException(element.Id+" · "+e.Message,e); }
            var item=element.Layout;
            controls.Add(element);
            rules.Add(item);
            foreach (var child in element.Children) Visit(child,level+1);
            item.End=controls.Count;
            if (element.Kind is Kind.Button or Kind.AssetPicker or Kind.TextInput) item.Flags|=Placement.Focus;
            rules[index]=item;
        }
        Visit(root,1);
        Rules=rules.ToArray();
        Plan=new(MemoryMarshal.AsBytes(Rules.AsSpan()));
        Paint=controls.Select(x=>x.Style).ToArray();
        names=controls.Select(x=>x.Id).ToArray();
        kinds=controls.Select(x=>x.Kind).ToArray();
        Attach(translations,transitions);
    }

    public void ValidateGame(string source)
    {
        int commands=0,letters=0;
        var path=new List<int>();
        for (int i=0;i<Count;i++)
        {
            while (path.Count>0 && Rules[path[^1]].End<=i) path.RemoveAt(path.Count-1);
            path.Add(i);
            commands+=2+(kinds[i] is Kind.Progress or Kind.Button or Kind.TextInput ? 2 : 1);
            letters+=Longest[i];
            if (kinds[i]==Kind.AssetPicker || commands>GameUI.CommandLimit || letters>GameUI.TextLimit)
                throw new InvalidDataException(source+" · "+string.Join(" → ",path.Select(Id))+" · "+
                    (kinds[i]==Kind.AssetPicker ? "AssetPicker requires Studio." : "Game UI frame capacity exceeded."));
        }
    }

    // Cooked data has no references to authoring files, templates or editor
    // assemblies. Versioned, fixed-width layout records, bounded UTF-8 strings.
    private const int Version=0x03495543;
    public byte[] Cook(string source)
    {
        ValidateGame(source);
        using var buffer=new MemoryStream();
        using var writer=new BinaryWriter(buffer,Encoding.UTF8,true);
        writer.Write(Version);
        writer.Write(Count);
        for (int i=0;i<Count;i++)
        {
            writer.Write(names[i]);
            writer.Write((byte)kinds[i]);
            writer.Write(MemoryMarshal.AsBytes(Rules.AsSpan(i,1)));
            var p=Paint[i];
            writer.Write(p.Text); writer.Write(p.Fill); writer.Write(p.Ink);
            writer.Write(p.Size); writer.Write(p.Radius); writer.Write(p.Value);
            writer.Write(p.Action); writer.Write(p.Binding);
            writer.Write((byte)p.Font); writer.Write((byte)p.Align);
            writer.Write(p.Wrap); writer.Write(p.RightToLeft);
            writer.Write(p.Shortcut);
        }
        WriteEffects(writer);
        if (buffer.Length>4*1024*1024) throw new InvalidDataException(source+" · Cooked UI exceeds 4 MiB.");
        return buffer.ToArray();
    }
    public static Component Load(byte[] cooked)
    {
        if (cooked.Length>4*1024*1024) throw new InvalidDataException("Oversized component.");
        using var stream=new MemoryStream(cooked,false);
        using var input=new BinaryReader(stream,new UTF8Encoding(false,true));
        int version=input.ReadInt32();
        if (version is not (Version or 0x02495543 or 0x01495543)) throw new InvalidDataException("Unknown component version.");
        int count=input.ReadInt32();
        if (count is <1 or >2048) throw new InvalidDataException("Invalid control count.");
        int index=0;
        Element Read(int level,int limit)
        {
            string id=input.ReadString();
            var kind=(Kind)input.ReadByte();
            var rule=new Layout();
            stream.ReadExactly(MemoryMarshal.AsBytes(MemoryMarshal.CreateSpan(ref rule,1)));
            if (level>32 || rule.End<=index || rule.End>limit) throw new InvalidDataException("Invalid tree.");
            var style=new Appearance(input.ReadString(),input.ReadUInt32(),input.ReadUInt32(),
                input.ReadSingle(),input.ReadSingle(),input.ReadSingle(),input.ReadInt32(),input.ReadString());
            if (version>=0x02495543)
                style=style with {Font=(UiFont)input.ReadByte(),Align=(UiAlign)input.ReadByte(),
                    Wrap=input.ReadBoolean(),RightToLeft=input.ReadBoolean()};
            else if (kind==Kind.Button) style=style with {Font=UiFont.Medium};
            if (version==Version) style=style with {Shortcut=input.ReadString()};
            ++index;
            List<Element> children=[];
            while (index<rule.End) children.Add(Read(level+1,rule.End));
            return new(id,kind,rule,style,children.ToArray());
        }
        var root=Read(1,count);
        var component=version>=0x02495543 ? ReadEffects(root,input) : new Component(root);
        if (index!=count || stream.Position!=stream.Length) throw new InvalidDataException("Unexpected trailing data.");
        component.ValidateGame("Cooked UI");
        return component;
    }
}
