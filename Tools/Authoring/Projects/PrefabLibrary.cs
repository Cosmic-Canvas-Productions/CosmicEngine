using ModelContextProtocol;
using System.Buffers;
using System.Numerics;
using System.Security.Cryptography;
using System.Text;

namespace Cosmic.Tools;

internal sealed record PrefabIndex(string Version,string[] Names);
internal sealed record PrefabAsset(Guid Id,string Name,string Digest,int Bytes,string RootName,Matrix4x4 Local,
    uint Objects,uint Meshes,uint Scripts,uint Lights,uint Cameras,bool HasBody,IReadOnlyList<PrefabInput> Inputs);
internal sealed record PrefabWrite(Snapshot State,PrefabAsset Asset,bool Changed,string? Backup,string? Warning);
internal sealed record PrefabEdit(Snapshot State,PrefabInstances Instances);

internal sealed partial class SceneTools
{
    private Revision EditingPrefab(string revision,Guid game)
    {
        if (project.GameId!=game) throw new McpException("Open the matching project before editing prefabs");
        var state=Expected(revision);
        if (state.Playing) throw new McpException("Stop play before editing prefabs");
        return state.Revision;
    }

    internal Prefab CaptureBranch(Guid game,string revision,ulong root,string label,Guid? id)=>
        Access(()=>project.CapturePrefab(EditingPrefab(revision,game),root,label,id));

    internal Snapshot PublishBranch(Guid game,string revision,CancellationToken cancel,Action publish)=>
        Access(()=>
        {
            _=EditingPrefab(revision,game);
            var current=Describe(project.State);
            cancel.ThrowIfCancellationRequested();
            publish();
            return current;
        });

    internal event Action<Prefab,string,PrefabInstances>? PlacedPrefab;
    internal PrefabEdit AddInstances(string revision,Prefab asset,PrefabPlacement[] places,CancellationToken cancel,string? digest=null)=>
        Mutate(()=>
        {
            var stamp=EditingPrefab(revision,asset.GameId);
            cancel.ThrowIfCancellationRequested();
            var added=project.InstantiateBatch(stamp,asset,places);
            if (digest!=null) PlacedPrefab?.Invoke(asset,digest,added);
            return new PrefabEdit(Describe(project.State),added);
        });
}

internal sealed partial class GameWorkspace
{
    internal const int MaximumPrefabs=4096;
    private const string PrefabSuffix=".cosmicprefab";
    internal string Prefabs=>Path.Combine(Root,"Prefabs");
    private readonly Dictionary<string,DiskScene> savedPrefabs=new(StringComparer.Ordinal);

    // Keep at most one large parse or encode active per project window.
    // File access and the native codec run off the presentation thread.
    // Never wait on this semaphore while holding a scene command lock.
    private readonly SemaphoreSlim prefabIo=new(1,1);
    private async Task<T> PrefabWork<T>(Func<T> work,CancellationToken cancel)
    {
        await prefabIo.WaitAsync(cancel).ConfigureAwait(false);
        try { return await Task.Run(work,cancel).ConfigureAwait(false); }
        finally { prefabIo.Release(); }
    }

    internal static void CheckPrefabName(string label)
    {
        if (string.IsNullOrWhiteSpace(label) || label.Length>80 || label.Trim()!=label ||
            label[0]=='.' || label[^1]=='.' || label.Any(char.IsControl) ||
            label.AsSpan().IndexOfAny("<>:\"/\\|?*".AsSpan())>=0 || Utf8.GetByteCount(label)>Prefab.MaxNameBytes ||
            !label.IsNormalized(NormalizationForm.FormC))
            throw new ArgumentException("Use a prefab name of 1–80 characters without path separators or reserved symbols");
        string key=label.Split('.',2)[0].TrimEnd().ToUpperInvariant();
        if (key is "CON" or "NUL" or "PRN" or "AUX" or "CONIN$" or "CONOUT$" ||
            (key.Length==4 && "123456789¹²³".Contains(key[3]) && key[..3] is "COM" or "LPT"))
            throw new ArgumentException("Choose a prefab name that can be used as a file");
    }

    private void CheckPrefabProject()
    {
        var current=Open(Manifest);
        if (current.Id!=Id || current.Imported!=Imported || current.Name!=Name || current.Animation!=Animation)
            throw new IOException("The project changed on disk. Reopen it before using the prefab library");
    }

    // Membership is independent of file contents. Browsing does no
    // parsing and hashing of full hierarchies. Inspection returns a digest
    // of the exact selected bytes, checked again for placement and updates.
    private PrefabIndex ScanPrefabs(CancellationToken cancel)
    {
        CheckPrefabProject();
        string folder=Prefabs;
        var entries=new List<string>();
        bool exists=true;
        try { Regular(folder,true); }
        catch (Exception e) when (e is FileNotFoundException or DirectoryNotFoundException) { exists=false; }
        if (exists)
        {
            var options=new EnumerationOptions { AttributesToSkip=0,IgnoreInaccessible=false,
                MatchCasing=MatchCasing.CaseInsensitive,MatchType=MatchType.Simple };
            foreach (string path in Directory.EnumerateFiles(folder,"*"+PrefabSuffix,options))
            {
                cancel.ThrowIfCancellationRequested();
                if (entries.Count>=MaximumPrefabs) throw new InvalidDataException("Too many prefab assets in this project");
                Regular(path);
                string name=Path.GetFileName(path);
                if (!name.EndsWith(PrefabSuffix,StringComparison.Ordinal))
                    throw new InvalidDataException("Use lowercase .cosmicprefab file extensions");
                string label=name[..^PrefabSuffix.Length];
                CheckPrefabName(label);
                entries.Add(label);
            }
        }
        foreach (var path in Features(cancel).Keys.Where(p=>p.StartsWith("Prefabs/",StringComparison.Ordinal)))
        {
            if (entries.Count>=MaximumPrefabs) throw new InvalidDataException("Too many prefab assets in this project");
            entries.Add(Path.GetFileName(path)[..^PrefabSuffix.Length]);
        }
        entries.Sort(StringComparer.OrdinalIgnoreCase);
        for (int i=1;i<entries.Count;++i)
            if (StringComparer.OrdinalIgnoreCase.Equals(entries[i-1],entries[i]))
                throw new InvalidDataException("Prefab names must differ by more than case");
        string version=Convert.ToHexString(SHA256.HashData(Utf8.GetBytes(string.Join('\n',entries))));
        return new(version,entries.ToArray());
    }

    internal Task<PrefabIndex> ListPrefabs(CancellationToken cancel=default)=>PrefabWork(()=>ScanPrefabs(cancel),cancel);

    private static PrefabAsset Summary(Prefab asset,string digest,int length)=>
        new(asset.Id,asset.Name,digest,length,asset.RootName,asset.Local,asset.Objects,asset.Meshes,
            asset.Scripts,asset.Lights,asset.Cameras,asset.HasBody,asset.Inputs);

    private const int HashChunk=64*1024;

    private static void CheckEnd(Stream stream)
    {
        Span<byte> probe=stackalloc byte[1];
        if (stream.Read(probe)!=0) throw new IOException("The prefab length changed");
    }

    private static string CheckFile(Stream stream,int length,CancellationToken cancel)
    {
        using var sha=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        var buffer=ArrayPool<byte>.Shared.Rent(HashChunk);
        try
        {
            while (length!=0)
            {
                cancel.ThrowIfCancellationRequested();
                int count=Math.Min(length,HashChunk);
                var part=buffer.AsSpan(0,count);
                stream.ReadExactly(part);
                sha.AppendData(part);
                length-=count;
            }
            CheckEnd(stream);
            return Convert.ToHexString(sha.GetHashAndReset());
        }
        finally { ArrayPool<byte>.Shared.Return(buffer,clearArray:true); }
    }

    // Only the input to the native decoder needs to be contiguous.
    // Avoid keeping a large encoded file in the pool after a cold read.
    private PrefabCache.Entry ReadAsset(Stream stream,int length,string label,string? expected,
                                        PrefabCache? cache,CancellationToken cancel)
    {
        var entry=cache?.Borrow(label,length);
        try
        {
            // A large cache hit needs one streaming pass. A changed
            // file is read and hashed again as one contiguous image.
            if (entry is {} held && length>HashChunk)
            {
                string current=CheckFile(stream,length,cancel);
                cancel.ThrowIfCancellationRequested();
                if (expected!=null && current!=expected) throw new IOException("The prefab changed. Inspect it again");
                if (current==held.Digest)
                {
                    cache!.Hit();
                    entry=null;
                    return held;
                }
                held.Asset.Dispose();
                entry=null;
                stream.Position=0;
            }

            var bytes=length<=HashChunk ? ArrayPool<byte>.Shared.Rent(length) : GC.AllocateUninitializedArray<byte>(length);
            try
            {
                var image=bytes.AsSpan(0,length);
                stream.ReadExactly(image);
                CheckEnd(stream);
                cancel.ThrowIfCancellationRequested();
                string digest=Convert.ToHexString(SHA256.HashData(image));
                if (expected!=null && digest!=expected) throw new IOException("The prefab changed. Inspect it again");
                if (entry is {} small && digest==small.Digest)
                {
                    cache!.Hit();
                    entry=null;
                    return small;
                }
                var asset=Prefab.Decode(image);
                if (asset.Name==label && asset.GameId==Id) return new(asset,digest,length);
                asset.Dispose();
                throw new InvalidDataException("Prefab name or project ID does not match");
            }
            finally
            {
                if (length<=HashChunk) ArrayPool<byte>.Shared.Return(bytes,clearArray:true);
            }
        }
        finally { entry?.Asset.Dispose(); }
    }

    private T ReadPrefab<T>(string label,string? expected,CancellationToken cancel,Func<Prefab,string,int,T> visit)
    {
        CheckPrefabName(label);
        CheckPrefabProject();
        var feature=PackagedPrefab(label,cancel);
        if (feature==null) Regular(Prefabs,true);
        else if (expected!=null && expected!=feature.Digest) throw new IOException("The packaged prefab changed. Inspect it again.");
        string file=feature?.Resolve(Root) ?? Path.Combine(Prefabs,label+PrefabSuffix);
        Regular(file);
        // Keep the file stable through scene insertion on Windows. The
        // asset is never executed. Script types come from the open game.
        using var stream=new FileStream(file,FileMode.Open,FileAccess.Read,FileShare.Read,1,FileOptions.SequentialScan);
        long length=stream.Length;
        if (length is <1 or >Prefab.MaxBytes) throw new InvalidDataException("Invalid prefab size");
        cancel.ThrowIfCancellationRequested();
        var cache=Volatile.Read(ref prefabCache);
        var entry=ReadAsset(stream,(int)length,label,expected ?? feature?.Digest,cache,cancel);
        try
        {
            cancel.ThrowIfCancellationRequested();
            return visit(entry.Asset,entry.Digest,entry.Bytes);
        }
        finally
        {
            if (cache!=null) cache.Return(entry);
            else entry.Asset.Dispose();
        }
    }

    // Legacy placement records omit local flags, actor links and instance
    // data. Only the exact original asset can supply those values safely.
    internal System.Text.Json.JsonElement?[]? OriginalPlacementNodes(PlacementData.Record record,CancellationToken cancel)
    {
        prefabIo.Wait(cancel);
        try
        {
            return ReadPrefab(record.Asset,record.Digest,cancel,(asset,_,_)=>
            {
                if (asset.Id!=record.Prefab || asset.Objects!=record.Members.Length)
                    throw new InvalidDataException("The original placement does not match the saved prefab.");
                return PlacementData.Nodes(asset);
            });
        }
        finally { prefabIo.Release(); }
    }

    internal Task<PrefabAsset> InspectPrefab(string label,string? expected=null,CancellationToken cancel=default)=>
        PrefabWork(()=>ReadPrefab(label,expected,cancel,Summary),cancel);

    internal Task<PrefabEdit> PlacePrefab(SceneTools tools,string revision,string label,string digest,
                                          PrefabPlacement[] places,CancellationToken cancel=default)=>
        PrefabWork(()=>
        {
            ArgumentException.ThrowIfNullOrEmpty(digest);
            return ReadPrefab(label,digest,cancel,(asset,hash,_)=>tools.AddInstances(revision,asset,places,cancel,hash));
        },cancel);

    // 'new' never replaces a file. Updating a prefab preserves its UUID.
    // A displaced version is kept as a backup using the scene writer.
    internal Task<PrefabWrite> SavePrefab(SceneTools tools,string revision,ulong root,string label,
        string expected,CancellationToken cancel=default,Action? staged=null)=>PrefabWork(()=>
    {
        ArgumentException.ThrowIfNullOrEmpty(expected);
        CheckPrefabName(label);
        using var lease=Lease();
        var index=ScanPrefabs(cancel);
        if (PackagedPrefab(label,cancel) is {} package)
            throw new IOException(package.Relative+" is locked. Choose a new name to save a local variant.");
        string file=Path.Combine(Prefabs,label+PrefabSuffix);
        int position=Array.BinarySearch(index.Names,label,StringComparer.OrdinalIgnoreCase);
        PrefabAsset? old=null;
        DiskScene? prior=null;
        if (expected=="new")
        {
            if (position>=0) throw new IOException("A prefab with this name already exists");
            if (index.Names.Length>=MaximumPrefabs) throw new IOException("Prefab count limit reached");
        }
        else
        {
            if (position<0 || index.Names[position]!=label) throw new IOException("The prefab name changed. Inspect the library again");
            old=ReadPrefab(label,expected,cancel,Summary);
            prior=savedPrefabs.TryGetValue(label,out var known) && known.Digest==old.Digest
                ? known : new DiskScene(file,old.Digest);
        }
        cancel.ThrowIfCancellationRequested();
        using var asset=tools.CaptureBranch(Id,revision,root,label,old?.Id);
        cancel.ThrowIfCancellationRequested();
        var bytes=asset.Encode();
        cancel.ThrowIfCancellationRequested();
        if (old!=null && Convert.ToHexString(SHA256.HashData(bytes))==old.Digest)
        {
            if (!SceneStorage.Matches(prior!)) throw new IOException("The prefab changed. Inspect it again");
            return new PrefabWrite(tools.PublishBranch(Id,revision,cancel,()=>{}),old,false,null,null);
        }
        Directory.CreateDirectory(Prefabs);
        Regular(Prefabs,true);
        Snapshot? state=null;
        var saved=SceneStorage.WritePrefab(file,prior,bytes,cancel,publish=>
        {
            staged?.Invoke();
            CheckPrefabProject();
            Regular(Prefabs,true);
            state=tools.PublishBranch(Id,revision,cancel,publish);
        });
        if (saved.Warning==null) savedPrefabs[label]=saved.Scene;
        else savedPrefabs.Remove(label);
        return new PrefabWrite(state!,Summary(asset,saved.Scene.Digest,bytes.Length),true,
            saved.Scene.Backup!=null ? Path.GetFileName(saved.Scene.Backup) : null,saved.Warning);
    },cancel);
}
