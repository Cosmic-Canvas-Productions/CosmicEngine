using System.Security.Cryptography;
using System.Text.Json;

namespace Cosmic.Tools;

// The plan covers the saved C# project plus every registered file. Keep the
// existing code-only identity for projects without a level list.
internal readonly record struct ExportSelection(string? Index,uint Document,string? Audio=null,
    string? ActorDigest=null,SourceFile[]? ActorInputs=null,SceneLighting? EditedLighting=null);
internal sealed record ExportInputs(string Digest,string Code,LevelLibrary? Index,LevelLibrary.Entry[] Levels,
    uint Document=0,string? SavedHome=null,StreamEstimate? Estimate=null,string? Pack=null,string? Motion=null,
    string? Audio=null,DataCopy[]? Data=null);

internal sealed partial class SceneTools
{
    internal unsafe ExportSelection ExportLevels(string revision) => Access(()=>
    {
        var stamp=ExportRevision(revision);
        var lighting=project.WithSceneHandle(handle=>
        {
            Native.Check(cosmic_scene_environment_v2(handle,stamp,out var settings,out _,(uint)sizeof(SceneLighting)));
            return settings;
        });
        var selected=new ExportSelection(project.RegisteredLevels?.Digest,project.EditLevel,project.Sounds?.FileHash,
                                         EditedLighting:lighting);
        if (project.Character==null || project.Library is not {Packed:false} library) return selected;
        var inputs=new SourceFile[library.Files];
        for (uint i=0;i<inputs.Length;++i) inputs[i]=project.SourceAt(i);
        return selected with { ActorDigest=library.Digest,ActorInputs=inputs };
    });
}

internal sealed partial class GameWorkspace
{
    private LevelLibrary? ExportIndex()
    {
        Regular(Root,true);
        string directory=Path.Combine(Root,"Assets");
        Regular(directory,true);
        return LevelLibrary.Discover(directory);
    }

    private static string TransferLevel(LevelLibrary index,LevelLibrary.Entry entry,
        string? destination,CancellationToken cancel,StreamMeasure? measure=null)
    {
        cancel.ThrowIfCancellationRequested();
        string file=index.FileName(entry.Id);
        LevelLibrary.Regular(Path.GetDirectoryName(file)!,true);
        LevelLibrary.Regular(file);
        using var input=new FileStream(file,FileMode.Open,FileAccess.Read,FileShare.Read|FileShare.Delete,
            4096,FileOptions.SequentialScan);
        if (input.Length is <1 or >Project.MaximumSceneBytes)
            throw new InvalidDataException($"Invalid file length for level {entry.Id}");
        using var output=destination==null ? null :
            new FileStream(destination,FileMode.CreateNew,FileAccess.Write,FileShare.None);
        string digest=measure==null ? BuiltGame.Hash(input,cancel,output) : measure.Saved(input);
        if (input.Position!=input.Length || (entry.Sha256!=null &&
            !string.Equals(entry.Sha256,digest,StringComparison.OrdinalIgnoreCase)))
            throw new IOException($"Level {entry.Id} changed on disk");
        output?.Flush(true);
        return digest;
    }

    private ExportInputs IncludeCharacter(ExportInputs plan,ExportSelection selected,CancellationToken cancel)
    {
        if (Animation==null) return plan;
        Animation.Validate(false); // The published reservation is derived from all levels after compilation.
        string Fingerprint(string path,long maximum)
        {
            Regular(path);
            using var input=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.Read|FileShare.Delete,
                4096,FileOptions.SequentialScan);
            if (input.Length<1 || input.Length>maximum) throw new InvalidDataException("Invalid character file size");
            return BuiltGame.Hash(input,cancel);
        }
        using var hash=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        if (EditableLibrary)
        {
            if (selected.ActorInputs is not { Length:>1 } inputs || selected.ActorDigest==null)
                throw new InvalidDataException("Open the editable character library before exporting");
            // Include the accepted recipe and dependency fingerprint in the
            // export token. Recheck each input at review and again at publish.
            string directory=Metadata.DirectoryPath(Path.GetDirectoryName(Assets)!);
            foreach (var input in inputs)
            {
                cancel.ThrowIfCancellationRequested();
                if (!input.Matches(ProjectInspection.Source(directory,input.Path)))
                    throw new InvalidDataException("A character source changed. Reimport assets before exporting.");
            }
            hash.AppendData("Cosmic.Export.Character.Source.1"u8);
            hash.AppendData(Convert.FromHexString(plan.Digest));
            hash.AppendData(Convert.FromHexString(selected.ActorDigest));
            return plan with { Digest=Convert.ToHexString(hash.GetHashAndReset()) };
        }
        string model=Fingerprint(Assets,8L<<30), motion=Fingerprint(Motion!,8L<<30);
        hash.AppendData("Cosmic.Export.Character.1"u8);
        hash.AppendData(Convert.FromHexString(plan.Digest));
        hash.AppendData(Convert.FromHexString(model));
        hash.AppendData(Convert.FromHexString(motion));
        return plan with { Digest=Convert.ToHexString(hash.GetHashAndReset()),Pack=model,Motion=motion };
    }

    internal ExportInputs CaptureExport(ExportSelection selected,CancellationToken cancel,StreamMeasure? measure=null,
        bool projectCosts=true)
    {
        cancel.ThrowIfCancellationRequested();
        var index=ExportIndex();
        if (index?.Digest!=selected.Index || (selected.Document!=0 && index?.Contains(selected.Document)!=true))
            throw new InvalidOperationException("The level list changed. Reopen the project before exporting");
        string code=Capture(cancel).Digest;
        ExportInputs Complete(ExportInputs plan)=>IncludeData(
            IncludeProfiles(IncludeSounds(IncludeCharacter(plan,selected,cancel),selected.Audio,cancel)),selected,cancel);
        if (index==null)
        {
            measure?.Edited();
            return Complete(new(code,code,null,[],Estimate:!projectCosts || measure==null ? null : StreamEstimate.From(measure.Read(),[])));
        }
        using var hash=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        // All fields after the tag are fixed-width digests. The list pins
        // their order, numeric IDs, display names and optional source hashes.
        hash.AppendData("Cosmic.Export.Levels.1"u8);
        hash.AppendData(Convert.FromHexString(code));
        hash.AppendData(Convert.FromHexString(index.Digest));
        // Measure the exact exported ordering. Hash the saved start scene
        // in its original position below so inspection never alters the token.
        string? home=null;
        if (selected.Document!=0) home=TransferLevel(index,new(0,"Start"),null,cancel,measure);
        else measure?.Edited();
        var entries=new LevelLibrary.Entry[index.Levels.Count];
        for (int i=0;i<entries.Length;++i)
        {
            var next=index.Get(index.Levels[i].Id);
            bool edited=selected.Document==next.Id;
            if (edited) measure?.Edited();
            string digest=TransferLevel(index,next,null,cancel,edited ? null : measure);
            entries[i]=next with { Sha256=digest };
            hash.AppendData(Convert.FromHexString(digest));
        }
        // A live edit to a secondary level belongs under its own ID.
        // Include the saved start scene and selected ID in the plan as
        // well as the saved index. Never use a secondary as the new home.
        if (home!=null)
        {
            Span<byte> id=stackalloc byte[4];
            System.Buffers.Binary.BinaryPrimitives.WriteUInt32LittleEndian(id,selected.Document);
            hash.AppendData(id);
            hash.AppendData(Convert.FromHexString(home));
        }
        var estimate=!projectCosts || measure==null ? null : StreamEstimate.From(measure.Read(index.Edges),entries);
        return Complete(new(Convert.ToHexString(hash.GetHashAndReset()),code,index,entries,
            selected.Document,home,estimate));
    }

    private static LevelLibrary.Entry[] CopyLevels(ExportInputs inputs,string scratch,CancellationToken cancel)
    {
        if (inputs.Index is not { } index) return [];
        string folder=Path.Combine(scratch,"Assets",LevelLibrary.Folder);
        Directory.CreateDirectory(folder);
        LevelLibrary.Regular(folder,true);
        LevelLibrary.Regular(index.Root,true);
        var published=new LevelLibrary.Entry[inputs.Levels.Length];
        for (int i=0;i<inputs.Levels.Length;++i)
        {
            var level=inputs.Levels[i];
            string target=HostPath.File(scratch,BuiltGame.LevelPath(level.Id));
            if (level.Id==inputs.Document)
            {
                string start=HostPath.File(scratch,BuiltGame.Scene);
                // WriteBuild captured the editor graph here. All moves
                // are within the private, unpublished staging directory.
                File.Move(start,target);
                using var live=new FileStream(target,FileMode.Open,FileAccess.Read,FileShare.Read);
                published[i]=level with { Sha256=BuiltGame.Hash(live,cancel) };
                _=TransferLevel(index,new(0,"Start",inputs.SavedHome),start,cancel);
            }
            else
            {
                _=TransferLevel(index,level,target,cancel);
                published[i]=level;
            }
        }
        cancel.ThrowIfCancellationRequested();
        using var output=new FileStream(HostPath.File(scratch,BuiltGame.Registry),FileMode.CreateNew,
            FileAccess.Write,FileShare.None);
        JsonSerializer.Serialize(output,index.Publish(published),LevelLibrary.Format);
        if (output.Length>LevelLibrary.MaximumPackedBytes)
            throw new InvalidDataException("Exported level list exceeds the manifest limit");
        output.Flush(true);
        return published;
    }
}
