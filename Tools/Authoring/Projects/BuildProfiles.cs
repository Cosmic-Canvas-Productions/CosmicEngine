using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Cosmic.Tools;

internal sealed record WindowsProfile(string Name,bool RequireSaved,bool RequireAudio,uint MinimumLevels,uint MaximumMiB,
    GameStreaming? Streaming,bool VerifyStartup=false,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] GameWindow? Window=null)
{
    internal void Validate()
    {
        if (string.IsNullOrWhiteSpace(Name) || Name.Length>64 || Name!=Name.Trim() ||
            Name.Any(c=>char.IsControl(c) || "<>:\"|?*/\\".Contains(c)) || Name is "." or "..")
            throw new InvalidDataException("Choose a profile name of 1–64 characters without path separators or reserved symbols.");
        if (MinimumLevels>LevelLibrary.MaximumLevels || MaximumMiB>1_048_576)
            throw new InvalidDataException($"Use up to {LevelLibrary.MaximumLevels} additional levels and a size ceiling up to 1 TiB.");
        Streaming?.Validate();
        Window?.Validate();
    }

    internal string? Problem(ExportInputs plan)
    {
        if (RequireAudio && plan.Audio==null) return "This profile requires a sound bank.";
        if (MinimumLevels>plan.Levels.Length) return $"Register at least {MinimumLevels} additional levels for {Name}.";
        if (Streaming!=null)
        {
            if (plan.Estimate==null) return "Indexed export requires a model or character library.";
            return plan.Estimate.Problem(Streaming);
        }
        return null;
    }
}

internal sealed record WindowsSettings(int Format,string Default,WindowsProfile[] Profiles)
{
    internal static WindowsSettings Starter=>new(1,"Windows",[new("Windows",false,false,0,0,null),
        new("Release",true,false,0,0,null)]);
    internal void Validate()
    {
        if (Format!=1 || Profiles is not {Length:>0 and <=32} || Profiles.Any(x=>x==null))
            throw new InvalidDataException("Expected Windows settings format 1 with 1–32 profiles.");
        var names=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var profile in Profiles)
        {
            profile.Validate();
            if (!names.Add(profile.Name)) throw new InvalidDataException("Duplicate Windows profile. "+profile.Name);
        }
        _=Select(Default);
    }
    internal WindowsProfile Select(string? name)=>Profiles.SingleOrDefault(p=>p.Name==(name ?? Default)) ??
        throw new InvalidDataException("Choose an existing Windows profile. "+(name ?? Default));
}

internal sealed record WindowsSettingsFile(string Digest,WindowsSettings Settings);

internal sealed partial class GameWorkspace
{
    internal const string WindowsFile="ProjectSettings/Windows.json";
    private static readonly JsonSerializerOptions SettingsFormat=new()
    {
        PropertyNamingPolicy=JsonNamingPolicy.CamelCase,AllowDuplicateProperties=false,
        RespectNullableAnnotations=true,RespectRequiredConstructorParameters=true,WriteIndented=true,MaxDepth=8,
        UnmappedMemberHandling=JsonUnmappedMemberHandling.Disallow
    };
    private DiskScene? priorSettings;
    private static string WindowsPath(string root)
    {
        Regular(root,true);
        string folder=Path.Combine(root,"ProjectSettings");
        if (Path.Exists(folder)) Regular(folder,true);
        return Path.Combine(folder,"Windows.json");
    }
    internal static WindowsSettingsFile ReadProfiles(string root)
    {
        string path=WindowsPath(root);
        if (!Path.Exists(path)) return new("absent",WindowsSettings.Starter);
        var bytes=ReadFile(path,65536);
        var data=JsonSerializer.Deserialize<WindowsSettings>(bytes,SettingsFormat) ??
            throw new InvalidDataException("Empty Windows settings.");
        data.Validate();
        return new(Convert.ToHexString(SHA256.HashData(bytes)),data);
    }
    internal WindowsSettingsFile WriteProfiles(WindowsSettings next,string expected,CancellationToken cancel,Action check)
    {
        next.Validate();
        var bytes=JsonSerializer.SerializeToUtf8Bytes(next,SettingsFormat);
        if (bytes.Length>65536) throw new InvalidDataException("Build profiles exceed 64 KiB.");
        using var lease=Lease();
        var current=ReadProfiles(Root);
        if (current.Digest!=expected) throw new IOException("Build profiles changed. Reload and review your changes.");
        cancel.ThrowIfCancellationRequested();
        check();
        Directory.CreateDirectory(Path.Combine(Root,"ProjectSettings"));
        string path=WindowsPath(Root);
        if (expected=="absent") priorSettings=SceneStorage.Create(path,stream=>stream.Write(bytes),cancel);
        else if (Convert.ToHexString(SHA256.HashData(bytes))!=expected)
        {
            var result=SceneStorage.UpdateScript(priorSettings?.Digest==expected ? priorSettings : new(path,expected),bytes,cancel);
            priorSettings=result.Scene;
            if (result.Warning!=null) throw new IOException(result.Warning);
        }
        var actual=ReadProfiles(Root);
        if (actual.Digest!=Convert.ToHexString(SHA256.HashData(bytes))) throw new IOException("Concurrent change to build profiles.");
        return actual;
    }

    private ExportInputs IncludeProfiles(ExportInputs plan)
    {
        var settings=ReadProfiles(Root);
        if (settings.Digest=="absent") return plan;
        using var hash=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        hash.AppendData("Cosmic.Export.Windows.1"u8);
        hash.AppendData(Convert.FromHexString(plan.Digest));
        hash.AppendData(Convert.FromHexString(settings.Digest));
        return plan with {Digest=Convert.ToHexString(hash.GetHashAndReset())};
    }
}
