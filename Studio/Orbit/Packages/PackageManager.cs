using Cosmic.Tools.Packages;
using Permission=Cosmic.Tools.Packages.Permission;
using Source=Cosmic.Tools.Packages.Source;

namespace Cosmic.Studio;

internal sealed record PackageInfo(PackageScope Scope,string Id,string Title,string Version,string Hash,
    string Range,Source Origin,bool Direct,string[] Dependencies,string[] Contents,string Description,
    string License,bool Customized,Permission Access,string? Commit,string? Warning,Worker? Worker=null);
internal sealed record PackageRequest(string Operation,string Id,string? Range=null,Source? Origin=null,string? Fork=null);
internal sealed record PackagePreview(string Token,Change[] Changes,string[] Warnings,Review[] Review);

internal sealed class PackageManager(StudioWindow host)
{
    private readonly Session s=host.Session;
    private readonly SemaphoreSlim operation=new(1,1);
    private readonly Dictionary<string,PackagePlan> proposals=[];
    private IReadOnlyDictionary<string,string> inactiveEditors=new Dictionary<string,string>();
    internal IReadOnlyList<ModelWorker> ModelWorkers {get;private set;}=[];
    internal bool Busy=>operation.CurrentCount==0;
    internal PackageStore Store(PackageScope scope)=>new(s.Game?.Root ?? throw new InvalidOperationException("Open a trusted game first."),
        s.Profile.Root,scope);

    internal async Task Start()
    {
        if (s.Game==null || host.Extensions.Safe) return;
        await Refresh(false);
    }
    private async Task Refresh(bool reload)
    {
        var next=new List<SourceUnit>();
        var templates=new List<LayoutFile>();
        var diagnostics=new List<string>();
        var blocked=new Dictionary<string,string>();
        var workers=new List<ModelWorker>();
        var token=s.Token;
        if (!host.Extensions.Safe)
        {
            await Task.Run(async ()=>
            {
                HashSet<string> ids=[];
                foreach (var scope in new[]{PackageScope.Project,PackageScope.Engine,PackageScope.User})
                {
                    if (scope==PackageScope.User && s.Options.NoUserPackages) continue;
                    var store=Store(scope);
                    if (!store.Exists) continue;
                    try
                    {
                        var set=await store.Restore(cancel:token).ConfigureAwait(false);
                        if (scope==PackageScope.Project) s.Game?.IndexFeatureContent(token);
                        var editorIds=new HashSet<string>();
                        var approved=new Dictionary<string,(Locked Release,SourceUnit Unit)>();
                        var scopeWorkers=new List<ModelWorker>();
                        foreach (var item in set.Resolved.Packages)
                        {
                            var tree=store.Verified(item,token);
                            if (tree.HasEditor) editorIds.Add(item.Id);
                            if (!ids.Add(item.Id))
                            {
                                diagnostics.Add(item.Id+" · another scope already supplies this package. "+scope+" is inactive.");
                                continue;
                            }
                            foreach (var file in tree.Paths.Where(f=>f.StartsWith("Layouts/",StringComparison.Ordinal) &&
                                f.EndsWith(".layout.json",StringComparison.Ordinal)).Take(12))
                            {
                                try
                                {
                                    var bytes=tree.FileBytes(file);
                                    if (bytes.Length>262144 || System.Text.Json.JsonSerializer.Deserialize<LayoutFile>(
                                            bytes,StudioProfile.Json) is not {Version:1,Preset:not null} layout)
                                        throw new InvalidDataException("Invalid package layout.");
                                    layout.Preset.Validate();
                                    var name=SavedLayout.RequireName(layout.Name+" · "+item.Id.Split('.').Last());
                                    templates.Add(new(1,name,layout.Preset.Portable()));
                                }
                                catch (Exception ex) {diagnostics.Add(item.Id+" · "+file+" · "+ex.Message);}
                            }
                            var access=store.Allowed(set,item);
                            if (access.HasFlag(Permission.Worker) && !tree.Native && !tree.Hooks &&
                                tree.Spec.Worker is {Protocol:ModelDecoder.Protocol,Decoder:{ } decoder})
                                scopeWorkers.Add(new(store,item.Id,tree.Spec.Title,item.Version,item.Hash,decoder));
                            if (!access.HasFlag(Permission.Editor)) continue;
                            if (tree.HasEditor && !tree.Native && !tree.Hooks)
                                approved.Add(item.Id,(item,EditorCompiler.Package(store,set,item,tree)));
                        }
                        // The lock has already passed cycle and version checks.
                        // Publish dependencies first and never borrow a helper
                        // from another scope, an ungranted or a blocked package.
                        var resolved=new Dictionary<string,bool>();
                        bool Activate(string id)
                        {
                            if (resolved.TryGetValue(id,out bool ready)) return ready;
                            if (!approved.TryGetValue(id,out var entry)) return false;
                            var dependencies=entry.Release.Dependencies.Keys.Where(editorIds.Contains).Order(StringComparer.Ordinal).ToArray();
                            foreach (var dependency in dependencies)
                            {
                                if (Activate(dependency)) continue;
                                var message="Editor inactive · requires an active editor grant for "+scope+"/"+dependency+".";
                                blocked[entry.Unit.Id]=message;
                                diagnostics.Add(entry.Unit.Id+" · "+message);
                                return resolved[id]=false;
                            }
                            next.Add(entry.Unit with {References=dependencies.Select(x=>approved[x].Unit.Id).ToArray()});
                            return resolved[id]=true;
                        }
                        foreach (var id in approved.Keys.Order(StringComparer.Ordinal)) Activate(id);
                        workers.AddRange(scopeWorkers);
                    }
                    catch (Exception e) when (e is not OperationCanceledException)
                    {diagnostics.Add(scope+" needs package repair · "+e.Message);}
                }
            },token);
        }
        token.ThrowIfCancellationRequested();
        inactiveEditors=blocked;
        ModelWorkers=workers.AsReadOnly();
        foreach (var message in diagnostics) s.Report(message,true);
        host.Workspaces.PackageTemplates(templates);
        host.Extensions.Packages.Clear();
        host.Extensions.Packages.AddRange(next);
        if (reload && !host.Extensions.Safe) await host.Extensions.Reload();
    }
    internal async Task<PackageInfo[]> Inspect(PackageScope scope,CancellationToken cancel)
        =>await Task.Run(()=>
    {
        var store=Store(scope);
        var set=store.Read();
        var rows=new List<PackageInfo>();
        foreach (var item in set.Resolved.Packages)
        {
            cancel.ThrowIfCancellationRequested();
            var direct=set.Direct.Requirements.FirstOrDefault(x=>x.Id==item.Id);
            PackageTree? tree=null;
            string? warning=null;
            Permission grant=Permission.None;
            try
            {
                tree=store.Verified(item,cancel);
                grant=store.Allowed(set,item);
                if (tree.Native || tree.Hooks) warning="Execution blocked · binary or build hook";
                else if (inactiveEditors.TryGetValue(scope+"/"+item.Id,out var blocked)) warning=blocked;
                if (scope==PackageScope.User && s.Options.NoUserPackages) warning="Personal tools disabled for this launch.";
            }
            catch (Exception ex) when (ex is not OperationCanceledException) {warning=ex.Message;}
            rows.Add(new(scope,item.Id,tree?.Spec.Title ?? item.Id,item.Version,item.Hash,direct?.Range ?? "",
                item.Origin,direct!=null,item.Dependencies.Select(d=>d.Key+" "+d.Value).ToArray(),
                tree?.Paths.ToArray() ?? [],tree?.Spec.Description ?? "",tree?.Spec.License ?? "",
                item.Base!=null,grant,item.Commit,warning,tree?.Spec.Worker));
        }
        return rows.ToArray();
    },cancel);

    internal async Task<PackagePreview> Preview(PackageScope scope,PackageRequest request,bool online,CancellationToken cancel)
    {
        var store=Store(scope);
        var plan=await Task.Run(async ()=>
        {
            return request.Operation switch
            {
                "add"=>await store.Add(new(request.Id,request.Range ?? "*",request.Origin ?? throw new InvalidOperationException("Choose a source.")),online,cancel),
                "update"=>await store.Update(request.Id,request.Range,online,cancel),
                "remove"=>await store.Remove(request.Id,cancel),
                "embed"=>await store.Customize(request.Id,null,cancel),
                "fork"=>await store.Customize(request.Id,request.Fork ?? throw new InvalidOperationException("Enter a new package ID."),cancel),
                _=>throw new ArgumentException("Unknown package operation.")
            };
        },cancel);
        if (proposals.Count>=32) proposals.Remove(proposals.Keys.First());
        proposals[plan.Token]=plan;
        return new(plan.Token,plan.Changes,plan.Warnings,plan.Review);
    }
    internal void Discard(string? token) { if (token!=null) proposals.Remove(token); }

    internal async Task Apply(string token,CancellationToken cancel)
    {
        if (!proposals.TryGetValue(token,out var plan)) throw new InvalidOperationException("No matching reviewed package change.");
        await Mutate(async ()=>
        {
            var store=Store(plan.Scope);
            await Task.Run(()=>store.Apply(plan,token,cancel),cancel);
            proposals.Remove(token);
            s.Report($"Package lock updated · {plan.Changes.Length} changes · review new execution permissions separately.");
        },cancel);
    }

    private async Task Mutate(Func<Task> action,CancellationToken cancel)
    {
        Dispatch.UIThread.VerifyAccess();
        if (!await operation.WaitAsync(0,cancel)) throw new InvalidOperationException("A package operation is in progress.");
        try
        {
            if (s.State.Playing || s.Writing || s.Compiling) throw new InvalidOperationException("Stop Play and finish active edits first.");
            await action();
            await Refresh(true);
        }
        finally {operation.Release();}
    }
    internal Task Decide(PackageScope scope,ExecutionRequest request,Permission grant,CancellationToken token)
        =>Mutate(()=>Task.Run(()=>
        {
            var store=Store(scope);
            if (grant==Permission.None) store.Revoke(request.Id);
            else store.Authorize(request,grant);
        },token),token);
    internal Task Restore(PackageScope scope,bool online,CancellationToken token)=>
        Mutate(()=>Task.Run(()=>Store(scope).Restore(true,online,token),token),token);
    internal Task Recover(PackageScope scope,bool previous,CancellationToken token)=>
        Mutate(()=>Task.Run(()=>Store(scope).Recover(previous),token),token);
}
