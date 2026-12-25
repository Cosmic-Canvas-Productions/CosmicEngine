using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Cosmic.Tools.Packages;

[Flags,JsonConverter(typeof(JsonStringEnumConverter<Permission>))]
internal enum Permission { None=0,Editor=1,Advanced=2,Runtime=4,Worker=8 }
internal sealed record ExecutionRequest(string Id,string Origin,string Version,string Hash,string Graph,
    string[] Dependencies,Permission Capabilities,string[] Warnings,string[] Actions);
internal sealed record Grant(string Digest,Permission Allows);

internal sealed partial class PackageStore
{
    private string GrantFile(string id)
    {
        string gameId="";
        if (Scope==PackageScope.Project && File.Exists(Path.Combine(Project,GameWorkspace.FileName)))
            gameId=GameWorkspace.ReadLayout(Project).Id.ToString("N");
        string key=Data.Hash(Encoding.UTF8.GetBytes(Root.ToUpperInvariant()+"|"+gameId));
        return Path.Combine(Profile,"Security","Packages",key,Data.Id(id)+".json");
    }
    private static Locked[] Closure(PackageSet set,Locked item)
    {
        var ids=new HashSet<string>();
        var graph=set.Resolved.Packages.ToDictionary(x=>x.Id);
        void Walk(Locked parent)
        {
            if (!ids.Add(parent.Id)) return;
            foreach (var child in parent.Dependencies.Keys) Walk(graph[child]);
        }
        Walk(item);
        return ids.Order(StringComparer.Ordinal).Select(id=>graph[id]).ToArray();
    }
    internal static string Authority(PackageSet set,Locked item)
        =>Data.Fingerprint(new {Profile=ReleaseProfile.Current,Graph=Closure(set,item)});
    internal ExecutionRequest ReviewExecution(string id,CancellationToken cancel=default)
    {
        var set=Read();
        var item=set.Resolved.Packages.Single(p=>p.Id==id);
        var tree=Verified(item,cancel);
        var audit=tree.Inspect(item.Origin.Kind+" "+item.Origin.Location);
        var graph=Closure(set,item);
        foreach (var dependency in graph) _=Verified(dependency,cancel);
        var features=Permission.None;
        var warnings=audit.Warnings.ToList();
        if (tree.HasEditor)
        {
            if (tree.Spec.Avalonia==null) features|=Permission.Editor;
            else if (tree.Spec.Avalonia=="12.2.2") features|=Permission.Advanced|Permission.Editor;
            else warnings.Add("The editor requires a different Avalonia API.");
        }
        if (tree.HasRuntime && Scope==PackageScope.Project) features|=Permission.Runtime;
        if (tree.Spec.Worker!=null) features|=Permission.Worker;
        if (tree.Native || tree.Hooks) features=Permission.None;
        return new(item.Id,audit.Origin,item.Version,item.Hash,Authority(set,item),
            graph.Select(p=>p.Id+" "+p.Version+" "+p.Hash+" · "+p.Origin.Kind+" "+p.Origin.Location).ToArray(),
            features,warnings.ToArray(),audit.Actions);
    }

    internal Permission Allowed(PackageSet set,Locked item)
    {
        string file=GrantFile(item.Id);
        if (!File.Exists(file)) return Permission.None;
        var decision=Data.Decode<Grant>(Data.Read(file,4096));
        return decision.Digest==Authority(set,item) ? decision.Allows : Permission.None;
    }
    internal void Authorize(ExecutionRequest reviewed,Permission grant)
    {
        if (grant==Permission.None) throw new InvalidOperationException("Use revoke to withdraw trust.");
        using var lease=Lease();
        var current=ReviewExecution(reviewed.Id);
        if (Data.Fingerprint(reviewed)!=Data.Fingerprint(current))
            throw new InvalidOperationException("Dependencies or execution requirements changed. Review again.");
        if ((grant&current.Capabilities)!=grant ||
            grant.HasFlag(Permission.Advanced) && !grant.HasFlag(Permission.Editor) ||
            grant.HasFlag(Permission.Editor) && current.Capabilities.HasFlag(Permission.Advanced) && !grant.HasFlag(Permission.Advanced))
            throw new InvalidOperationException("Unsupported execution permission. "+string.Join(" ",current.Warnings));
        Put(GrantFile(current.Id),Data.Encode(new Grant(current.Graph,grant)),true);
    }
    internal void Revoke(string id)
    {
        var path=GrantFile(id);
        if (!File.Exists(path)) return;
        Data.Regular(path);
        File.Delete(path);
    }

    internal IEnumerable<(Locked Item,PackageTree Content)> Runtime(CancellationToken cancel)
    {
        if (!Exists) yield break;
        var set=Read();
        foreach (var item in set.Resolved.Packages)
        {
            var tree=Verified(item,cancel);
            if (!tree.HasRuntime) continue;
            if (tree.Native || tree.Hooks || !Allowed(set,item).HasFlag(Permission.Runtime))
                throw new InvalidOperationException("Review runtime execution before building "+item.Id+" "+item.Version+".");
            yield return (item,tree);
        }
        if (Read().Stamp!=set.Stamp) throw new IOException("Package selection changed.");
    }
}
