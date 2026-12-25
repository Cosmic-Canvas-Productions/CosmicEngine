using System.Text.Json;
using System.Text.Json.Serialization;

namespace Cosmic;

internal sealed record DataSource(string Source,string? Target=null,long? Bytes=null,string? Sha256=null);
internal sealed record DataManifest(int CosmicData,DataSource[] Files)
{
    private static readonly JsonSerializerOptions DataFormat=new()
    {
        PropertyNamingPolicy=JsonNamingPolicy.CamelCase,AllowDuplicateProperties=false,
        RespectRequiredConstructorParameters=true,RespectNullableAnnotations=true,MaxDepth=5,
        UnmappedMemberHandling=JsonUnmappedMemberHandling.Disallow
    };

    internal static DataManifest Parse(ReadOnlySpan<byte> source)
    {
        DataManifest? manifest;
        try { manifest=JsonSerializer.Deserialize<DataManifest>(source,DataFormat); }
        catch (JsonException e) { throw new InvalidDataException(GameResources.Descriptor+" · "+e.Message,e); }
        if (manifest is not { CosmicData:1, Files.Length:>0 and <=GameResources.MaximumFiles } ||
            manifest.Files.Any(item=>item==null))
            throw new InvalidDataException($"Use cosmicData 1 and 1–{GameResources.MaximumFiles} files in {GameResources.Descriptor}");
        var targets=manifest.Files.Select(item=>item.Target ?? item.Source).ToArray();
        GameResources.ValidateTargets(targets);
        foreach (var item in manifest.Files) GameResources.Parts(item.Source);
        return manifest;
    }
}

// One logical name works in Studio, a loose build and the published Player.
// Read the source manifest on demand so the editor can repair it in place.
// A built game only consults its validated list of published targets.
internal sealed record GameDataFiles(string Assets,string[]? Exported=null)
{
    private FileStream Read(string name)
    {
        string path=GameResources.Resolve(Assets,name);
        if ((File.GetAttributes(path)&(FileAttributes.ReparsePoint|FileAttributes.Directory))!=0)
            throw new InvalidDataException("A regular game data file is required. "+name);
        return new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.Read,4096,FileOptions.SequentialScan);
    }

    internal Stream Open(string target)
    {
        GameResources.Parts(target);
        if (Exported!=null)
        {
            if (Exported.Contains(target,StringComparer.Ordinal)) return Read(target);
            throw Missing(target);
        }
        using var description=Read(GameResources.Descriptor);
        if (description.Length>1<<20) throw new InvalidDataException("Game.data.json exceeds 1 MiB.");
        var bytes=new byte[description.Length];
        description.ReadExactly(bytes);
        var manifest=DataManifest.Parse(bytes);
        var item=manifest.Files.FirstOrDefault(e=>(e.Target ?? e.Source)==target) ?? throw Missing(target);
        var stream=Read(item.Source);
        try
        {
            if (stream.Length>GameResources.MaximumBytes || item.Bytes!=null && item.Bytes!=stream.Length)
                throw new InvalidDataException("Invalid length for game data "+target);
            if (item.Sha256!=null)
            {
                if (!string.Equals(item.Sha256,BuiltGame.Hash(stream,default),StringComparison.OrdinalIgnoreCase))
                    throw new InvalidDataException("Game data SHA-256 mismatch for "+target);
                stream.Position=0;
            }
            return stream;
        }
        catch { stream.Dispose();throw; }
    }

    private static FileNotFoundException Missing(string target)=>new("No game data target was declared for "+target,target);
}
