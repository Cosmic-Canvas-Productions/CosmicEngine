using System.Linq.Expressions;
using System.Numerics;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Cosmic;

// The numeric key survives a rename, just like ScriptAttribute on its type.
// Only mutable public instance fields opted in by their author are exposed.
[AttributeUsage(AttributeTargets.Field, AllowMultiple = false, Inherited = false)]
public sealed class ExposeAttribute(uint id) : Attribute
{
    public uint Id { get; } = id;
    public AssetKind Asset { get; set; }
    public double Minimum { get; set; } = double.NegativeInfinity;
    public double Maximum { get; set; } = double.PositiveInfinity;
}

public enum ScriptFieldKind : uint { Bool = 1, Int, Float, Vector3, Object, Text, Draft }

// Only explicit declarations migrate saved values. A rename can keep
// the same Expose ID and needs no annotation.
[AttributeUsage(AttributeTargets.Field, AllowMultiple = true, Inherited = false)]
public sealed class FormerFieldAttribute(uint id) : Attribute
{
    public FormerFieldAttribute(uint id, ScriptFieldKind kind) : this(id) => Kind=kind;
    public uint Id { get; } = id;
    public ScriptFieldKind? Kind { get; }
}

public readonly record struct FormerScriptField(uint Id, ScriptFieldKind Kind, uint Target);

public readonly record struct ScriptFieldInfo(uint Id, string Name, ScriptFieldKind Kind,
                                               double? Minimum, double? Maximum)
{
    public AssetKind? Asset { get; init; }
    public IReadOnlyList<ScriptOption>? Options { get; init; }
    public bool Flags { get; init; }
}

// Resolved once per play. No pointer or reference into the native world.
public readonly struct ObjectReference
{
    public ulong Id { get; }
    public bool IsSet => Id != 0;
    internal object? Identity { get; }
    internal uint Row { get; }
    internal ObjectReference(ulong id, object identity, uint row)
        => (Id, Identity, Row) = (id, identity, row);
}

// Editing values are deliberately independent of runtime ObjectReference.
// A draft index is only valid inside one atomic creation request.
public readonly record struct ScriptField
{
    public ulong Script { get; }
    public uint Id { get; }
    public ScriptFieldKind Kind { get; }
    public int Integer { get; }
    public Vector3 Vector { get; }
    public ulong Target { get; }
    public string? Text { get; }
    public bool Boolean => Integer != 0;
    public float Number => Vector.X;

    private ScriptField(ulong script, uint id, ScriptFieldKind kind)
        => (Script, Id, Kind) = (script, id, kind);
    public ScriptField(ulong script, uint id, bool value) : this(script, id, ScriptFieldKind.Bool)
        => Integer = value ? 1 : 0;
    public ScriptField(ulong script, uint id, int value) : this(script, id, ScriptFieldKind.Int)
        => Integer = value;
    public ScriptField(ulong script, uint id, float value) : this(script, id, ScriptFieldKind.Float)
        => Vector = new Vector3(value, 0, 0);
    public ScriptField(ulong script, uint id, Vector3 value) : this(script, id, ScriptFieldKind.Vector3)
        => Vector = value;
    public ScriptField(ulong script, uint id, string value) : this(script, id, ScriptFieldKind.Text)
        => Text = value ?? throw new ArgumentNullException(nameof(value));
    private ScriptField(ulong script, uint id, ScriptFieldKind kind, ulong target, int index) : this(script, id, kind)
        => (Target, Integer) = (target, index);
    public static ScriptField Reference(ulong script, uint id, ulong target)
        => new(script, id, ScriptFieldKind.Object, target, 0);
    public static ScriptField Draft(ulong script, uint id, int index)
        => new(script, id, ScriptFieldKind.Draft, 0, index);
    public static ScriptField Asset(ulong script,uint id,ulong assetId)
        => new(script,id,assetId.ToString(System.Globalization.CultureInfo.InvariantCulture));
    public static ScriptField Choice<T>(ulong script,uint id,T value) where T:struct,Enum
        => new(script,id,Convert.ToInt32(value,System.Globalization.CultureInfo.InvariantCulture));

    internal static ScriptField Read(in Native.Field field) => field.Kind switch
    {
        ScriptFieldKind.Bool => new(field.Script, field.Id, field.Integer != 0),
        ScriptFieldKind.Int => new(field.Script, field.Id, field.Integer),
        ScriptFieldKind.Float => new(field.Script, field.Id, field.Vector.X),
        ScriptFieldKind.Vector3 => new(field.Script, field.Id, field.Vector),
        ScriptFieldKind.Object => Reference(field.Script, field.Id, field.Target),
        ScriptFieldKind.Text => new(field.Script, field.Id, field.LengthOrRow == 0 ? "" :
            Marshal.PtrToStringUTF8(field.Text, checked((int)field.LengthOrRow))!),
        _ => throw new InvalidOperationException("Invalid stored script field")
    };
}

internal sealed unsafe partial class Dispatcher
{
    // One typed assignment per field, built on first use and owned by
    // the dispatcher. Inspecting a schema never emits code. A host without
    // a JIT uses ordinary reflection during binding.
    private sealed class Exposed(ScriptFieldInfo info,FieldInfo[] path)
    {
        internal ScriptFieldInfo Info => info;
        internal Type FieldType => path[^1].FieldType;
        private Delegate? setter;

        private void AssignBoxed(object owner,int index,object? value)
        {
            if (index==path.Length-1)
            {
                path[index].SetValue(owner,FieldType.IsEnum ? Enum.ToObject(FieldType,value!) : value);
                return;
            }
            object child=path[index].GetValue(owner)!;
            AssignBoxed(child,index+1,value);
            path[index].SetValue(owner,child);
        }

        internal void Assign<T>(Behaviour instance, T value)
        {
            if (!RuntimeFeature.IsDynamicCodeCompiled)
            {
                AssignBoxed(instance,0,value);
                return;
            }
            if (setter == null)
            {
                var target = Expression.Parameter(typeof(Behaviour));
                var input = Expression.Parameter(typeof(T));
                Expression access=Expression.Convert(target,path[0].DeclaringType!);
                foreach (var member in path) access=Expression.Field(access,member);
                Expression assigned=FieldType.IsEnum ? Expression.Convert(input,FieldType) : input;
                setter = Expression.Lambda<Action<Behaviour,T>>(
                    Expression.Assign(access, assigned), target, input).Compile();
            }
            ((Action<Behaviour,T>)setter)(instance, value);
        }
    }

    private readonly Dictionary<(ulong, uint), Exposed> exposed = [];
    private readonly Dictionary<ulong, IReadOnlyList<ScriptFieldInfo>> descriptors = [];
    private Dictionary<ulong, IReadOnlyList<FormerScriptField>>? formerFields;
    private int formerCount;
    internal bool HasMigrations => formerCount!=0;

    internal IReadOnlyList<FormerScriptField> Former(ulong script) =>
        formerFields!=null && formerFields.TryGetValue(script,out var values)
            ? values : Array.Empty<FormerScriptField>();

    private static bool ValidEndpoint(double? endpoint, ScriptFieldKind kind)
    {
        if (endpoint is not double value) return true;
        if (!double.IsFinite(value)) return false;
        if (kind == ScriptFieldKind.Int)
            return value >= int.MinValue && value <= int.MaxValue && double.IsInteger(value);
        if (kind != ScriptFieldKind.Float) return false;
        float stored = (float)value;
        return float.IsFinite(stored) && (value == 0 || stored != 0);
    }

    private Group? RegisterFields(ulong script, Type type)
    {
        List<ScriptFieldInfo> fields = [];
        List<FormerScriptField>? former=null;
        List<Watch>? watches = null;
        for (Type? current = type; current != null && current != typeof(Behaviour); current = current.BaseType)
        {
            foreach (var entry in Members(current,[],"",0))
            {
                var member=entry.Path[^1];
                var marker = member.GetCustomAttribute<ExposeAttribute>();
                var observe = member.GetCustomAttribute<ObserveAttribute>();
                bool migrate=member.IsDefined(typeof(FormerFieldAttribute),false);
                if (migrate && marker==null)
                    throw new ArgumentException($"FormerField requires Expose on {type.FullName}.{member.Name}");
                if (marker == null && observe == null) continue;
                if (!member.IsPublic || member.IsStatic || member.IsLiteral || (entry.Path.Length>1 && observe!=null) ||
                    (marker != null && (observe != null || member.IsInitOnly || marker.Id == 0 || fields.Count >= 64)))
                    throw new ArgumentException(marker != null
                        ? $"Invalid exposed field {type.FullName}.{member.Name}"
                        : $"Invalid observed field {type.FullName}.{member.Name}");
                var t = member.FieldType;
                var kind = t == typeof(bool) ? ScriptFieldKind.Bool :
                           t == typeof(int) || marker!=null && t.IsEnum ? ScriptFieldKind.Int :
                           t == typeof(float) ? ScriptFieldKind.Float :
                           t == typeof(Vector3) ? ScriptFieldKind.Vector3 :
                           t == typeof(ObjectReference) ? ScriptFieldKind.Object :
                           t == typeof(string) || marker!=null && t==typeof(AssetReference) ? ScriptFieldKind.Text :
                           throw new ArgumentException($"Unsupported field type on {type.FullName}.{member.Name}");
                if (marker == null)
                {
                    watches ??= [];
                    if (observe!.Id == 0 || watches.Count >= 64 ||
                        watches.Any(item => item.Info.Id == observe.Id || item.Info.Name == member.Name))
                        throw new ArgumentException($"Invalid observed field {type.FullName}.{member.Name}");
                    watches.Add(new(new(observe.Id, member.Name, kind, null, null),member));
                    continue;
                }
                double? min = marker.Minimum == double.NegativeInfinity ? null : marker.Minimum;
                double? max = marker.Maximum == double.PositiveInfinity ? null : marker.Maximum;
                if (!ValidEndpoint(min, kind) || !ValidEndpoint(max, kind) || min > max)
                    throw new ArgumentException($"Invalid range on {type.FullName}.{member.Name}");
                uint id=SettingId(marker.Id,entry.Offset,entry.Name);
                var info=SettingType(new(id,entry.Name,kind,min,max),t,marker.Asset);
                hasAssetSettings|=info.Asset.HasValue;
                if (!exposed.TryAdd((script,id),new(info,entry.Path)))
                    throw new ArgumentException($"Duplicate field ID {id} on {type.FullName}");
                fields.Add(info);
                if (!migrate) continue;
                former ??= [];
                foreach (var old in member.GetCustomAttributes<FormerFieldAttribute>(false))
                {
                    var previous=old.Kind ?? kind;
                    static bool Numeric(ScriptFieldKind k) => k is ScriptFieldKind.Int or ScriptFieldKind.Float;
                    if (old.Id==0 || old.Id>uint.MaxValue-entry.Offset || former.Count>=64 ||
                        (previous==kind ? old.Id==marker.Id : !Numeric(kind) || !Numeric(previous)) ||
                        former.Any(f=>f.Id==entry.Offset+old.Id && f.Kind==previous))
                        throw new ArgumentException($"Invalid former field {old.Id} on {type.FullName}.{member.Name}");
                    former.Add(new(entry.Offset+old.Id,previous,id));
                }
            }
        }
        fields.Sort((a,b) => a.Id.CompareTo(b.Id));
        descriptors.Add(script, fields.AsReadOnly());
        if (former!=null)
        {
            foreach (var alias in former)
                if (alias.Id!=alias.Target && exposed.ContainsKey((script,alias.Id)))
                    throw new ArgumentException($"Former field {alias.Id} is still in use on {type.FullName}");
            (formerFields ??= []).Add(script,former.AsReadOnly());
            formerCount=checked(formerCount+former.Count);
        }
        return watches == null ? null : RegisterWatches(script,fields,watches);
    }

    internal bool Registered(ulong script) => types.ContainsKey(script);

    internal IReadOnlyList<ScriptFieldInfo> Describe(ulong script)
        => descriptors.TryGetValue(script, out var fields) ? fields : Array.Empty<ScriptFieldInfo>();

    private AssetKind? Validate(ulong script, uint field, ScriptFieldKind kind, double number)
    {
        if (!exposed.TryGetValue((script, field), out var member))
            throw new ArgumentException($"No trusted field {field} on script {script}");
        var info = member.Info;
        if (info.Kind != kind)
            throw new ArgumentException($"Expected {info.Kind} for {script}.{info.Name}");
        if (kind is not (ScriptFieldKind.Float or ScriptFieldKind.Int)) return info.Asset;
        if (info.Options!=null && !ValidChoice(info,member.FieldType,(int)number))
            throw new ArgumentException($"Unknown enum value {number} for {script}.{info.Name}");
        if (types.TryGetValue(script,out var registration) && registration.PoolSizeField==field &&
            number is <1 or >262144)
            throw new ArgumentException($"Expected a pool size between 1 and 262144 for {script}.{info.Name}");
        // Compare in the field's own precision. The decimal endpoint 0.1
        // must accept the nearest representable 0.1f. Keep all int32 bits.
        bool outside = kind == ScriptFieldKind.Float
            ? (float)number < (float?)info.Minimum || (float)number > (float?)info.Maximum
            : number < info.Minimum || number > info.Maximum;
        if (!double.IsFinite(number) || outside)
            throw new ArgumentException($"Value outside the range of {script}.{info.Name}");
        return null;
    }

    internal void ValidateReset(ulong script, uint field)
    {
        if (!exposed.ContainsKey((script, field)))
            throw new ArgumentException($"No trusted field {field} on script {script}");
    }

    internal AssetReference ValidateEdit(in ScriptField value, bool draft)
    {
        var kind=Validate(value.Script,value.Id,draft && value.Kind==ScriptFieldKind.Draft ? ScriptFieldKind.Object : value.Kind,
            value.Kind==ScriptFieldKind.Int ? (double)value.Integer : value.Number);
        return kind.HasValue ? AssetReference.Parse(kind.Value,value.Text) : default;
    }

    // Check the entire scene before constructing even the first behaviour.
    // A type mismatch on a later object must never execute earlier scripts.
    private void CheckBindings(Native.Call* call, ref uint index)
    {
        uint cursor = 0;
        bool passiveOnly=true, scalarOnly=true;
        uint transformRow=uint.MaxValue;
        ulong controller=0;
        Registration? registration=null;
        ulong previous=0;
        for (uint i = 0; i < call->BindingCount; ++i)
        {
            index = i;
            ref readonly var binding = ref call->Bindings[i];
            if (registration==null || previous!=binding.Script)
            {
                if (!types.TryGetValue(binding.Script,out registration))
                    throw new InvalidOperationException($"No trusted component registered for script asset {binding.Script}");
                previous=binding.Script;
                passiveOnly &= registration.Update==UpdateKind.Passive;
                scalarOnly &= registration.Update==UpdateKind.Scalar;
            }
            if (call->Rows == null || binding.Row >= call->RowCount || binding.FieldCount > call->FieldCount - cursor ||
                (binding.FieldCount != 0 && call->Fields == null))
                throw new InvalidOperationException("Invalid startup binding range");
            if (localControllers.Count!=0 && localControllers.Contains(binding.Script))
            {
                if (transformRow==binding.Row)
                    throw CompetingControllers(call->Rows[binding.Row].Id,controller,binding.Script);
                transformRow=binding.Row;
                controller=binding.Script;
            }
            int poolSize=registration.PoolSize;
            registration.Observed?.CountSlot(call->Rows[binding.Row].Id);
            for (uint j = 0; j < binding.FieldCount; ++j)
            {
                ref readonly var raw = ref call->Fields[cursor++];
                if (raw.Script != binding.Script) throw new InvalidOperationException("Invalid script field owner");
                Validate(raw.Script, raw.Id, raw.Kind, raw.Kind == ScriptFieldKind.Int ? (double)raw.Integer : raw.Vector.X);
                if (raw.Id==registration.PoolSizeField) poolSize=raw.Integer;
                if (raw.Kind == ScriptFieldKind.Object && raw.Target != 0 &&
                    (raw.LengthOrRow >= call->RowCount || call->Rows[raw.LengthOrRow].Id != raw.Target))
                    throw new InvalidOperationException("Invalid script target row");
            }
            if (scope.Spawns!=null)
                scope.Spawns.Bind((int)i,binding.Row,poolSize,RequiresPersistence(binding.Script));
            else if (poolSize!=0)
                throw new InvalidOperationException("The player did not reserve the requested spawn template");
        }
        index = uint.MaxValue;
        if (cursor != call->FieldCount) throw new InvalidOperationException("Unclaimed script fields");
        PlanUpdates(call,scalarOnly,passiveOnly);
    }

    private void BindFields(Behaviour instance, Native.Field* fields, uint count)
    {
        for (uint i = 0; i < count; ++i)
        {
            ref readonly var raw = ref fields[i];
            var member = exposed[(raw.Script, raw.Id)];
            switch (raw.Kind)
            {
                case ScriptFieldKind.Bool: member.Assign(instance, raw.Integer != 0); break;
                case ScriptFieldKind.Int: member.Assign(instance, raw.Integer); break;
                case ScriptFieldKind.Float: member.Assign(instance, raw.Vector.X); break;
                case ScriptFieldKind.Vector3: member.Assign(instance, raw.Vector); break;
                case ScriptFieldKind.Text:
                    var text=ScriptField.Read(raw).Text!;
                    if (member.Info.Asset is { } kind) member.Assign(instance,AssetReference.Parse(kind,text));
                    else member.Assign(instance,text);
                    break;
                case ScriptFieldKind.Object:
                    member.Assign(instance, raw.Target == 0 ? default :
                        new ObjectReference(raw.Target, scope.ReferenceIdentity(), raw.LengthOrRow));
                    break;
                default: throw new InvalidOperationException("Unknown field type");
            }
        }
    }
}

