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

// Each set bit addresses one numeric ID. Pulses report both edges on
// the first tick of a step, even if the final held state is unchanged.
public readonly record struct ButtonInput(ulong Held, ulong Pulses = 0);

[StructLayout(LayoutKind.Sequential)]
public readonly struct ButtonState
{
    private readonly ulong held, pressed, released;

    internal static ulong Mask(int id)
    {
        if (id is < 1 or > 64) throw new ArgumentOutOfRangeException(nameof(id), "Action IDs use 1 to 64");
        return 1UL << (id-1);
    }
    public bool Down(int id) => (held & Mask(id)) != 0;
    public bool Pressed(int id) => (pressed & Mask(id)) != 0;
    public bool Released(int id) => (released & Mask(id)) != 0;
    public ButtonInput Sample => new(held, pressed & released);
}

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct ControlBinding(ushort Source, ushort Action);

// Compile and validate names when the project opens. Gameplay code
// checks one bit by stable numeric ID without strings or device handles.
public sealed class GameActions
{
    private static readonly Dictionary<string, ushort> Sources = ControlNames();
    private readonly Dictionary<string, int> names = new(StringComparer.Ordinal);
    private readonly ulong known;
    public IReadOnlyList<ActionDefinition> Buttons { get; }
    public IReadOnlyList<ActionDefinition> Movement { get; }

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
                var bit = ButtonState.Mask(action.Id);
                var name = action.Name;
                if ((known & bit) != 0 || name is not { Length: >= 1 and <= 48 } ||
                    !char.IsAsciiLetter(name[0]) || !name.All(c => char.IsAsciiLetterOrDigit(c) || c == '_') ||
                    !unique.Add(name))
                    throw new ArgumentException($"Invalid or duplicate action {action.Id} '{name}'");
                registered.Add(Define(action.Id, name, action.Controls));
                names.Add(name, action.Id);
                known |= bit;
            }
        }
        Buttons = Array.AsReadOnly(registered.OrderBy(a => a.Id).ToArray());
    }

    private GameActions(GameActions original, Dictionary<string,string[]> changes)
    {
        ActionDefinition Apply(ActionDefinition item) =>
            changes.Remove(item.Name, out var controls) ? Define(item.Id, item.Name, controls) : item;
        Buttons = Array.AsReadOnly(original.Buttons.Select(Apply).ToArray());
        Movement = Array.AsReadOnly(original.Movement.Select(Apply).ToArray());
        if (changes.Count != 0) throw new ArgumentException($"Unknown binding action '{changes.Keys.First()}'");
        known = original.known;
        names = original.names;
    }

    private static ActionDefinition Define(int id, string name, string[] controls)
    {
        if (controls == null || controls.Length > 16)
            throw new ArgumentException($"Expected up to 16 controls for '{name}'");
        var unique = new HashSet<string>(StringComparer.Ordinal);
        foreach (var source in controls)
        {
            if (source == null || !Sources.ContainsKey(source) || !unique.Add(source))
                throw new ArgumentException($"Unknown or repeated control '{source}' for '{name}'");
        }
        return new(id, name, Array.AsReadOnly((string[])controls.Clone()));
    }

    public GameActions WithBindings(string path) => ReadBindings(path)(this);

    // Capture the operator's bindings once. A script reload may change
    // defaults, but it does not implicitly load a changed bindings file.
    internal static Func<GameActions,GameActions> ReadBindings(string path)
    {
        using var file = File.OpenRead(path);
        if (file.Length is < 2 or > 65536) throw new ArgumentException("Expected a binding file up to 64 KiB");
        using var json = JsonDocument.Parse(file, new JsonDocumentOptions { MaxDepth = 5, AllowDuplicateProperties = false });
        var root = json.RootElement;
        if (root.ValueKind != JsonValueKind.Object || root.EnumerateObject().Count() != 2 ||
            !root.TryGetProperty("cosmicBindings", out var version) || version.ValueKind != JsonValueKind.Number ||
            !version.TryGetInt32(out int value) || value != 1 ||
            !root.TryGetProperty("controls", out var controls) || controls.ValueKind != JsonValueKind.Object)
            throw new ArgumentException("Expected cosmicBindings version 1 and a controls object");
        var changes = new Dictionary<string,string[]>(StringComparer.Ordinal);
        foreach (var row in controls.EnumerateObject())
        {
            if (row.Value.ValueKind != JsonValueKind.Array || row.Value.GetArrayLength() > 16)
                throw new ArgumentException($"Expected an array of up to 16 controls for '{row.Name}'");
            changes.Add(row.Name, row.Value.EnumerateArray().Select(v =>
                v.ValueKind == JsonValueKind.String ? v.GetString()! : throw new ArgumentException("Expected control name")).ToArray());
        }
        return original => new GameActions(original,new(changes,StringComparer.Ordinal));
    }

    public int Id(string name) => name != null && names.TryGetValue(name, out int id)
        ? id : throw new ArgumentException($"Unknown action '{name}'");

    private ulong Mask(IReadOnlyList<string>? actions)
    {
        ulong result = 0;
        if (actions == null) return result;
        if (actions.Count > 64) throw new ArgumentException("Too many button names");
        for (int i = 0; i < actions.Count; ++i)
        {
            var bit = ButtonState.Mask(Id(actions[i]));
            if ((result & bit) != 0) throw new ArgumentException($"Duplicate action '{actions[i]}'");
            result |= bit;
        }
        return result;
    }

    public ButtonInput Sample(IReadOnlyList<string>? held = null, IReadOnlyList<string>? taps = null) =>
        new(Mask(held), Mask(taps));

    internal void Validate(ButtonInput buttons)
    {
        if (((buttons.Held | buttons.Pulses) & ~known) != 0) throw new ArgumentException("Undeclared game action");
    }

    internal ControlBinding[] Compile() =>
        Buttons.Concat(Movement).SelectMany(a => a.Controls.Select(c =>
            new ControlBinding(Sources[c], (ushort)a.Id))).ToArray();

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
        Add("Key", 40, "Enter");
        Add("Key", 42, "Backspace", "Tab", "Space", "Minus", "Equals", "LeftBracket", "RightBracket", "Backslash");
        Add("Key", 51, "Semicolon", "Quote", "Grave", "Comma", "Period", "Slash", "CapsLock");
        Add("Key", 58, "F1", "F2", "F3", "F4");
        Add("Key", 65, "F8", "F9", "F10", "F11", "F12");
        Add("Key", 73, "Insert", "Home", "PageUp", "Delete", "End", "PageDown", "Right", "Left", "Down", "Up");
        Add("Key", 224, "LeftCtrl", "LeftShift", "LeftAlt");
        Add("Key", 228, "RightCtrl", "RightShift", "RightAlt");
        Add("Mouse", 512, "Left", "Middle", "Right", "X1", "X2");
        Add("Pad", 544, "South", "East", "West", "North", "Back", "Guide", "Start", "LeftStick", "RightStick",
            "LeftShoulder", "RightShoulder", "Up", "Down", "Left", "Right");
        Add("Pad", 576, "LeftTrigger", "RightTrigger");
        return result;
    }
}
