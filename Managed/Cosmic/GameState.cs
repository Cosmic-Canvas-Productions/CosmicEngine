using System.Reflection;
using System.Runtime.CompilerServices;

namespace Cosmic;

/// <summary>
/// A small, versioned value shared by all scripts in one game run.
/// Apply to a public unmanaged struct implementing ISaveState. IDs are
/// stable across saves and separate from component and object IDs.
/// </summary>
[AttributeUsage(AttributeTargets.Struct,Inherited=false)]
public sealed class GameStateAttribute(uint id) : Attribute
{
    public uint Id { get; }=id;
}

/// <summary>One game-wide state declaration and its in-memory value size.</summary>
public sealed record GameStateType(uint Id,string Name,int Bytes);

public sealed partial class Project
{
    /// <summary>Declarations in this project's trusted game assembly, in ID order.</summary>
    public IReadOnlyList<GameStateType> GameStates
    {
        get { lock (gate) return dispatcher.GameStates; }
    }

    /// <summary>Copy a game value at a committed play revision. No live reference escapes.</summary>
    public T ReadGameState<T>(Revision expected) where T:unmanaged,ISaveState
    {
        lock (ScriptGate)
        {
            var state=State;
            if (!state.Playing || state.Revision!=expected)
                throw new InvalidOperationException("Inspect game data at the current play revision");
            return dispatcher.ReadGameState<T>();
        }
    }
}

// One immutable table per loaded script image. No global type cache or
// static reference can keep a collectible game assembly alive.
internal sealed partial class GameLayout
{
    // Bounded value copies keep entry predictable. Large collections
    // belong in explicit game storage, outside a callback's stack frame.
    internal const int MaximumTypes=256, MaximumValueBytes=16384, MaximumBytes=256*1024;
    private const BindingFlags Fields=BindingFlags.Instance|BindingFlags.Public|BindingFlags.NonPublic;
    internal abstract class Format(uint id,Type type,int bytes)
    {
        internal readonly GameStateType Description=new(id,type.FullName ?? type.Name,bytes);
        internal readonly Type Type=type;
        // Owner 0 cannot refer to a scene object. (1,0) belongs to the
        // level header. The remaining keys sort alongside script records.
        internal readonly SaveKey Key=new((ulong)id+1,0);
        internal abstract ISaveState Create(ISaveState? source);
        internal abstract object Copy(ISaveState source);
    }

    private sealed class Format<T>(uint id) : Format(id,typeof(T),Unsafe.SizeOf<T>()) where T:unmanaged,ISaveState
    {
        internal override ISaveState Create(ISaveState? source)=>new Cell<T>((Cell<T>?)source);
        internal override object Copy(ISaveState source)=>((Cell<T>)source).Value;
    }

    // Only the owner constructs a new value. Entry into another level
    // copies the last committed version, including changes in the tick
    // requesting entry. A failed startup discards only this copy.
    internal sealed class Cell<T>(Cell<T>? prior) : ISaveState where T:unmanaged,ISaveState
    {
        internal T Value=prior==null ? new T() : prior.Value;
        public uint StateVersion
        {
            get
            {
                var copy=Value;
                return copy.StateVersion;
            }
        }
        public void WriteState(StateWriter writer)
        {
            var copy=Value;
            copy.WriteState(writer);
        }
        public void ReadState(ref StateReader reader,uint version,ulong savedTick)=>
            Value.ReadState(ref reader,version,savedTick);
    }

    internal readonly Format[] Formats;
    internal readonly IReadOnlyList<GameStateType> Types;
    internal readonly int Bytes;
    internal readonly Dictionary<Type,int> Slots;

    internal GameLayout(List<Format> formats)
    {
        formats.Sort(static (a,b)=>a.Description.Id.CompareTo(b.Description.Id));
        Formats=formats.ToArray();
        Slots=new(Formats.Length);
        for (int i=0;i<Formats.Length;++i)
        {
            var item=Formats[i];
            if (i>0 && item.Description.Id==Formats[i-1].Description.Id)
                throw new ArgumentException($"Duplicate game state ID {item.Description.Id}");
            if (item.Description.Bytes>MaximumValueBytes)
                throw new ArgumentException($"Game state {item.Description.Name} exceeds {MaximumValueBytes} bytes");
            Bytes=checked(Bytes+item.Description.Bytes);
            Slots.Add(item.Type,i);
        }
        if (Bytes>MaximumBytes) throw new ArgumentException($"Game data exceeds {MaximumBytes} bytes");
        Types=Array.AsReadOnly(Formats.Select(f=>f.Description).ToArray());
        Readings=DescribeFields(Formats);
    }

    private static bool IsPortableValue(Type type,HashSet<Type> seen)
    {
        if (type==typeof(nint) || type==typeof(nuint) || !type.IsValueType || type.IsByRefLike ||
            type.IsPointer || type.IsFunctionPointer || type.ContainsGenericParameters) return false;
        if (type.IsPrimitive || type.IsEnum || !seen.Add(type)) return true;
        foreach (var field in type.GetFields(Fields))
            if (!IsPortableValue(field.FieldType,seen)) return false;
        return true;
    }

    internal static void Register(ref List<Format>? formats,Type type,uint id)
    {
        if (id==0 || !typeof(ISaveState).IsAssignableFrom(type) || !IsPortableValue(type,[]))
            throw new ArgumentException($"Invalid game state {type.FullName}. Use a nonzero ID and an unmanaged " +
                "value type implementing ISaveState without pointers or native handles.");
        formats??=[];
        if (formats.Count>=MaximumTypes) throw new ArgumentException($"More than {MaximumTypes} game states");
        var factory=typeof(Format<>).MakeGenericType(type);
        formats.Add((Format)Activator.CreateInstance(factory,new object[]{id})!);
    }
}

internal sealed partial class GameValues
{
    internal readonly GameLayout Layout;
    internal readonly ISaveState[] Cells;

    internal GameValues(GameLayout layout,GameValues? prior)
    {
        if (prior!=null && prior.Layout!=layout) throw new InvalidOperationException("The game state schema changed");
        Layout=layout;
        Cells=new ISaveState[layout.Formats.Length];
        for (int i=0;i<Cells.Length;++i) Cells[i]=layout.Formats[i].Create(prior?.Cells[i]);
    }

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    internal ref T Get<T>() where T:unmanaged,ISaveState
    {
        if (Cells[0] is GameLayout.Cell<T> first) return ref first.Value;
        if (!Layout.Slots.TryGetValue(typeof(T),out int slot))
            throw new InvalidOperationException($"Missing game state {typeof(T).FullName}");
        return ref ((GameLayout.Cell<T>)Cells[slot]).Value;
    }
}

internal sealed unsafe partial class Dispatcher
{
    private readonly GameLayout? gameLayout;
    internal IReadOnlyList<GameStateType> GameStates=>gameLayout?.Types ?? Array.Empty<GameStateType>();
    internal int GameStateBytes=>gameLayout?.Bytes ?? 0;
    internal T ReadGameState<T>() where T:unmanaged,ISaveState=>scope.GameState<T>();

    // Merge the already ordered game records backwards into the space
    // left at the end of the component array. No sort or temporary buffer.
    private void MergeGameState(int components,GameValues values)
    {
        int component=components-1,game=values.Cells.Length-1;
        for (int write=saved.Length-1;game>=0;--write)
        {
            var key=values.Layout.Formats[game].Key;
            if (component>=0 && saved[component].Key.CompareTo(key)>0) saved[write]=saved[component--];
            else saved[write]=new StateBinding(key,uint.MaxValue,values.Cells[game--]);
        }
    }
}
