using Cosmic.Tools;
using Cosmic.Tools.Packages;
using Data=Cosmic.Tools.Packages.Data;

namespace Cosmic.Studio;

internal sealed record DecoderRecipe(int Format,PackageScope Scope,string Package,string Version,string Release,
    string Name,string Extension,Dictionary<string,string> Options,string OriginalHash,string ModelHash,string Diagnostic,bool Warning)
{
    internal static string? Key(SourceFile source)
    {
        var file=Path.GetFileName(source.Path);
        const string prefix="Decoded-";
        return file.StartsWith(prefix,StringComparison.Ordinal) && file.EndsWith(".glb",StringComparison.Ordinal) &&
            file.Length==prefix.Length+32+4 && Guid.TryParseExact(file.AsSpan(prefix.Length,32),"N",out var id)
            ? id.ToString("N") : null;
    }
    internal static string Location(string key)=>"ProjectSettings/Importers/"+key;
    internal static (DecoderRecipe Recipe,string Original) Read(GameWorkspace game,SourceFile source)
    {
        var key=Key(source) ?? throw new InvalidDataException("This model has no decoder history.");
        var directory=AssetOperations.Child(game.Root,Location(key));
        var recipe=Data.Decode<DecoderRecipe>(Data.Read(AssetOperations.Child(directory,"Recipe.json"),64<<10));
        if (recipe.Format!=1 || !Enum.IsDefined(recipe.Scope) || !Data.IsHash(recipe.Release) ||
            !Data.IsHash(recipe.OriginalHash) || !Data.IsHash(recipe.ModelHash) || recipe.Options.Count>32 ||
            !Metadata.LocalName(recipe.Name) || recipe.Name.Length>255 || recipe.Diagnostic.Length>4096 ||
            !string.Equals(Path.GetExtension(recipe.Name).ToLowerInvariant(),recipe.Extension,StringComparison.Ordinal))
            throw new InvalidDataException("Invalid decoder history.");
        Data.Id(recipe.Package);
        _=Semver.Parse(recipe.Version);
        return (recipe,AssetOperations.Child(directory,"Input.bin"));
    }
}

// Keep the input and settings out of the native model mount. The staged GLB
// is verified by the regular importer. Its unique filename identifies one
// immutable source snapshot, even after moving the model or restoring a backup.
internal sealed class DecodedImport : IDisposable
{
    private readonly GameWorkspace game;
    private readonly string key,folder;
    internal readonly ModelWorker Worker;
    internal readonly DecoderRecipe Recipe;
    internal readonly string Model;
    internal string Summary=>Worker.Label+"\n"+Recipe.Name+" · "+
        string.Join(", ",Recipe.Options.Select(x=>x.Key+"="+x.Value))+"\n"+
        (Recipe.Warning ? "Warning · " : "")+Recipe.Diagnostic;

    private DecodedImport(GameWorkspace game,ModelWorker worker,DecoderRecipe recipe)
    {
        this.game=game;
        Worker=worker;
        Recipe=recipe;
        key=Guid.NewGuid().ToString("N");
        folder=AssetOperations.Child(game.Root,"Library/Decoder-"+key);
        if (Path.Exists(folder)) throw new IOException("Decoder staging already exists.");
        Directory.CreateDirectory(folder);
        Model=AssetOperations.Child(folder,"Decoded-"+key+".glb");
    }

    internal static async Task<DecodedImport> Prepare(GameWorkspace game,ModelWorker worker,string path,
        IReadOnlyDictionary<string,string> settings,CancellationToken cancel,DecoderRecipe? retained=null)
    {
        worker.RequireCurrent(cancel);
        var name=retained?.Name ?? Path.GetFileName(path);
        var extension=Path.GetExtension(name).ToLowerInvariant();
        if (!Metadata.LocalName(name) || name.Length>255 || !worker.Decoder.Extensions.Contains(extension,StringComparer.Ordinal))
            throw new InvalidDataException("Choose a supported input file.");
        var options=worker.Decoder.Normalize(settings);
        using var source=Metadata.Read(path,worker.Decoder.InputBytes);
        var original=GC.AllocateUninitializedArray<byte>((int)source.Length);
        await source.ReadExactlyAsync(original,cancel).ConfigureAwait(false);
        string hash=Data.Hash(original);
        if (retained!=null && retained.OriginalHash!=hash)
            throw new IOException("The retained source changed. Choose a replacement input explicitly.");
        var result=await RestrictedWorker.Decode(worker,extension,original,options,cancel).ConfigureAwait(false);
        var recipe=new DecoderRecipe(1,worker.Store.Scope,worker.Id,worker.Version,worker.Hash,name,extension,
            options,hash,Data.Hash(result.Glb),result.Diagnostic,result.Warning);
        var draft=new DecodedImport(game,worker,recipe);
        try
        {
            static void Write(string file,byte[] content)
            {
                using var output=new FileStream(file,FileMode.CreateNew,FileAccess.Write,FileShare.None);
                output.Write(content);
                output.Flush(true);
            }
            var history=AssetOperations.Child(draft.folder,"History");
            Directory.CreateDirectory(history);
            Write(AssetOperations.Child(history,"Input.bin"),original);
            Write(AssetOperations.Child(history,"Recipe.json"),Data.Encode(recipe));
            Write(draft.Model,result.Glb);
            cancel.ThrowIfCancellationRequested();
            return draft;
        }
        catch {draft.Dispose();throw;}
    }

    internal void Publish(CancellationToken cancel)
    {
        var staging=AssetOperations.Child(game.Root,"Library/Decoder-"+key);
        var history=AssetOperations.Child(staging,"History");
        if (Metadata.HashFile(AssetOperations.Child(staging,Path.GetFileName(Model)),Worker.Decoder.OutputBytes)!=Recipe.ModelHash ||
            Metadata.HashFile(AssetOperations.Child(history,"Input.bin"),Worker.Decoder.InputBytes)!=Recipe.OriginalHash ||
            !Data.Read(AssetOperations.Child(history,"Recipe.json"),64<<10).AsSpan().SequenceEqual(Data.Encode(Recipe)))
            throw new IOException("Converted model or import settings changed during review.");
        Worker.RequireCurrent(cancel);
        cancel.ThrowIfCancellationRequested();
        Directory.CreateDirectory(AssetOperations.Child(game.Root,"ProjectSettings/Importers"));
        Directory.Move(history,AssetOperations.Child(game.Root,DecoderRecipe.Location(key)));
    }

    public void Dispose()
    {
        try
        {
            if (!Directory.Exists(folder)) return;
            var staging=AssetOperations.Child(game.Root,"Library/Decoder-"+key);
            File.Delete(AssetOperations.Child(staging,Path.GetFileName(Model)));
            var history=AssetOperations.Child(staging,"History");
            if (Directory.Exists(history))
            {
                File.Delete(AssetOperations.Child(history,"Input.bin"));
                File.Delete(AssetOperations.Child(history,"Recipe.json"));
                Directory.Delete(history);
            }
            Directory.Delete(staging);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException)
        { Console.Error.WriteLine("Could not remove decoder staging. "+e.Message); }
    }
}
