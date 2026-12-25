using System.Globalization;
using System.Text;
using System.Text.Json;
using static Cosmic.Tools.Metadata;

namespace Cosmic.Tools;

internal sealed class UnsupportedProject(string message) : Exception(message);

internal sealed record ProjectInspection(string Root,Guid Id,string Name,int ProjectFormat,int SceneFormat,
    string Content,int ContentFormat,int? MotionFormat,int Levels,int Prefabs,string ApiHash,
    string[] Required,ProjectVersion? Version,string? UiHash=null)
{
    internal static string Kind(GameWorkspace game)=>game.CharacterProject ? "character" : game.Imported ? "library" : "catalog";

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

    private static int Header(string file,ReadOnlySpan<byte> tag,int maximum,bool ascii=false)
    {
        Span<byte> bytes=stackalloc byte[8];
        using var stream=Metadata.Read(file,long.MaxValue);
        stream.ReadExactly(bytes);
        int version=bytes[^1]-(ascii ? '0' : 0);
        if (tag.Length!=7 || !bytes.StartsWith(tag) || version<1 || version>maximum)
            throw new UnsupportedProject("Unrecognized binary format in "+Path.GetFileName(file));
        return version;
    }

    private static int Scene(string path,HashSet<string> required)
    {
        using var doc=Document(path);
        var root=doc.RootElement;
        int format=Format(root,"cosmicScene",11);
        Require(root.TryGetProperty("objects",out var objects) && objects.ValueKind==JsonValueKind.Array,
            "Missing scene objects");
        if (root.TryGetProperty("physics",out _)) required.Add("physics");
        foreach (var item in objects.EnumerateArray())
        {
            Require(item.ValueKind==JsonValueKind.Object,"Invalid scene object");
            if (item.TryGetProperty("body",out _)) required.Add("physics");
            if (item.TryGetProperty("particles",out _)) required.Add("gpu-particles");
        }
        return format;
    }

    // Only bounded, relative names below Assets can be inspected. Recheck
    // every directory before reading a dependency. Never follow a URL.
    internal static string Source(string assets,string? name)
    {
        if (string.IsNullOrEmpty(name) || Encoding.UTF8.GetByteCount(name)>2048 || name.Contains('\\') || name.Contains(':'))
            throw new InvalidDataException("Invalid model source path");
        string path=assets;
        var parts=name.Split('/');
        for (int i=0;i<parts.Length;i++)
        {
            string part=parts[i];
            Require(LocalName(part),"Unsafe model source path");
            path=Path.Combine(path,part);
            Regular(path,i!=parts.Length-1);
        }
        return path;
    }

    // Native localUri permits leading "./" segments, including an escaped
    // dot, but never escaped separators, remote URLs, queries or parents.
    internal static string LocalUri(string uri)
    {
        Require(uri.Length is >0 and <=6144 && !uri.Contains('?') && !uri.Contains('#'),"Invalid glTF file URI");
        var data=Encoding.UTF8.GetBytes(uri);
        Require(data.Length<=6144,"Oversized glTF file URI");
        int count=0;
        for (int i=0;i<data.Length;i++)
        {
            byte c=data[i];
            if (c=='%')
            {
                if (i+2>=data.Length || !byte.TryParse(data.AsSpan(i+1,2),NumberStyles.AllowHexSpecifier,
                        CultureInfo.InvariantCulture,out c) || c=='/' || c=='\\')
                    throw new InvalidDataException("Unsafe percent escape in glTF URI");
                i+=2;
            }
            data[count++]=c;
        }
        int start=0;
        while (start+1<count && data[start]=='.' && data[start+1]=='/') start+=2;
        return new UTF8Encoding(false,true).GetString(data,start,count-start);
    }

    private static void Library(string assets,Guid project,JsonElement json,long recipeBytes)
    {
        if (!json.TryGetProperty("sources",out var sources) || sources.ValueKind!=JsonValueKind.Array ||
            sources.GetArrayLength() is <1 or >=16384) throw new InvalidDataException("Invalid library sources");
        HashSet<string> visited=new(Paths);
        long total=recipeBytes;
        void Include(string path,long limit)
        {
            long length=new FileInfo(path).Length;
            Require(length>0 && length<=limit,"Empty or oversized model input "+path);
            if (!visited.Add(path)) return;
            total=checked(total+length);
            Require(visited.Count<ModelInputs.MaximumFiles && total<=ModelInputs.MaximumTotal,
                "The selected source set exceeds the library budget");
        }
        foreach (var item in sources.EnumerateArray())
        {
            if (item.ValueKind!=JsonValueKind.Object || !item.TryGetProperty("file",out var file) ||
                file.ValueKind!=JsonValueKind.String) throw new InvalidDataException("Missing library source path");
            if (item.TryGetProperty("model",out var metadata))
                Require(metadata.TryGetProperty("project",out var owner) &&
                    Guid.TryParseExact(owner.GetString(),"N",out var id) && id==project,
                    "Imported model belongs to a different project");
            string model=Source(assets,file.GetString());
            Include(model,ModelInputs.MaximumSource);
            foreach (string name in ModelInputs.Dependencies(model,item))
                Include(Source(Path.GetDirectoryName(model)!,name),ModelInputs.MaximumSource);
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
        if (game.Motion is {} packedMotion)
        {
            data=Header(game.Assets,"COSPACK"u8,21);
            motion=Header(packedMotion,"COSRIG\0"u8,15);
        }
        else
        {
            using var metadata=Document(game.Assets,game.Imported ? Project.MaximumRecipeBytes : 32<<20);
            var json=metadata.RootElement;
            data=Format(json,game.Imported ? "cosmicLibrary" : "cosmicAssets",2);
            if (game.Imported)
            {
                // Publication follows successful native import. Do not reparse
                // potentially large model inputs to create a new project's pin.
                Library(assets,game.Id,json,new FileInfo(game.Assets).Length);
                bool animated=GameWorkspace.HasMotion(json);
                Require(animated==(game.Animation!=null),"The character selection and project type disagree");
                if (animated) required.UnionWith(["library","character"]);
                if (json.TryGetProperty("lastMaterial",out _)) required.Add("retired-material-ids");
            }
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
                // A stored prefab can be the only asset using a newer
                // component, even before its first placement in a level.
                int prefabVersion=Format(item.RootElement,"cosmicPrefab",8);
                if (prefabVersion>=5 && item.RootElement.TryGetProperty("objects",out var prefabObjects) &&
                    prefabObjects.ValueKind==JsonValueKind.Array &&
                    prefabObjects.EnumerateArray().Any(row=>row.ValueKind==JsonValueKind.Object && row.TryGetProperty("particles",out _)))
                    required.Add("gpu-particles");
                scene=Math.Max(scene,prefabVersion switch {8=>11,7=>10,6=>9,5=>8,4=>7,3=>6,2=>5,_=>1});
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
                // SoundBank encodes the final format digit as ASCII. Both
                // resident and aligned banks are readable by the runtime.
                Header(game.AudioFile,"CAUDIO0"u8,2,ascii:true);
                required.Add("audio");
            }
        }
        string ui=Path.Combine(root,"API","Cosmic.UI.dll");
        string? uiHash=Exists(ui) ? HashFile(ui) : null;
        if (uiHash!=null) required.Add("game-ui");
        return new(root,game.Id,game.Name,1,scene,content,data,motion,levels,prefabs,HashFile(game.Api),
            required.Order(StringComparer.Ordinal).ToArray(),version,uiHash);
    }
}
