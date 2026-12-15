using System.Security.Cryptography;

namespace Cosmic.Tools;

internal sealed record DiskScene(string FileName,string Digest,string? Backup=null,string? BackupDigest=null);
internal sealed record DiskImage(DiskScene Scene,byte[] Bytes);
internal sealed record WrittenScene(DiskScene Scene,string? Warning=null);

// A named scene and its SHA-256 are one version. A timeout, full disk or
// interrupted writer must not publish a prefix or truncate the old file.
internal static class SceneStorage
{
    internal static DiskImage Read(string path,string? digest=null)
    {
        path=Path.GetFullPath(path);
        using var stream=ReadStable(path);
        int size=Size(stream);
        var bytes=GC.AllocateUninitializedArray<byte>(size);
        stream.ReadExactly(bytes);
        string actual=Convert.ToHexString(SHA256.HashData(bytes));
        if (digest!=null && digest!=actual) throw new IOException("The scene copy changed on disk");
        return new(new(path,actual),bytes);
    }

    internal static bool Matches(DiskScene scene)
    {
        using var file=ReadStable(scene.FileName);
        return Hash(file,script:false)==scene.Digest;
    }

    private static FileStream ReadStable(string path)
    {
        if ((File.GetAttributes(path)&(FileAttributes.ReparsePoint|FileAttributes.Directory))!=0)
            throw new IOException("Choose a regular scene file");
        return new(path,FileMode.Open,FileAccess.Read,FileShare.Read|FileShare.Delete,65536,FileOptions.SequentialScan);
    }

    private static int Size(FileStream file,bool script=false)
    {
        long size=file.Length;
        if (script)
        {
            if (size>GameWorkspace.MaximumCodeBytes) throw new IOException("Invalid script file size");
        }
        else if (size is <1 or >Project.MaximumSceneBytes) throw new IOException("Invalid scene file size");
        return (int)size;
    }

    private static string Hash(FileStream file,bool script)
    {
        Size(file,script);
        return Convert.ToHexString(SHA256.HashData(file));
    }

    private sealed class Sink(Stream file,IncrementalHash hash) : Stream
    {
        public override void Write(ReadOnlySpan<byte> bytes)
        {
            if (bytes.Length>Project.MaximumSceneBytes-file.Position) throw new IOException("Scene too large");
            hash.AppendData(bytes);
            file.Write(bytes);
        }
        public override void Write(byte[] data,int offset,int size)=>Write(data.AsSpan(offset,size));
        public override bool CanRead=>false;
        public override bool CanSeek=>false;
        public override bool CanWrite=>true;
        public override long Length=>file.Length;
        public override long Position { get=>file.Position; set=>throw new NotSupportedException(); }
        public override void Flush()=>file.Flush();
        public override int Read(byte[] data,int offset,int size)=>throw new NotSupportedException();
        public override long Seek(long offset,SeekOrigin origin)=>throw new NotSupportedException();
        public override void SetLength(long value)=>throw new NotSupportedException();
    }

    internal static DiskScene Create(string path,Action<Stream> write,CancellationToken cancel=default) =>
        Publish(path,null,write,cancel).Scene;

    internal static WrittenScene Update(DiskScene original,Action<Stream> write,CancellationToken cancel=default) =>
        Publish(original.FileName,original,write,cancel);

    // Prefabs stage and flush before the caller rechecks its scene
    // revision. Only the final single filesystem operation needs the gate.
    internal static WrittenScene WritePrefab(string path,DiskScene? prior,byte[] bytes,CancellationToken cancel,
                                              Action<Action> commit)
    {
        if (prior!=null && prior.FileName!=path) throw new ArgumentException("Prefab path changed");
        return Stage(Path.GetDirectoryName(path)!,stream=>stream.Write(bytes),cancel,(temp,digest)=>
        {
            if (prior!=null) return Replace(temp,path,digest,prior,cancel,false,commit);
            commit(()=>File.Move(temp,path,overwrite:false));
            return new(new(path,digest));
        });
    }

    // The small index is the commit point. A reader can discover a new
    // numeric ID only after both files are flushed and the scene is in
    // place. Existing scene files are never overwritten by registration.
    internal static WrittenScene Register(string path,DiskScene? prior,byte[] bytes,string? scene,
        Action<Stream>? write,CancellationToken cancel,Action<Action> commit)
    {
        if (prior!=null && prior.FileName!=path) throw new ArgumentException("Level list path changed");
        if ((scene==null)!=(write==null)) throw new ArgumentException("Missing level content");
        WrittenScene Index(string? temporary,string? content)
        {
            bool placed=false,accepted=false;
            try
            {
                return Stage(Path.GetDirectoryName(path)!,output=>output.Write(bytes),cancel,(temp,digest)=>
                {
                    void Commit(Action publish)=>commit(()=>
                    {
                        if (temporary!=null)
                        {
                            File.Move(temporary,scene!,overwrite:false);
                            placed=true;
                        }
                        publish();
                        accepted=true;
                    });
                    if (prior!=null) return Replace(temp,path,digest,prior,cancel,false,Commit,"level list");
                    Commit(()=>File.Move(temp,path,overwrite:false));
                    return new(new(path,digest));
                });
            }
            catch (Exception failure) when (placed && !accepted)
            {
                // A failed replace may have displaced the old file. Only
                // undo our move when we can still identify both versions.
                // Keep anything ambiguous for inspection. Recovery also
                // skips unregistered scene files left by a process crash.
                bool reverted=false;
                try
                {
                    if ((prior==null ? !Path.Exists(path) : Matches(prior)) &&
                        Matches(new DiskScene(scene!,content!)))
                    {
                        File.Move(scene!,temporary!,overwrite:false);
                        reverted=true;
                    }
                }
                catch (Exception error) when (error is IOException or UnauthorizedAccessException) { }
                if (!reverted) throw new IOException("Check the level list and the retained scene at "+scene,failure);
                throw;
            }
        }
        return scene==null ? Index(null,null) : Stage(Path.GetDirectoryName(scene)!,write!,cancel,Index);
    }

    internal static WrittenScene SaveLevel(DiskScene original,Action<Stream> write,CancellationToken cancel,
        Action<Action> commit) =>
        Stage(Path.GetDirectoryName(original.FileName)!,write,cancel,(temp,digest)=>
            Replace(temp,original.FileName,digest,original,cancel,false,commit,"level"));

    // The dependency folder must be in place before making a recipe
    // visible. The caller wraps both operations in the native scene gate.
    internal static WrittenScene WriteRecipe(DiskScene prior,byte[] bytes,CancellationToken cancel,
                                             Action<Action> commit) =>
        Stage(Path.GetDirectoryName(prior.FileName)!,file=>file.Write(bytes),cancel,
            (temp,digest)=>Replace(temp,prior.FileName,digest,prior,cancel,false,commit,"library recipe"));

    // A valid scene has at least one byte. Empty C# source is valid too.
    internal static WrittenScene UpdateScript(DiskScene original,byte[] content,CancellationToken cancel)=>
        Publish(original.FileName,original,stream=>stream.Write(content),cancel,script:true);

    // Recovery chooses a unique destination from the hash of the exact
    // serialized bytes. Explicit Save As and MCP never replace a file.
    internal static DiskScene Snapshot(string folder,Func<string,string> leaf,Action<Stream> write,CancellationToken cancel) =>
        Stage(folder,write,cancel,(temp,digest)=>Install(temp,Path.Combine(folder,leaf(digest)),digest)).Scene;

    private static WrittenScene Publish(string path,DiskScene? original,Action<Stream> write,CancellationToken cancel,bool script=false)
    {
        path=Path.GetFullPath(path);
        if (Path.GetFileName(path).Contains(':')) throw new IOException("Choose a regular scene file");
        return Stage(Path.GetDirectoryName(path)!,write,cancel,(temp,digest)=>
            original==null ? Install(temp,path,digest) : Replace(temp,path,digest,original,cancel,script),script);
    }

    private static WrittenScene Stage(string folder,Action<Stream> write,CancellationToken cancel,
        Func<string,string,WrittenScene> publish,bool script=false)
    {
        cancel.ThrowIfCancellationRequested();
        string temp=Path.Combine(folder,$".cosmic-{Guid.NewGuid():N}.part");
        bool owned=false;
        try
        {
            string digest;
            using (var file=new FileStream(temp,FileMode.CreateNew,FileAccess.Write,FileShare.None,65536))
            {
                owned=true;
                using var hash=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
                using var sink=new Sink(file,hash);
                write(sink);
                Size(file,script);
                cancel.ThrowIfCancellationRequested();
                file.Flush(true);
                digest=Convert.ToHexString(hash.GetHashAndReset());
            }
            cancel.ThrowIfCancellationRequested();
            var result=publish(temp,digest);
            owned=false;
            return result;
        }
        finally
        {
            if (owned)
            {
                try { File.Delete(temp); }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException)
                { Console.Error.WriteLine($"Could not remove temporary scene {temp}. {e.Message}"); }
            }
        }
    }

    private static WrittenScene Install(string temp,string path,string digest)
    {
        File.Move(temp,path,overwrite:false);
        return new(new(path,digest));
    }

    private static WrittenScene Replace(string temp,string path,string digest,DiskScene original,CancellationToken cancel,
        bool script,Action<Action>? commit=null,string resource="prefab")
    {
        // Serialize cooperating writers. The read handle denies in-place
        // changes until ReplaceFile returns. An external program may still
        // rename a different file over the destination, so keep and verify
        // the actual file displaced by the operating system.
        using var guard=new FileStream(path+".cosmic-lock",FileMode.CreateNew,FileAccess.Write,
            FileShare.None,1,FileOptions.DeleteOnClose);
        using var source=ReadStable(path);
        if (Hash(source,script)!=original.Digest)
            throw new IOException(commit!=null ? $"The {resource} changed on disk. Inspect it again." :
                script ? "The script changed on disk. Read it again." :
                "The scene changed on disk. Save As to keep your edits in a new file.");
        cancel.ThrowIfCancellationRequested();
        string backup=path+$".{Guid.NewGuid():N}.bak";
        if (commit!=null) commit(()=>File.Replace(temp,path,backup));
        else File.Replace(temp,path,backup);
        DiskScene result=new(path,digest,backup,original.Digest);
        try
        {
            using var displaced=ReadStable(backup);
            using var current=ReadStable(path);
            if (Hash(displaced,script)!=original.Digest || Hash(current,script)!=digest)
                return new(result with { BackupDigest=null },
                    $"Another writer changed this file during save. Inspect the previous version at {backup}.");
            // Only retire a backup created by this open document. Never
            // rotate in an existing path or delete a modified backup.
            if (original is { Backup: {} old, BackupDigest: {} expected } && File.Exists(old))
            {
                using var prior=ReadStable(old);
                if (Hash(prior,script)==expected) File.Delete(old);
            }
            return new(result);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            return new(result with { BackupDigest=null },$"Check the saved file and backup at {backup}. {e.Message}");
        }
    }
}
