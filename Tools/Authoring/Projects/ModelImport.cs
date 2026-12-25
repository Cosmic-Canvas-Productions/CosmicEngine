using System.Diagnostics;
using System.Globalization;
using System.Text;
using System.Text.Json;

namespace Cosmic.Tools;

internal class ModelSelection
{
    internal string Source { get; }
    internal uint? Scene { get; }
    internal IReadOnlyList<string> Meshes { get; }

    internal ModelSelection(string source,uint? scene=null,IEnumerable<string>? meshes=null)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(source);
        Source=Path.GetFullPath(source);
        if (!ModelSource.Supports(Source)) throw new ArgumentException("Choose a local glTF, GLB, FBX or OBJ model.");
        var names=meshes?.ToArray() ?? [];
        if (names.Length>65_536) throw new ArgumentException("Too many selected meshes");
        var selected=new HashSet<string>(StringComparer.Ordinal);
        foreach (string mesh in names)
            if (string.IsNullOrEmpty(mesh) || mesh.Contains('\0') || !selected.Add(mesh))
                throw new ArgumentException("Choose a nonempty, unique name for each mesh");
        (Scene,Meshes)=(scene,Array.AsReadOnly(names));
    }
}

internal sealed class ModelImport : ModelSelection
{
    internal const int MaximumTextureSize=8192;
    internal int TextureSize { get; }
    internal float Density { get; }
    internal bool Approximate { get; }

    internal ModelImport(string source,int textureSize=512,float density=16,uint? scene=null,
                         bool approximate=false,IEnumerable<string>? meshes=null) : base(source,scene,meshes)
    {
        if (textureSize is <4 or >MaximumTextureSize)
            throw new ArgumentException($"Working texture size must be from 4 to {MaximumTextureSize} pixels");
        if (!float.IsFinite(density) || (density!=0 && density is <0.125f or >256))
            throw new ArgumentException("Use zero or 0.125 to 256 chart texels per metre");
        (TextureSize,Density,Approximate)=(textureSize,density,approximate);
    }

    internal static ModelImport Parse(string file,ReadOnlySpan<string> arguments)
    {
        const NumberStyles integer=NumberStyles.None;
        var inv=CultureInfo.InvariantCulture;
        int? size=null;
        float? density=null;
        uint? scene=null;
        bool approximate=false;
        List<string> meshes=[];
        for (int i=0;i<arguments.Length;++i)
        {
            var key=arguments[i];
            if (key=="--approximate" && !approximate) { approximate=true; continue; }
            if (++i==arguments.Length) throw new ArgumentException("Missing import option value");
            var value=arguments[i];
            switch (key)
            {
                case "--size" when size==null: size=int.Parse(value,integer,inv); break;
                case "--density" when density==null: density=float.Parse(value,NumberStyles.Float,inv); break;
                case "--scene" when scene==null: scene=uint.Parse(value,integer,inv); break;
                case "--mesh": meshes.Add(value); break;
                default: throw new ArgumentException("Unknown or repeated import option "+key);
            }
        }
        return new ModelImport(file,size ?? 512,density ?? 16,scene,approximate,meshes);
    }
}

internal sealed record ModelProject(GameWorkspace Workspace,string Summary,double ImportMilliseconds,
                                    int Meshes,int Materials,int TextureSize);

internal sealed partial class GameWorkspace
{
    internal static Task<ModelProject> FromModel(string destination,string name,ModelImport model,
        CancellationToken cancel=default,Action? staged=null)=>
        ImportProject(destination,name,model,cancel,staged,null);

    private static Task<ModelProject> ImportProject(string destination,string name,ModelImport model,
        CancellationToken cancel,Action? staged,Action<GameWorkspace,JsonElement>? setup)=>Task.Run(async ()=>
    {
        cancel.ThrowIfCancellationRequested();
        Regular(model.Source);
        using var draft=new Creation(destination,name,true);
        var game=draft.Game;
        var identity=Guid.NewGuid();
        using var normalized=await ModelSource.Prepare(model.Source,model.TextureSize,model.Approximate,cancel).ConfigureAwait(false);
        var content=await ProjectCompiler.Import(model,normalized.Path,game,identity,cancel).ConfigureAwait(false);
        if (content.ExitCode!=0)
            throw new InvalidDataException(content.Output.Length>0 ? content.Output : "The model importer could not read this source");
        cancel.ThrowIfCancellationRequested();
        // Display counts from the published recipe, independent of the
        // human-readable importer report and the current locale.
        using var recipe=JsonDocument.Parse(ReadFile(game.Assets,Project.MaximumRecipeBytes));
        int size=recipe.RootElement.GetProperty("textureSize").GetInt32();
        // Creation includes the same reusable assembly as a later
        // import. Refuse an incompatible or stale importer before
        // publishing the project.
        var entries=recipe.RootElement.GetProperty("sources");
        if (entries.GetArrayLength()!=1 || !entries[0].TryGetProperty("model",out var entry) ||
            entry.GetProperty("project").GetString()!=game.Id.ToString("N") ||
            entry.GetProperty("id").GetString()!=identity.ToString("N") ||
            entry.GetProperty("name").GetString()!=game.Name.Normalize() ||
            (entry.TryGetProperty("scene",out var index) ? index.GetUInt32() : (uint?)null)!=model.Scene)
            throw new InvalidDataException("The importer did not retain the selected model");
        int meshCount=0,materialCount=0;
        foreach (var source in entries.EnumerateArray())
        {
            meshCount+=source.GetProperty("meshes").GetArrayLength();
            materialCount+=source.GetProperty("materials").GetArrayLength();
        }
        game.UpdateLibraryMotion(HasMotion(recipe.RootElement));
        if (setup==null) Install("Move.cs",Path.Combine(game.Root,"Move.cs"));
        else setup(game,entries[0]);
        normalized.Originals?.Stage(game.Root,cancel);
        staged?.Invoke();
        var published=draft.Publish(cancel);
        return new ModelProject(published,normalized.Summary+content.Output,
            normalized.Milliseconds+content.Milliseconds,meshCount,materialCount,size);
    },cancel);
}

internal static partial class ProjectCompiler
{
    // Commands are built here and always run the kit's importer. Its
    // output folder belongs to a private, unpublished project.
    private static ProcessStartInfo Importer()
    {
        string tools=GameWorkspace.ToolDirectory;
        string program=Path.Combine(tools,OperatingSystem.IsWindows() ? "CosmicImport.exe" : "CosmicImport");
        if (!File.Exists(program)) throw new FileNotFoundException("The kit is missing the model importer",program);
        return new ProcessStartInfo(program)
        {
            WorkingDirectory=tools,UseShellExecute=false,CreateNoWindow=true,
            RedirectStandardInput=true,RedirectStandardOutput=true,RedirectStandardError=true,
            StandardOutputEncoding=Encoding.UTF8,StandardErrorEncoding=Encoding.UTF8
        };
    }

    internal static Task<CompilerReport> Import(ModelImport model,string file,GameWorkspace game,Guid id,CancellationToken cancel)
    {
        var info=Importer();
        var options=info.ArgumentList;
        options.Add("create");
        options.Add(file);
        options.Add(Path.Combine(game.Root,"Assets"));
        options.Add("--cache");
        options.Add(game.Cache);
        options.Add("--model");
        options.Add(game.Id.ToString("N"));
        options.Add(id.ToString("N"));
        options.Add(game.Name.Normalize());
        options.Add("--size");
        options.Add(model.TextureSize.ToString(CultureInfo.InvariantCulture));
        options.Add("--density");
        options.Add(model.Density.ToString("R",CultureInfo.InvariantCulture));
        foreach (string mesh in model.Meshes)
        {
            options.Add("--mesh");
            options.Add(mesh);
        }
        if (model.Scene is {} index)
        {
            options.Add("--scene");
            options.Add(index.ToString(CultureInfo.InvariantCulture));
        }
        if (model.Approximate) options.Add("--approximate");
        return Execute(info,"model import",Timeout.InfiniteTimeSpan,cancel);
    }
}
