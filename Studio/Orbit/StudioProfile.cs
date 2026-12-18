using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace Cosmic.Studio;

internal sealed partial class StudioProfile
{
    internal string Root {get;}
    internal string Workspace {get;}
    internal string Key {get;}
    internal static readonly JsonSerializerOptions Json=new(JsonSerializerDefaults.Web)
    {
        WriteIndented=true,AllowDuplicateProperties=false,MaxDepth=48
    };
    internal StudioProfile(Options options)
    {
        string root=options.Profile ?? (options.Check is { } folder ?
            Path.Combine(folder,"LocalProfile") :
            Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"Cosmic","Studio"));
        Root=Path.GetFullPath(root);
        if (options.Workspace is { } project &&
            !Path.GetRelativePath(project.Root,Root).StartsWith(".."+Path.DirectorySeparatorChar,StringComparison.Ordinal) &&
            !Path.IsPathRooted(Path.GetRelativePath(project.Root,Root)))
            throw new InvalidDataException("Keep the Studio profile outside the game.");
        string path=Path.TrimEndingDirectorySeparator(Path.GetFullPath(options.Workspace?.Root ?? options.Scene));
        string scope=options.Workspace?.Id.ToString("N") ?? "scene";
        Key=scope+"-"+Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(path.ToUpperInvariant())))[..24];
        Workspace=Path.Combine(Root,"Workspaces",Key);
    }
    internal static T? Read<T>(string file)
    {
        if (!File.Exists(file)) return default;
        using var stream=new FileStream(file,FileMode.Open,FileAccess.Read,FileShare.Read|FileShare.Delete);
        if (stream.Length>4*1024*1024) throw new InvalidDataException("Oversized preference file.");
        return JsonSerializer.Deserialize<T>(stream,Json);
    }
    internal static void Store<T>(string file,T value,string? backup=null)
    {
        var path=Path.GetDirectoryName(file)!;
        Directory.CreateDirectory(path);
        string temporary=Path.Combine(path,"."+Guid.NewGuid().ToString("N")+".part");
        try
        {
            using (var stream=new FileStream(temporary,FileMode.CreateNew,FileAccess.Write,FileShare.None))
            {
                JsonSerializer.Serialize(stream,value,Json);
                if (stream.Length>4*1024*1024) throw new InvalidDataException("Preference file exceeds 4 MiB.");
                stream.Flush(true);
            }
            if (File.Exists(file)) File.Replace(temporary,file,backup ?? file+".previous");
            else File.Move(temporary,file);
        }
        finally { if (File.Exists(temporary)) File.Delete(temporary); }
    }
}
