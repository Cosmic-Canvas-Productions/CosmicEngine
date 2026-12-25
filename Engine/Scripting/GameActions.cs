using System.Reflection;
using System.Runtime.InteropServices;
using System.Text.Json;

namespace Cosmic;

[AttributeUsage(AttributeTargets.Assembly, AllowMultiple = true)]
public sealed class GameActionAttribute(int id, string name, params string[] controls) : Attribute
{
    public int Id { get; } = id;
    public string Name { get; } = name;
    public string[] Controls { get; } = controls;
}

public sealed record ActionDefinition(int Id, string Name, IReadOnlyList<string> Controls);

// Keep provenance separate from action identity, which belongs to gameplay
// and recorded inputs. A file can explicitly choose the same key as a default.
internal enum BindingOrigin { BuiltIn, Script, File, Studio, Runtime }

/// <summary>Radial dead zone for both sticks and whether the left stick also supplies Move.</summary>
public readonly record struct AnalogOptions(float DeadZone=.18f,bool InjectLeftStick=true)
{
    public AnalogOptions():this(.18f,true) { }
    internal void Validate()
    {
        if (!(DeadZone>=0 && DeadZone<1)) throw new ArgumentOutOfRangeException(nameof(DeadZone));
    }
}

// The first 64 IDs retain the original mask API. WithHeld and WithPulse
// address every declared button without shifting an ID modulo 64.
public readonly record struct ButtonInput(ulong Held, ulong Pulses = 0)
{
    internal ExtraActions MoreHeld {get; init;}
    internal ExtraActions MorePulses {get; init;}
    internal bool Extended=>MoreHeld!=default || MorePulses!=default;
    internal bool HasPulses=>Pulses!=0 || MorePulses!=default;
    internal ButtonInput Continue()=>this with { Pulses=0,MorePulses=default };
    public bool IsHeld(int id)=>id<=64 ? (Held&ButtonState.Mask(id))!=0 : (MoreHeld&ExtraActions.Mask(id))!=default;
    public bool IsPulsed(int id)=>id<=64 ? (Pulses&ButtonState.Mask(id))!=0 : (MorePulses&ExtraActions.Mask(id))!=default;
    public ButtonInput WithHeld(int id,bool down=true)
    {
        if (id<=64)
        {
            ulong mask=ButtonState.Mask(id);
            return this with { Held=down ? Held|mask : Held&~mask };
        }
        var bit=ExtraActions.Mask(id);
        return this with { MoreHeld=down ? MoreHeld|bit : MoreHeld&~bit };
    }
    public ButtonInput WithPulse(int id)=>id<=64 ? this with { Pulses=Pulses|ButtonState.Mask(id) }
        : this with { MorePulses=MorePulses|ExtraActions.Mask(id) };
}

public readonly struct ButtonState
{
    private readonly CompactButtons low;
    private readonly ExtraActions held,pressed,released;
    internal ButtonState(CompactButtons low,ButtonInput previous,ButtonInput next)
    {
        this.low=low;
        held=next.MoreHeld;
        pressed=(held&~previous.MoreHeld)|next.MorePulses;
        released=(previous.MoreHeld&~held)|next.MorePulses;
    }
    internal static ButtonState Advance(ButtonInput previous,ButtonInput next)=>new(
        new(next.Held,(next.Held&~previous.Held)|next.Pulses,(previous.Held&~next.Held)|next.Pulses),previous,next);
    internal static ulong Mask(int id)
    {
        if (id is <1 or >64) throw new ArgumentOutOfRangeException(nameof(id),"Expected a compact action ID in 1 to 64");
        return 1UL<<(id-1);
    }
    public bool Down(int id)=>id<=64 ? (low.Held&Mask(id))!=0 : (held&ExtraActions.Mask(id))!=default;
    public bool Pressed(int id)=>id<=64 ? (low.Pressed&Mask(id))!=0 : (pressed&ExtraActions.Mask(id))!=default;
    public bool Released(int id)=>id<=64 ? (low.Released&Mask(id))!=0 : (released&ExtraActions.Mask(id))!=default;
    public ButtonInput Sample=>new(low.Held,low.Pressed&low.Released){MoreHeld=held,MorePulses=pressed&released};
}

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct ControlBinding(ushort Source, ushort Action);

// Compile and validate names when the project opens. Gameplay code
// checks one bit by stable numeric ID without strings or device handles.
public sealed class GameActions
{
    private static readonly Dictionary<string, ushort> Sources = ControlNames();
    private static readonly Dictionary<int,string> ControlByCode=Sources.ToDictionary(p=>(int)p.Value,p=>p.Key);
    public static IReadOnlyList<string> PhysicalControls {get;}=Array.AsReadOnly(Sources.Keys.ToArray());
    internal static string? Control(int code)=>ControlByCode.GetValueOrDefault(code);
    private readonly Dictionary<string, int> names = new(StringComparer.Ordinal);
    private readonly Dictionary<string,BindingOrigin> origins=new(StringComparer.Ordinal);
    internal BindingOrigin Origin(string action)
    {
        CheckName(action);
        return origins.TryGetValue(action,out var origin) ? origin :
            names.ContainsKey(action) ? BindingOrigin.Script : BindingOrigin.BuiltIn;
    }
    internal BindingOrigin DeadZoneSource {get;private set;}
    internal BindingOrigin LeftStickSource {get;private set;}
    internal BindingOrigin OrderSource {get;private set;}
    public const int MaximumId=256;
    private readonly ButtonInput known;
    public IReadOnlyList<ActionDefinition> Buttons { get; }
    public IReadOnlyList<ActionDefinition> Movement { get; }
    public AnalogOptions Analog {get; private init;}=new();
    public IReadOnlyList<int> GamepadOrder {get; private init;}=
        Array.AsReadOnly(Enumerable.Range(0,TickInput.MaximumPlayers).ToArray());

    internal GameActions(Assembly? assembly)
    {
        Movement = Array.AsReadOnly<ActionDefinition>([
            Define(65, "MoveLeft", ["Key.A", "Key.Left", "Pad.Left"]),
            Define(66, "MoveRight", ["Key.D", "Key.Right", "Pad.Right"]),
            Define(67, "MoveDown", ["Key.S", "Key.Down", "Pad.Down"]),
            Define(68, "MoveUp", ["Key.W", "Key.Up", "Pad.Up"])
        ]);
        var registered = new List<ActionDefinition>();
        var unique = new HashSet<string>(Movement.Select(a => a.Name), StringComparer.OrdinalIgnoreCase);
        if (assembly != null)
        {
            foreach (var action in assembly.GetCustomAttributes<GameActionAttribute>())
            {
                if (action.Id is <1 or >MaximumId) throw new ArgumentException($"Game action IDs must be in 1 to {MaximumId}");
                var name = action.Name;
                if (known.IsHeld(action.Id) || name is not { Length: >= 1 and <= 48 } ||
                    !char.IsAsciiLetter(name[0]) || !name.All(c => char.IsAsciiLetterOrDigit(c) || c == '_') ||
                    !unique.Add(name))
                    throw new ArgumentException($"Invalid or duplicate action {action.Id} '{name}'");
                registered.Add(Define(action.Id, name, action.Controls));
                names.Add(name, action.Id);
                known=known.WithHeld(action.Id);
            }
        }
        Buttons = Array.AsReadOnly(registered.OrderBy(a => a.Id).ToArray());
    }

    private GameActions(GameActions original, Dictionary<string,string[]> changes,BindingOrigin source=BindingOrigin.Runtime)
    {
        origins=new(original.origins,StringComparer.Ordinal);
        foreach (var action in changes.Keys) origins[action]=source;
        DeadZoneSource=original.DeadZoneSource;
        LeftStickSource=original.LeftStickSource;
        OrderSource=original.OrderSource;
        ActionDefinition Apply(ActionDefinition item) =>
            changes.Remove(item.Name, out var controls) ? Define(item.Id, item.Name, controls) : item;
        Buttons = Array.AsReadOnly(original.Buttons.Select(Apply).ToArray());
        Movement = Array.AsReadOnly(original.Movement.Select(Apply).ToArray());
        if (changes.Count != 0) throw new ArgumentException($"Unknown binding action '{changes.Keys.First()}'");
        known = original.known;
        names = original.names;
        Analog=original.Analog;
        GamepadOrder=original.GamepadOrder;
    }

    private static ActionDefinition Define(int id, string name, string[] controls)
    {
        if (controls == null || controls.Length>Sources.Count)
            throw new ArgumentException($"Expected distinct physical controls for '{name}'");
        var unique = new HashSet<string>(StringComparer.Ordinal);
        foreach (var source in controls)
        {
            if (source == null || !Sources.ContainsKey(source) || !unique.Add(source))
                throw new ArgumentException($"Unknown or repeated control '{source}' for '{name}'");
        }
        return new(id, name, Array.AsReadOnly((string[])controls.Clone()));
    }

    public GameActions WithBindings(string path) => ReadBindings(path)(this);

    public GameActions Rebind(string action,params string[] controls)=>
        new(this,new(StringComparer.Ordinal){{action,controls}});

    internal GameActions WithStudioBindings(IReadOnlyDictionary<string,string[]> changes,AnalogOptions? analog,int[]? order)
    {
        var result=new GameActions(this,new(changes,StringComparer.Ordinal),BindingOrigin.Studio);
        if (analog.HasValue)
        {
            result=result.WithAnalog(analog.Value);
            result.DeadZoneSource=result.LeftStickSource=BindingOrigin.Studio;
        }
        if (order!=null)
        {
            result=result.WithGamepadOrder(order);
            result.OrderSource=BindingOrigin.Studio;
        }
        return result;
    }

    public GameActions WithAnalog(AnalogOptions options)
    {
        options.Validate();
        return new GameActions(this,new()){Analog=options,DeadZoneSource=BindingOrigin.Runtime,LeftStickSource=BindingOrigin.Runtime};
    }

    public GameActions WithGamepadOrder(params int[] order)
    {
        ArgumentNullException.ThrowIfNull(order);
        if (order.Length>TickInput.MaximumPlayers || order.Any(i=>i is <0 or >=TickInput.MaximumPlayers) ||
            order.Distinct().Count()!=order.Length) throw new ArgumentException("Expected distinct player slots from 0 to 7");
        return new GameActions(this,new()) {OrderSource=BindingOrigin.Runtime,GamepadOrder=Array.AsReadOnly(order.Concat(
            Enumerable.Range(0,TickInput.MaximumPlayers).Except(order)).ToArray())};
    }

    // Capture the operator's bindings once. A script reload may change
    // defaults, but it does not implicitly load a changed bindings file.
    internal static Func<GameActions,GameActions> ReadBindings(string path)
    {
        using var file = File.OpenRead(path);
        if (file.Length is <2 or >1048576) throw new ArgumentException("Expected a binding file up to 1 MiB");
        using var json = JsonDocument.Parse(file, new JsonDocumentOptions { MaxDepth = 5, AllowDuplicateProperties = false });
        var root = json.RootElement;
        if (root.ValueKind != JsonValueKind.Object ||
            !root.TryGetProperty("cosmicBindings", out var version) || version.ValueKind != JsonValueKind.Number ||
            !version.TryGetInt32(out int value) || value is not (1 or 2) ||
            !root.TryGetProperty("controls", out var controls) || controls.ValueKind != JsonValueKind.Object)
            throw new ArgumentException("Expected cosmicBindings version 1 or 2 and a controls object");
        if (value==1 && file.Length>65536) throw new ArgumentException("Version 1 bindings may use up to 64 KiB");
        float? deadZone=null;
        bool? inject=null;
        int[]? order=null;
        foreach (var setting in root.EnumerateObject())
        {
            if (setting.Name is "cosmicBindings" or "controls") continue;
            var data=setting.Value;
            switch (setting.Name)
            {
                case "deadZone" when value==2 && data.ValueKind==JsonValueKind.Number && data.TryGetSingle(out var z):
                    deadZone=z;
                    break;
                case "injectLeftStick" when value==2 && data.ValueKind is JsonValueKind.False or JsonValueKind.True:
                    inject=data.GetBoolean();
                    break;
                case "gamepadOrder" when value==2 && data.ValueKind==JsonValueKind.Array &&
                    data.GetArrayLength()<=TickInput.MaximumPlayers:
                    order=data.EnumerateArray().Select(v=>v.ValueKind==JsonValueKind.Number && v.TryGetInt32(out int slot)
                        ? slot : throw new ArgumentException("Expected integer gamepad player slot")).ToArray();
                    break;
                default: throw new ArgumentException($"Unknown or invalid binding setting '{setting.Name}'");
            }
        }
        var changes = new Dictionary<string,string[]>(StringComparer.Ordinal);
        foreach (var row in controls.EnumerateObject())
        {
            if (row.Value.ValueKind != JsonValueKind.Array || row.Value.GetArrayLength()>Sources.Count)
                throw new ArgumentException($"Expected an array of distinct controls for '{row.Name}'");
            changes.Add(row.Name, row.Value.EnumerateArray().Select(v =>
                v.ValueKind == JsonValueKind.String ? v.GetString()! : throw new ArgumentException("Expected control name")).ToArray());
        }
        return original =>
        {
            var result=new GameActions(original,new(changes,StringComparer.Ordinal),BindingOrigin.File);
            if (deadZone.HasValue || inject.HasValue)
            {
                result=result.WithAnalog(new(deadZone ?? result.Analog.DeadZone,inject ?? result.Analog.InjectLeftStick));
                result.DeadZoneSource=deadZone.HasValue ? BindingOrigin.File : original.DeadZoneSource;
                result.LeftStickSource=inject.HasValue ? BindingOrigin.File : original.LeftStickSource;
            }
            if (order!=null)
            {
                result=result.WithGamepadOrder(order);
                result.OrderSource=BindingOrigin.File;
            }
            return result;
        };
    }

    public int Id(string name) => name != null && names.TryGetValue(name, out int id)
        ? id : throw new ArgumentException($"Unknown action '{name}'");

    public bool Matches(int action,string name)=>name!=null && names.TryGetValue(name,out int id) && id==action;

    internal void CheckName(string action)
    {
        if (action==null || !names.ContainsKey(action) && !Movement.Any(m=>m.Name==action))
            throw new ArgumentException($"Unknown binding action '{action}'");
    }

    private ButtonInput Mask(IReadOnlyList<string>? actions)
    {
        ButtonInput result=default;
        if (actions==null) return result;
        if (actions.Count>MaximumId) throw new ArgumentException("Too many button names");
        for (int i=0;i<actions.Count;++i)
        {
            int id=Id(actions[i]);
            if (result.IsHeld(id)) throw new ArgumentException($"Duplicate action '{actions[i]}'");
            result=result.WithHeld(id);
        }
        return result;
    }

    public ButtonInput Sample(IReadOnlyList<string>? held=null,IReadOnlyList<string>? taps=null)
    {
        var down=Mask(held);
        var pulse=Mask(taps);
        return down with {Pulses=pulse.Held,MorePulses=pulse.MoreHeld};
    }

    internal void Validate(ButtonInput buttons)
    {
        if (((buttons.Held|buttons.Pulses)&~known.Held)!=0 ||
            ((buttons.MoreHeld|buttons.MorePulses)&~known.MoreHeld)!=default)
            throw new ArgumentException("Undeclared game action");
    }

    internal void Validate(int action)
    {
        if (action is <1 or >MaximumId || !known.IsHeld(action))
            throw new ArgumentException($"Undeclared game action {action}");
    }

    internal static bool ValidText(string? value,int maximum)
    {
        if (value==null) return true;
        if (value.Length>maximum) return false;
        for (int i=0;i<value.Length;++i)
        {
            if (!char.IsSurrogate(value[i])) continue;
            if (!char.IsSurrogatePair(value,i)) return false;
            ++i;
        }
        return true;
    }

    internal void Validate(in TickInput sample)
    {
        static bool Axis(System.Numerics.Vector2 v)=>Math.Abs(v.X)<=1 && Math.Abs(v.Y)<=1;
        static bool Finite(System.Numerics.Vector2 v)=>float.IsFinite(v.X) && float.IsFinite(v.Y);
        for (int i=0;i<sample.PlayerCount;++i)
        {
            var p=sample.Player(i);
            Validate(p.Buttons);
            var pad=p.Gamepad;
            if (!Axis(p.Move) || !Axis(pad.Left) || !Axis(pad.Right) ||
                !(pad.LeftTrigger>=0 && pad.LeftTrigger<=1 && pad.RightTrigger>=0 && pad.RightTrigger<=1) ||
                !pad.Connected && pad!=default)
                throw new ArgumentException("Expected normalized finite axes and triggers");
            if (pad.Connected)
                for (int j=0;j<i;++j)
                    if (sample.Player(j).Gamepad.Connection==pad.Connection)
                        throw new ArgumentException("A gamepad connection can only belong to one local player");
        }
        if (!Finite(sample.Pointer.Position) || !Finite(sample.Pointer.Delta) || !Finite(sample.Pointer.Wheel) ||
            (ushort)sample.Menu>=4096 || !ValidText(sample.Text,4096))
            throw new ArgumentException("Invalid pointer, menu or text input");
        if (sample.Binding is {} binding)
        {
            CheckName(binding.Action);
            if (binding.Control!=null && !Sources.ContainsKey(binding.Control))
                throw new ArgumentException("Invalid control binding");
        }
        foreach (var e in sample.Interactions)
        {
            if (e.Action!=0 || string.IsNullOrEmpty(e.Element)) Validate(e.Action);
            if (e.Owner==0 || e.Script==0 || e.Element==null || !ValidText(e.Element,1024) ||
                !(e.Down || e.Pressed || e.Released))
                throw new ArgumentException("Invalid UI interaction");
        }
    }

    // Only the compact ABI shares the direction slots with buttons. New
    // input drivers map direction bindings independently from action IDs.
    internal ControlBinding[] Compile() =>
        Buttons.Where(a=>a.Id<=64).Concat(Movement).SelectMany(a=>a.Controls.Select(c=>
            new ControlBinding(Sources[c],(ushort)a.Id))).ToArray();
    internal static ushort Source(string name)=>Sources[name];

    // Physical USB keyboard usages and compact mouse/gamepad ranges.
    // The native adapter checks the layout against the platform constants.
    private static Dictionary<string, ushort> ControlNames()
    {
        var result = new Dictionary<string,ushort>(StringComparer.Ordinal);
        void Add(string group, int first, params string[] controls)
        {
            foreach (var name in controls) result.Add(group + "." + name, checked((ushort)first++));
        }
        Add("Key", 4, "ABCDEFGHIJKLMNOPQRSTUVWXYZ1234567890".Select(c => c.ToString()).ToArray());
        Add("Key", 40, "Enter", "Escape");
        Add("Key", 42, "Backspace", "Tab", "Space", "Minus", "Equals", "LeftBracket", "RightBracket", "Backslash");
        Add("Key", 51, "Semicolon", "Quote", "Grave", "Comma", "Period", "Slash", "CapsLock");
        Add("Key", 58, "F1", "F2", "F3", "F4", "F5", "F6", "F7");
        Add("Key", 65, "F8", "F9", "F10", "F11", "F12");
        Add("Key", 72, "Pause", "Insert", "Home", "PageUp", "Delete", "End", "PageDown", "Right", "Left", "Down", "Up");
        Add("Key", 224, "LeftCtrl", "LeftShift", "LeftAlt");
        Add("Key", 228, "RightCtrl", "RightShift", "RightAlt");
        Add("Mouse", 512, "Left", "Middle", "Right", "X1", "X2");
        Add("Pad", 544, "South", "East", "West", "North", "Back", "Guide", "Start", "LeftStick", "RightStick",
            "LeftShoulder", "RightShoulder", "Up", "Down", "Left", "Right");
        Add("Pad", 576, "LeftTrigger", "RightTrigger");
        return result;
    }
}
