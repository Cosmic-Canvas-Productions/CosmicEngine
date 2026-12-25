using Avalonia.Controls.Templates;
using Avalonia.VisualTree;

namespace Cosmic.Studio;
internal sealed class ActivityPane : IDisposable
{
    private readonly StudioWindow host;
    private readonly ActivityService service;
    private readonly bool agentOnly;
    private readonly TextBlock summary=Label("",13,Muted);
    private readonly TextBlock description=Label("",13);
    private readonly ListBox items=new(){Background=PanelBg};
    private readonly StackPanel filters=Row();
    private readonly Button cancel;
    private readonly Button folder,approve,reject,undo,resolve;
    private readonly DispatcherTimer timer=new(){Interval=TimeSpan.FromSeconds(1)};
    private string filter="Recent";
    internal readonly Control Root;
    private Window? management;
    internal Window? Management=>management;
    private ActivityItem? Item=>items.SelectedItem as ActivityItem;

    internal ActivityPane(StudioWindow host,bool agentOnly=false)
    {
        this.host=host;
        this.agentOnly=agentOnly;
        service=host.Session.Activity;
        description.TextWrapping=summary.TextWrapping=TextWrapping.Wrap;
        description.TextTrimming=summary.TextTrimming=TextTrimming.None;
        items.ItemTemplate=new FuncDataTemplate<ActivityItem>((entry,_)=>
        {
            if (entry==null) return null;
            var state=Label(entry.State.ToString(),12,entry.Issue ? ErrorBrush : entry.Live ? Warn : Muted);
            var heading=Across("*,Auto",Label(entry.Title,13.5,Fore,true),state);
            var sub=Across("*,Auto",Label(entry.Actor+"    "+entry.Stage,12.5,Muted),
                Label(entry.Updated.ToLocalTime().ToString("T"),12,Dim));
            return Surface(Column(heading,sub),Brushes.Transparent,7);
        });
        items.SelectionChanged+=(_,_)=>Details();
        cancel=ActionButton("Cancel job",()=>
        {
            if (Item is {} entry) {service.Cancel(entry.Id);host.Link?.CancelActivity(entry.Id);}
            Details();
        });
        approve=ActionButton("Apply proposal",()=>Decision(true));
        reject=ActionButton("Decline",()=>Decision(false));
        undo=ActionButton("Undo change",()=>host.Session.Try(()=>
        {
            lock (host.Session.Tools.Commands)
            {
                if (!CanUndo(Item)) throw new InvalidOperationException("History changed. Review the current document.");
                host.Session.Tools.Undo(Item!.Receipt!.After);
            }
            host.Session.Refresh();
            service.Record("Studio","Undo","Reverted activity #"+Item!.Id,ActivityState.Applied,parent:Item.Id);
            Refresh();
        }));
        resolve=ActionButton("Resolve issue",()=>{if (Item!=null) service.Resolve(Item.Id);Refresh();},flat:true);
        folder=ActionButton("Open folder",()=>host.Session.Try(()=>
        {
            var path=Item?.Target;
            if (path==null || !Path.IsPathFullyQualified(path)) return;
            if (!Directory.Exists(path)) path=Path.GetDirectoryName(path);
            if (path!=null && Directory.Exists(path))
                System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(path){UseShellExecute=true});
        }));
        var actions=new WrapPanel();
        actions.Children.AddRange([approve,reject,undo,cancel,folder,resolve,ActionButton("See Console",()=>host.Dock.Show("console","project"),flat:true),
            ActionButton("Mark reviewed",()=>{service.MarkReviewed(agentOnly);Refresh();},flat:true)]);
        if (!agentOnly)
            actions.Children.Add(ActionButton("Agent activity",()=>host.Dock.Show("agents","activity"),flat:true));
        var details=Scroll(description);
        details.MaxHeight=135;
        var list=Column(summary,details,actions);
        list.Spacing=8;
        var head=new ScrollViewer{Content=filters,HorizontalScrollBarVisibility=Avalonia.Controls.Primitives.ScrollBarVisibility.Auto,
            VerticalScrollBarVisibility=Avalonia.Controls.Primitives.ScrollBarVisibility.Disabled};
        Root=Down("Auto,*,Auto",Surface(head,PanelBg,6),items,Surface(list,Inset,10));
        service.Changed+=Changed;
        Root.AttachedToVisualTree+=(_,_)=>{Refresh();timer.Start();};
        Root.DetachedFromVisualTree+=(_,_)=>timer.Stop();
        timer.Tick+=(_,_)=>{if (Item?.Live==true || Item?.Receipt!=null) Details();};
        FilterButtons();
    }
    private void FilterButtons()
    {
        filters.Children.Clear();
        if (agentOnly) filters.Children.Add(ActionButton("Session controls…",Manage));
        foreach (var name in new[]{"Recent","Running","Attention","Since review","Changes","Completed","Pending","Issues"})
            filters.Children.Add(ActionButton(name,()=>{filter=name;FilterButtons();Refresh();},flat:filter!=name));
    }
    private void Decision(bool accept)=>host.Session.Try(()=>
    {
        if (Item!=null) host.Link?.Decide(Item.Id,accept);
        Refresh();
    });
    private bool CanUndo(ActivityItem? item)
    {
        if (item?.Receipt is not {Undoable:true} receipt || host.Session.Closed || host.Session.Edits.AllPending>0) return false;
        var state=host.Session.Tools.Status();
        return state.CanUndo && !state.Playing && receipt.After==state.Revision;
    }
    internal void Manage()
    {
        if (management!=null) {management.Activate();return;}
        management=new AgentControls(host);
        management.Closed+=(_,_)=>management=null;
        management.Show(host);
    }
    private void Changed()
    {
        if (Root.IsAttachedToVisualTree()) Refresh();
    }
    internal void Refresh()
    {
        var current=Item?.Id;
        var summaryData=service.Review(agentOnly);
        var all=service.Entries();
        IEnumerable<ActivityItem> next=filter switch
        {
            "Running"=>all.Where(x=>x.Live),
            "Attention"=>all.Where(x=>x.Issue || x.State==ActivityState.Proposed),
            "Since review"=>summaryData.Entries,
            "Changes"=>summaryData.Entries.Where(x=>x.State is ActivityState.Applied or ActivityState.Saved),
            "Completed"=>summaryData.Entries.Where(x=>x.State==ActivityState.Completed),
            "Pending"=>summaryData.Entries.Where(x=>x.Live || x.State==ActivityState.Proposed),
            "Issues"=>summaryData.Entries.Where(x=>x.Issue),
            _=>all
        };
        if (agentOnly) next=next.Where(x=>x.Agent);
        var rows=next.ToArray();
        items.ItemsSource=rows;
        items.SelectedItem=rows.FirstOrDefault(x=>x.Id==current) ?? rows.FirstOrDefault();
        summary.Text=$"Since review  ·  {summaryData.Changes} changes    {summaryData.Completed} completed    "+
            $"{summaryData.Pending} pending    {summaryData.Issues} issues"+
            (summaryData.Oldest is { } oldest && summaryData.LastEvictedAt!=null ?
                "\nPartial history · earliest entry "+oldest.ToLocalTime().ToString("g") : "");
        Details();
    }
    private void Details()
    {
        var item=Item;
        cancel.IsVisible=item!=null && (service.CanCancel(item.Id) || host.Link?.CanCancelActivity(item.Id)==true);
        approve.IsVisible=reject.IsVisible=item!=null && item.State==ActivityState.Proposed && host.Link?.Pending(item.Id)==true;
        undo.IsVisible=CanUndo(item);
        resolve.IsVisible=item?.Issue==true;
        folder.IsVisible=item?.Target!=null && !item.Agent && Path.IsPathFullyQualified(item.Target) &&
            (item.State is ActivityState.Saved or ActivityState.Completed);
        if (item==null) {description.Text=agentOnly ? "No recorded requests." : "No matching activity.";return;}
        var duration=(item.Live ? DateTime.UtcNow : item.Updated)-item.Started;
        var preview=approve.IsVisible ? host.Link?.Preview(item.Id) : null;
        description.Text=$"#{item.Id}   {item.Actor}   ·   {item.Started.ToLocalTime():g}   ·   {duration.TotalSeconds:F1} s\n"+
            item.Stage+(string.IsNullOrEmpty(item.Target) ? "" : "\n"+item.Target)+(item.Parent!=null ? "\nPart of #"+item.Parent : "")+
            (item.Receipt is not {} receipt ? "" : "\n"+(preview ?? string.Join("\n",receipt.Details))+
            (preview==null && receipt.Omitted>0 ? $"\n+ {receipt.Omitted} more" : "")+
            (receipt.Before=="" ? "" : "\nRevision "+receipt.Before)+(receipt.After=="" ? "" : "\n→ "+receipt.After));
    }
    public void Dispose()
    {
        service.Changed-=Changed;
        management?.Close();
        timer.Stop();
    }
}
