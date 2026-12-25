using System.Numerics;
using System.Runtime.InteropServices;

namespace Cosmic;

// Preserve the original wire layouts for old hosts and compact replays.
// Additional action banks and local players are owned by the managed driver.
[StructLayout(LayoutKind.Sequential)]
internal readonly record struct CompactTick(Vector2 Move,ulong Held,ulong Pulses)
{
    internal TickInput Expand()=>new(Move,new(Held,Pulses));
}
[StructLayout(LayoutKind.Sequential)]
internal readonly record struct CompactButtons(ulong Held,ulong Pressed,ulong Released);

internal readonly record struct ExtraActions(ulong B,ulong C,ulong D)
{
    internal static ExtraActions Mask(int id)
    {
        if (id is <=64 or >GameActions.MaximumId) throw new ArgumentOutOfRangeException(nameof(id));
        ulong bit=1UL<<((id-1)&63);
        return id<=128 ? new(bit,0,0) : id<=192 ? new(0,bit,0) : new(0,0,bit);
    }
    public static ExtraActions operator |(ExtraActions x,ExtraActions y)=>new(x.B|y.B,x.C|y.C,x.D|y.D);
    public static ExtraActions operator &(ExtraActions x,ExtraActions y)=>new(x.B&y.B,x.C&y.C,x.D&y.D);
    public static ExtraActions operator ~(ExtraActions x)=>new(~x.B,~x.C,~x.D);
}

/// <summary>Normalized stick axes, upward positive, with independent analog triggers.
/// The connection number belongs to this play session, not to an OS handle.</summary>
public readonly record struct GamepadSample(uint Connection,Vector2 Left,Vector2 Right,float LeftTrigger,float RightTrigger)
{
    public bool Connected=>Connection!=0;
}

/// <summary>Position normalized to the whole Game image. Delta is in logical 1,280 × 720
/// units at the current aspect ratio. Wheel movement is reported in scroll steps.</summary>
public readonly record struct PointerSample(Vector2 Position,Vector2 Delta,Vector2 Wheel,bool Present=true);

/// <summary>One local player. The keyboard and pointer belong to player zero by default.</summary>
public readonly record struct LocalSample(Vector2 Move,ButtonInput Buttons,GamepadSample Gamepad=default);

public readonly record struct LocalInput(Vector2 Move,ButtonState Buttons,GamepadSample Gamepad);

[Flags]
public enum MenuCommands : ushort
{
    None=0,Next=1,Previous=2,Accept=4,Cancel=8,Backspace=16,Delete=32,
    Left=64,Right=128,Up=256,Down=512,Home=1024,End=2048
}

/// <summary>A pointer interaction is addressed to one attachment and one control.
/// A short tap can have both edges on its first and only simulation tick.</summary>
public readonly record struct UiInteraction(ulong Owner,ulong Script,string Element,int Action,bool Down,bool Pressed,bool Released);

/// <summary>Complete fixed-tick input. The first two fields also work with the compact API.</summary>
public readonly record struct TickInput(Vector2 Move,ButtonInput Buttons)
{
    public const int MaximumPlayers=8;
    private readonly LocalSample[]? others;
    private readonly UiInteraction[]? interactions;
    public GamepadSample Gamepad {get; init;}
    public PointerSample Pointer {get; init;}
    public string? Text {get; init;}
    public MenuCommands Menu {get; init;}
    public BindingResult? Binding {get; init;}
    public int PlayerCount=>1+(others?.Length ?? 0);
    public ReadOnlySpan<UiInteraction> Interactions=>interactions;
    public bool Equals(TickInput other)=>Move.Equals(other.Move) && Buttons==other.Buttons &&
        Gamepad==other.Gamepad && Pointer==other.Pointer && (Text ?? "")==(other.Text ?? "") &&
        Menu==other.Menu && Binding==other.Binding && others.AsSpan().SequenceEqual(other.others) &&
        Interactions.SequenceEqual(other.Interactions);
    public override int GetHashCode()
    {
        var hash=new HashCode();
        hash.Add(Move);hash.Add(Buttons);hash.Add(Gamepad);hash.Add(Pointer);
        hash.Add(Text ?? "");hash.Add(Menu);hash.Add(Binding);hash.Add(PlayerCount);
        foreach (var sample in others.AsSpan()) hash.Add(sample);
        foreach (var control in Interactions) hash.Add(control);
        return hash.ToHashCode();
    }
    public LocalSample Player(int slot)=>slot switch
    {
        0=>new(Move,Buttons,Gamepad),
        >0 and <MaximumPlayers=>slot<PlayerCount ? others![slot-1] : default,
        _=>throw new ArgumentOutOfRangeException(nameof(slot))
    };

    public TickInput WithPlayers(ReadOnlySpan<LocalSample> additional)
    {
        if (additional.Length>=MaximumPlayers) throw new ArgumentOutOfRangeException(nameof(additional));
        return new(this,additional.IsEmpty ? null : additional.ToArray(),interactions);
    }
    public TickInput WithInteractions(ReadOnlySpan<UiInteraction> events)
    {
        if (events.Length>GameUI.CommandLimit) throw new ArgumentOutOfRangeException(nameof(events));
        return new(this,others,events.IsEmpty ? null : events.ToArray());
    }
    internal TickInput(TickInput source,LocalSample[]? additional,UiInteraction[]? events):this(source.Move,source.Buttons)
    {
        (Gamepad,Pointer,Text,Menu)=(source.Gamepad,source.Pointer,source.Text,source.Menu);
        Binding=source.Binding;
        (others,interactions)=(additional,events);
    }

    internal CompactTick Compact=>new(Move,Buttons.Held,Buttons.Pulses);
    internal bool Extended=>Buttons.Extended || Gamepad!=default || Pointer!=default || !string.IsNullOrEmpty(Text) ||
        Menu!=0 || Binding.HasValue || others!=null || interactions!=null;

    internal TickInput Continue()
    {
        var next=this with {Buttons=Buttons.Continue(),Pointer=Pointer with {Delta=default,Wheel=default},
            Text=null,Menu=0,Binding=null};
        var remaining=others;
        if (others!=null)
        {
            for (int i=0;i<others.Length;i++)
                if (others[i].Buttons.HasPulses)
                {
                    if (remaining==others) remaining=(LocalSample[])others.Clone();
                    remaining![i]=others[i] with {Buttons=others[i].Buttons.Continue()};
                }
        }
        var events=interactions;
        if (interactions!=null && Array.Exists(interactions,e=>e.Pressed || e.Released))
        {
            events=interactions.Where(e=>e.Down).Select(e=>e with {Pressed=false,Released=false}).ToArray();
            if (events.Length==0) events=null;
        }
        return new(next,remaining,events);
    }
}

/// <summary>Immutable view of the current simulation tick for a script callback.</summary>
public readonly ref partial struct GameInput
{
    private readonly InputState state;
    internal GameInput(InputState state,ulong owner,ulong script)
    {
        this.state=state;
        MenuFocus=owner==state.Focus.Owner && script==state.Focus.Script;
        Captured=!MenuFocus && (state.Focus.Mode==UiInputMode.Modal || state.Focus.OwnsKeyboard);
    }
    /// <summary>True for the frontmost interactive attachment on the preceding committed frame.</summary>
    public bool MenuFocus {get;}
    /// <summary>True for attachments behind the active modal menu.</summary>
    public bool Captured {get;}
    public bool Matches(int action,string name)=>state.Actions?.Matches(action,name)==true;
    public int PlayerCount=>Captured ? 1 : state.Sample.PlayerCount;
    public LocalInput Player(int slot)
    {
        var current=state.Sample.Player(slot);
        return Captured ? default : new(current.Move,state.Buttons[slot],current.Gamepad);
    }
    public PointerSample Pointer=>Captured ? default : state.Sample.Pointer;
    public ReadOnlySpan<char> Text=>Captured ? default : state.Sample.Text;
    public MenuCommands Menu=>Captured ? default : state.Sample.Menu;
    public ReadOnlySpan<UiInteraction> Interactions=>Captured ? default : state.Sample.Interactions;
}

internal sealed partial class InputState
{
    internal readonly ButtonState[] Buttons=new ButtonState[TickInput.MaximumPlayers];
    internal TickInput Sample;
    internal UiControl Focus;
    private ulong selectedOwner,selectedScript;
    internal GameActions? Actions;
    internal void Reset(GameActions actions)
    {
        Actions=actions;
        changes?.Clear();
        Sample=default;
        Focus=default;
        selectedOwner=selectedScript=0;
        Array.Clear(Buttons);
    }
    internal void Advance(in TickInput extra,Vector2 move,CompactButtons buttons,UiFrame? frame,GameActions actions)
    {
        Actions=actions;
        Focus=frame==null ? default : UiTarget.Focus(frame.Targets);
        // A pointer press transfers navigation to that attachment. Keep its
        // selection until it disappears, the user cancels or another is clicked.
        if (frame!=null && Focus.Mode!=UiInputMode.Modal)
        {
            foreach (var hit in extra.Interactions)
                if (hit.Pressed) (selectedOwner,selectedScript)=(hit.Owner,hit.Script);
            if (selectedOwner!=0)
            {
                var targets=frame.Targets;
                UiControl match=default;
                for (int i=targets.Length-1;i>=0;i--)
                {
                    var control=targets[i].Control;
                    if (control.Owner!=selectedOwner || control.Script!=selectedScript) continue;
                    if (match.Owner==0 || control.OwnsKeyboard) match=control;
                    if (control.OwnsKeyboard) break;
                }
                if (match.Owner!=0) Focus=match;
                else selectedOwner=selectedScript=0;
            }
        }
        if ((extra.Menu&MenuCommands.Cancel)!=0) selectedOwner=selectedScript=0;
        var prior=Sample;
        Sample=extra with {Move=move,Buttons=extra.Buttons with {Held=buttons.Held,Pulses=buttons.Pressed&buttons.Released}};
        Buttons[0]=new(buttons,prior.Buttons,Sample.Buttons);
        int count=Math.Max(prior.PlayerCount,Sample.PlayerCount);
        for (int i=1;i<Buttons.Length;++i)
            Buttons[i]=i<count ? ButtonState.Advance(prior.Player(i).Buttons,Sample.Player(i).Buttons) : default;
    }
}
