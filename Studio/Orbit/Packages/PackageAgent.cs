using System.ComponentModel;
using Cosmic.Tools.Packages;
using ModelContextProtocol;
using ModelContextProtocol.Server;
using Source=Cosmic.Tools.Packages.Source;

namespace Cosmic.Studio;

internal sealed record AgentPackage(string Id,string Version,string Digest,string Source,string? Commit,
    bool Direct,string[] Dependencies,bool Customized,bool ReviewNeeded);
internal sealed record PackageInventory(AgentPackage[] Packages,bool ChangesAllowed,bool ExecutionAllowed);

internal sealed partial class OrbitAgent
{
    private string? packageToken;
    private void CheckPackageAccess()
    {
        if (Session.Game==null || !Link.Has(AgentAccess.Packages))
            throw new McpException("Package changes require a separate launch grant.");
        if (Session.Project.State.Playing) throw new McpException("Stop Play first.");
    }

    [McpServerTool(Name="studio_packages",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Inspect the shared project's locked dependency set. Machine paths, grants and personal tools are kept private.")]
    public async Task<PackageInventory> PackageInventory(CancellationToken cancellationToken)
    {
        if (Session.Game==null) throw new McpException("Open a game first.");
        var rows=await host.Packages.Inspect(PackageScope.Project,cancellationToken);
        return new(rows.Select(p=>new AgentPackage(p.Id,p.Version,p.Hash,p.Origin.Kind.ToString(),p.Commit,p.Direct,
            p.Dependencies,p.Customized,p.Warning!=null || p.Access==Permission.None)).ToArray(),
            Link.Has(AgentAccess.Packages),false);
    }

    [McpServerTool(Name="studio_package_preview",Destructive=false,OpenWorld=false,UseStructuredContent=true)]
    [Description("Preview add, update, remove, embed or fork. Uses only the host-approved directory registry and matched kit. The returned token binds the proposed graph. No execution grant is available.")]
    public async Task<PackagePreview> PackagePreview(string operation,string id,CancellationToken cancellationToken,
        string? range=null,string? forkId=null)
    {
        CheckPackageAccess();
        string? registry=Session.Options.PackageRegistry;
        var store=host.Packages.Store(PackageScope.Project);
        var set=await Task.Run(store.Read,cancellationToken);
        bool Approved(Source o)=>o.Kind is SourceKind.Kit or SourceKind.Embedded ||
            o.Kind==SourceKind.Registry && string.Equals(o.Location,registry,StringComparison.OrdinalIgnoreCase);
        if (set.Resolved.Packages.Any(x=>!Approved(x.Origin) || x.Base is { } b && !Approved(b.Origin)) ||
            set.Direct.Origins?.Values.Any(v=>!Approved(v))==true)
            throw new McpException("This set contains origins outside the approved registry. Review it in Studio.");
        Source? source=null;
        if (operation=="add")
        {
            if (Cosmic.Tools.Packages.Data.Reserved(id)) source=new(SourceKind.Kit);
            else if (registry!=null) source=new(SourceKind.Registry,registry);
            else throw new McpException("Ask the host to select a directory registry.");
        }
        var preview=await Ui(()=>host.Packages.Preview(PackageScope.Project,new(operation,id,range,source,forkId),
            false,cancellationToken),cancellationToken).Unwrap();
        packageToken=preview.Token;
        return preview with {Review=preview.Review.Select(r=>r with {Origin=r.Origin.Split(' ')[0]}).ToArray()};
    }

    [McpServerTool(Name="studio_package_apply",Destructive=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Apply this connection's last reviewed package proposal. Package execution still requires local approval.")]
    public async Task<PackageInventory> PackageApply(string token,CancellationToken cancellationToken)
    {
        CheckPackageAccess();
        if (token==null || Interlocked.CompareExchange(ref packageToken,null,packageToken is string current && current==token ? current : null)!=token)
            throw new McpException("Use the token returned to this connection by studio_package_preview.");
        await Ui(()=>
        {
            CheckPackageAccess();
            return host.Packages.Apply(token,cancellationToken);
        },cancellationToken).Unwrap();
        return await PackageInventory(cancellationToken);
    }
}
