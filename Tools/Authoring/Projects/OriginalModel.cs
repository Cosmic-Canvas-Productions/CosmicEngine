using static Cosmic.Tools.Metadata;

namespace Cosmic.Tools;

// On Windows a reader of a child file can briefly prevent renaming a
// directory. Retry only the rename, rechecking ownership and content before
// each attempt. A conflict, validation failure or cancellation is terminal.
internal static class ModelPublication
{
    internal static void Move(string source,string destination,CancellationToken cancel,Action<bool> verify)
    {
        for (int attempt=0;;attempt++)
        {
            cancel.ThrowIfCancellationRequested();
            if (Exists(destination)) throw new IOException("The model destination already exists. "+destination);
            DirectoryPath(source);
            DirectoryPath(Path.GetDirectoryName(destination)!);
            verify(attempt!=0);
            cancel.ThrowIfCancellationRequested();
            try {Directory.Move(source,destination);return;}
            catch (Exception ex) when (attempt<5 && OperatingSystem.IsWindows() &&
                ex is IOException or UnauthorizedAccessException &&
                unchecked((uint)ex.HResult) is 0x80070005 or 0x80070020 or 0x80070021 &&
                !Path.Exists(destination) && Directory.Exists(source))
            {
                if (cancel.WaitHandle.WaitOne(16<<attempt)) cancel.ThrowIfCancellationRequested();
            }
        }
    }
}

// The editable glTF stays within the normal model mount. Its filename carries
// an immutable key so moving the source or restoring a recipe also restores the
// right original. No artist's absolute paths are written to the project.
internal sealed class OriginalModel
{
    private sealed record Entry(string Path,string Sha256);
    private sealed record Manifest(string Source,Entry[] Files);
    private const string Prefix="Original-",Name="Originals.json",DirectoryName="ProjectSettings/Importers";
    private readonly byte[] bytes;
    private readonly Manifest manifest;
    private readonly string folder,key;
    internal string Converted=>Prefix+key+".gltf";
    internal string Original=>Path.GetFullPath(manifest.Source,folder);
    internal int Count=>manifest.Files.Length;
    internal string Relative=>DirectoryName+"/"+Prefix+key;
    internal IEnumerable<string> Files=>manifest.Files.Select(x=>"Source/"+x.Path).Prepend(Name);

    internal static string? Key(string source)
    {
        string file=Path.GetFileName(source);
        if (!file.StartsWith(Prefix,StringComparison.Ordinal) || !file.EndsWith(".gltf",StringComparison.Ordinal) ||
            file.Length!=Prefix.Length+64+5) return null;
        string digest=file[Prefix.Length..^5];
        return IsDigest(digest) ? digest : null;
    }

    private OriginalModel(string folder,string file)
    {
        this.folder=Path.GetFullPath(folder);
        DirectoryPath(Path.GetDirectoryName(file)!);
        bytes=Bytes(file,48<<20);
        key=Hash(bytes).ToLowerInvariant();
        manifest=Decode<Manifest>(bytes);
        var names=new HashSet<string>(Paths);
        foreach (var item in manifest.Files)
            Require(item!=null && item.Path.Length<=2048 && !item.Path.Contains('\\') && !item.Path.Contains(':') &&
                item.Path.Split('/').All(LocalName) && names.Add(item.Path) && IsDigest(item.Sha256),
                "Invalid or duplicate original model dependency.");
        Require(LocalName(manifest.Source) && Path.GetExtension(manifest.Source).ToLowerInvariant() is ".obj" or ".fbx" &&
            names.Contains(manifest.Source),"Missing original OBJ or FBX model.");
    }

    internal static OriginalModel Capture(string source,string converted)
    {
        var path=Path.GetFullPath(source);
        var original=new OriginalModel(Path.GetDirectoryName(path)!,Path.Combine(converted,Name));
        Require(Paths.Equals(path,original.Original),"The converter returned another model's source.");
        return original;
    }

    internal static OriginalModel Open(string project,string source)
    {
        string digest=Key(source) ?? throw new InvalidDataException("This source has no original model.");
        string location=Path.Combine(project,DirectoryName,Prefix+digest);
        var result=new OriginalModel(Path.Combine(location,"Source"),Path.Combine(location,Name));
        Require(result.key==digest,"The original model manifest changed.");
        return result;
    }

    private static string DirectoryIn(string parent,string child)
    {
        string path=Path.Combine(DirectoryPath(parent),child);
        Directory.CreateDirectory(path);
        return DirectoryPath(path);
    }

    private static string Importers(string root)=>DirectoryIn(DirectoryIn(root,"ProjectSettings"),"Importers");

    // Read only dependencies actually consumed by the converter. Hash while
    // copying to detect an edit between conversion and publication.
    private void Transfer(string? destination,CancellationToken cancel)
    {
        foreach (var item in manifest.Files)
        {
            cancel.ThrowIfCancellationRequested();
            string path=Path.Combine(folder,item.Path);
            DirectoryPath(Path.GetDirectoryName(path)!);
            using var input=Read(path,long.MaxValue);
            string? output=null;
            if (destination!=null)
            {
                string parent=destination;
                foreach (string part in item.Path.Split('/').SkipLast(1)) parent=DirectoryIn(parent,part);
                output=Path.Combine(parent,Path.GetFileName(item.Path));
            }
            using var copy=output==null ? null : new FileStream(output,FileMode.CreateNew,FileAccess.Write,FileShare.None);
            Require(BuiltGame.Hash(input,cancel,copy).Equals(item.Sha256,StringComparison.OrdinalIgnoreCase),
                "An original model input changed. Import it again. "+item.Path);
            copy?.Flush(true);
        }
    }

    internal void Verify(CancellationToken cancel)=>Transfer(null,cancel);

    // Stage only in a private project draft or source transaction.
    internal void Stage(string root,CancellationToken cancel)
    {
        string location=DirectoryIn(Importers(root),Prefix+key);
        using (var file=new FileStream(Path.Combine(location,Name),FileMode.CreateNew,FileAccess.Write,FileShare.None))
        {
            file.Write(bytes);
            file.Flush(true);
        }
        Transfer(DirectoryIn(location,"Source"),cancel);
    }

    internal void Publish(string stage,string project,CancellationToken cancel)
    {
        string target=Path.Combine(Importers(project),Prefix+key);
        if (Exists(target))
        {
            Open(project,Converted).Verify(cancel);
            cancel.ThrowIfCancellationRequested();
            return;
        }
        ModelPublication.Move(Path.Combine(stage,Relative),target,cancel,_=>Open(stage,Converted).Verify(cancel));
    }
}
