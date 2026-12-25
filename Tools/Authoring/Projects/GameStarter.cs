using System.Text.Json;

namespace Cosmic.Tools;

// One list drives the editor, CLI and the inventory shipped with the kit.
// Each starter has editable sources. Named examples can supply their own
// glTF instead of generating primitives in the new project.
internal sealed record GameSource(string Name,string[] Scripts,string[] Textures)
{
    internal IEnumerable<string> Files=>Scripts.Concat(Textures).Concat(
        ["Game.library.json","Game.scene.json",Name+".gltf",Name+".bin"]);
}

internal sealed record GameStarter(string Id,string Name,string Description,bool Physics,ProjectTemplate? Template,
                                   GameSource? Source=null)
{
    private static readonly IReadOnlyList<GameStarter> Definitions=Array.AsReadOnly<GameStarter>(
    [
        new("desk-fan","Desk fan","Animated model with a C# component",false,ProjectTemplate.DeskFan),
        new("balance","Balance","Playable physics game with C# controls",true,ProjectTemplate.Balance),
        new("highline","Highline","Run, climb and jump between clock towers",true,null,
            new("Highline",["Courier.cs","WalkingMotor.cs","Costume.cs","Signals.cs"],
                ["Celadon.png","Ripple.png","Spun.png","Stars.png"])),
        new("moonwake","Moonwake","Catch lanterns in a nighttime canal",true,null,
            new("Moonwake",["Ferry.cs","Lantern.cs","Deck.cs"],
                ["Celadon.png","Ripple.png","Spun.png","Stars.png","Walnut.png"])),
        new("empty","Empty","A camera, editable primitives and no game scripts",false,ProjectTemplate.Empty)
    ]);

    private static string Tools=>GameWorkspace.ToolDirectory;
    private static string ArtRoot(GameSource art)=>Path.Combine(Tools,"Templates",art.Name);
    internal static IReadOnlyList<GameStarter> All=>Definitions.Where(starter=>
        starter.Source is not {} art || Directory.Exists(ArtRoot(art))).ToArray();

    internal string? Unavailable()
    {
        if (Physics && !File.Exists(Path.Combine(Tools,"CosmicPhysics.dll")))
            return Name+" requires a Studio kit or a managed kit built with physics";
        if (Template!=ProjectTemplate.Empty && !File.Exists(Path.Combine(Tools,OperatingSystem.IsWindows() ? "CosmicImport.exe" : "CosmicImport")))
            return "The kit is missing the model importer";
        if (Source is {} art)
        {
            string root=ArtRoot(art);
            foreach (string file in art.Files)
                if (!File.Exists(Path.Combine(root,file)))
                    return $"The kit is missing {file} from the {art.Name} source art";
        }
        return null;
    }

    internal static GameStarter Find(string id)=>All.FirstOrDefault(item=>item.Id==id) ??
        throw new ArgumentException("Choose a template from "+string.Join(", ",All.Select(item=>item.Id)));

    internal Task<GameWorkspace> Create(string destination,string name,CancellationToken cancel)
    {
        cancel.ThrowIfCancellationRequested();
        if (Unavailable() is {} issue) throw new InvalidOperationException(issue);
        if (Template is {} choice) return GameWorkspace.CreateTemplate(destination,name,choice,cancel);
        var art=Source ?? throw new InvalidOperationException("Missing the template definition");
        return GameWorkspace.FromTemplate(destination,name,art,Path.Combine(ArtRoot(art),art.Name+".gltf"),cancel);
    }

    internal static string Describe()=>JsonSerializer.Serialize(All.Select(starter=>new
    {
        id=starter.Id,name=starter.Name,description=starter.Description,requiresPhysics=starter.Physics,
        content="library",editableLibrary=true,available=starter.Unavailable()==null,
        unavailableReason=starter.Unavailable()
    }));
}

internal sealed partial class GameWorkspace
{
    internal static async Task<GameWorkspace> FromTemplate(string destination,string name,GameSource art,string path,
        CancellationToken cancel)
    {
        string folder=Metadata.DirectoryPath(Path.GetDirectoryName(path)!);
        Stream Open(string leaf)=>Metadata.Read(Path.Combine(folder,leaf),64L<<20);
        using var source=Open("Game.library.json");
        using var recipe=JsonDocument.Parse(source);
        var data=recipe.RootElement;
        var model=new ModelImport(path,data.GetProperty("textureSize").GetInt32(),data.GetProperty("chartDensity").GetSingle());
        var result=await ImportProject(destination,name,model,cancel,null,Configure).ConfigureAwait(false);
        return result.Workspace;

        void Configure(GameWorkspace game,JsonElement entry)
        {
            // The scripted layout addresses meshes and materials by ID.
            // Avoid binding it to an incompatible export of the source art.
            var expected=data.GetProperty("sources")[0];
            foreach (string key in new[]{"file","meshes","materials"})
                if (!JsonElement.DeepEquals(expected.GetProperty(key),entry.GetProperty(key)))
                    throw new InvalidDataException(art.Name+" art and template disagree on "+key);
            Regular(game.Scene);
            using (var scene=Open("Game.scene.json"))
            using (var output=new FileStream(game.Scene,FileMode.Truncate,FileAccess.Write,FileShare.None))
            {
                scene.CopyTo(output);
                output.Flush(true);
            }
            Directory.CreateDirectory(game.Scripts);
            foreach (string file in art.Scripts)
            {
                using var input=Open(file);
                using var copy=new FileStream(Path.Combine(game.Scripts,file),FileMode.CreateNew,FileAccess.Write,FileShare.None);
                input.CopyTo(copy);
                copy.Flush(true);
            }
        }
    }
}
