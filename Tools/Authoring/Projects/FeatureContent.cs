using Cosmic.Tools.Packages;

namespace Cosmic.Tools;

internal sealed partial class GameWorkspace
{
    // Embedded features keep the public document and prefab names. Index
    // immutable hashes, never a path supplied by a scene or MCP client.
    private sealed record FeatureFile(string Package,string Path,string Digest)
    {
        internal string Relative=>"Packages/"+Package+"/"+Path;
        internal string Resolve(string root)
        {
            string path=root;
            foreach (var part in Relative.Split('/'))
            {
                Regular(path,true);
                path=System.IO.Path.Combine(path,part);
            }
            Regular(path);
            return path;
        }
    }
    private sealed record FeatureSet(string Stamp,Dictionary<string,FeatureFile> Files);
    private FeatureSet? featureIndex;
    private static readonly IReadOnlyDictionary<string,FeatureFile> emptyContent=new Dictionary<string,FeatureFile>();
    private IReadOnlyDictionary<string,FeatureFile> Features(CancellationToken cancel)
    {
        var store=Packages;
        if (!store.Exists) return emptyContent;
        var snapshot=store.Read();
        var existing=Volatile.Read(ref featureIndex);
        if (existing?.Stamp==snapshot.Stamp) return existing.Files;
        var index=new Dictionary<string,FeatureFile>(StringComparer.OrdinalIgnoreCase);
        int waves=0;
        foreach (var item in snapshot.Resolved.Packages)
        {
            if (item.Origin.Kind!=SourceKind.Embedded) continue;
            var tree=store.Verified(item,cancel);
            foreach (var path in tree.Paths)
            {
                cancel.ThrowIfCancellationRequested();
                if (path.Split('/') is ["Assets","UI",var file] && Path.GetExtension(file) is ".cui" or ".cstyle" or ".ctheme")
                    ScreenName(Path.GetFileNameWithoutExtension(file));
                else if (path.Split('/') is ["Prefabs",var label] && label.EndsWith(PrefabSuffix,StringComparison.Ordinal))
                    CheckPrefabName(label[..^PrefabSuffix.Length]);
                else if (path.Split('/') is ["Assets","Audio",..] && path.EndsWith(".wav",StringComparison.OrdinalIgnoreCase))
                {
                    var feature=new FeatureFile(item.Id,path,tree.FileHash(path));
                    if (++waves>SoundCatalog.MaxClips || !index.TryAdd(feature.Relative,feature))
                        throw new InvalidDataException("Too many embedded WAVE sources or duplicate package path. "+path);
                    continue;
                }
                else continue;
                if (index.Count-waves>=MaximumPrefabs+3*1024 || !index.TryAdd(path,new(item.Id,path,tree.FileHash(path))))
                    throw new InvalidDataException("Too many embedded documents or duplicate content path. "+path);
            }
        }
        foreach (var entry in index.Values)
        {
            if (!entry.Path.StartsWith("Assets/UI/",StringComparison.Ordinal)) continue;
            string name=Path.GetFileNameWithoutExtension(entry.Path);
            if (!index.TryGetValue("Assets/UI/"+name+".cui",out var layout) || layout.Package!=entry.Package ||
                Path.GetFileNameWithoutExtension(layout.Path)!=name)
                throw new InvalidDataException(entry.Relative+" needs a matching layout in the same package.");
        }
        if (store.Read().Stamp!=snapshot.Stamp) throw new IOException("Package selection changed. Refresh the project.");
        Volatile.Write(ref featureIndex,new(snapshot.Stamp,index));
        return index;
    }

    internal void IndexFeatureContent(CancellationToken cancel)=>_=Features(cancel);
    private string[] PackagedWaves(CancellationToken cancel)=>Features(cancel).Values
        .Where(x=>x.Path.StartsWith("Assets/Audio/",StringComparison.Ordinal))
        .Select(x=>x.Relative).Order(StringComparer.Ordinal).ToArray();

    private AudioInput PackagedWave(WaveSource wave,string leaf,CancellationToken cancel)
    {
        if (!Features(cancel).TryGetValue(wave.File,out var file) || file.Relative!=wave.File ||
            !file.Path.StartsWith("Assets/Audio/",StringComparison.Ordinal))
            throw new FileNotFoundException("Missing verified embedded audio source. "+wave.File);
        string resolved=file.Resolve(Root);
        var hash=AudioDigest(resolved,cancel,wave:true);
        if (!string.Equals(file.Digest,hash,StringComparison.OrdinalIgnoreCase))
            throw new IOException("Embedded audio source changed. Verify its package. "+file.Relative);
        return new(wave with { File=resolved },leaf,hash,file.Relative);
    }

    internal string PrefabSource(string name,CancellationToken cancel)
    {
        CheckPrefabName(name);
        return PackagedPrefab(name,cancel)?.Relative ?? "Prefabs/"+name+PrefabSuffix;
    }
    private FeatureFile? PackagedPrefab(string name,CancellationToken cancel)
    {
        var path="Prefabs/"+name+PrefabSuffix;
        if (!Features(cancel).TryGetValue(path,out var file)) return null;
        if (file.Path!=path || File.Exists(Path.Combine(Root,path)))
            throw new InvalidDataException("Ambiguous prefab. Keep one exact name across embedded features and Prefabs. "+name);
        return file;
    }
}
