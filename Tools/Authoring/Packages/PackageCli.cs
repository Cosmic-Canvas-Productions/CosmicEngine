using System.Text.Json;

namespace Cosmic.Tools.Packages;

// The CLI uses the same immutable proposal, review token and execution
// service as Studio. Inspecting a project never invokes SDK or editor code.
internal static class PackageCli
{
    internal static async Task<int> Run(string[] args)
    {
        using var stop=new CancellationTokenSource();
        void Cancel(object? sender,ConsoleCancelEventArgs e){e.Cancel=true;stop.Cancel();}
        Console.CancelKeyPress+=Cancel;
        try
        {
            var output=await Execute(args,stop.Token);
            Console.WriteLine(JsonSerializer.Serialize(output,Data.Json));
            return 0;
        }
        catch (Exception e) {Console.Error.WriteLine(e.Message);return 1;}
        finally {Console.CancelKeyPress-=Cancel;}
    }
    private static async Task<object> Execute(string[] args,CancellationToken cancel)
    {
        switch (args)
        {
            case ["create",var directory,var name,var title,..var extra] when extra is [] or ["--runtime"]:
                PackageCatalog.Create(directory,name,title,extra.Length!=0);
                return PackageTree.Folder(directory,cancel).Inspect(directory);
            case ["inspect",var input]:
                return (Directory.Exists(input) ? PackageTree.Folder(input,cancel) : PackageTree.Unpack(input,cancel)).Inspect(input);
            case ["pack",var folder,var archive]:
                var tree=PackageTree.Folder(folder,cancel);
                tree.Archive(archive,cancel);
                if (PackageTree.Unpack(archive,cancel).Digest!=tree.Digest) throw new IOException("Package archive mismatch.");
                return new {archive,tree.Digest};
            case ["catalog",var target,..var packages]:return PackageCatalog.Generate(target,packages,cancel);
            case ["validate",var index]:return PackageCatalog.Validate(index,cancel);
        }
        if (args is not [var operation,..]) throw new ArgumentException("Supply a package action.");
        var flags=new HashSet<string>();
        var values=new Dictionary<string,string>();
        for (int i=1;i<args.Length;i++)
        {
            var key=args[i];
            if (key is "--sources" or "--online")
            {
                if (!flags.Add(key)) throw new ArgumentException("Duplicate "+key);
            }
            else if (key is not ("--project" or "--profile" or "--scope" or "--id" or "--range" or "--source" or
                "--kind" or "--ref" or "--subfolder" or "--apply" or "--fork" or "--from" or "--grant" or "--approve") ||
                ++i>=args.Length || !values.TryAdd(key,args[i]))
                throw new ArgumentException("Unexpected option "+key);
        }
        string Need(string key)=>values.GetValueOrDefault(key) ?? throw new ArgumentException("Expected "+key+".");
        string? Opt(string key)=>values.GetValueOrDefault(key);
        string Id()=>Data.Id(Need("--id"));
        var game=GameWorkspace.ReadLayout(Need("--project"));
        var store=new PackageStore(game.Root,Opt("--profile"),Enum.Parse<PackageScope>(Opt("--scope") ?? "Project",true));
        bool online=flags.Contains("--online");
        PackagePlan plan;
        switch (operation)
        {
            case "list": return store.Read();
            case "storage": return PackageStorage.Scan(store.Profile,store,cancel);
            case "restore": return await store.Restore(flags.Contains("--sources"),online,cancel);
            case "add":
                var kind=Enum.Parse<SourceKind>(Need("--kind"),true);
                string location=kind switch {SourceKind.Kit=>"",SourceKind.Embedded=>Id(),_=>Need("--source")};
                if (kind!=SourceKind.Embedded && location!="" && !location.StartsWith("https://",StringComparison.OrdinalIgnoreCase))
                    location=Path.GetFullPath(location);
                plan=await store.Add(new(Id(),Opt("--range") ?? "*",new(kind,location,Opt("--ref"),Opt("--subfolder"))),online,cancel);
                break;
            case "update": plan=await store.Update(Id(),Opt("--range"),online,cancel); break;
            case "remove": plan=await store.Remove(Id(),cancel);break;
            case "resolve":plan=await store.Resolve(Data.Decode<Manifest>(Data.Read(Need("--from"))),online,cancel);break;
            case "embed":plan=await store.Customize(Id(),null,cancel);break;
            case "fork":plan=await store.Customize(Id(),Need("--fork"),cancel);break;
            case "compare":return await store.Compare(Id(),Need("--range"),online,cancel);
            case "review":return store.ReviewExecution(Id(),cancel);
            case "trust":
                var request=store.ReviewExecution(Id(),cancel);
                if (Need("--approve")!=request.Graph) throw new InvalidOperationException("Review this dependency graph first.");
                var granted=Enum.Parse<Permission>(Need("--grant"),true);
                store.Authorize(request,granted);
                return new{request.Id,granted};
            case "revoke":
                store.Revoke(Id());
                return new {id=Id(),restartRequired=true};
            case "recover": case "rollback":
                store.Recover(operation=="rollback");return store.Read();
            default:throw new ArgumentException("Unknown package operation "+operation+".");
        }
        if (Opt("--apply") is { } reviewed) return store.Apply(plan,reviewed,cancel);
        return new{plan.Scope,plan.Token,plan.Changes,plan.Warnings,plan.Review,plan.Resolved};
    }
}
