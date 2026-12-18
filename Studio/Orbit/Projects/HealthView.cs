using Cosmic.Tools;

namespace Cosmic.Studio;

// Bounded pages also keep very large hierarchies out of the visual tree.
internal sealed class HealthView
{
    internal readonly Grid Root;
    internal readonly TextBox Filter=Entry(hint:"Search the current section…");
    internal readonly ListBox Rows=new(){Background=Inset,BorderThickness=new(0),FontSize=13};
    private readonly Dictionary<string,Button> sections=new();
    private readonly ContentControl detail=new();
    private readonly HealthReport report;
    private readonly TextBlock page=Label("",12,Muted),selected=ProjectStart.Paragraph("");
    private readonly Grid listing;
    private readonly Button previous,next;
    private readonly DispatcherTimer timer=new(){Interval=TimeSpan.FromMilliseconds(160)};
    private int offset,version;
    private string section="";
    private const int PageSize=256;
    private CancellationTokenSource? search;
    internal HealthView(HealthReport data)
    {
        report=data;
        var tabs=new WrapPanel();
        foreach (var label in new[]{"Overview","Hierarchy","Assets","Settings","Packages","Files","Issues"})
        {
            var button=ActionButton(label,()=>Show(label),flat:true);
            button.Margin=new(0,0,3,3);
            sections.Add(label,button);
            tabs.Children.Add(button);
        }
        next=ActionButton("Next",()=>{offset+=PageSize;Update();});
        previous=ActionButton("Previous",()=>{offset-=PageSize;Update();});
        Rows.SelectionChanged+=(_,_)=>selected.Text=Rows.SelectedItem as string ?? "";
        selected.MaxLines=3;
        var header=Across("*,Auto",Filter,Row(page,previous,next));
        Filter.Margin=new(0,0,8,0);
        listing=Down("32,*,Auto",header,Rows,selected);
        Root=Down("Auto,*",tabs,detail);
        timer.Tick+=(_,_)=>{timer.Stop();offset=0;Update();};
        Filter.TextChanged+=(_,_)=>{timer.Stop();timer.Start();};
        Root.DetachedFromVisualTree+=(_,_)=>{timer.Stop();search?.Cancel();};
        Root.AttachedToVisualTree+=(_,_)=>{if (section!="Overview") Update();};
        Show("Overview");
    }
    private Control Summary()
    {
        var summary=Column();
        summary.Spacing=10;
        void Add(string name,string text,IBrush? color=null)
        {
            var value=new SelectableTextBlock{Text=text,FontSize=13,TextWrapping=TextWrapping.Wrap,Foreground=color ?? Fore};
            var key=Label(name,13,Muted);
            key.VerticalAlignment=VerticalAlignment.Top;
            summary.Children.Add(Across("110,*",key,value));
        }
        Add("Project ID",report.Project ?? "Unavailable");
        Add("Engine pin",report.Pin ?? "Unpinned or unavailable");
        Add("This engine",report.Installation ?? "Development build");
        Add("Input API",report.Api ?? "Unavailable");
        Add("Requires",report.Requirements.Length==0 ? "Unverified" : string.Join(", ",report.Requirements));
        Add("Recognized",$"{report.Objects.Length:N0} objects    ·    {report.Resources.Length:N0} assets and sources    ·    {report.Packages.Length} packages");
        if (report.Truncated) Add("Limits","Some content exceeds the inspection limits.",Warn);
        if (report.Findings.Length>0)
        {
            int errors=report.Findings.Count(i=>i.Severity=="Error");
            Add("Issues",$"{errors} blocking    ·    {report.Findings.Length-errors} for review",Warn);
        }
        var flags=new WrapPanel();
        foreach (var op in report.Operations)
        {
            var line=Label(op.Operation.ToUpperInvariant()+"   "+op.Status,12,op.CanOpen ? Fore : Warn);
            var child=Surface(line,Group,7,3).Hint(op.Reason+" "+op.NextAction);
            child.Margin=new(0,0,5,5);
            flags.Children.Add(child);
        }
        summary.Children.Add(flags);
        foreach (var entry in report.Operations.GroupBy(v=>(v.Reason,v.NextAction)))
            summary.Children.Add(ProjectStart.Paragraph((entry.Count()==report.Operations.Length ? "" :
                string.Join(", ",entry.Select(o=>o.Operation))+"  ·  ")+entry.Key.Reason.TrimEnd('.')+". "+entry.Key.NextAction.TrimEnd('.')+".",
                entry.All(v=>v.CanOpen) ? Muted : Warn));
        summary.Children.Add(ProjectStart.Paragraph("Metadata checks only. Gameplay and exports require separate validation.",Dim));
        return Scroll(Surface(summary,Inset,16,5));
    }
    internal void Show(string name)
    {
        timer.Stop();
        search?.Cancel();
        version++;
        foreach (var (label,button) in sections) button.Background=label==name ? Active : Brushes.Transparent;
        section=name;
        offset=0;
        if (name=="Overview") detail.Content=Summary();
        else {detail.Content=listing;Filter.Text="";Update();}
    }
    private IEnumerable<string> Lines(string name)=>name switch
    {
        "Hierarchy"=>report.Objects.Select(o=>$"{o.Scene}    ·    #{o.Id}    {o.Name}    ·    parent {o.Parent}    {string.Join("  ",o.Components)}"),
        "Assets"=>report.Resources.Select(a=>$"{a.Group}  {a.Id}    {a.Name}    ·    {a.Source}"),
        "Settings"=>report.Resources.Where(a=>a.Group=="Settings").Select(a=>a.Source)
            .Concat(report.Resources.Where(a=>a.Group=="Build profile").Select(a=>a.Name+"    "+a.Source))
            .Concat(report.Operations.Select(o=>$"{o.Operation}  ·  {o.Status}    {o.Reason}    {o.NextAction}")),
        "Packages"=>report.Packages.Select(p=>$"{p.Id}    {p.Version}    {p.Kind}    {p.State}    {p.Digest}"),
        "Files"=>report.Files.Select(f=>$"{f.Role}    {f.Path}   "+(f.Directory ? "folder · contents excluded" : $"{f.Bytes:N0} bytes")),
        "Issues"=>report.Findings.Select(f=>$"{f.Severity}    {f.Subject}   →   {f.Consumer}    {f.Detail}"),
        _=>[]
    };
    private async void Update()
    {
        if (section=="Overview") return;
        var ticket=++version;
        search?.Cancel();
        using var stop=search=new();
        string needle=Filter.Text?.Trim() ?? "",tab=section;
        int skip=offset;
        previous.IsEnabled=next.IsEnabled=false;
        try
        {
            var result=await Task.Run(()=>
            {
                List<string> list=[];
                int count=0;
                foreach (string line in Lines(tab))
                {
                    stop.Token.ThrowIfCancellationRequested();
                    if (!line.Contains(needle,StringComparison.OrdinalIgnoreCase)) continue;
                    if (count++>=skip && list.Count<PageSize) list.Add(line);
                }
                return (list,count);
            },stop.Token);
            if (version!=ticket || stop.IsCancellationRequested) return;
            Rows.ItemsSource=result.list;
            page.Text=result.count==0 ? "No entries" : $"{skip+1:N0}–{skip+result.list.Count:N0} / {result.count:N0}";
            previous.IsEnabled=skip>0;
            next.IsEnabled=result.count>skip+PageSize;
            if (result.list.Count>0) {Rows.SelectedIndex=0;Rows.ScrollIntoView(0);}
        }
        catch(OperationCanceledException) {}
        catch(Exception ex) {if (ticket==version) selected.Text=ex.Message;}
        finally {if (search==stop) search=null;}
    }
}
