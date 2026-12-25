using System.Runtime.InteropServices;

namespace Cosmic;

// Mirror cosmic::ui::Command exactly, including padding-free 32-bit color
// and enum fields. Ownership and game actions stay on the simulation side.
[StructLayout(LayoutKind.Sequential)]
internal struct UiCommand
{
    internal float X,Y,Width,Height;
    internal UiShape Kind;
    internal UiAnchor Anchor;
    internal uint Top,Bottom,Edge;
    internal float Radius,Stroke,Value;
    internal uint First,Count,Flags;
    internal UiAlign Align;

    internal UiCommand(UiRect r,UiShape kind)
    {
        if (!(r.X>=-32768 && r.X<=32768 && r.Y>=-32768 && r.Y<=32768 &&
              r.Width>=0 && r.Width<=32768 && r.Height>=0 && r.Height<=32768) ||
              r.Anchor>UiAnchor.BottomRight)
            throw new ArgumentException("Invalid UI rectangle or anchor");
        X=r.X; Y=r.Y; Width=r.Width; Height=r.Height; Anchor=r.Anchor; Kind=kind;
    }
}

// A compact snapshot of interactive regions. The editor displays a frame
// asynchronously, so a pointer always uses its matching regions.
internal readonly record struct UiTarget(UiRect Area,int Action,UiControl Control=default)
{
    internal const int Push=-1,Pop=-2;

    private bool Contains(float x,float y,float width,float height,float scale)
    {
        uint point=(uint)Area.Anchor;
        float w=Area.Width*scale,h=Area.Height*scale;
        float left=(width-w)*((point%3)*.5f)+Area.X*scale,top=(height-h)*((point/3)*.5f)+Area.Y*scale;
        return x>=left && x<left+w && y>=top && y<top+h;
    }

    internal static UiControl Focus(ReadOnlySpan<UiTarget> targets)
    {
        UiControl top=default;
        for (int i=targets.Length-1;i>=0;--i)
        {
            var control=targets[i].Control;
            if (control.Mode==UiInputMode.Modal) return control;
            if (targets[i].Action<0) continue;
            if (top.Owner==0 || !top.OwnsKeyboard && control.OwnsKeyboard) top=control;
        }
        return top;
    }

    internal static int Hit(ReadOnlySpan<UiTarget> targets,int width,int height,float x,float y)
        =>Find(targets,width,height,x,y)?.Action ?? 0;

    internal static UiControl? Find(ReadOnlySpan<UiTarget> targets,int width,int height,float x,float y)
    {
        if (width is <1 or >32768 || height is <1 or >32768 || !float.IsFinite(x) || !float.IsFinite(y))
            throw new ArgumentException("Invalid UI viewport or pointer");
        if (targets.IsEmpty || x<0 || y<0 || x>=width || y>=height) return null;
        float scale=Math.Min(width/GameUI.Width,height/GameUI.Height);
        // Rectangular touch targets. Only buttons capture. Painter order
        // wins and a point outside a clip skips its entire subtree.
        int skip=0;
        var top=Focus(targets);
        UiControl? hit=null;
        foreach (ref readonly var item in targets)
        {
            if (item.Action==Push)
            {
                if (skip!=0 || !item.Contains(x,y,width,height,scale)) ++skip;
            }
            else if (item.Action==Pop)
            {
                if (skip!=0) --skip;
            }
            else if (skip==0 && (top.Mode!=UiInputMode.Modal ||
                top.Owner==item.Control.Owner && top.Script==item.Control.Script) &&
                item.Contains(x,y,width,height,scale)) hit=item.Control with {Action=item.Action};
        }
        return hit;
    }
}

internal readonly record struct UiSource(ulong Owner,ulong Script,int Action,string Element="",UiInputMode Mode=default,
    bool OwnsKeyboard=false);

// One of two frames reserved at startup. No references to script code,
// borrowed characters, or caller-owned command data survive a callback.
internal sealed partial class UiFrame(GameActions actions)
{
    private readonly UiCommand[] commands=new UiCommand[GameUI.CommandLimit];
    private readonly UiSource[] sources=new UiSource[GameUI.CommandLimit];
    private readonly char[] text=new char[GameUI.TextLimit];
    private readonly UiTarget[] targets=new UiTarget[GameUI.CommandLimit];
    private int cost,count,units,buttons,depth,regions;
    private bool modal;
    internal ReadOnlySpan<UiTarget> Targets=>targets.AsSpan(0,buttons==0 && !modal ? 0 : regions);
    private ulong owner,script;
    private UiSummary? summary;
    internal ulong Tick { get; private set; }
    internal ReadOnlySpan<UiCommand> Commands=>commands.AsSpan(0,count);
    internal ReadOnlySpan<char> Text=>text.AsSpan(0,units);

    internal void Begin(ulong tick)
    {
        reflow?.Reset();
        Tick=tick;
        cost=count=units=buttons=depth=regions=0;
        modal=false;
        summary=null;
    }

    internal void Select(ulong objectId,ulong scriptId)
    {
        owner=objectId;
        script=scriptId;
    }

    internal void Finish()
    {
        if (depth!=0) throw new InvalidOperationException("The UI script left a clip open");
    }

    private void Append(in UiCommand command,int action=0)
    {
        int charge=command.Kind==UiShape.Counter ? (int)command.Count : 1;
        if (charge>commands.Length-cost) throw new InvalidOperationException("UI command capacity exceeded");
        cost+=charge;
        commands[count]=command;
        sources[count++]=new(owner,script,action);
    }

    internal void Push(UiRect area,bool capture=false)
    {
        if (depth==GameUI.ClipLimit) throw new InvalidOperationException("UI clip nesting limit exceeded");
        Append(new UiCommand(area,UiShape.Clip));
        // A message or a loading screen may be modal without a button.
        // Keep ownership on its existing clip, without adding a fake hit.
        if (capture)
        {
            modal=true;
            sources[count-1]=new(owner,script,0,"",UiInputMode.Modal);
            targets[regions++]=new(area,UiTarget.Push,new(owner,script,"",0,UiInputMode.Modal));
        }
        else targets[regions++]=new(area,UiTarget.Push);
        ++depth;
    }

    internal void Pop()
    {
        if (depth==0) throw new InvalidOperationException("No active UI clip");
        Append(new UiCommand(default,UiShape.EndClip));
        targets[regions++]=new(default,UiTarget.Pop);
        --depth;
    }

    internal void Shape(UiRect area,UiShape kind,UiColor fill,UiColor bottom,
                        UiColor edge,float radius,float stroke,float value)
    {
        if (!(radius>=0 && radius<=32768 && stroke>=0 && stroke<=32768) ||
            (kind==UiShape.Arc && !(stroke>0 && value>=0 && value<=1)))
            throw new ArgumentException("Invalid UI shape");
        Append(new UiCommand(area,kind) {
            Top=fill.Rgba,Bottom=bottom.Rgba,Edge=edge.Rgba,Radius=radius,Stroke=stroke,Value=value
        });
    }

    private UiCommand MakeLabel(UiRect area,ReadOnlySpan<char> value,float size,UiColor ink,
                                UiFont font,UiAlign align,bool wrap,bool rtl)
    {
        if (!(size>=1 && size<=512) || font>UiFont.Mono || align>UiAlign.Right ||
            value.Length>GameUI.LabelLimit) throw new ArgumentException("Invalid UI text style or length");
        if (value.Length>text.Length-units) throw new InvalidOperationException("UI text capacity exceeded");
        for (int i=0;i<value.Length;++i)
        {
            char c=value[i];
            if (char.IsHighSurrogate(c))
            {
                if (++i==value.Length || !char.IsLowSurrogate(value[i]))
                    throw new ArgumentException("Incomplete UI surrogate pair");
            }
            else if (char.IsLowSurrogate(c) || (char.IsControl(c) && c is not ('\t' or '\r' or '\n')))
                throw new ArgumentException("Invalid UI text");
        }
        return new(area,UiShape.Label) {
            Top=ink.Rgba,Bottom=ink.Rgba,Value=size,First=(uint)units,Count=(uint)value.Length,
            Flags=(uint)font | (wrap ? 4u : 0u) | (rtl ? 8u : 0u),Align=align
        };
    }

    private void Write(in UiCommand cmd,ReadOnlySpan<char> value,int action)
    {
        Append(cmd,action);
        value.CopyTo(text.AsSpan(units));
        units+=value.Length;
    }

    internal void Label(UiRect area,ReadOnlySpan<char> value,float size,UiColor ink,
                        UiFont font,UiAlign align,bool wrap,bool rtl)
    {
        Write(MakeLabel(area,value,size,ink,font,align,wrap,rtl),value,0);
    }

    internal void Counter(UiRect area,ReadOnlySpan<char> value,float size,UiColor ink,UiAlign align)
    {
        if (value.Length is 0 or >GameUI.CounterLimit)
            throw new ArgumentException("Expected 1 to 64 counter characters");
        foreach (var c in value) if (!"0123456789-+.,:/%° ".Contains(c))
            throw new ArgumentException("Invalid counter character");
        var cmd=MakeLabel(area,value,size,ink,UiFont.Mono,align,false,false);
        cmd.Kind=UiShape.Counter;
        Write(cmd,value,0);
    }

    internal void Button(UiRect area,int action,ReadOnlySpan<char> caption,float size,UiColor ink,
                         UiColor fill,float radius,UiFont font,float stroke,UiColor edge,
                         string element="",UiInputMode mode=UiInputMode.Shared,bool field=false,bool rtl=false,
                         bool ownsKeyboard=false)
    {
        if (area.Width<=0 || area.Height<=0 || (ink.Rgba&255)==0 || !field && caption.IsWhiteSpace())
            throw new ArgumentException("A button requires nonzero area and a visible caption");
        if (!field) actions.Validate(action);
        if (!Enum.IsDefined(mode) || !GameActions.ValidText(element,1024))
            throw new ArgumentException("Invalid control identity or input mode");
        // Validate both commands before either becomes visible, even if a
        // script catches an exception and continues composing the same frame.
        if (commands.Length-cost<2) throw new InvalidOperationException("UI button exceeds command capacity");
        var align=field ? (rtl ? UiAlign.Right : UiAlign.Left) : UiAlign.Center;
        var label=MakeLabel(area,caption,size,ink,font,align,false,rtl);
        Shape(area,UiShape.Panel,fill,fill,edge,radius,stroke,0);
        Write(label,caption,action);
        sources[count-1]=new(owner,script,action,element,mode,ownsKeyboard);
        targets[regions++]=new(area,action,new UiControl(owner,script,element,action,mode){OwnsKeyboard=ownsKeyboard});
        ++buttons;
    }

    internal UiSummary Describe()
    {
        if (summary.HasValue) return summary.Value;
        // Hash on demand. A renderer copying a frame pays no hashing cost.
        ulong hash=14695981039346656037;
        static ulong Mix(ulong value,ulong word)=>unchecked((value^word)*1099511628211);
        hash=Mix(hash,(uint)count);
        foreach (var word in MemoryMarshal.Cast<UiCommand,uint>(Commands)) hash=Mix(hash,word);
        for (int i=0;i<count;++i)
        {
            ref readonly var source=ref sources[i];
            hash=Mix(hash,source.Owner);
            hash=Mix(hash,source.Script);
            hash=Mix(hash,(uint)source.Action);
            if (source.Element.Length!=0 || source.Mode!=UiInputMode.Shared)
            {
                hash=Mix(hash,(uint)source.Mode|(source.OwnsKeyboard ? 0x100u : 0));
                hash=Mix(hash,(uint)source.Element.Length);
                foreach (char c in source.Element) hash=Mix(hash,c);
            }
        }
        foreach (var c in Text) hash=Mix(hash,c);
        var result=new UiSummary(Tick,hash,count,units,buttons);
        summary=result;
        return result;
    }

    internal int Read(int offset,Span<UiElement> destination,int width=0,int height=0)
    {
        if ((uint)offset>(uint)count) throw new ArgumentOutOfRangeException(nameof(offset));
        var rendered=width==0 && height==0 ? Commands : Present(width,height).Commands;
        int length=Math.Min(count-offset,destination.Length);
        for (int i=0;i<length;++i)
        {
            ref readonly var cmd=ref rendered[offset+i];
            ref readonly var source=ref sources[offset+i];
            destination[i]=new(source.Owner,source.Script,source.Action,cmd.Kind,
                new(cmd.X,cmd.Y,cmd.Width,cmd.Height,cmd.Anchor),new(cmd.Top),new(cmd.Bottom),
                new(cmd.Edge),cmd.Radius,cmd.Stroke,cmd.Value,(UiFont)(cmd.Flags&3),cmd.Align,
                (cmd.Flags&4)!=0,(cmd.Flags&8)!=0,new string(text,(int)cmd.First,(int)cmd.Count))
                {Element=source.Element,Mode=source.Mode,OwnsKeyboard=source.OwnsKeyboard};
        }
        return length;
    }

    internal int Hit(int width,int height,float x,float y)=>UiTarget.Hit(Present(width,height).Targets,width,height,x,y);
}
