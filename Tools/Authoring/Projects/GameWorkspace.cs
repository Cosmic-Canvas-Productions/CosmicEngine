using System.Text.Json;

namespace Cosmic.Tools;

internal enum ProjectTemplate { Empty, DeskFan, Balance }

// The project describes a fixed layout. A manifest cannot point the
// editor at another project, choose an executable or supply build flags.
internal sealed partial class GameWorkspace
{
    internal const string FileName="Game.cosmicproject";
    private const int Version=1;
    internal string Root { get; }
    internal string Name { get; }
    internal Guid Id { get; }
    internal bool Imported { get; }
    // Explicit character projects keep their requested budgets. Ordinary
    // libraries infer motion from the accepted recipe. A model addition
    // can then publish files and metadata through one recipe switch.
    private readonly GameAnimation? declaredAnimation;
    private volatile bool libraryMotion;
    internal bool CharacterProject=>declaredAnimation!=null;
    internal GameAnimation? Animation=>declaredAnimation ?? (libraryMotion ? GameAnimation.Default : null);
    internal void UpdateLibraryMotion(bool active)
    {
        if (EditableLibrary && !CharacterProject) libraryMotion=active;
    }

    internal static bool HasMotion(JsonElement recipe)
    {
        if (recipe.ValueKind!=JsonValueKind.Object || !recipe.TryGetProperty("sources",out var sources) ||
            sources.ValueKind!=JsonValueKind.Array) throw new InvalidDataException("Invalid library sources");
        foreach (var source in sources.EnumerateArray())
            if (source.ValueKind==JsonValueKind.Object && source.TryGetProperty("character",out _)) return true;
        return false;
    }
    internal bool EditableLibrary { get; }
    internal string? Motion=>Animation!=null && !EditableLibrary ? Path.Combine(Root,BuiltGame.Motion) : null;
    private static readonly JsonSerializerOptions MotionFormat=new()
    {
        PropertyNamingPolicy=JsonNamingPolicy.CamelCase, AllowDuplicateProperties=false,
        RespectRequiredConstructorParameters=true, WriteIndented=true
    };
    internal string Manifest=>Path.Combine(Root,FileName);
    internal string Scene=>Path.Combine(Root,"Assets","Game.scene.json");
    internal string Assets=>Animation!=null && !EditableLibrary ? Path.Combine(Root,BuiltGame.Pack) :
        Path.Combine(Root,"Assets",Imported ? "Game.library.json" : "Game.assets.json");
    internal string Saves=>Path.Combine(Root,"Scenes");
    internal string Scripts=>Path.Combine(Root,"Scripts");
    internal string ProjectFile=>Path.Combine(Root,"Game.csproj");
    internal string Api=>Path.Combine(Root,"API","Cosmic.dll");
    internal string AssemblyPath=>Path.Combine(Root,"bin","Release","net10.0","Game.dll");
    internal string Cache=>Path.Combine(Root,"Library");
    internal string ViewCache=>Path.Combine(Cache,"Viewport");
    internal string ExportFolder=>Path.Combine(Root,"Builds");

    internal CheckpointStore Checkpoints(uint slot,bool writable,string? profile=null)
    {
        Regular(Root,true);
        string directory=Path.Combine(Root,"UserData");
        Directory.CreateDirectory(directory);
        Regular(directory,true);
        var target=profile==null ? new GameSaveSlot(directory,Id,slot) : GameSaveSlot.OpenProfile(directory,profile,Id,slot);
        return new CheckpointStore(target,writable);
    }

    private GameWorkspace(string root,string name,Guid id,bool imported,GameAnimation? animation=null,
                          bool packed=false)
    {
        if (string.IsNullOrWhiteSpace(name) || name.Length>80 || name.Any(char.IsControl) ||
            name.Trim()!=name || id==Guid.Empty)
            throw new InvalidDataException("A project needs a name of 1–80 characters and a unique ID");
        (Root,Name,Id,Imported)=(root,name,id,imported);
        declaredAnimation=animation;
        EditableLibrary=imported && !packed;
    }

    private static void Regular(string path,bool directory=false)
    {
        var attrs=File.GetAttributes(path);
        if ((attrs&FileAttributes.ReparsePoint)!=0 || directory!=((attrs&FileAttributes.Directory)!=0))
            throw new IOException("Expected a regular project "+(directory ? "directory" : "file")+" at "+path);
    }

    private static byte[] ReadFile(string path,int limit)
    {
        Regular(path);
        using var input=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.Read|FileShare.Delete);
        if (input.Length>limit) throw new InvalidDataException($"File is larger than {limit} bytes. {path}");
        var bytes=GC.AllocateUninitializedArray<byte>((int)input.Length);
        input.ReadExactly(bytes);
        return bytes;
    }

    internal static GameWorkspace Open(string file)
    {
        var game=ReadLayout(file);
        _=ProjectVersion.ReadFor(game);
        return game;
    }

    // Policy belongs at the execution boundary. Inspectors can describe a
    // different installation without loading or compiling the project.
    internal static GameWorkspace OpenForUse(string file)
    {
        var game=ReadLayout(file);
        ProjectVersion.ReadFor(game)?.CheckOpen(game);
        return game;
    }

    // Discovery and upgrade planning use exactly the normal manifest and
    // layout checks without selecting a runtime or starting project code.
    internal static GameWorkspace ReadLayout(string file)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(file);
        string resolved=Path.GetFullPath(file);
        if (Directory.Exists(resolved)) resolved=Path.Combine(resolved,FileName);
        if (!Path.GetFileName(resolved).Equals(FileName,OperatingSystem.IsWindows() ?
                StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal))
            throw new InvalidDataException($"Open a {FileName} file or the folder containing it");
        string root=Path.GetDirectoryName(resolved)!;
        Regular(root,true);
        using var json=JsonDocument.Parse(ReadFile(resolved,16*1024),new JsonDocumentOptions{ MaxDepth=4,AllowDuplicateProperties=false });
        if (json.RootElement.ValueKind!=JsonValueKind.Object)
            throw new InvalidDataException("Expected a Cosmic project");
        var names=new HashSet<string>(StringComparer.Ordinal);
        string? title=null,content=null;
        GameAnimation? animation=null;
        Guid id=default;
        int version=0;
        foreach (var property in json.RootElement.EnumerateObject())
        {
            if (!names.Add(property.Name)) throw new InvalidDataException("Duplicate project property "+property.Name);
            var value=property.Value;
            switch (property.Name)
            {
                case "cosmicProject" when value.ValueKind==JsonValueKind.Number && value.TryGetInt32(out version): break;
                case "id" when value.ValueKind==JsonValueKind.String && value.TryGetGuid(out id): break;
                case "name" when value.ValueKind==JsonValueKind.String: title=value.GetString(); break;
                case "content" when value.ValueKind==JsonValueKind.String: content=value.GetString(); break;
                case "animation" when value.ValueKind==JsonValueKind.Object:
                    animation=value.Deserialize<GameAnimation>(MotionFormat);
                    break;
                default: throw new InvalidDataException("Unknown or invalid project property "+property.Name);
            }
        }
        if (version!=Version || title==null || content is not ("catalog" or "library" or "character" or "characterLibrary") ||
            (content is "character" or "characterLibrary")!=(animation!=null))
            throw new InvalidDataException("Incomplete or unsupported Cosmic project");
        animation?.Validate(false);
        var result=new GameWorkspace(root,title,id,content!="catalog",animation,packed:content=="character");
        Regular(Path.Combine(root,"Assets"),true);
        Regular(result.Scene);
        Regular(result.Assets);
        if (result.EditableLibrary && !result.CharacterProject)
        {
            try
            {
                using var recipe=JsonDocument.Parse(ReadFile(result.Assets,Project.MaximumRecipeBytes),
                    new JsonDocumentOptions {AllowDuplicateProperties=false});
                result.UpdateLibraryMotion(HasMotion(recipe.RootElement));
            }
            catch (JsonException error)
            {
                throw new InvalidDataException($"Invalid library recipe at {result.Assets}. {error.Message}",error);
            }
        }
        if (result.Motion is {} motion) Regular(motion);
        Regular(result.ProjectFile);
        Regular(Path.Combine(root,"API"),true);
        Regular(result.Api);
        Regular(result.Scripts,true);
        Regular(result.Saves,true);
        return result;
    }

    private static Stream Resource(string name)=>
        typeof(GameWorkspace).Assembly.GetManifestResourceStream("Cosmic.Templates."+name) ??
        throw new InvalidOperationException("Missing project template "+name);

    private static void Install(string resource,string path)
    {
        using var input=Resource(resource);
        using var output=new FileStream(path,FileMode.CreateNew,FileAccess.Write,FileShare.None);
        input.CopyTo(output);
        output.Flush(true);
    }

    // Keep an incomplete project private. An import or template must
    // finish before the project appears at the requested destination.
    private sealed class Creation : IDisposable
    {
        internal GameWorkspace Game { get; }
        private readonly GameWorkspace target;
        private bool published;

        internal Creation(string destination,string name,bool imported,GameAnimation? animation=null)
        {
            ArgumentException.ThrowIfNullOrWhiteSpace(destination);
            string path=Path.TrimEndingDirectorySeparator(Path.GetFullPath(destination));
            string? parent=Path.GetDirectoryName(path);
            if (parent==null || !Directory.Exists(parent))
                throw new DirectoryNotFoundException("Choose a parent folder that already exists");
            if (Path.Exists(path)) throw new IOException("Choose a new project folder");
            target=new GameWorkspace(path,name,Guid.NewGuid(),imported,animation);
            Game=new GameWorkspace(Path.Combine(parent,".cosmic-create-"+Guid.NewGuid().ToString("N")),
                name,target.Id,imported,animation);
            Directory.CreateDirectory(Game.Root);
        }

        internal GameWorkspace Publish(CancellationToken cancel)
        {
            cancel.ThrowIfCancellationRequested();
            Directory.CreateDirectory(Path.Combine(Game.Root,"API"));
            Directory.CreateDirectory(Game.Saves);
            File.WriteAllBytes(Path.Combine(Game.Saves,".gitkeep"),[]);
            Directory.CreateDirectory(Game.Scripts);
            if (Game.EditableLibrary)
            {
                Directory.CreateDirectory(Game.Incoming);
                File.WriteAllBytes(Path.Combine(Game.Scripts,".gitkeep"),[]);
            }
            Install("Game.csproj",Game.ProjectFile);
            File.Copy(typeof(Behaviour).Assembly.Location,Game.Api);
            File.WriteAllText(Path.Combine(Game.Root,".gitignore"),"/bin/\n/obj/\n/Library/\n/Builds/\n/UserData/\n/Scenes/.cosmic-recovery/\n*.cosmic-lock\n*.bak\n");
            using (var file=new FileStream(Game.Manifest,FileMode.CreateNew,FileAccess.Write,FileShare.None))
            {
                if (Game.CharacterProject)
                    JsonSerializer.Serialize(file,new {cosmicProject=Version,id=Game.Id,name=Game.Name,
                        content="characterLibrary",animation=Game.Animation},MotionFormat);
                else
                    JsonSerializer.Serialize(file,new {cosmicProject=Version,id=Game.Id,name=Game.Name,
                        content=Game.Imported ? "library" : "catalog"},new JsonSerializerOptions{WriteIndented=true});
                file.Flush(true);
            }
            ProjectVersion.PinNew(Game);
            // Indexing a file can transiently block the publish rename on
            // Windows. Never merge with an existing destination or retry
            // a content, metadata or compatibility failure.
            for (int attempt=0;;attempt++)
            {
                cancel.ThrowIfCancellationRequested();
                if (Path.Exists(target.Root)) throw new IOException("Choose a new project folder");
                var checkedProject=OpenForUse(Game.Root);
                target.UpdateLibraryMotion(checkedProject.Animation!=null);
                cancel.ThrowIfCancellationRequested();
                try {Directory.Move(Game.Root,target.Root);break;}
                catch (Exception e) when (attempt<6 && OperatingSystem.IsWindows() &&
                    e is IOException or UnauthorizedAccessException &&
                    unchecked((uint)e.HResult) is 0x80070005 or 0x80070020 or 0x80070021 &&
                    !Path.Exists(target.Root) && Directory.Exists(Game.Root))
                {
                    if (cancel.WaitHandle.WaitOne(16<<attempt)) cancel.ThrowIfCancellationRequested();
                }
            }
            published=true;
            return target;
        }

        public void Dispose()
        {
            if (published || !Directory.Exists(Game.Root)) return;
            Regular(Game.Root,true);
            Directory.Delete(Game.Root,true);
        }
    }

    // Kept for compatibility checks against existing catalog games. New
    // projects use CreateTemplate and have editable model sources.
    internal static GameWorkspace Create(string destination,string name,ProjectTemplate template,
        CancellationToken cancel=default)
    {
        if (!Enum.IsDefined(template)) throw new ArgumentOutOfRangeException(nameof(template));
        cancel.ThrowIfCancellationRequested();
        using var draft=new Creation(destination,name,false);
        var pending=draft.Game;
        Directory.CreateDirectory(Path.Combine(pending.Root,"Assets"));
        Directory.CreateDirectory(pending.Scripts);
        Install("Gallery.json",pending.Assets);
        pending.InstallStarter(template);
        return draft.Publish(cancel);
    }

    private void InstallStarter(ProjectTemplate template)
    {
        if (template==ProjectTemplate.Balance)
        {
            Install("Balance.json",Scene);
            Install("Beam.cs",Path.Combine(Scripts,"Beam.cs"));
            Install("Markers.cs",Path.Combine(Scripts,"Markers.cs"));
        }
        else if (template==ProjectTemplate.DeskFan)
        {
            Install("Fan.json",Scene);
            Install("Rotor.cs",Path.Combine(Scripts,"Rotor.cs"));
        }
        else Install("Empty.json",Scene);
    }
}
