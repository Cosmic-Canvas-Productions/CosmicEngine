using System.Text.Json.Nodes;
using static Cosmic.Tools.Metadata;

namespace Cosmic.Tools;

internal sealed record CharacterCopyPlan(string Source,string Destination,Guid ProjectId,string Name,
    string SourceDigest,string Generator,string Importer,long CopyBytes,string SourceDirectory,
    string OriginalArt,string ArtSha256,uint? Scene,string[] RetainedAtSource)
{
    internal string Id=>Digest(this);
}

// Recover the editable source of an older cooked character project. The
// artist supplies the original file. Never infer a rig from bind geometry.
internal static class CharacterCopy
{
    private static (CharacterCopyPlan Plan,ProjectInspection Project,ProjectInventory Files) Review(
        string source,string destination,string model,uint? scene,CancellationToken cancel)
    {
        var project=ProjectInspection.Inspect(source);
        Require(project.Content=="character" && project.MotionFormat!=null,
            "Choose a cooked character project with both Game.cpack and Game.crig.");
        string target=CopyUpgrade.NewDestination(destination,project.Root,DirectoryPath(GameWorkspace.RuntimeRoot));
        var files=new ProjectInventory(project.Root,cancel);
        var names=new HashSet<string>(files.Entries.Select(e=>e.Relative),StringComparer.OrdinalIgnoreCase);
        Require(!names.Contains("Assets/Game.library.json"),"A library recipe already exists. Review it before converting this character.");
        string directory="Source";
        for (int i=1;names.Contains("Assets/"+directory);++i) directory="Source-"+i;
        string original=Path.GetFullPath(model);
        Regular(original,false);
        Require(Path.GetExtension(original).ToLowerInvariant() is ".gltf" or ".glb","Supply the original glTF or GLB.");
        var game=GameWorkspace.Open(source);
        using var prior=Open(game);
        Require(prior.Library.Files>1 && prior.SourceAt(1).Matches(original),
            "This model differs from the packed character's source. Supply the original glTF or GLB.");
        var importer=Path.Combine(GameWorkspace.ToolDirectory,OperatingSystem.IsWindows() ? "CosmicImport.exe" : "CosmicImport");
        var plan=new CharacterCopyPlan(project.Root,target,project.Id,project.Name,files.Fingerprint,
            HashFile(typeof(GameWorkspace).Assembly.Location),HashFile(importer),files.Total,directory,
            original,HashFile(original,ModelInputs.MaximumSource),scene,files.Retained);
        return (plan,project,files);
    }

    private static Project Open(GameWorkspace game)=>Project.OpenCharacter(game.Id,game.Scene,game.Assets,game.Motion,
        motionLimitBytes:(ulong)game.Animation!.MotionMiB<<20,poseSlots:game.Animation.Slots);

    internal static CharacterCopyPlan Plan(string source,string destination,string model,uint? scene,CancellationToken cancel)=>
        Review(source,destination,model,scene,cancel).Plan;

    private static void Compare(Project previous,Project next)
    {
        static IEnumerable<(ulong,string)> Sources(Project project)=>
            Enumerable.Range(1,checked((int)project.Library.Files-1))
                .Select(i=>project.SourceAt((uint)i)).Select(file=>(file.Size,file.Digest)).Order();
        Require(Sources(previous).SequenceEqual(Sources(next)),
            "A character dependency differs. Restore the original buffers and images before converting.");
        var a=previous.Character!;
        var b=next.Character!;
        Require(a.Parts.SequenceEqual(b.Parts) && a.TransformTracks.SequenceEqual(b.TransformTracks) &&
            a.Bones.SequenceEqual(b.Bones) && a.Clips.SequenceEqual(b.Clips) &&
            previous.State.AssetCount==next.State.AssetCount,"Rig, clips or part layout changed. Check the original scene selection.");
        for (uint i=0;i<previous.State.AssetCount;++i)
        {
            var old=previous.AssetAt(i);
            var fresh=next.AssetAt(i);
            Require(old.Kind==fresh.Kind && old.Id==fresh.Id && old.Name==fresh.Name && old.Slots==fresh.Slots,
                "The character catalog layout changed at "+old.Name);
            if (old.Kind!=AssetKind.Mesh) continue;
            var before=previous.Origin(old.Kind,old.Id);
            var after=next.Origin(fresh.Kind,fresh.Id);
            Require(before.Materials.SequenceEqual(after.Materials) && before.Mesh?.Vertices==after.Mesh?.Vertices &&
                before.Mesh?.Triangles==after.Mesh?.Triangles,"Mesh or material numbering changed at "+old.Name);
        }
    }

    internal static async Task<string> Publish(string source,string destination,string model,uint? scene,
                                              string confirmation,CancellationToken cancel)
    {
        Require(IsDigest(confirmation),"Supply the exact reviewed character copy plan ID.");
        var (plan,project,files)=Review(source,destination,model,scene,cancel);
        Require(plan.Id==confirmation,"The reviewed character copy has changed. Check the current inputs.");
        var parent=Path.GetDirectoryName(plan.Destination)!;
        var candidate=Path.Combine(parent,".cosmic-character-"+Guid.NewGuid().ToString("N"));
        var game=GameWorkspace.Open(source);
        using var prior=Open(game);
        try
        {
            files.CopyTo(candidate,cancel,libraryCopy:true,replaceCharacter:true);
            string assets=Path.Combine(candidate,"Assets");
            var rig=prior.Character!;
            var meshes=Enumerable.Range(0,(int)prior.State.AssetCount).Select(i=>prior.AssetAt((uint)i))
                .Where(asset=>asset.Kind==AssetKind.Mesh).ToArray();
            bool scenery=rig.TransformTracks.Count!=0 || meshes.Any(asset=>!rig.Animates(asset.Id));
            ulong firstMesh=rig.Parts.Count==0 ? checked(rig.TransformTracks[0].Id-(ulong)meshes.Length) : rig.Parts[0].Mesh;
            var request=new CharacterImport(plan.OriginalArt,(int)prior.Library.TextureSize,scene,
                rig.Parts.Count==1 && rig.TransformTracks.Count==0 ? rig.Parts[0].SourceNode : null,
                prior.Library.Approximate,game.Animation!,scenery,prior.Library.ChartDensity,firstMesh);
            string stage=Path.Combine(candidate,".cosmic-source-"+Guid.NewGuid().ToString("N"));
            var imported=await ProjectCompiler.ImportCharacter(request,stage,cancel).ConfigureAwait(false);
            if (imported.ExitCode!=0) throw new InvalidDataException(imported.Output);
            string recipe=Path.Combine(stage,"Game.library.json");
            var metadata=JsonNode.Parse(File.ReadAllBytes(recipe))!;
            var first=metadata["sources"]![0]!;
            string relative=first["file"]!.GetValue<string>();
            Require(relative.StartsWith("Source/",StringComparison.Ordinal),"Unexpected character source location");
            first["file"]=plan.SourceDirectory+relative["Source".Length..];
            WriteNew(Path.Combine(assets,"Game.library.json"),metadata);
            Directory.Move(DirectoryPath(Path.Combine(stage,"Source")),Path.Combine(assets,plan.SourceDirectory));
            File.Delete(recipe);
            if (scenery) File.Delete(Path.Combine(stage,"Scenery.scene.json"));
            File.Delete(Path.Combine(stage,"Actors.scene.json"));
            Directory.Delete(stage);
            WriteNew(Path.Combine(candidate,GameWorkspace.FileName),new {cosmicProject=project.ProjectFormat,
                id=project.Id,name=project.Name,content="characterLibrary",animation=game.Animation});
            if (project.Version is {} pin)
            {
                var old=pin.Requirements;
                var required=old.Required.Append("library").Distinct().Order(StringComparer.Ordinal).ToArray();
                var updated=old with {Required=required,Optional=old.Optional.Except(required).ToArray()};
                WriteNew(Path.Combine(candidate,ProjectVersion.FileName),pin with {Requirements=updated});
            }
            var copy=ProjectInspection.Inspect(candidate);
            Require(copy.Id==plan.ProjectId && copy.Name==plan.Name && copy.Content=="character" &&
                copy.SceneFormat==project.SceneFormat && copy.Prefabs==project.Prefabs && copy.Levels==project.Levels &&
                copy.ApiHash==project.ApiHash && copy.UiHash==project.UiHash,"Converted project identity or scene layout changed");
            var workspace=GameWorkspace.Open(candidate);
            using (var converted=Open(workspace)) Compare(prior,converted);
            await workspace.CheckLibraryCopy(files,copy.Prefabs,cancel).ConfigureAwait(false);
            var result=new ProjectInventory(candidate,cancel);
            static bool Original(ProjectInventory.Entry e)=>!Paths.Equals(e.Relative,GameWorkspace.FileName) &&
                !Paths.Equals(e.Relative,ProjectVersion.FileName) && !Paths.Equals(e.Relative,BuiltGame.Pack) &&
                !Paths.Equals(e.Relative,BuiltGame.Motion);
            string added="Assets/"+plan.SourceDirectory;
            bool Generated(ProjectInventory.Entry e)=>e.Relative=="Assets/Game.library.json" || e.Relative==added ||
                e.Relative.StartsWith(added+"/",StringComparison.Ordinal);
            Require(files.Entries.Where(Original).SequenceEqual(result.Entries.Where(e=>Original(e) && !Generated(e))),
                "Converted copy changed authored files.");
            Require(Plan(source,destination,model,scene,cancel).Id==confirmation,"Inputs changed while converting the character.");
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
