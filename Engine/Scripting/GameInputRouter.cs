using System.Numerics;
using System.Text;

namespace Cosmic;

/// <summary>Stateful fixed-step mapping shared by Studio and Player. Supply hardware events in order,
/// call Advance once per simulated batch, and Cancel when focus is lost. No wall clock is sampled.</summary>
public sealed class GameInputRouter
{
    private const int Mouse=512,Pad=544,LeftTrigger=576,Sources=578,Left=GameActions.MaximumId+1;
    private readonly Slot[] slots=Enumerable.Range(0,TickInput.MaximumPlayers).Select(_=>new Slot()).ToArray();
    private readonly int[]?[] mapping=new int[Sources][];
    private readonly List<UiInteraction> interactions=[];
    private readonly StringBuilder text=new();
    private UiControl? captured;
    private bool pendingPress;
    private PointerSample pointer;
    private MenuCommands commands;
    private uint sequence;
    public GameActions Actions {get; private set;}
    public bool PointerCaptured=>captured.HasValue;
    public string? WaitingForBinding {get;private set;}
    private BindingResult? binding;

    private sealed class Slot
    {
        internal readonly bool[] Physical=new bool[Sources];
        internal readonly ushort[] Counts=new ushort[Left+4];
        internal readonly short[] Axes=new short[6];
        internal uint Device,Connection;
        private ButtonInput held,pressed,released,previous;

        internal void Change(int action,bool down)
        {
            ref ushort sources=ref Counts[action];
            if (down ? sources++!=0 : --sources!=0) return;
            if (action>=Left) return;
            held=held.WithHeld(action,down);
            if (down) pressed=pressed.WithHeld(action);
            else released=released.WithHeld(action);
        }
        internal void Tap(int action)
        {
            pressed=pressed.WithHeld(action);
            released=released.WithHeld(action);
        }
        internal void Abandon(int action)
        {
            if (--Counts[action]!=0 || action>=Left) return;
            held=held.WithHeld(action,false);
            if (!released.IsHeld(action)) pressed=pressed.WithHeld(action,false);
        }
        internal void Recount(int action,ushort count)
        {
            Counts[action]=count;
            if (action>=Left) return;
            held=held.WithHeld(action,count!=0);
            pressed=pressed.WithHeld(action,false);
            released=released.WithHeld(action,false);
        }
        internal void Clear()
        {
            Array.Clear(Physical);
            Array.Clear(Counts);
            Array.Clear(Axes);
            held=pressed=default;
            released=previous;
        }
        internal void DiscardPulses()=>pressed=released=default;
        internal LocalSample Sample(AnalogOptions analog)
        {
            static float Normalize(short v)=>v/(v<0 ? 32768f : 32767f);
            Vector2 Stick(int first)
            {
                var value=new Vector2(Normalize(Axes[first]),-Normalize(Axes[first+1]));
                float length=value.Length(),zone=analog.DeadZone;
                if (length<=zone) return default;
                float gain=(Math.Min(length,1)-zone)/((1-zone)*length);
                return Vector2.Clamp(value*gain,-Vector2.One,Vector2.One);
            }
            float Direction(int first,float axis)
            {
                bool negative=Counts[first]!=0,positive=Counts[first+1]!=0;
                return negative||positive ? (positive ? 1 : 0)-(negative ? 1 : 0) : analog.InjectLeftStick ? axis : 0;
            }
            var pad=new GamepadSample(Connection,Stick(0),Stick(2),
                Math.Max(0,Normalize(Axes[4])),Math.Max(0,Normalize(Axes[5])));
            var move=new Vector2(Direction(Left,pad.Left.X),Direction(Left+2,pad.Left.Y));
            var buttons=held with {Pulses=pressed.Held&released.Held,MorePulses=pressed.MoreHeld&released.MoreHeld};
            previous=held;
            pressed=released=default;
            return new(move,buttons,pad);
        }
    }

    public GameInputRouter(GameActions actions)
    {
        ArgumentNullException.ThrowIfNull(actions);
        Actions=actions;
        Map();
    }

    private void Map()
    {
        Array.Clear(mapping);
        void Register(ActionDefinition action,int id)
        {
            foreach (string control in action.Controls)
            {
                ushort code=GameActions.Source(control);
                mapping[code]=[..mapping[code] ?? [],id];
            }
        }
        foreach (var button in Actions.Buttons) Register(button,button.Id);
        for (int i=0;i<Actions.Movement.Count;i++) Register(Actions.Movement[i],Left+i);
    }

    internal bool Bound(int source)=>(uint)source<Sources && mapping[source]!=null;

    /// <summary>Resolve the changed action from the new map and current physical levels.
    /// Preserve unrelated holds, pending taps, analog channels and pointer capture.</summary>
    public void Rebind(string action,params string[] controls)
    {
        var next=Actions.Rebind(action,controls);
        int id=0;
        foreach (var button in next.Buttons)
            if (button.Name==action) id=button.Id;
        for (int i=0;i<next.Movement.Count;i++)
            if (next.Movement[i].Name==action) id=Left+i;
        foreach (var slot in slots)
        {
            ushort count=0;
            if (slot==slots[0] && captured is {Mode:UiInputMode.Shared} owner && owner.Action==id) ++count;
            foreach (string control in controls)
                if (slot.Physical[GameActions.Source(control)]) ++count;
            slot.Recount(id,count);
        }
        Actions=next;
        Map();
    }

    public void CaptureBinding(string action)
    {
        Actions.CheckName(action);
        WaitingForBinding=action;
    }

    private bool Capture(int source)
    {
        if (WaitingForBinding is not {} action) return false;
        // During interactive capture Escape cancels. An explicit mapping can bind it.
        string? control=source==41 ? null : GameActions.Control(source);
        if (control==null && source!=41) return false;
        WaitingForBinding=null;
        if (control!=null) Rebind(action,control);
        binding=new(action,control);
        return true;
    }

    private void Set(Slot slot,int source,bool down,bool menu=true)
    {
        if (slot.Physical[source]==down) return;
        if (down && menu && Capture(source)) return;
        slot.Physical[source]=down;
        if (mapping[source] is {} targets)
            foreach (int action in targets) slot.Change(action,down);
        if (!menu || !down || slot!=slots[0]) return;
        commands|=source switch
        {
            43=>slot.Physical[225] || slot.Physical[229] ? MenuCommands.Previous : MenuCommands.Next,
            40 or Pad=>MenuCommands.Accept,
            41 or Pad+1=>MenuCommands.Cancel,
            42=>MenuCommands.Backspace,
            76=>MenuCommands.Delete,
            74=>MenuCommands.Home,
            77=>MenuCommands.End,
            79 or Pad+14=>MenuCommands.Right,
            80 or Pad+13=>MenuCommands.Left,
            81 or Pad+12=>MenuCommands.Down,
            82 or Pad+11=>MenuCommands.Up,
            _=>MenuCommands.None
        };
    }

    /// <summary>Physical USB usage or Cosmic mouse code (512 through 516).</summary>
    public void Key(uint source,bool down)
    {
        if (source is >0 and <Mouse) Set(slots[0],(int)source,down);
        else if (source is >=Mouse and <=Mouse+4) MouseButton((int)source-Mouse+1,down);
    }
    public void Tap(int action)
    {
        Actions.Validate(action);
        slots[0].Tap(action);
    }
    public void Motion(Vector2 normalizedPosition,Vector2 logicalDelta)
    {
        pointer=new(normalizedPosition,pointer.Delta+logicalDelta,pointer.Wheel);
    }
    public void Wheel(Vector2 steps)=>pointer=pointer with {Wheel=pointer.Wheel+steps};
    public void Text(ReadOnlySpan<char> characters)
    {
        foreach (var rune in characters.EnumerateRunes())
        {
            if (text.Length+rune.Utf16SequenceLength>GameUI.LabelLimit) break;
            if (!Rune.IsControl(rune)) text.Append(rune.ToString());
        }
    }
    /// <summary>Buttons 1–5 are left, middle, right, X1, X2. The first primary press captures
    /// the addressed control until release, even when the pointer leaves its rectangle.</summary>
    public void MouseButton(int button,bool down,UiControl? hit=null)
    {
        if (button is <1 or >5) return;
        int source=Mouse+button-1;
        if (button==1 && captured is {} owner)
        {
            if (!down) Release(owner);
            return;
        }
        if (slots[0].Physical[source]==down) return;
        if (down && Capture(source)) return;
        if (button==1 && down && hit is {} target)
        {
            if (target.Mode==UiInputMode.Shared)
            {
                Actions.Validate(target.Action);
                slots[0].Change(target.Action,true);
            }
            captured=target;
            pendingPress=true;
            return;
        }
        Set(slots[0],source,down);
    }
    private void Release(UiControl owner)
    {
        if (owner.Mode==UiInputMode.Shared) slots[0].Change(owner.Action,false);
        if (interactions.Count<GameUI.CommandLimit) interactions.Add(owner.Interact(false,pendingPress,true));
        captured=null;
        pendingPress=false;
    }

    internal void ReleasePointer()
    {
        // A scene change invalidates this frame's targets. Previously sampled
        // holds release through the ordinary button diff. An unsampled press
        // must not become a synthetic tap in the next scene.
        var first=slots[0];
        if (captured is {Mode:UiInputMode.Shared} owner) first.Abandon(owner.Action);
        captured=null;
        pendingPress=false;
        interactions.Clear();
        pointer=default;
        for (int source=Mouse;source<=Mouse+4;++source)
        {
            if (!first.Physical[source]) continue;
            first.Physical[source]=false;
            if (mapping[source] is {} targets)
                foreach (int action in targets) first.Abandon(action);
        }
    }

    /// <summary>Return the player slot of a host connection, or -1 if disconnected.</summary>
    public int SlotOf(uint device)
    {
        if (device!=0)
            for (int i=0;i<slots.Length;i++) if (slots[i].Device==device) return i;
        return -1;
    }
    internal (int Player,uint Connection)[] Connections()
    {
        List<(int,uint)> result=[];
        for (int i=0;i<slots.Length;i++)
            if (slots[i].Device!=0) result.Add((i,slots[i].Connection));
        return result.ToArray();
    }
    public int Connect(uint device)
    {
        if (device==0) throw new ArgumentOutOfRangeException(nameof(device));
        int index=SlotOf(device);
        if (index>=0) return index;
        foreach (int candidate in Actions.GamepadOrder)
        {
            var slot=slots[candidate];
            if (slot.Device!=0) continue;
            slot.Device=device;
            slot.Connection=checked(++sequence);
            return candidate;
        }
        return -1;
    }
    private void Detach(Slot slot)
    {
        for (int source=Pad;source<Sources;++source) Set(slot,source,false);
        Array.Clear(slot.Axes);
        slot.Device=slot.Connection=0;
    }
    public void Disconnect(uint device)
    {
        int index=SlotOf(device);
        if (index>=0) Detach(slots[index]);
    }
    public void DisconnectAll()
    {
        foreach (var slot in slots) Detach(slot);
    }

    internal void RefreshGamepads(ReadOnlySpan<PhysicalEvent> snapshot)
    {
        // A complete snapshot contains only nonzero axes and down buttons.
        // Diff against the held sources to avoid inventing taps on recovery.
        foreach (var slot in slots)
        {
            if (slot.Device==0) continue;
            bool found=false;
            uint buttons=0,axes=0;
            foreach (ref readonly var item in snapshot)
            {
                if (item.Device!=slot.Device) continue;
                if (item.Kind==PhysicalKind.Connect) found=true;
                if (item.Kind==PhysicalKind.PadButton) buttons|=1u<<(int)item.Code;
                if (item.Kind==PhysicalKind.PadAxis) axes|=1u<<(int)item.Code;
            }
            if (!found) {Detach(slot);continue;}
            for (int i=0;i<32;++i) if ((buttons&(1u<<i))==0) Set(slot,Pad+i,false);
            for (int i=0;i<slot.Axes.Length;++i) if ((axes&(1u<<i))==0) PadAxis(slot.Device,i,0);
        }
        foreach (ref readonly var item in snapshot) item.Apply(this);
    }

    internal void AssignConnection(uint connection,int player)
    {
        foreach (var slot in slots)
            if (slot.Connection==connection) {Assign(slot.Device,player);return;}
    }

    /// <summary>Move a connected pad, swapping if necessary. Logical releases and presses are
    /// recomputed for the affected players. Keyboard and mouse stay with player zero.</summary>
    public void Assign(uint device,int player)
    {
        int old=SlotOf(device);
        if (old<0) throw new ArgumentException("Gamepad is not connected",nameof(device));
        if ((uint)player>=slots.Length) throw new ArgumentOutOfRangeException(nameof(player));
        if (old==player) return;
        var a=slots[old];var b=slots[player];
        for (int i=Pad;i<Sources;++i)
        {
            bool first=a.Physical[i];
            Set(a,i,b.Physical[i],false);
            Set(b,i,first,false);
        }
        for (int i=0;i<a.Axes.Length;i++) (a.Axes[i],b.Axes[i])=(b.Axes[i],a.Axes[i]);
        (a.Device,b.Device)=(b.Device,a.Device);
        (a.Connection,b.Connection)=(b.Connection,a.Connection);
    }
    public void PadButton(uint device,int button,bool down)
    {
        int index=SlotOf(device);
        if (index>=0 && button is >=0 and <32) Set(slots[index],Pad+button,down);
    }
    /// <summary>SDL ordering: left XY, right XY, left and right triggers. Digital trigger
    /// bindings use hysteresis independently of the continuous trigger values.</summary>
    public void PadAxis(uint device,int axis,short value)
    {
        int index=SlotOf(device);
        if (index<0 || axis is <0 or >5) return;
        var slot=slots[index];
        slot.Axes[axis]=value;
        if (axis>=4 && value is >=18022 or <=13107) Set(slot,LeftTrigger+axis-4,value>=18022);
    }

    /// <summary>Drop unsampled taps and transient data. Previously sampled holds release on the next step.</summary>
    public void Cancel()
    {
        if (WaitingForBinding is {} action) binding=new(action,null);
        WaitingForBinding=null;
        interactions.Clear();
        if (captured is {} owner && !pendingPress) interactions.Add(owner.Interact(false,false,true));
        captured=null;
        pendingPress=false;
        text.Clear();
        pointer=default;
        commands=0;
        foreach (var slot in slots) slot.Clear();
    }

    public TickInput Advance()
    {
        var first=slots[0].Sample(Actions.Analog);
        int last=slots.Length-1;
        while (last>0 && slots[last].Device==0) --last;
        LocalSample[]? others=last==0 ? null : new LocalSample[last];
        // Detached players still need their edge history drained before re-use.
        for (int i=1;i<slots.Length;++i)
        {
            var sample=slots[i].Sample(Actions.Analog);
            if (i<=last) others![i-1]=sample;
        }
        if (captured is {} hit && interactions.Count<GameUI.CommandLimit)
            interactions.Add(hit.Interact(true,pendingPress,false));
        pendingPress=false;
        var primary=new TickInput(first.Move,first.Buttons) {Gamepad=first.Gamepad,Pointer=pointer,
            Menu=commands,Text=text.Length!=0 ? text.ToString() : null,Binding=binding};
        binding=null;
        TickInput result=new(primary,others,interactions.Count==0 ? null : interactions.ToArray());
        interactions.Clear();
        text.Clear();
        pointer=pointer with {Delta=default,Wheel=default};
        commands=0;
        return result;
    }

    internal void DiscardPulses()
    {
        interactions.Clear();
        text.Clear();
        commands=0;
        pointer=pointer with {Delta=default,Wheel=default};
        foreach (var slot in slots) slot.DiscardPulses();
    }
}
