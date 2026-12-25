using System.Text.Json;

namespace Cosmic.Tools;

internal sealed partial class GameWorkspace
{
    internal static async Task<GameWorkspace> CreateTemplate(string destination,string name,ProjectTemplate template,
        CancellationToken cancel)
    {
        cancel.ThrowIfCancellationRequested();
        if (!Enum.IsDefined(template)) throw new ArgumentOutOfRangeException(nameof(template));
        if (template==ProjectTemplate.Empty) return NewStudioProject(destination,name,cancel:cancel,camera:true);
        using var draft=new Creation(destination,name,true);
        var game=draft.Game;
        Directory.CreateDirectory(game.AssetRoot);
        Directory.CreateDirectory(game.Scripts);
        using var input=Resource("Gallery.json");
        await MaterializeCatalog(input,game.AssetRoot,game.Assets,cancel).ConfigureAwait(false);
        game.InstallStarter(template);
        InitializeWorkspace(game);
        return draft.Publish(cancel);
    }

    // Catalog IDs belong to the game. Map the source keys to editable
    // resources in a private staging tree without renumbering any scene,
    // script, prefab or level. No path from the catalog is executed.
    internal static async Task MaterializeCatalog(Stream catalog,string folder,string recipe,CancellationToken cancel,
        string sourceDirectory="Gallery")
    {
        using var doc=JsonDocument.Parse(catalog,new(){MaxDepth=12,AllowDuplicateProperties=false});
        var root=doc.RootElement;
        string Field(JsonElement row,string name)=>row.TryGetProperty(name,out var field) &&
            field.ValueKind==JsonValueKind.String && field.GetString() is {Length:>0} value ? value :
            throw new InvalidDataException("Missing catalog "+name+".");
        var materials=root.GetProperty("materials").EnumerateArray().Select(row=>
        {
            string key=Field(row,"source");
            return new {id=Field(row,"id"),name=Field(row,"name"),select=key,
                surface=key=="gallery/emitter" ? new { model="emitter",nits=1000 } : null};
        }).ToArray();
        string fallback=materials.FirstOrDefault(x=>x.select=="gallery/travertine")?.id ?? materials.FirstOrDefault()?.id ??
            throw new InvalidDataException("Catalog conversion needs at least one material.");
        var meshes=root.GetProperty("meshes").EnumerateArray().Select(row=>
            new {id=Field(row,"id"),name=Field(row,"name"),select=Field(row,"source"),materials=new[]{fallback}}).ToArray();
        if (materials.Select(m=>m.select).Concat(meshes.Select(m=>m.select)).Any(x=>!x.StartsWith("gallery/",StringComparison.Ordinal)))
            throw new InvalidDataException("A provider for these catalog keys is required to create an editable library");
        var directory=Path.Combine(folder,sourceDirectory);
        await ProjectCompiler.GenerateGallery(directory,cancel).ConfigureAwait(false);
        var source=new {file=sourceDirectory+"/Source.gltf",meshes,materials};
        var bytes=JsonSerializer.SerializeToUtf8Bytes(
            new { cosmicLibrary=1,textureSize=768,chartDensity=32,approximate=false,sources=new[]{source} },
            new JsonSerializerOptions{WriteIndented=true,DefaultIgnoreCondition=System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingNull});
        using (var stream=new FileStream(recipe,FileMode.CreateNew,FileAccess.Write,FileShare.None))
        {
            stream.Write(bytes);
            stream.Flush(true);
        }
        await ProjectCompiler.CheckSources(recipe,cancel).ConfigureAwait(false);
    }
}

internal static partial class ProjectCompiler
{
    internal static Task GenerateGallery(string destination,CancellationToken cancel)=>
        SourceCommand("gallery",destination,cancel);

    internal static Task CheckSources(string recipe,CancellationToken cancel)=>
        SourceCommand("check",recipe,cancel);

    private static async Task SourceCommand(string command,string file,CancellationToken cancel)
    {
        var info=Importer();
        info.ArgumentList.Add(command);
        info.ArgumentList.Add(file);
        var result=await Execute(info,"source "+command,Timeout.InfiniteTimeSpan,cancel).ConfigureAwait(false);
        if (result.ExitCode!=0)
            throw new InvalidDataException(result.Output.Length>0 ? result.Output : "Source "+command+" failed");
    }
}
