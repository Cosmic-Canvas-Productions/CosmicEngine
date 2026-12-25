using System.Globalization;
using System.Reflection;

namespace Cosmic;

/// <summary>Expose annotated leaves of a mutable value type. The offset is
/// added to every nested field ID, including any former IDs.</summary>
[AttributeUsage(AttributeTargets.Field,AllowMultiple=false,Inherited=false)]
public sealed class ExposeGroupAttribute(uint offset=0) : Attribute
{
    public uint Offset { get; }=offset;
}

public readonly record struct ScriptOption(string Name,int Value);

/// <summary>Logical catalog key. Zero denotes an unassigned asset.
/// Declare its expected type on ExposeAttribute.Asset.</summary>
public readonly record struct AssetReference(AssetKind Kind,ulong Id)
{
    public bool IsSet=>Id!=0;
    internal static AssetReference Parse(AssetKind kind,string? text)
    {
        if (string.IsNullOrEmpty(text) || (text.Length>1 && text[0]=='0') ||
            !ulong.TryParse(text,NumberStyles.None,CultureInfo.InvariantCulture,out ulong id))
            throw new ArgumentException($"Expected a decimal {kind} asset ID, or zero to clear it");
        return new(kind,id);
    }
}

internal sealed unsafe partial class Dispatcher
{
    private readonly record struct MemberPath(FieldInfo[] Path,string Name,uint Offset);

    private static IEnumerable<MemberPath> Members(Type type,FieldInfo[] path,string prefix,uint offset)
    {
        foreach (var member in type.GetFields(BindingFlags.Public | BindingFlags.NonPublic |
                     BindingFlags.Instance | BindingFlags.Static | BindingFlags.DeclaredOnly))
        {
            var group=member.GetCustomAttribute<ExposeGroupAttribute>();
            bool leaf=member.IsDefined(typeof(ExposeAttribute),false) ||
                member.IsDefined(typeof(ObserveAttribute),false) || member.IsDefined(typeof(FormerFieldAttribute),false);
            if (group==null)
            {
                if (leaf) yield return new([..path,member],prefix+member.Name,offset);
                continue;
            }
            var value=member.FieldType;
            if (leaf || !member.IsPublic || member.IsStatic || member.IsInitOnly || !value.IsValueType ||
                value.IsEnum || value.IsPrimitive || value.IsByRefLike || Nullable.GetUnderlyingType(value)!=null)
                throw new ArgumentException($"Expected a mutable public settings struct on {type.FullName}.{member.Name}");
            if (group.Offset>uint.MaxValue-offset)
                throw new ArgumentException($"Settings field IDs overflow on {type.FullName}.{member.Name}");
            bool found=false;
            foreach (var child in Members(value,[..path,member],prefix+member.Name+".",offset+group.Offset))
            {
                found=true;
                yield return child;
            }
            if (!found) throw new ArgumentException($"No exposed settings on {type.FullName}.{member.Name}");
        }
    }

    private static uint SettingId(uint local,uint offset,string name)
    {
        if (local==0 || local>uint.MaxValue-offset)
            throw new ArgumentException($"Invalid exposed field ID on {name}");
        return local+offset;
    }

    private static ScriptFieldInfo SettingType(ScriptFieldInfo info,Type type,AssetKind asset)
    {
        if (type==typeof(AssetReference))
        {
            if (asset is not (AssetKind.Mesh or AssetKind.Material or AssetKind.Script or AssetKind.Sound))
                throw new ArgumentException($"Declare the asset kind on {info.Name}");
            return info with { Asset=asset };
        }
        if (asset!=0) throw new ArgumentException($"Asset kind requires AssetReference on {info.Name}");
        if (!type.IsEnum) return info;
        var choices=new List<ScriptOption>();
        foreach (var name in Enum.GetNames(type))
        {
            try { choices.Add(new(name,Convert.ToInt32(Enum.Parse(type,name),CultureInfo.InvariantCulture))); }
            catch (OverflowException error)
            {
                throw new ArgumentException($"The values of {type.FullName} must fit a saved Int32",error);
            }
        }
        if (choices.Count==0) throw new ArgumentException($"Empty enum {type.FullName} cannot be exposed");
        return info with { Options=choices.AsReadOnly(),Flags=type.IsDefined(typeof(FlagsAttribute),false) };
    }

    private static bool ValidChoice(in ScriptFieldInfo info,Type type,int value)
    {
        var choices=info.Options!;
        int mask=0;
        for (int i=0;i<choices.Count;++i)
        {
            int option=choices[i].Value;
            if (option==value) return true;
            mask|=option;
        }
        if (!info.Flags || (value&~mask)!=0) return false;
        // A signed negative flag (often All = -1) sign-extends the bit
        // mask. Reject values that would truncate during enum binding.
        return Type.GetTypeCode(type) switch
        {
            TypeCode.SByte => value is >=sbyte.MinValue and <=sbyte.MaxValue,
            TypeCode.Byte => value is >=0 and <=byte.MaxValue,
            TypeCode.Int16 => value is >=short.MinValue and <=short.MaxValue,
            TypeCode.UInt16 => value is >=0 and <=ushort.MaxValue,
            TypeCode.UInt32 or TypeCode.UInt64 => value>=0,
            _ => true
        };
    }

    private bool hasAssetSettings;
    private void CheckAssets(Native.Call* call,ref uint binding)
    {
        CheckDeclaredSounds(call,ref binding);
        if (!hasAssetSettings || call->FieldCount==0) return;
        uint cursor=0;
        for (uint i=0;i<call->BindingCount;++i)
        {
            for (uint j=0;j<call->Bindings[i].FieldCount;++j)
            {
                ref readonly var raw=ref call->Fields[cursor++];
                if (raw.Kind!=ScriptFieldKind.Text || exposed[(raw.Script,raw.Id)].Info.Asset is not { } kind) continue;
                binding=i;
                var asset=AssetReference.Parse(kind,ScriptField.Read(raw).Text);
                if (!asset.IsSet) continue;
                if (kind==AssetKind.Sound)
                {
                    RequireSound(asset.Id,raw.Script);
                    continue;
                }
                if (kind==AssetKind.Script)
                {
                    if (!Registered(asset.Id)) throw new ArgumentException($"Unknown script asset {asset.Id}");
                    continue;
                }
                if ((Native.ScriptOptions.Supported&Native.GameplayCommands)==0)
                    throw new NotSupportedException("The selected host cannot check script asset references");
                Native.Check(Native.Gameplay.cosmic_gameplay_asset(call->Generation,kind,asset.Id));
            }
        }
        binding=uint.MaxValue;
    }
}

public sealed unsafe partial class Project
{
    private void ValidateSettingAsset(AssetReference asset)
    {
        if (!asset.IsSet) return;
        if (asset.Kind==AssetKind.Sound)
        {
            if (audio?.Bank.Catalog.TryFind(asset.Id,out _)==true) return;
        }
        else if (asset.Kind==AssetKind.Script)
        {
            if (dispatcher.Registered(asset.Id)) return;
        }
        else
        {
            Native.Check(Native.cosmic_status(owner,out var status));
            if ((status.Flags&8)==0) return;
            uint first=0,last=status.Assets;
            while (first<last)
            {
                uint mid=first+(last-first)/2;
                Native.Check(Native.cosmic_asset(owner,mid,out var entry));
                if (entry.Kind==asset.Kind && entry.Id==asset.Id) return;
                if (entry.Kind<asset.Kind || (entry.Kind==asset.Kind && entry.Id<asset.Id)) first=mid+1;
                else last=mid;
            }
        }
        throw new ArgumentException($"No {asset.Kind} asset {asset.Id} in the active project");
    }
}
