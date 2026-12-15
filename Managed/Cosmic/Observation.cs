using System.Linq.Expressions;
using System.Runtime.CompilerServices;
using System.Numerics;
using System.Reflection;

namespace Cosmic;

// Explicit, read-only snapshot of a live instance field. Reading an
// observation never invokes a user getter or serializes a script object.
[AttributeUsage(AttributeTargets.Field, AllowMultiple = false, Inherited = false)]
public sealed class ObserveAttribute(uint id) : Attribute
{
    public uint Id { get; } = id;
}

internal sealed unsafe partial class Dispatcher
{
    // Scalar reads use reflection on cold fields. Compile a typed load only
    // for a batch. All reads share the same validation, including inherited
    // fields. The delegate belongs to this dispatcher, never a static cache.
    private sealed class Watch(ScriptFieldInfo info, FieldInfo field)
    {
        internal ScriptFieldInfo Info => info;
        private Delegate? getter;

        private T Value<T>(Behaviour instance, bool batch)
        {
            if (getter is Func<Behaviour,T> read) return read(instance);
            if (!batch || !RuntimeFeature.IsDynamicCodeCompiled) return (T)field.GetValue(instance)!;
            var target = Expression.Parameter(typeof(Behaviour));
            var member = Expression.Field(Expression.Convert(target,field.DeclaringType!),field);
            var compiled = Expression.Lambda<Func<Behaviour,T>>(member,target).Compile();
            getter = compiled;
            return compiled(instance);
        }

        internal ScriptField Read(Behaviour instance, object? identity, ulong script, bool batch)
        {
            uint key = info.Id;
            switch (info.Kind)
            {
                case ScriptFieldKind.Bool: return new(script,key,Value<bool>(instance,batch));
                case ScriptFieldKind.Int: return new(script,key,Value<int>(instance,batch));
                case ScriptFieldKind.Float:
                    float x = Value<float>(instance,batch);
                    if (float.IsFinite(x)) return new(script,key,x);
                    break;
                case ScriptFieldKind.Vector3:
                    Vector3 v = Value<Vector3>(instance,batch);
                    if (float.IsFinite(v.X) && float.IsFinite(v.Y) && float.IsFinite(v.Z))
                        return new(script,key,v);
                    break;
                case ScriptFieldKind.Object:
                    ObjectReference obj = Value<ObjectReference>(instance,batch);
                    if (!obj.IsSet || ReferenceEquals(obj.Identity,identity))
                        return ScriptField.Reference(script,key,obj.Id);
                    break;
                case ScriptFieldKind.Text:
                    string? text = Value<string>(instance,batch);
                    if (text != null && Project.TextBytes(text) is >= 0 and <= 1024)
                        return new(script,key,text);
                    break;
            }
            throw new InvalidOperationException($"Invalid live value for {script}.{info.Name}");
        }
    }

    private sealed class Group(Watch[] fields)
    {
        internal Watch[] Fields => fields;
        internal IReadOnlyList<ScriptFieldInfo> Schema { get; } =
            Array.AsReadOnly(fields.Select(w => w.Info).ToArray());
        internal ObjectSlots? Slots { get; private set; }
        private int count;
        private ulong first, last;

        // Count during validation and fill during construction. No extra
        // traversal over the bindings just to make observations visible.
        internal void CountSlot(ulong id)
        {
            if (count++==0) first=last=id;
            else { first=Math.Min(first,id); last=Math.Max(last,id); }
        }

        internal void AddSlot(ulong id,int value)
        {
            Slots ??= ObjectSlots.ForRange(count,first,last);
            Slots.Add(id,value);
        }

        internal void Clear()
        {
            Slots=null;
            count=0;
        }
    }

    private List<Group>? watched;
    // Staging is per play, used only while holding ScriptGate. Preserve
    // the largest requested capacity so a shorter final batch cannot
    // allocate another buffer. Bounds are 1,024 objects x 64 fields.
    private ScriptField[] observationScratch = [];
    internal bool HasWatches => watched != null;

    private Group RegisterWatches(ulong script, List<ScriptFieldInfo> settings, List<Watch> watches)
    {
        foreach (var item in watches)
            if (settings.Any(s => s.Id == item.Info.Id || s.Name == item.Info.Name))
                throw new ArgumentException($"A saved setting conflicts with {script}.{item.Info.Name}");
        watches.Sort((a,b) => a.Info.Id.CompareTo(b.Info.Id));
        var group=new Group(watches.ToArray());
        (watched ??= []).Add(group);
        return group;
    }

    private void ReleaseWatches()
    {
        observationScratch = [];
        if (watched == null) return;
        foreach (var group in watched) group.Clear();
    }

    internal IReadOnlyList<ScriptFieldInfo> WatchSchema(ulong script) =>
        types.TryGetValue(script,out var match) && match.Observed is { } group
            ? group.Schema : Array.Empty<ScriptFieldInfo>();

    private Group LiveGroup(Revision stamp, ulong script)
    {
        if (stamp.Generation != generation || !types.TryGetValue(script,out var match) ||
            match.Observed is not { Slots:not null } group)
            throw new InvalidOperationException("No observable component in the current play session");
        return group;
    }

    private Behaviour LiveInstance(Group group, ulong id)
    {
        if (!group.Slots!.TryGetValue(id,out int slot) || slot >= started)
            throw new InvalidOperationException("No observable component on this object in the current play session");
        return instances[slot];
    }

    internal ScriptField[] Observe(Revision stamp, ulong id, ulong script)
    {
        var group = LiveGroup(stamp,script);
        var instance = LiveInstance(group,id);
        var result = new ScriptField[group.Fields.Length];
        for (int i = 0; i < result.Length; ++i)
            result[i] = group.Fields[i].Read(instance,scope.Identity,script,false);
        return result;
    }

    internal int ReadObservations(Revision stamp, ulong script, ReadOnlySpan<ulong> ids, Span<ScriptField> output)
    {
        if (ids.Length is < 1 or > 1024) throw new ArgumentOutOfRangeException(nameof(ids));
        var group = LiveGroup(stamp,script);
        int required = checked(ids.Length * group.Fields.Length);
        if (output.Length < required) throw new ArgumentException("Insufficient space for live values",nameof(output));
        // A bad reference, text value or number on the final object must
        // leave the entire caller's buffer intact. Never retain live text.
        if (required > observationScratch.Length)
            observationScratch = new ScriptField[BitOperations.RoundUpToPowerOf2((uint)required)];
        var values = observationScratch.AsSpan(0,required);
        try
        {
            int cursor = 0;
            foreach (ulong id in ids)
            {
                var instance = LiveInstance(group,id);
                foreach (var field in group.Fields)
                    values[cursor++] = field.Read(instance,scope.Identity,script,true);
            }
            values.CopyTo(output);
            return required;
        }
        finally { values.Clear(); }
    }
}

public sealed unsafe partial class Project
{
    public bool HasObservations { get { lock (gate) return dispatcher.HasWatches; } }
    public IReadOnlyList<ScriptFieldInfo> DescribeObservations(ulong script)
    {
        lock (gate) return dispatcher.WatchSchema(script);
    }

    private void CheckObservationRevision(Revision expected)
    {
        var state = State;
        if (state.Revision != expected || !state.Playing)
            throw new InvalidOperationException("Supply the current play revision to read live fields");
    }

    public ScriptField[] Observe(Revision expected, ulong id, ulong script)
    {
        lock (ScriptGate)
        {
            CheckObservationRevision(expected);
            return dispatcher.Observe(expected,id,script);
        }
    }

    /// <summary>
    /// Read one component on 1 to 1,024 objects at the same play revision.
    /// Values follow the order of ids, including repeats. Each row follows
    /// DescribeObservations(script). Returns the number of fields written.
    /// A failed read leaves destination unchanged.
    /// </summary>
    public int ReadObservations(Revision expected, ulong script, ReadOnlySpan<ulong> ids,
                                Span<ScriptField> destination)
    {
        lock (ScriptGate)
        {
            CheckObservationRevision(expected);
            return dispatcher.ReadObservations(expected,script,ids,destination);
        }
    }
}
