using System.Reflection;
using System.Reflection.Metadata;
using System.Runtime.Loader;

namespace Cosmic;

/// <summary>Includes an additional sibling DLL in the trusted game build.
/// Use for reflection-only managed libraries and native dependencies the
/// compiler cannot discover. Place the file alongside the game assembly.</summary>
[AttributeUsage(AttributeTargets.Assembly,AllowMultiple=true)]
public sealed class GameDependencyAttribute(string file,bool native=false) : Attribute
{
    public string File {get;}=file;
    public bool Native {get;}=native;
}

/// <summary>Require an action when loading the assembly or script.
/// The optional name also protects against accidental reuse of an ID.</summary>
[AttributeUsage(AttributeTargets.Assembly|AttributeTargets.Class,AllowMultiple=true,Inherited=true)]
public sealed class RequiresGameActionAttribute(int id,string? name=null) : Attribute
{
    public int Id {get;}=id;
    public string? Name {get;}=name;

    internal static void Validate(GameActions actions,IEnumerable<RequiresGameActionAttribute> requirements,string owner)
    {
        foreach (var item in requirements)
        {
            var action=actions.Buttons.FirstOrDefault(b=>b.Id==item.Id);
            if (action==null || item.Name!=null && action.Name!=item.Name)
                throw new InvalidDataException($"{owner} requires game action {item.Id}"+
                    (item.Name==null ? "." : $" named '{item.Name}'."));
        }
    }
}

internal sealed unsafe partial class Dispatcher
{
    // The packaged loader already validated the complete private dependency
    // closure. A host supplying an arbitrary Assembly instead must explicitly
    // name trusted component libraries. Never scan all assemblies in a process.
    private IEnumerable<Type> ComponentTypes(Assembly entry)
    {
        foreach (var type in entry.GetExportedTypes()) yield return type;
        var context=AssemblyLoadContext.GetLoadContext(entry);
        IEnumerable<Assembly> libraries=context is ScriptImage.Context image ? image.ComponentAssemblies :
            entry.GetCustomAttributes<GameDependencyAttribute>()
                .Where(declaration=>!declaration.Native)
                .Select(declaration=>
                {
                    if (string.IsNullOrEmpty(declaration.File) || declaration.File!=Path.GetFileName(declaration.File) ||
                        !declaration.File.EndsWith(".dll",StringComparison.OrdinalIgnoreCase))
                        throw new InvalidDataException("A managed game dependency must be a sibling DLL");
                    var name=new AssemblyName { Name=Path.GetFileNameWithoutExtension(declaration.File) };
                    return (context ?? AssemblyLoadContext.Default).LoadFromAssemblyName(name);
                });
        foreach (var library in libraries.Distinct().OrderBy(a=>a.FullName,StringComparer.Ordinal))
        {
            if (library==entry || library==typeof(Behaviour).Assembly) continue;
            bool checkedActions=false;
            foreach (var type in library.GetExportedTypes())
            {
                if (!type.IsDefined(typeof(ScriptAttribute),false)) continue;
                if (!checkedActions)
                {
                    RegisterSounds(0,library);
                    RequiresGameActionAttribute.Validate(Actions,library.GetCustomAttributes<RequiresGameActionAttribute>(),
                        library.GetName().Name ?? "Component library");
                    checkedActions=true;
                }
                yield return type;
            }
        }
    }
}

internal static class DeclaredLibraries
{
    // Do not execute an assembly just to inspect its dependency declarations.
    internal static IEnumerable<(string File,bool Native)> Read(MetadataReader reader)
    {
        foreach (var handle in reader.GetAssemblyDefinition().GetCustomAttributes())
        {
            var attribute=reader.GetCustomAttribute(handle);
            if (attribute.Constructor.Kind!=HandleKind.MemberReference) continue;
            var member=reader.GetMemberReference((MemberReferenceHandle)attribute.Constructor);
            if (member.Parent.Kind!=HandleKind.TypeReference) continue;
            var type=reader.GetTypeReference((TypeReferenceHandle)member.Parent);
            if (!reader.StringComparer.Equals(type.Name,nameof(GameDependencyAttribute)) ||
                !reader.StringComparer.Equals(type.Namespace,nameof(Cosmic)) ||
                type.ResolutionScope.Kind!=HandleKind.AssemblyReference ||
                !reader.StringComparer.Equals(reader.GetAssemblyReference((AssemblyReferenceHandle)type.ResolutionScope).Name,"Cosmic"))
                continue;
            var (file,native)=Decode(reader,attribute);
            if (!file.EndsWith(".dll",StringComparison.OrdinalIgnoreCase) || file.Length is <=4 or >255 ||
                file!=Path.GetFileName(file) || file[0]=='.' || file[0]==' ' ||
                file.Equals("Game.dll",StringComparison.OrdinalIgnoreCase) ||
                file.Equals("Cosmic.dll",StringComparison.OrdinalIgnoreCase) ||
                file.Equals("CosmicNative.dll",StringComparison.OrdinalIgnoreCase) ||
                file.Equals("CosmicPhysics.dll",StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException($"Invalid game dependency '{file}'. Use a sibling DLL name.");
            GameResources.Parts(file);
            yield return (file,native);
        }
    }

    private static (string File,bool Native) Decode(MetadataReader reader,CustomAttribute attribute)
    {
        var blob=reader.GetBlobReader(attribute.Value);
        if (blob.ReadUInt16()!=1 || blob.ReadSerializedString() is not {} file || blob.RemainingBytes!=3)
            throw new BadImageFormatException("Malformed game dependency.");
        byte native=blob.ReadByte();
        if (native>1 || blob.ReadUInt16()!=0) throw new BadImageFormatException("Invalid dependency kind.");
        return (file,native==1);
    }
}
