using System.Text;
using Cosmic.Tools;

namespace Cosmic.Studio;

// A local artist's working copy is useful on this workstation only. The
// project retains a portable, independently verified snapshot on every machine.
internal static class ModelSourceLink
{
    private static string Preference(Session session,Guid id,string source,bool converted=false)
    {
        // Converted filenames carry the original manifest digest. Native
        // sources use their project-relative mount so restoring a recipe
        // also restores the right link, even for two exports of the same name.
        string key=converted ? OriginalModel.Key(source) ?? throw new InvalidDataException("Missing original model key.") :
            "Mounted-"+Metadata.Hash(Encoding.UTF8.GetBytes(source));
        return Path.Combine(session.Profile.Workspace,$"Original-{id:N}-{key}.json");
    }

    // A user can also drop a glTF/GLB produced by an offline conversion.
    // An explicit native source link wins over the filename convention. In
    // particular, it can coexist with the OBJ which produced that same glTF.
    internal static OriginalModel? Archive(Session session,Guid id,string source)=>
        OriginalModel.Key(source)==null || File.Exists(Preference(session,id,source)) ? null :
            OriginalModel.Open(session.Game!.Root,source);

    internal static bool Decoded(Session session,SourceFile source)=>
        DecoderRecipe.Key(source)!=null && !File.Exists(Preference(session,Identity(session,source.Index),source.Path));

    internal static bool Available(Session session,SourceFile source)=>
        !Decoded(session,source) &&
        (OriginalModel.Key(source.Path)!=null || Identity(session,source.Index)!=Guid.Empty);

    internal static Guid Identity(Session session,uint index)
    {
        for (uint i=0;i<session.Project.Library.Models;i++)
        {
            var model=session.Project.ModelAt(i);
            if (model.File==index) return model.Id;
        }
        return Guid.Empty;
    }

    internal static void Record(Session session,Guid id,string source,string? path,string? previous=null)
    {
        if (path==null && previous==null) return;
        if (id==Guid.Empty && OriginalModel.Key(source)==null) return;
        try
        {
            // Moving a GLB/glTF changes only its mount, including when its
            // working copy is temporarily offline. Never link to an old mount.
            path??=StudioProfile.Read<string>(Preference(session,id,previous!));
            if (path==null) return;
            var game=session.Game!;
            bool converted=Path.GetExtension(path).ToLowerInvariant() is ".obj" or ".fbx";
            var saved=converted ? OriginalModel.Open(game.Root,source).Original :
                Path.GetFullPath(source,Path.GetDirectoryName(game.Assets)!);
            if (!Path.IsPathFullyQualified(path) || !Metadata.Paths.Equals(Path.GetFileName(path),Path.GetFileName(saved)))
                throw new InvalidDataException("This local source link is invalid. Relink the original model.");
            if (!Metadata.Paths.Equals(Path.GetFullPath(path),saved))
                StudioProfile.Store(Preference(session,id,source,converted),Path.GetFullPath(path));
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or InvalidDataException or ArgumentException or System.Text.Json.JsonException)
        {session.Report("Imported model. Could not remember the working copy. "+ex.Message,true);}
    }

    internal static string? Read(Session session,Guid id,string source,OriginalModel? archive=null)
    {
        string? path=StudioProfile.Read<string>(Preference(session,id,source,archive!=null));
        if (path==null) return null;
        if (!Path.IsPathFullyQualified(path) || !Metadata.Paths.Equals(Path.GetFileName(path),Path.GetFileName(archive?.Original ?? source)))
            throw new InvalidDataException("This local source link is invalid. Relink the original model.");
        return File.Exists(path) ? path : null;
    }
}

internal sealed partial class ProjectPane
{
    internal async Task ReimportOriginal(BrowserItem item)
    {
        CurrentItem(item);
        if (!CanImport || s.Game is not { } game || item.Source is not { } source || !ModelSourceLink.Available(s,source))
            throw new InvalidOperationException("Choose a model in an editable library.");
        Importing=true;
        try
        {
            string revision=s.Tools.Status().Revision;
            Guid id=ModelSourceLink.Identity(s,source.Index);
            var (saved,working)=await Task.Run(()=>
            {
                var history=ModelSourceLink.Archive(s,id,source.Path);
                string? local=ModelSourceLink.Read(s,id,source.Path,history);
                history?.Verify(s.Token);
                return (history?.Original ?? AssetOperations.Child(Path.GetDirectoryName(game.Assets)!,source.Path),local);
            },s.Token);
            if (s.Tools.Status().Revision!=revision) throw new InvalidOperationException("The selected source changed.");
            CurrentItem(item);
            var result=await Operations.Transfer(source.Index,"Model-"+Guid.NewGuid().ToString("N"),
                working ?? saved,s.Token);
            Browse(Shelf.Models);
            Focus(Array.FindIndex(matches,row=>row.Model?.Id==id));
            if (result.Library.Warning!=null) s.Report(result.Library.Warning,true);
            else s.Report(working!=null ? "Reimported "+working :
                "Reimported the saved original. Relink to use changes from another working copy.");
        }
        finally {Importing=false;}
    }
}
