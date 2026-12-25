using System.Runtime.CompilerServices;

namespace Cosmic.Tools.Packages;

internal sealed partial class PackageStore
{
    private sealed record Need(string Id,string Range,Source? Parent,string[] Path)
    {
        internal string Reason=>string.Join(" → ",Path.Append(Id+" "+Range));
    }
    private sealed record Choice(Locked Release,string Cause);
    private sealed record Staged(PackageTree Tree,BaseRelease Base);
    internal Task<PackagePlan> Add(Requirement request,bool online=false,CancellationToken cancel=default)
    {
        var before=Read();
        if (before.Resolved.Packages.Any(x=>x.Id==request.Id && x.Origin.Kind==SourceKind.Embedded) && request.Source.Kind!=SourceKind.Embedded)
            throw new InvalidOperationException("Keep the customized source or explicitly remove its override first.");
        var entries=before.Direct.Requirements.Where(x=>x.Id!=request.Id).Append(request).OrderBy(x=>x.Id,StringComparer.Ordinal);
        return Solve(before,before.Direct with {Requirements=entries.ToArray()},request.Id,online,null,cancel);
    }

    internal Task<PackagePlan> Update(string id,string? range=null,bool online=false,CancellationToken cancel=default)
    {
        var before=Read();
        if (!before.Resolved.Packages.Any(x=>x.Id==id)) throw new ArgumentException("Package is not installed.");
        if (range!=null && !before.Direct.Requirements.Any(x=>x.Id==id))
            throw new InvalidOperationException("Only a direct requirement may change its range.");
        var direct=before.Direct with {Requirements=before.Direct.Requirements
            .Select(r=>r.Id==id && range!=null ? r with {Range=range} : r).ToArray()};
        return Solve(before,direct,id,online,null,cancel);
    }

    internal Task<PackagePlan> Remove(string id,CancellationToken cancel=default)
    {
        var before=Read();
        if (!before.Direct.Requirements.Any(r=>r.Id==id))
            throw new InvalidOperationException("Remove the direct package that requires "+id+".");
        var direct=before.Direct with {Requirements=before.Direct.Requirements.Where(r=>r.Id!=id).ToArray()};
        return Solve(before,direct,null,false,null,cancel);
    }

    internal Task<PackagePlan> Resolve(Manifest requested,bool online=false,CancellationToken cancel=default)
        =>Solve(Read(),requested,null,online,null,cancel);

    internal Task<PackagePlan> Customize(string id,string? forkId=null,CancellationToken cancel=default)
    {
        if (Scope!=PackageScope.Project) throw new InvalidOperationException("Customize a project requirement.");
        var before=Read();
        var original=before.Resolved.Packages.Single(p=>p.Id==id);
        if (original.Origin.Kind==SourceKind.Embedded && original.Base==null)
            throw new InvalidOperationException("This is an original embedded feature. Publish an archive before forking it.");
        var tree=Verified(original,cancel);
        var from=original.Base ?? new BaseRelease(original.Id,original.Version,original.Hash,original.Origin,original.Commit);
        if (forkId!=null)
        {
            if (before.Resolved.Packages.Any(p=>p.Id==forkId)) throw new InvalidDataException("Package ID is already in use.");
            tree=tree.Fork(forkId);
        }
        else if (original.Base!=null) throw new InvalidOperationException("Already embedded.");
        string target=tree.Spec.Id;
        if (Path.Exists(Embedded(target))) throw new IOException("Preserving existing package source. Choose a new ID or review the existing folder.");
        var request=new Requirement(target,tree.Spec.Version,new(SourceKind.Embedded,target));
        var direct=before.Direct.Requirements.Where(r=>r.Id!=target).Append(request).OrderBy(r=>r.Id,StringComparer.Ordinal);
        return Solve(before,before.Direct with {Requirements=direct.ToArray()},target,false,new(tree,from),cancel);
    }

    internal async Task<Conflict[]> Compare(string id,string version,bool online=false,CancellationToken cancel=default)
    {
        var previous=Read().Resolved.Packages.Single(p=>p.Id==id).Base ?? throw new InvalidOperationException("Select an embedded tool.");
        var original=PackageTree.Folder(Address(previous.Hash),cancel);
        if (original.Digest!=previous.Hash) throw new InvalidDataException("Original release unavailable. Local work preserved.");
        var mine=PackageTree.Folder(Embedded(id),cancel);
        var incoming=(await Fetch(previous.Origin,previous.Id,null,version,online,cancel).ConfigureAwait(false)).Tree;
        if (incoming.Spec.Id!=previous.Id || incoming.Spec.Version!=version) throw new InvalidDataException("Unexpected upstream version.");
        Save(incoming,cancel);
        return original.Paths.Concat(mine.Paths).Concat(incoming.Paths).Distinct().Order(StringComparer.Ordinal)
            .Select(path=>
            {
                string a=original.FileHash(path),b=mine.FileHash(path),c=incoming.FileHash(path);
                return new Conflict(path,a,b,c,a!=b && a!=c && b!=c);
            }).Where(x=>x.Original!=x.Mine || x.Original!=x.Incoming).ToArray();
    }

    private async Task<PackagePlan> Solve(PackageSet before,Manifest direct,string? update,bool online,Staged? staged,
        CancellationToken cancel)
    {
        Check(direct);
        var installed=before.Resolved.Packages.ToDictionary(p=>p.Id);
        var selected=new Dictionary<string,Choice>(StringComparer.Ordinal);
        var catalogs=new Dictionary<string,Catalog>(StringComparer.OrdinalIgnoreCase);
        var offers=new Dictionary<(string Id,Source Source),Locked>();
        var reasons=new List<string>();
        var options=new SortedSet<string>(StringComparer.Ordinal);
        const int maxSearches=20000,maxPending=2048;
        int searches=0;
        string? budgetFailure=null;
        void Issue(string line)
        {
            if (reasons.Count<12 && !reasons.Contains(line)) reasons.Add(line);
        }
        async IAsyncEnumerable<Locked> Candidates(Need need,Source origin,[EnumeratorCancellation] CancellationToken token)
        {
            string id=need.Id;
            var old=installed.GetValueOrDefault(id);
            if (old!=null && old.Origin==origin && id!=update && Semver.Accepts(need.Range,Semver.Parse(old.Version)))
            {
                yield return old;
                if (origin.Kind!=SourceKind.Registry) yield break;
            }
            if (origin.Kind==SourceKind.Registry)
            {
                if (!catalogs.TryGetValue(origin.Location,out var registry))
                    registry=catalogs[origin.Location]=PackageCatalog.Read(origin.Location);
                var ordered=registry.Releases.Where(r=>r.Package.Id==id)
                    .OrderByDescending(r=>Semver.Parse(r.Package.Version)).ToArray();
                var valid=ordered.Where(r=>Semver.Accepts(need.Range,Semver.Parse(r.Package.Version)) &&
                    Semver.Accepts(r.Package.Engine,engine,true)).ToArray();
                foreach (var release in ordered.Take(8)) options.Add(id+" "+release.Package.Version);
                foreach (var release in valid)
                {
                    token.ThrowIfCancellationRequested();
                    if (old!=null && release.Package.Version==old.Version && old.Origin==origin)
                    {
                        if (old.Hash!=release.Hash) throw new InvalidDataException("A published registry version changed. "+id+" "+old.Version);
                        if (id!=update) continue;
                    }
                    var p=release.Package;
                    yield return new(p.Id,p.Version,release.Hash,origin,null,p.Dependencies);
                }
                yield break;
            }
            if (!offers.TryGetValue((id,origin),out var offer))
            {
                (PackageTree Tree,string? Commit) result=staged!=null && id==staged.Tree.Spec.Id
                    ? (staged.Tree,null) : await Fetch(origin,id,null,null,online,token).ConfigureAwait(false);
                var tree=result.Tree;
                if (tree.Spec.Id!=id) throw new InvalidDataException("Expected "+id+", found "+tree.Spec.Id+".");
                Compatible(tree);
                Save(tree,token);
                var basis=origin.Kind==SourceKind.Embedded ? staged?.Tree.Spec.Id==id ? staged.Base : old?.Base : null;
                offer=offers[(id,origin)]=new(id,tree.Spec.Version,tree.Digest,origin,result.Commit,tree.Spec.Dependencies,basis);
            }
            if (Semver.Accepts(need.Range,Semver.Parse(offer.Version))) yield return offer;
            else options.Add(id+" "+offer.Version);
        }

        // Depth-first backtracking, with the locked release first for every
        // unchanged input. Only the complete graph may become a proposal.
        async Task<bool> Search(List<Need> pending)
        {
            cancel.ThrowIfCancellationRequested();
            if (++searches>maxSearches)
                throw new InvalidDataException($"Dependency search exhausted {maxSearches} steps. No conclusion about compatibility. Pin ambiguous ranges to reduce backtracking.");
            if (pending.Count>maxPending)
            {
                budgetFailure??=$"Dependency queue exceeds {maxPending} pending requirements at {pending[^1].Id}.";
                return false;
            }
            // Bound synchronous continuations even for a dense acyclic graph.
            if ((searches & 31)==0) await Task.Yield();
            if (pending.Count==0) return true;
            var need=pending[^1];
            pending.RemoveAt(pending.Count-1);
            // A path is bounded by the lock capacity. The per-package fan-out
            // limit is independent of depth, and only a repeated ID is a cycle.
            if (need.Path.Any(x=>x.StartsWith(need.Id+" ",StringComparison.Ordinal)))
            {Issue("Cycle · "+need.Reason);return false;}
            var source=Origin(direct,need.Id,need.Parent);
            if (selected.TryGetValue(need.Id,out var prior))
            {
                if (prior.Release.Origin!=source || !Semver.Accepts(need.Range,Semver.Parse(prior.Release.Version)))
                {
                    Issue(prior.Cause+" selected "+prior.Release.Version+" from "+prior.Release.Origin.Location+
                        " conflicts with "+need.Reason+" from "+source.Location+".");
                    return false;
                }
                return await Search(pending).ConfigureAwait(false);
            }
            if (selected.Count==MaxLocked)
            {
                budgetFailure??=$"Dependency graph exceeds {MaxLocked} distinct packages at {need.Id} (path length {need.Path.Length+1}).";
                return false;
            }
            bool any=false;
            await foreach (var release in Candidates(need,source,cancel).ConfigureAwait(false))
            {
                any=true;
                var branch=new List<Need>(pending);
                string[] path=[..need.Path,release.Id+" "+release.Version];
                foreach (var (child,range) in release.Dependencies.OrderByDescending(x=>x.Key,StringComparer.Ordinal))
                    branch.Add(new(child,range,release.Base?.Origin ?? release.Origin,path));
                selected.Add(need.Id,new(release,need.Reason));
                if (await Search(branch).ConfigureAwait(false)) return true;
                selected.Remove(need.Id);
            }
            if (!any)
            {
                if (source.Kind==SourceKind.Registry && !catalogs[source.Location].Releases.Any(r=>r.Package.Id==need.Id))
                    Issue("Package unavailable · "+need.Reason+" is absent from "+source.Location);
                else Issue("No compatible release · "+need.Reason+" from "+source.Location);
            }
            return false;
        }
        var pending=direct.Requirements.OrderByDescending(x=>x.Id,StringComparer.Ordinal)
            .Select(r=>new Need(r.Id,r.Range,null,[])).ToList();
        if (!await Search(pending).ConfigureAwait(false))
        {
            if (budgetFailure!=null) reasons.Insert(0,budgetFailure);
            if (options.Count!=0 && budgetFailure==null) reasons.Add("Available versions · "+string.Join(", ",options.Take(20)));
            throw new InvalidDataException(string.Join("\n",reasons));
        }
        var file=new Lockfile(1,Data.Fingerprint(direct),selected.OrderBy(x=>x.Key,StringComparer.Ordinal)
            .Select(p=>p.Value.Release).ToArray());
        Check(direct,file);
        List<Review> reviews=[];
        List<string> warnings=[];
        var changes=new List<Change>();
        foreach (var item in file.Packages)
        {
            var id=item.Id;
            if (!Directory.Exists(Address(item.Hash)) && item.Origin.Kind!=SourceKind.Embedded)
            {
                var acquired=await Fetch(item.Origin,item.Id,item.Commit,item.Version,online,cancel).ConfigureAwait(false);
                if (acquired.Tree.Digest!=item.Hash) throw new InvalidDataException("Source changed during resolution. "+id);
                Save(acquired.Tree,cancel);
            }
            var tree=staged?.Tree.Spec.Id==id ? staged.Tree : Verified(item,cancel);
            var review=tree.Inspect(item.Origin.Kind+" "+item.Origin.Location);
            reviews.Add(review);
            warnings.AddRange(review.Warnings.Select(w=>id+" · "+w));
            if (item.Origin.Kind is SourceKind.Archive or SourceKind.Folder ||
                item.Origin.Kind==SourceKind.Git && !item.Origin.Location.StartsWith("https://",StringComparison.OrdinalIgnoreCase))
                warnings.Add(id+" uses a machine path. Embed it or share the origin before transferring.");
            if (item.Base!=null) warnings.Add(id+" uses an editable copy of "+item.Base.Id+" "+item.Base.Version+".");
            installed.TryGetValue(id,out var prior);
            if (prior==null || Data.Fingerprint(item)!=Data.Fingerprint(prior))
                changes.Add(new(id,prior?.Version,item.Version,selected[id].Cause,item.Hash));
        }
        foreach (var old in installed.Values.Where(p=>!selected.ContainsKey(p.Id)))
            changes.Add(new(old.Id,old.Version,null,"No remaining requirement. Authored files are retained.",null));
        if (installed.TryGetValue(update ?? "",out var previous) && selected.TryGetValue(previous.Id,out var next) &&
            previous.Version==next.Release.Version && previous.Hash==next.Release.Hash && reasons.Count!=0)
            warnings.Add("The locked release is the latest compatible version. "+string.Join(" ",reasons));
        return new(Scope,before.Stamp,direct,file,changes.ToArray(),reviews.ToArray(),warnings.ToArray());
    }
}
