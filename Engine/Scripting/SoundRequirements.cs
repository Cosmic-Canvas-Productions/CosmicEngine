using System.Reflection;

namespace Cosmic;

/// <summary>
/// Declare a required sound used from code, including default values without
/// scene overrides. Assembly declarations apply to every level. Class
/// declarations apply wherever that script type is attached.
/// </summary>
[AttributeUsage(AttributeTargets.Assembly|AttributeTargets.Class,AllowMultiple=true,Inherited=true)]
public sealed class RequiresSoundAttribute(ulong id) : Attribute
{
    public ulong Id { get; }=id;
}

public readonly record struct SoundUse(ulong Sound,ulong ObjectId,ulong Script,uint Field,string Source);

internal sealed unsafe partial class Dispatcher
{
    private readonly Dictionary<ulong,ulong[]> soundRequirements=new(ObjectIdComparer.Instance);

    private void RegisterSounds(ulong script,ICustomAttributeProvider owner)
    {
        var ids=owner.GetCustomAttributes(typeof(RequiresSoundAttribute),true)
            .Cast<RequiresSoundAttribute>().Select(x=>x.Id).Distinct().Order().ToArray();
        if (ids.Length==0) return;
        if (ids[0]==0) throw new InvalidDataException($"A required sound on {owner} must have a positive ID");
        if (script==0 && soundRequirements.TryGetValue(0,out var existing))
            ids=existing.Concat(ids).Distinct().Order().ToArray();
        soundRequirements[script]=ids;
    }

    internal IReadOnlyList<ulong> RequiredSounds(ulong script)=>
        soundRequirements.TryGetValue(script,out var ids) ? ids : Array.Empty<ulong>();

    private void RequireSound(ulong id,ulong script)
    {
        if (soundEngine==null || !soundEngine.Bank.Catalog.TryFind(id,out _))
            throw new InvalidDataException(script==0 ? $"Game requires sound {id}" : $"Script {script} requires sound {id}");
    }

    private void CheckDeclaredSounds(Native.Call* call,ref uint binding)
    {
        if (soundRequirements.Count==0) return;
        if (soundRequirements.TryGetValue(0,out var game))
            foreach (ulong id in game) RequireSound(id,0);
        for (uint i=0;i<call->BindingCount;++i)
        {
            ulong script=call->Bindings[i].Script;
            if (!soundRequirements.TryGetValue(script,out var sounds)) continue;
            binding=i;
            foreach (ulong id in sounds) RequireSound(id,script);
        }
        binding=uint.MaxValue;
    }
}

public sealed unsafe partial class Project
{
    /// <summary>
    /// Inspect declared dependencies and typed field overrides in the active
    /// scene without running any user code. A zero object denotes the assembly.
    /// </summary>
    public IReadOnlyList<SoundUse> SoundUses()
    {
        lock (gate)
        {
            List<SoundUse> uses=[];
            foreach (ulong id in dispatcher.RequiredSounds(0)) uses.Add(new(id,0,0,0,"Game assembly"));
            var types=new Dictionary<ulong,Dictionary<uint,string>>();
            foreach (var script in dispatcher.ScriptTypes)
            {
                var fields=dispatcher.Describe(script.Id).Where(x=>x.Asset==AssetKind.Sound).ToDictionary(x=>x.Id,x=>x.Name);
                if (fields.Count!=0 || dispatcher.RequiredSounds(script.Id).Count!=0) types.Add(script.Id,fields);
            }
            if (types.Count==0) return uses;
            uint count=State.Count;
            for (uint row=0;row<count;++row)
            {
                var item=At(row);
                foreach (ulong script in item.Scripts)
                {
                    if (!types.TryGetValue(script,out var fields)) continue;
                    foreach (ulong id in dispatcher.RequiredSounds(script))
                        uses.Add(new(id,item.Id,script,0,$"{item.Name} (object {item.Id}, script {script})"));
                    if (fields.Count==0) continue;
                    foreach (var field in GetScriptFields(item.Id,script))
                    {
                        if (!fields.TryGetValue(field.Id,out var name)) continue;
                        var sound=AssetReference.Parse(AssetKind.Sound,field.Text);
                        if (sound.IsSet)
                            uses.Add(new(sound.Id,item.Id,script,field.Id,$"{item.Name} (object {item.Id}, script {script}, {name})"));
                    }
                }
            }
            return uses;
        }
    }

    internal ulong[] RequiredSounds(ulong script)
    {
        lock (gate) return dispatcher.RequiredSounds(script).ToArray();
    }

    private ReferencePage SoundUsers(ulong id,uint offset,Span<ulong> result)
    {
        if (id==0 || result.IsEmpty) throw new ArgumentException("Supply a sound ID and result buffer");
        var owners=SoundUses().Where(x=>x.Sound==id && x.ObjectId!=0).Select(x=>x.ObjectId).Distinct().ToArray();
        if (offset>owners.Length) throw new ArgumentOutOfRangeException(nameof(offset));
        int written=Math.Min(result.Length,owners.Length-(int)offset);
        owners.AsSpan((int)offset,written).CopyTo(result);
        uint next=offset+(uint)written;
        return new((uint)written,next<owners.Length ? next : 0);
    }
}
