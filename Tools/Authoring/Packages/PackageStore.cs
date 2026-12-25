using System.Text;
using System.Text.Json;

namespace Cosmic.Tools.Packages;

internal sealed record PackageSet(Manifest Direct,Lockfile Resolved,string Stamp);
internal sealed record Change(string Id,string? Previous,string? Next,string Cause,string? Hash);
internal sealed record PackagePlan(PackageScope Scope,string Previous,Manifest Direct,Lockfile Resolved,
    Change[] Changes,Review[] Review,string[] Warnings)
{
    internal string Token=>Data.Fingerprint(new {Scope,Previous,Direct,Resolved});
}

internal sealed partial class PackageStore
{
    internal const string ManifestFile="manifest.json",LockFile="packages-lock.json";
    private const int MaxRequirements=128,MaxLocked=256;
    internal readonly PackageScope Scope;
    internal readonly string Root,Cache,Kit,Profile,Project;
    private readonly string manifest,locked,journal,backup;
    private readonly Semver engine=Semver.Parse(ReleaseProfile.Current.Version);
    private sealed record Journal(byte[]? Manifest,byte[]? Lock,string NewManifest,string NewLock);
    private static readonly Manifest Empty=new(1,[]);
    private static readonly Lockfile None=new(1,Data.Fingerprint(Empty),[]);

    internal static string DefaultProfile=>Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"Cosmic","Studio");
    internal static string CacheAt(string profile)=>Path.Combine(Path.GetFullPath(profile),"Cache","Packages","v1");
    internal PackageStore(string project,string? profile=null,PackageScope scope=PackageScope.Project,string? kit=null)
    {
        Project=Path.TrimEndingDirectorySeparator(Path.GetFullPath(project));
        Profile=Path.TrimEndingDirectorySeparator(Path.GetFullPath(profile ?? DefaultProfile));
        if (Under(Profile,Project)) throw new InvalidDataException("A profile must be outside the game.");
        // The CLI and Studio in an installation must resolve
        // identical immutable kit sources. A standalone/test host can carry
        // those beside its own executable.
        string bundled=Path.Combine(GameWorkspace.RuntimeRoot,"bin","Cosmic.Studio",GameWorkspace.HostConfiguration,"Packages","Kit");
        string local=Path.Combine(AppContext.BaseDirectory,"Packages","Kit");
        Kit=Path.GetFullPath(kit ?? (Directory.Exists(local) ? local : bundled));
        Cache=CacheAt(Profile);
        Scope=scope;
        Root=scope switch
        {
            PackageScope.Project=>Path.Combine(Project,"Packages"),
            PackageScope.User=>Path.Combine(Profile,"User","Packages"),
            PackageScope.Engine=>Path.Combine(Profile,"Kits",Data.Hash(Encoding.UTF8.GetBytes(Kit.ToUpperInvariant()))[..24],"Packages"),
            _=>throw new ArgumentOutOfRangeException(nameof(scope))
        };
        manifest=Path.Combine(Root,ManifestFile);
        locked=Path.Combine(Root,LockFile);
        journal=Path.Combine(Root,".pending.json");
        backup=Path.Combine(Profile,"Recovery","Packages",Data.Hash(Encoding.UTF8.GetBytes(Root.ToUpperInvariant()))+".json");
    }
    private static bool Under(string path,string parent)
    {
        var relative=Path.GetRelativePath(parent,path);
        return !Path.IsPathRooted(relative) && relative!=".." &&
            !relative.StartsWith(".."+Path.DirectorySeparatorChar,StringComparison.Ordinal);
    }
    internal bool Exists=>File.Exists(manifest) || File.Exists(locked) || File.Exists(journal);
    internal string Address(string hash)=>Data.IsHash(hash) ? Path.Combine(Cache,hash)
        : throw new InvalidDataException("Invalid package hash.");
    internal string Embedded(string id)=>Path.Combine(Root,Data.Id(id));

    private void Check(string id,Source source,bool original=false)
    {
        Data.Id(id);
        if (source==null || !Enum.IsDefined(source.Kind) || source.Location.Length>2048 ||
            source.Location.Any(char.IsControl) || source.Kind!=SourceKind.Git && (source.Ref!=null || source.Subfolder!=null))
            throw new InvalidDataException("Invalid package origin for "+id+".");
        if (Scope==PackageScope.Engine && source.Kind!=SourceKind.Kit)
            throw new InvalidDataException("Engine scope only enables bundled tools.");
        if (Data.Reserved(id) && source.Kind is not (SourceKind.Kit or SourceKind.Embedded))
            throw new InvalidDataException("Only a matched kit may supply "+id+".");
        if (source.Kind==SourceKind.Embedded)
        {
            if (Scope!=PackageScope.Project || source.Location!=id || original)
                throw new InvalidDataException("Only a project can contain an explicit embedded package.");
        }
        else if (source.Kind==SourceKind.Kit)
        {
            if (source.Location!="" || !Data.Reserved(id)) throw new InvalidDataException("Invalid bundled origin.");
        }
        else if (source.Kind==SourceKind.Git) GitPackage.Check(source);
        else if (!Path.IsPathFullyQualified(source.Location) || source.Location.Contains("://",StringComparison.Ordinal) ||
            Path.GetFullPath(source.Location)!=source.Location)
            throw new InvalidDataException("Use an absolute normalized origin. Embed to make editable source portable.");
    }
    private void Check(Manifest file)
    {
        if (file.Format!=1) throw new InvalidDataException("Unsupported package manifest version.");
        if (file.Requirements.Length>MaxRequirements || file.Origins?.Count>MaxRequirements)
            throw new InvalidDataException($"The package manifest allows {MaxRequirements} direct requirements and {MaxRequirements} explicit origins.");
        var ids=new HashSet<string>();
        foreach (var item in file.Requirements)
        {
            if (item==null || !ids.Add(item.Id)) throw new InvalidDataException("Duplicate requirement.");
            Check(item.Id,item.Source);
            _=Semver.Accepts(item.Range,engine);
        }
        if (file.Origins!=null) foreach (var (id,source) in file.Origins) Check(id,source);
    }
    private Source Origin(Manifest direct,string id,Source? parent)
    {
        if (direct.Requirements.FirstOrDefault(r=>r.Id==id) is { } requirement) return requirement.Source;
        if (direct.Origins?.TryGetValue(id,out var exact)==true) return exact;
        if (Data.Reserved(id)) return new(SourceKind.Kit);
        if (parent?.Kind==SourceKind.Registry) return parent;
        throw new InvalidDataException("Declare an approved origin for "+id+" in the manifest.");
    }

    private void Check(Manifest direct,Lockfile file)
    {
        Check(direct);
        if (file.Packages.Length>MaxLocked)
            throw new InvalidDataException($"The package lock exceeds its limit of {MaxLocked} distinct packages.");
        if (file.Format!=1 || file.Manifest!=Data.Fingerprint(direct) ||
            file.Packages.Any(x=>x==null)) throw new InvalidDataException("Package lock does not match the manifest. Resolve explicitly.");
        var map=file.Packages.ToDictionary(p=>p.Id,StringComparer.Ordinal);
        HashSet<string> visiting=[],visited=[];
        void Visit(string id,string range,Source? source)
        {
            Data.Id(id);
            if (!map.TryGetValue(id,out var item) || !Data.IsHash(item.Hash) ||
                item.Origin!=Origin(direct,id,source) || !Semver.Accepts(range,Semver.Parse(item.Version)))
                throw new InvalidDataException("Locked version or origin of "+id+" cannot satisfy "+range+".");
            Check(id,item.Origin);
            if ((item.Commit!=null)!=(item.Origin.Kind==SourceKind.Git) ||
                item.Commit!=null && !GitPackage.Commit().IsMatch(item.Commit))
                throw new InvalidDataException("Missing or invalid locked commit.");
            if (item.Origin.Kind==SourceKind.Embedded && (item.Base!=null || Data.Reserved(item.Id)))
            {
                if (item.Base==null || !Data.IsHash(item.Base.Hash) || Data.Reserved(item.Id) && item.Id!=item.Base.Id)
                    throw new InvalidDataException("Embedded origin missing.");
                Check(item.Base.Id,item.Base.Origin,true);
                _=Semver.Parse(item.Base.Version);
            }
            else if (item.Base!=null) throw new InvalidDataException("Unexpected override base.");
            if (visited.Contains(id)) return;
            if (!visiting.Add(id)) throw new InvalidDataException("Package dependency cycle through "+id+".");
            if (item.Dependencies.Count>64) throw new InvalidDataException("Too many dependencies.");
            foreach (var (child,version) in item.Dependencies)
                Visit(child,version,item.Base?.Origin ?? item.Origin);
            visiting.Remove(id);
            visited.Add(id);
        }
        foreach (var entry in direct.Requirements) Visit(entry.Id,entry.Range,null);
        if (visited.Count!=map.Count) throw new InvalidDataException("Unreachable packages in the lock.");
    }

    private static string Stamp(byte[]? direct,byte[]? file)=>Data.Hash(Encoding.ASCII.GetBytes(
        (direct==null ? "none" : Data.Hash(direct))+"/"+(file==null ? "none" : Data.Hash(file))));
    private static byte[]? Existing(string file)=>File.Exists(file) ? Data.Read(file) : null;
    internal PackageSet Read()
    {
        if (Directory.Exists(Root)) Data.Regular(Root,true);
        if (File.Exists(journal)) throw new IOException("An interrupted package operation needs recovery.");
        var a=Existing(manifest);
        var b=Existing(locked);
        if (a==null && b==null) return new(Empty,None,Stamp(null,null));
        if (a==null || b==null) throw new InvalidDataException("Incomplete package pair. Restore a backup or resolve the manifest.");
        var direct=Data.Decode<Manifest>(a);
        var file=Data.Decode<Lockfile>(b);
        Check(direct,file);
        return new(direct,file,Stamp(a,b));
    }
    private FileStream Lease()
    {
        Directory.CreateDirectory(Root);
        Data.Regular(Root,true);
        return new(Path.Combine(Root,".packages.lease"),FileMode.OpenOrCreate,FileAccess.ReadWrite,FileShare.None,1,FileOptions.DeleteOnClose);
    }
    private static void Put(string file,byte[] content,bool overwrite)
    {
        var folder=Path.GetDirectoryName(file)!;
        Directory.CreateDirectory(folder);
        Data.Regular(folder,true);
        if (File.Exists(file)) Data.Regular(file);
        var stage=Path.Combine(folder,".write-"+Guid.NewGuid().ToString("N"));
        try
        {
            using (var stream=new FileStream(stage,FileMode.CreateNew,FileAccess.Write,FileShare.None))
            { stream.Write(content);stream.Flush(true); }
            File.Move(stage,file,overwrite);
        }
        finally { if (File.Exists(stage)) File.Delete(stage); }
    }
    private void Reverse(Journal change)
    {
        static void Validate(string file,byte[]? before,string written)
        {
            var now=Existing(file);
            if (now==null ? before==null : Data.Hash(now)==written || before!=null && now.AsSpan().SequenceEqual(before)) return;
            throw new IOException("A newer file exists. Keep both versions for manual recovery. "+file);
        }
        Validate(manifest,change.Manifest,change.NewManifest);
        Validate(locked,change.Lock,change.NewLock);
        void Restore(string file,byte[]? previous)
        {
            if (previous==null) { if (File.Exists(file)) File.Delete(file); }
            else Put(file,previous,true);
        }
        Restore(manifest,change.Manifest);
        Restore(locked,change.Lock);
    }
    internal void Recover(bool previous)
    {
        using var lease=Lease();
        string file=previous ? backup : journal;
        if (previous && File.Exists(journal)) throw new InvalidOperationException("Recover the pending write first.");
        var change=Data.Decode<Journal>(Data.Read(file,16*1024*1024));
        if ((change.Manifest==null)!=(change.Lock==null)) throw new InvalidDataException("Invalid backup.");
        if (change.Manifest!=null) Check(Data.Decode<Manifest>(change.Manifest),Data.Decode<Lockfile>(change.Lock!));
        Reverse(change);
        if (!previous) File.Delete(journal);
    }
    internal PackageSet Apply(PackagePlan plan,string expected,CancellationToken cancel=default)
    {
        if (expected!=plan.Token || plan.Scope!=Scope) throw new InvalidDataException("Review this exact change first.");
        Check(plan.Direct,plan.Resolved);
        using var lease=Lease();
        var current=Read();
        if (current.Stamp!=plan.Previous) throw new IOException("Stale package plan. Refresh before applying.");
        var copies=new List<(string Destination,PackageTree Source)>();
        foreach (var item in plan.Resolved.Packages)
        {
            cancel.ThrowIfCancellationRequested();
            if (item.Base!=null && !current.Resolved.Packages.Any(x=>x.Id==item.Id && x.Base!=null))
            {
                var existing=Embedded(item.Id);
                if (Path.Exists(existing)) throw new IOException("Editable source appeared after review. "+item.Id);
                var tree=PackageTree.Folder(Address(item.Hash),cancel);
                if (tree.Digest!=item.Hash || tree.Spec.Id!=item.Id) throw new InvalidDataException("Staged source mismatch.");
                copies.Add((existing,tree));
            }
            else _=Verified(item,cancel);
            if (item.Origin.Kind==SourceKind.Folder && plan.Changes.Any(c=>c.Id==item.Id) &&
                PackageTree.Folder(item.Origin.Location,cancel).Digest!=item.Hash)
                throw new IOException("Local package changed after review. "+item.Id);
        }
        byte[] a=Data.Encode(plan.Direct),b=Data.Encode(plan.Resolved);
        if (a.Length>4*1024*1024 || b.Length>4*1024*1024) throw new InvalidDataException("Package metadata too large.");
        var change=new Journal(Existing(manifest),Existing(locked),Data.Hash(a),Data.Hash(b));
        if (Stamp(change.Manifest,change.Lock)!=plan.Previous) throw new IOException("Stale package files.");
        cancel.ThrowIfCancellationRequested();
        Put(journal,Data.Encode(change),false);
        try
        {
            foreach (var (destination,tree) in copies) tree.Materialize(destination,cancel);
            Put(manifest,a,true);
            Put(locked,b,true);
            Put(backup,Data.Encode(change),true);
            File.Delete(journal);
        }
        catch
        {
            Reverse(change);
            File.Delete(journal);
            throw;
        }
        return Read();
    }

    private void Save(PackageTree tree,CancellationToken cancel)
    {
        var path=Address(tree.Digest);
        if (!Directory.Exists(path))
        {
            try { tree.Materialize(path,cancel);return; }
            catch (IOException) when (Directory.Exists(path)) { }
        }
        if (PackageTree.Folder(path,cancel).Digest!=tree.Digest)
            throw new InvalidDataException("Cache integrity failure for "+tree.Spec.Id+". Quarantine it before restoring.");
    }
    internal PackageTree Verified(Locked item,CancellationToken cancel=default)
    {
        var folder=item.Origin.Kind==SourceKind.Embedded ? Embedded(item.Id) : Address(item.Hash);
        var tree=PackageTree.Folder(folder,cancel);
        if (tree.Spec.Id!=item.Id || tree.Spec.Version!=item.Version || tree.Digest!=item.Hash ||
            Data.Fingerprint(tree.Spec.Dependencies)!=Data.Fingerprint(item.Dependencies))
            throw new InvalidDataException("Package identity changed. Review "+item.Id+" "+item.Version+" before use.");
        Compatible(tree);
        return tree;
    }
    private void Compatible(PackageTree tree)
    {
        if (!Semver.Accepts(tree.Spec.Engine,engine,true))
            throw new InvalidDataException(tree.Spec.Id+" requires engine "+tree.Spec.Engine+".");
        if (Scope!=PackageScope.Project && tree.HasRuntime)
            throw new InvalidDataException("Runtime dependencies belong to the project. "+tree.Spec.Id);
    }

    internal async Task<PackageSet> Restore(bool sources=false,bool online=false,CancellationToken cancel=default)
    {
        var set=Read();
        foreach (var item in set.Resolved.Packages)
        {
            cancel.ThrowIfCancellationRequested();
            if (item.Origin.Kind!=SourceKind.Embedded && !Directory.Exists(Address(item.Hash)))
            {
                if (!sources && item.Origin.Kind!=SourceKind.Kit) throw new FileNotFoundException(
                    $"Missing {item.Id} {item.Version} from {item.Origin.Location}. Restore explicitly from its approved origin.");
                var acquired=await Fetch(item.Origin,item.Id,item.Commit,item.Version,online,cancel).ConfigureAwait(false);
                if (acquired.Tree.Digest!=item.Hash) throw new InvalidDataException("Content mismatch on locked restore. "+item.Id);
                Save(acquired.Tree,cancel);
            }
            _=Verified(item,cancel);
        }
        if (Read().Stamp!=set.Stamp) throw new IOException("Package set changed while restoring.");
        return set;
    }

    private async Task<(PackageTree Tree,string? Commit)> Fetch(Source origin,string id,string? commit,string? version,
        bool online,CancellationToken cancel)
    {
        Check(id,origin);
        switch (origin.Kind)
        {
            case SourceKind.Kit: return (PackageTree.Folder(Path.Combine(Kit,id),cancel),null);
            case SourceKind.Embedded: return (PackageTree.Folder(Embedded(id),cancel),null);
            case SourceKind.Folder: return (PackageTree.Folder(origin.Location,cancel),null);
            case SourceKind.Archive: return (PackageTree.Unpack(origin.Location,cancel),null);
            case SourceKind.Git: return await GitPackage.Fetch(origin,commit,online,cancel).ConfigureAwait(false);
            case SourceKind.Registry:
                var registry=PackageCatalog.Read(origin.Location);
                var release=registry.Releases.SingleOrDefault(r=>r.Package.Id==id && r.Package.Version==version)
                    ?? throw new FileNotFoundException($"Missing {id} {version} in {origin.Location}.");
                return (PackageCatalog.Extract(origin.Location,release,cancel),null);
            default: throw new InvalidOperationException("Unsupported source.");
        }
    }
}
