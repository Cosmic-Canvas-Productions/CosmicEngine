using Cosmic.Tools;
using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;

namespace Cosmic.Studio;
internal sealed record AgentHealthRow(string Kind,string Id,string Name,string File,string Detail);
internal sealed record AgentHealthPage(string Snapshot,string Section,string? Project,string? Pin,string? Installation,bool Compatible,
    int Objects,int Resources,int Issues,bool Truncated,int Total,int Offset,int? Next,AgentHealthRow[] Rows);
internal sealed record AgentRepository(string[] Providers,string? Provider,string? Revision,int Tracked,int Changed,int Total,
    int Offset,int? Next,HealthIssue[] Findings,int? Unstaged=null,int? Untracked=null);

internal sealed partial class OrbitAgent
{
    private sealed record Scan(string Key,HealthReport Report);
    private Scan? scan;
    private readonly SemaphoreSlim scanLock=new(1,1);
    private Task<HealthReport> ReadHealth(CancellationToken token)=>SourceWork(()=>
        ProjectHealth.Read(ProjectGame.Root,Session.Profile.Root,token),token);

    [McpServerTool(Name="studio_health",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Inspect saved metadata. Choose operations, files, hierarchy, assets, packages or issues. Omit snapshot to refresh. Reuse snapshot with next for stable pages. No builds, imports or restores.")]
    public async Task<AgentHealthPage> Health(CancellationToken cancellationToken,string section="operations",
        string? snapshot=null,int offset=0,int limit=64)
    {
        if (offset<0 || limit is <1 or >128 || snapshot==null && offset!=0) throw new McpException("Use the previous snapshot and next offset. Limit 1–128.");
        if (!await scanLock.WaitAsync(0,cancellationToken)) throw new McpException("A health scan is already active.");
        try
        {
            if (snapshot==null) scan=new(Guid.NewGuid().ToString("N"),await ReadHealth(cancellationToken));
            else if (snapshot!=scan?.Key) throw new McpException("Expired inspection snapshot. Start with no token.");
            var report=scan!.Report;
            static string Local(string text)=>text.Contains(":\\") || text.Contains(":/") || text.Contains("\\\\") ||
                text.StartsWith('/') || text.Contains("file:",StringComparison.OrdinalIgnoreCase) || text.Any(char.IsControl)
                ? "Inspect the local diagnostic in Studio." : text;
            IEnumerable<AgentHealthRow> Rows()=>section switch
            {
                "operations"=>report.Operations.Select(x=>new AgentHealthRow("Operation",x.Operation,x.Status,"",x.Reason)),
                "hierarchy"=>report.Objects.Select(x=>new AgentHealthRow("Object",x.Id,x.Name,x.Scene,"parent "+x.Parent+" · "+string.Join(", ",x.Components))),
                "assets"=>report.Resources.Select(x=>new AgentHealthRow(x.Group,x.Id,x.Name,x.Source,"")),
                "files"=>report.Files.Where(x=>x.Role==FileRole.Shared && !x.Directory)
                    .Select(x=>new AgentHealthRow("Shared","",Path.GetFileName(x.Path),x.Path,x.Bytes.ToString())),
                "packages"=>report.Packages.Select(x=>new AgentHealthRow(x.Kind,x.Id,x.Version,"",x.State+" · "+x.Digest)),
                "issues"=>report.Findings.Select(x=>new AgentHealthRow(x.Severity,"",x.Subject,x.Consumer,
                    x.Detail)),
                _=>throw new McpException("Choose operations, files, hierarchy, assets, packages or issues.")
            };
            int count=section switch
            {
                "operations"=>report.Operations.Length,"hierarchy"=>report.Objects.Length,"assets"=>report.Resources.Length,
                "packages"=>report.Packages.Length,"issues"=>report.Findings.Length,_=>Rows().Count()
            };
            if (offset>count) throw new McpException("Offset exceeds the page count.");
            return new(scan.Key,section,report.Project,report.Pin,report.Installation,report.Ready,
                report.Objects.Length,report.Resources.Length,report.Findings.Length,report.Truncated,count,offset,
                offset+limit<count ? offset+limit : null,Rows().Skip(offset).Take(limit)
                    .Select(x=>new AgentHealthRow(Local(x.Kind),Local(x.Id),Local(x.Name),Local(x.File),Local(x.Detail))).ToArray());
        }
        finally {scanLock.Release();}
    }

    [McpServerTool(Name="studio_repository",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("List approved local repository providers or compare ownership against indexed paths. Changed is HEAD versus index. Unstaged and untracked count working-tree changes when the provider supports them. No staging, history text, credentials, branches or remote operations.")]
    public async Task<AgentRepository> Repository(CancellationToken cancellationToken,string? provider=null,int offset=0,int limit=64)
    {
        if (offset<0 || limit is <1 or >128) throw new McpException("Choose a nonnegative offset and 1–128 rows.");
        var keys=await Ui(()=>host.Extensions.RepositoryKeys,cancellationToken);
        if (provider==null) return new(keys,null,null,0,0,0,0,null,[]);
        if (!keys.Contains(provider)) throw new McpException("Choose a locally approved provider.");
        if (!await scanLock.WaitAsync(0,cancellationToken)) throw new McpException("A health scan is already active.");
        try
        {
            var health=await ReadHealth(cancellationToken);
            var data=await Ui(()=>host.Extensions.InspectRepository(provider,health,cancellationToken),cancellationToken).Unwrap();
            int count=data.Findings.Length;
            if (offset>count) throw new McpException("Offset exceeds the page count.");
            return new(keys,provider,data.Reference,data.Tracked,data.Changes.Length,count,offset,offset+limit<count ? offset+limit : null,
                data.Findings.Skip(offset).Take(limit).ToArray(),
                data.WorkingTree?.Count(f=>f.Status!="Untracked"),data.WorkingTree?.Count(f=>f.Status=="Untracked"));
        }
        finally {scanLock.Release();}
    }
}
