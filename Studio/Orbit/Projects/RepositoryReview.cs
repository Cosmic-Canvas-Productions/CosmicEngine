using Cosmic.Editor.UI;
using Cosmic.Tools;

namespace Cosmic.Studio;
internal sealed record RepositoryReview(string Provider,string Reference,int Tracked,RepositoryFile[] Changes,
    string[] Recent,HealthIssue[] Findings,RepositoryFile[]? WorkingTree,string? ComparisonNote);

internal sealed partial class ExtensionService
{
    internal string[] RepositoryKeys=>tools.Values.Where(t=>t.Provider is IRepositoryProvider)
        .Select(t=>t.Key).Order(StringComparer.Ordinal).ToArray();

    internal async Task<RepositoryReview> InspectRepository(string key,HealthReport report,CancellationToken cancel)
    {
        if (Safe || s.Game==null || s.Game.Root!=report.Root || Busy) throw new InvalidOperationException("Use a trusted project with an active repository provider.");
        var entry=tools.Values.SingleOrDefault(x=>x.Key==key);
        if (entry?.Provider is not IRepositoryProvider provider) throw new InvalidOperationException("Select an enabled repository provider.");
        var module=modules[entry.Origin];
        using var lifetime=CancellationTokenSource.CreateLinkedTokenSource(cancel,s.Token,module.Lifetime);
        var token=lifetime.Token;
        var result=await Task.Run(async ()=>
        {
            var value=await provider.InspectAsync(report.Root,token).WaitAsync(token);
            token.ThrowIfCancellationRequested();
            return CompareIndex(key,report,value,token);
        },token);
        token.ThrowIfCancellationRequested();
        if (Safe || !tools.TryGetValue(entry.Id,out var next) || next.Provider!=entry.Provider)
            throw new InvalidOperationException("Repository provider changed during inspection.");
        return result;
    }

    private static RepositoryReview CompareIndex(string key,HealthReport report,RepositorySnapshot value,CancellationToken token)
    {
        if (value==null || value.Files is not {Length:<=100000} || value.Reference is not {Length:>0 and <=1024} ||
            value.Recent is not {Length:<=100} || value.Recent.Any(r=>r==null || r.Length>4096) ||
            value.WorkingTree is {Length:>100000} || value.ComparisonNote is {Length:>512})
            throw new InvalidDataException("Invalid repository snapshot.");
        Dictionary<string,RepositoryFile> tracked=new(StringComparer.OrdinalIgnoreCase);
        var changes=new List<RepositoryFile>();
        List<HealthIssue> results=[];
        void Add(string name,string reason,string kind="Review")
        {
            if (results.Count<4096) results.Add(new(kind,name,key,reason));
            else if (results.Count==4096) results.Add(new("Review","Index",key,"More findings omitted after 4,096 entries."));
        }
        static void Validate(RepositoryFile[] items,CancellationToken cancel)
        {
            var seen=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach (var item in items)
            {
                cancel.ThrowIfCancellationRequested();
                if (item==null || item.Path is not {Length:>0 and <=1024} || item.Path.Contains('\\') ||
                    item.Path.Split('/').Any(part=>!Metadata.LocalName(part)) || item.Status is not {Length:>0 and <=128} ||
                    item.Revision is not {Length:<=1024} || !seen.Add(item.Path))
                    throw new InvalidDataException("Invalid or ambiguous repository path.");
            }
        }
        Validate(value.Files,token);
        if (value.WorkingTree!=null) Validate(value.WorkingTree,token);
        foreach (var item in value.Files)
        {
            token.ThrowIfCancellationRequested();
            var role=ProjectHealth.Classify(item.Path);
            if (item.Status!="Tracked") changes.Add(item);
            if (item.Status=="Staged removal") continue;
            tracked.Add(item.Path,item);
            if (item.Status=="Unmerged") Add(item.Path,"Unresolved repository conflict.","Error");
            if (role==FileRole.Generated) Add(item.Path,"Rebuildable output is tracked. Review its ownership.");
            if (role==FileRole.Private) Add(item.Path,"Private data is tracked. Review before sharing.","Error");
            if (role==FileRole.Retained) Add(item.Path,"Tracked deliverable. Check whether it belongs in the project history.");
        }
        var actual=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var file in report.Files.Where(f=>f.Role==FileRole.Shared && !f.Directory))
        {
            token.ThrowIfCancellationRequested();
            actual.Add(file.Path);
            if (!tracked.TryGetValue(file.Path,out var record)) Add(file.Path,"Shared input omitted from this index.","Error");
            else if (record.Path!=file.Path) Add(file.Path,"Letter case differs from the tracked path.");
        }
        foreach (var file in tracked.Keys)
            if (ProjectHealth.Classify(file)==FileRole.Shared && !actual.Contains(file))
                Add(file,"Tracked input missing from this working copy.","Error");
        return new(key,value.Reference,tracked.Count,changes.ToArray(),value.Recent,results.ToArray(),value.WorkingTree,value.ComparisonNote);
    }
}

internal sealed class HealthPane
{
    private readonly StudioWindow host;
    private readonly Session s;
    private readonly ComboBox providers=new(){MinWidth=160,MaxWidth=280,MinHeight=28};
    private readonly ContentControl detail=new();
    private readonly Button repository,refresh;
    private readonly TextBlock message=Label("",13,Muted);
    internal readonly Control Root;
    internal HealthReport? Last {get;private set;}
    internal RepositoryReview? LastRepository {get;private set;}
    internal bool Busy {get;private set;}
    internal HealthPane(StudioWindow host)
    {
        this.host=host;
        s=host.Session;
        refresh=ActionButton("Inspect files",()=>_=s.TryAsync(()=>Inspect(false)));
        repository=ActionButton("Compare index",()=>_=s.TryAsync(()=>Inspect(true)),
            "Read the selected provider’s tracked files, staged changes and recent history.");
        var controls=new WrapPanel();
        foreach (var item in new Control[]{refresh,providers,repository,ActionButton("Packages",()=>host.Dock.Show("packages"))})
        {
            item.Margin=new(0,0,6,6);
            controls.Children.Add(item);
        }
        detail.Content=ProjectStart.Paragraph("Inspect the saved project without compiling or importing. For repository checks enable a provider such as com.cosmic.git in Package Manager.");
        Root=Surface(Down("Auto,*,Auto",controls,detail,message),PanelBg,12);
        Root.AttachedToVisualTree+=(_,_)=>Providers();
        Providers();
    }
    internal void Providers()
    {
        var current=providers.SelectedItem as string;
        var list=host.Extensions.RepositoryKeys;
        providers.ItemsSource=list;
        providers.SelectedItem=list.FirstOrDefault(x=>x==current) ?? list.FirstOrDefault();
        providers.IsVisible=list.Length!=0;
        repository.IsEnabled=s.Game!=null && list.Length>0 && !Busy;
        refresh.IsEnabled=s.Game!=null && !Busy;
    }

    internal async Task Inspect(bool index)
    {
        if (Busy || s.Game is not {} game) return;
        var key=providers.SelectedItem as string;
        Busy=true;
        Providers();
        message.Text="Reading saved files…";
        try
        {
            var state=await s.Activity.Run("Inspect project",job=>Task.Run(()=>ProjectHealth.Read(game.Root,s.Profile.Root,job.Token),job.Token),
                s.Token,target:game.Manifest,summary:v=>$"{v.Files.Length} entries · {v.Findings.Length} findings");
            Last=state;
            LastRepository=null;
            if (!index)
            {
                detail.Content=new HealthView(state).Root;
                message.Text="Saved data only    ·    "+state.Files.Length+" entries";
                return;
            }
            if (key==null) throw new InvalidOperationException("Choose a provider.");
            var result=await s.Activity.Run("Compare repository",job=>host.Extensions.InspectRepository(key,state,job.Token),
                s.Token,target:key,summary:r=>$"{r.Tracked} tracked · {r.Findings.Length} findings");
            LastRepository=result;
            var rows=new List<string>();
            rows.AddRange(result.Findings.Select(f=>$"{f.Severity}   {f.Subject}   ·   {f.Detail}"));
            if (result.Findings.Length==0) rows.Add("All recognized shared inputs are tracked.");
            rows.Add("HEAD → Index    ·    "+result.Changes.Length+" staged or conflicted");
            rows.AddRange(result.Changes.Select(f=>f.Status+"   "+f.Path));
            if (result.WorkingTree is {} work)
            {
                rows.Add("Index → Working tree    ·    "+work.Length+" unstaged, untracked or conflicted");
                rows.AddRange(work.Select(f=>f.Status+"   "+f.Path));
            }
            else rows.Add("Working tree not inspected by this provider.");
            rows.AddRange(result.Recent.Select(r=>"History    "+r));
            detail.Content=Down("Auto,*",ProjectStart.Paragraph("Ownership findings compare shared project paths with the index. "+
                (result.ComparisonNote ?? "")),
                new ListBox { ItemsSource=rows,Background=Inset });
            message.Text=$"{result.Tracked} tracked    ·    {result.Changes.Length} index changes    ·    "+
                (result.WorkingTree==null ? "" : $"{result.WorkingTree.Length} working-tree changes    ·    ")+
                $"{result.Findings.Length} findings    ·    {result.Reference}";
        }
        catch(Exception e) {message.Text=e.Message;throw;}
        finally {Busy=false;Providers();}
    }
}
