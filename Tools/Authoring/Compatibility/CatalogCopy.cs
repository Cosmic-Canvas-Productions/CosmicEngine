using static Cosmic.Tools.Metadata;

namespace Cosmic.Tools;

internal sealed record LibraryCopyPlan(string Source,string Destination,Guid ProjectId,string Name,
    string SourceDigest,string Generator,string Importer,long CopyBytes,string SourceDirectory,string[] RetainedAtSource)
{
    internal string Id=>Digest(this);
}

// Convert only a fresh private copy of a catalog project. This is a data
// conversion, not an engine upgrade. No assembly from the game is loaded.
internal static class CatalogCopy
{
    private static (LibraryCopyPlan Plan,ProjectInspection Project,ProjectInventory Files) Review(
        string source,string destination,CancellationToken cancel)
    {
        var project=ProjectInspection.Inspect(source);
        Require(project.Content=="catalog","Choose a project using a legacy asset catalog.");
        string target=CopyUpgrade.NewDestination(destination,project.Root,DirectoryPath(GameWorkspace.RuntimeRoot));
        var files=new ProjectInventory(project.Root,cancel);
        var names=new HashSet<string>(files.Entries.Select(e=>e.Relative),StringComparer.OrdinalIgnoreCase);
        Require(!names.Contains("Assets/Game.library.json"),"A library recipe already exists. Review it before converting this catalog.");
        string directory="Gallery";
        for (int i=1;names.Contains("Assets/"+directory);++i) directory="Gallery-"+i;
        var importer=Path.Combine(GameWorkspace.ToolDirectory,OperatingSystem.IsWindows() ? "CosmicImport.exe" : "CosmicImport");
        var plan=new LibraryCopyPlan(project.Root,target,project.Id,project.Name,files.Fingerprint,
            HashFile(typeof(GameWorkspace).Assembly.Location),HashFile(importer),files.Total,directory,files.Retained);
        return (plan,project,files);
    }

    internal static LibraryCopyPlan Plan(string source,string destination,CancellationToken cancel)=>
        Review(source,destination,cancel).Plan;

    internal static async Task<string> Publish(string source,string destination,string confirmation,CancellationToken cancel)
    {
        Require(IsDigest(confirmation),"Supply the exact reviewed catalog conversion plan ID.");
        var (plan,project,files)=Review(source,destination,cancel);
        Require(plan.Id==confirmation,"The reviewed catalog copy has changed. Review the current project again.");
        var parent=Path.GetDirectoryName(plan.Destination)!;
        var candidate=Path.Combine(parent,".cosmic-library-"+Guid.NewGuid().ToString("N"));
        files.CopyTo(candidate,cancel,libraryCopy:true);
        try
        {
            string assets=Path.Combine(candidate,"Assets");
            using (var input=Read(Path.Combine(assets,"Game.assets.json"),32<<20))
                await GameWorkspace.MaterializeCatalog(input,assets,Path.Combine(assets,"Game.library.json"),cancel,
                    plan.SourceDirectory).ConfigureAwait(false);
            WriteNew(Path.Combine(candidate,GameWorkspace.FileName),
                new {cosmicProject=project.ProjectFormat,id=project.Id,name=project.Name,content="library"});
            if (project.Version is {} pin)
            {
                var old=pin.Requirements;
                var required=old.Required.Where(k=>k!="catalog").Append("library").Distinct().Order(StringComparer.Ordinal).ToArray();
                var updated=old with {Content="library",Required=required,Optional=old.Optional.Except(required).ToArray()};
                WriteNew(Path.Combine(candidate,ProjectVersion.FileName),pin with {Requirements=updated});
            }
            var copy=ProjectInspection.Inspect(candidate);
            Require(copy.Id==plan.ProjectId && copy.Name==plan.Name && copy.Content=="library" &&
                copy.SceneFormat==project.SceneFormat && copy.Prefabs==project.Prefabs && copy.Levels==project.Levels &&
                copy.ApiHash==project.ApiHash && copy.UiHash==project.UiHash,"Converted project identity or scene layout changed");
            var workspace=GameWorkspace.Open(candidate);
            await workspace.CheckLibraryCopy(files,copy.Prefabs,cancel).ConfigureAwait(false);
            var result=new ProjectInventory(candidate,cancel);
            static bool Original(ProjectInventory.Entry e)=>!Paths.Equals(e.Relative,GameWorkspace.FileName) &&
                !Paths.Equals(e.Relative,ProjectVersion.FileName);
            string added="Assets/"+plan.SourceDirectory;
            bool Generated(ProjectInventory.Entry e)=>e.Relative=="Assets/Game.library.json" || e.Relative==added ||
                e.Relative.StartsWith(added+"/",StringComparison.Ordinal);
            Require(files.Entries.Where(Original).SequenceEqual(result.Entries.Where(e=>Original(e) && !Generated(e))),
                "Converted copy changed authored files.");
            Require(Plan(source,destination,cancel).Id==confirmation,"Inputs changed while converting the catalog.");
            cancel.ThrowIfCancellationRequested();
            DirectoryPath(parent);
            DirectoryPath(candidate);
            Directory.Move(candidate,plan.Destination);
            return Path.Combine(plan.Destination,GameWorkspace.FileName);
        }
        catch (Exception ex) when (ex is not OperationCanceledException)
        {
            throw new IOException($"{ex.Message} Inspect the unpublished copy at {candidate}",ex);
        }
    }
}

internal sealed partial class GameWorkspace
{
    internal static bool IsNamedScene(ProjectInventory.Entry file)=>
        !file.Directory && file.Relative.StartsWith("Scenes/",StringComparison.OrdinalIgnoreCase) &&
        file.Relative.EndsWith(".scene.json",StringComparison.OrdinalIgnoreCase);

    private void CheckCopiedScenes(ProjectInventory files,CancellationToken cancel)
    {
        cancel.ThrowIfCancellationRequested();
        var levels=ExportIndex();
        // Bind once to the candidate library. Preparing a scene compiles a private
        // edit world without committing it, running scripts or opening a cache.
        var opener=Animation is {} actor
            ? Project.CharacterOpener(Motion,(ulong)actor.MotionMiB<<20,actor.Slots) : null;
        using var project=Project.OpenPlayer(Id,Scene,null,false,Assets,true,levels,opener);
        var revision=project.State.Revision;
        void Check(string relative,string? pinned=null)
        {
            cancel.ThrowIfCancellationRequested();
            try
            {
                string path=Path.Combine(Root,relative);
                DirectoryPath(Path.GetDirectoryName(path)!);
                var bytes=Bytes(path,Project.MaximumSceneBytes);
                if (pinned!=null && !Hash(bytes).Equals(pinned,StringComparison.OrdinalIgnoreCase))
                    throw new InvalidDataException("The level no longer matches its saved hash.");
                using var prepared=project.PrepareScene(revision,bytes,cancel);
            }
            catch (Exception error) when (error is InvalidDataException or IOException or UnauthorizedAccessException or
                                           InvalidOperationException or ArgumentException)
            {
                throw new InvalidDataException($"Cannot validate {relative} against the copied library. {error.Message}",error);
            }
        }
        if (levels!=null)
            foreach (var level in levels.Levels)
                Check($"Assets/{LevelLibrary.Folder}/{LevelLibrary.Leaf(level.Id)}",levels.Get(level.Id).Sha256);
        foreach (var file in files.Entries)
            if (IsNamedScene(file)) Check(file.Relative);
    }

    internal async Task CheckLibraryCopy(ProjectInventory files,int prefabCount,CancellationToken cancel)
    {
        CheckCopiedScenes(files,cancel);
        if (prefabCount==0) return;
        var index=await ListPrefabs(cancel).ConfigureAwait(false);
        Metadata.Require(index.Names.Length==prefabCount,"The prefab inventory changed.");
        foreach (string name in index.Names) await InspectPrefab(name,cancel:cancel).ConfigureAwait(false);
    }
}
