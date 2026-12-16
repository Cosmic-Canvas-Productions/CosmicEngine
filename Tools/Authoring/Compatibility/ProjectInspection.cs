using System.Text.Json;
using static Cosmic.Tools.Metadata;

namespace Cosmic.Tools;

internal sealed class UnsupportedProject(string message) : Exception(message);

internal sealed record ProjectInspection(string Root,Guid Id,string Name,int ProjectFormat,int SceneFormat,
    string Content,int ContentFormat,int? MotionFormat,int Levels,int Prefabs,string ApiHash,
    string[] Required,ProjectVersion? Version)
{
    internal static string Kind(GameWorkspace game)=>game.Animation!=null ? "character" : game.Imported ? "library" : "catalog";

    private static JsonDocument Document(string path,int bound=64<<20) =>
        JsonDocument.Parse(Bytes(path,bound),new JsonDocumentOptions { MaxDepth=48,AllowDuplicateProperties=false });

    private static int Format(JsonElement json,string key,int highest)
    {
        if (json.ValueKind!=JsonValueKind.Object || !json.TryGetProperty(key,out var property) ||
            property.ValueKind!=JsonValueKind.Number || !property.TryGetInt32(out var number) || number<1)
            throw new InvalidDataException("Invalid "+key+" format");
        if (number>highest) throw new UnsupportedProject($"Unsupported {key} format {number}");
        return number;
    }

    private static int Header(string file,ReadOnlySpan<byte> tag,int maximum=0)
    {
        Span<byte> bytes=stackalloc byte[8];
        using var stream=Metadata.Read(file,long.MaxValue);
        stream.ReadExactly(bytes);
        if (tag.Length==8 && bytes.SequenceEqual(tag)) return 1;
        if (tag.Length!=7 || !bytes.StartsWith(tag) || bytes[^1]<1 || bytes[^1]>maximum)
            throw new UnsupportedProject("Unrecognized binary format in "+Path.GetFileName(file));
        return bytes[^1];
    }

    private static int Scene(string path,HashSet<string> required)
    {
        using var doc=Document(path);
        var root=doc.RootElement;
        int format=Format(root,"cosmicScene",4);
        Require(root.TryGetProperty("objects",out var objects) && objects.ValueKind==JsonValueKind.Array,
            "Missing scene objects");
        if (root.TryGetProperty("physics",out _)) required.Add("physics");
        foreach (var item in objects.EnumerateArray())
        {
            Require(item.ValueKind==JsonValueKind.Object,"Invalid scene object");
            if (item.TryGetProperty("body",out _)) required.Add("physics");
        }
        return format;
    }

    // Only bounded, relative names below Assets can be inspected. Recheck
    // every directory before reading a dependency. Never follow a URL.
    private static string Source(string assets,string? name)
    {
        if (string.IsNullOrEmpty(name) || name.Length>1024 || name.Contains('\\') || name.Contains(':'))
            throw new InvalidDataException("Invalid model source path");
        string path=assets;
        var parts=name.Split('/');
        for (int i=0;i<parts.Length;i++)
        {
            string part=parts[i];
            Require(part.Length!=0 && part!="." && part!=".." && part.TrimEnd(' ','.')==part &&
                !part.Any(char.IsControl) && part.IndexOfAny(Path.GetInvalidFileNameChars())<0,"Unsafe model source path");
            path=Path.Combine(path,part);
            Regular(path,i!=parts.Length-1);
        }
        return path;
    }

    private static void Library(string assets,JsonElement json)
    {
        if (!json.TryGetProperty("sources",out var sources) || sources.ValueKind!=JsonValueKind.Array ||
            sources.GetArrayLength() is <1 or >4096) throw new InvalidDataException("Invalid library sources");
        foreach (var item in sources.EnumerateArray())
        {
            if (item.ValueKind!=JsonValueKind.Object || !item.TryGetProperty("file",out var file) ||
                file.ValueKind!=JsonValueKind.String) throw new InvalidDataException("Missing library source path");
            string model=Source(assets,file.GetString());
            if (!Path.GetExtension(model).Equals(".gltf",StringComparison.OrdinalIgnoreCase)) continue;
            using var gltf=Document(model);
            foreach (var name in new[]{"buffers","images"})
            {
                if (!gltf.RootElement.TryGetProperty(name,out var entries)) continue;
                Require(entries.ValueKind==JsonValueKind.Array,"Invalid glTF "+name);
                foreach (var entry in entries.EnumerateArray())
                {
                    if (!entry.TryGetProperty("uri",out var field)) continue;
                    string uri=field.GetString() ?? throw new InvalidDataException("Missing glTF dependency");
                    if (!uri.StartsWith("data:",StringComparison.OrdinalIgnoreCase))
                        Source(Path.GetDirectoryName(model)!,Uri.UnescapeDataString(uri));
                }
            }
        }
    }

    internal static ProjectInspection Inspect(string input)
    {
        string path=Path.GetFullPath(input);
        if (!Directory.Exists(path) && !Path.GetFileName(path).Equals(GameWorkspace.FileName,StringComparison.OrdinalIgnoreCase))
            throw new FileNotFoundException("Choose a project directory or "+GameWorkspace.FileName,input);
        string root=DirectoryPath(Directory.Exists(path) ? path : Path.GetDirectoryName(path)!);
        string file=Path.Combine(root,GameWorkspace.FileName);
        using (var manifest=Document(file,16*1024)) Format(manifest.RootElement,"cosmicProject",1);
        var game=GameWorkspace.ReadLayout(root);
        var version=ProjectVersion.ReadFor(game);
        string content=Kind(game);
        var required=new HashSet<string>(StringComparer.Ordinal){content};
        if (version!=null) required.UnionWith(version.Requirements.Required);
        string assets=Path.Combine(root,"Assets");
        int data;
        int? motion=null;
        if (game.Animation!=null)
        {
            data=Header(game.Assets,"COSPACK"u8,3);
            motion=Header(game.Motion,"COSRIG\0"u8,2);
        }
        else
        {
            using var metadata=Document(game.Assets);
            var json=metadata.RootElement;
            data=Format(json,game.Imported ? "cosmicLibrary" : "cosmicAssets",2);
            if (game.Imported) Library(assets,json);
            else Require(json.TryGetProperty("meshes",out var meshes) && meshes.ValueKind==JsonValueKind.Array &&
                json.TryGetProperty("materials",out var materials) && materials.ValueKind==JsonValueKind.Array,
                "Invalid gallery catalog");
        }
        int scene=Scene(game.Scene,required);
        int levels=0;
        if (LevelLibrary.Discover(assets) is {} index)
        {
            required.Add("levels");
            string folder=DirectoryPath(Path.Combine(assets,LevelLibrary.Folder));
            foreach (var level in index.Levels)
            {
                scene=Math.Max(scene,Scene(Path.Combine(folder,LevelLibrary.Leaf(level.Id)),required));
                levels++;
            }
        }
        int prefabs=0;
        if (Exists(game.Prefabs))
        {
            Regular(game.Prefabs,true);
            foreach (var prefab in Directory.EnumerateFiles(game.Prefabs,"*.cosmicprefab",new EnumerationOptions
                { AttributesToSkip=0,IgnoreInaccessible=false,MatchCasing=MatchCasing.CaseInsensitive }))
            {
                Require(++prefabs<=GameWorkspace.MaximumPrefabs,"Prefab count exceeds the project limit");
                Require(prefab.EndsWith(".cosmicprefab",StringComparison.Ordinal),"Use lowercase prefab extensions");
                using var item=Document(prefab);
                Format(item.RootElement,"cosmicPrefab",1);
                Require(item.RootElement.TryGetProperty("project",out var owner) &&
                    owner.ValueKind==JsonValueKind.String && Guid.TryParseExact(owner.GetString(),"N",out var id) &&
                    id==game.Id,
                    "Prefab belongs to a different project");
                required.Add("prefabs");
            }
        }
        if (Exists(Path.GetDirectoryName(game.AudioFile)!))
        {
            Regular(Path.GetDirectoryName(game.AudioFile)!,true);
            if (Exists(game.AudioFile))
            {
                Header(game.AudioFile,"CAUDIO01"u8);
                required.Add("audio");
            }
        }
        return new(root,game.Id,game.Name,1,scene,content,data,motion,levels,prefabs,HashFile(game.Api),
            required.Order(StringComparer.Ordinal).ToArray(),version);
    }
}
