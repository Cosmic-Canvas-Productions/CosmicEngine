namespace Cosmic.Studio;

internal sealed partial class AgentLink
{
    internal bool CanCancelActivity(long id)
    {
        lock(gate) return id>0 && calls.Values.Any(r=>r.Record==id && !r.Published && !r.Committing && !r.Stop.IsCancellationRequested);
    }
    internal void CancelActivity(long id)
    {
        Request? request;
        lock(gate) request=calls.Values.FirstOrDefault(r=>r.Record==id && id>0 && !r.Published && !r.Committing);
        if (request!=null)
        {
            s.Activity.Progress(id,"Cancellation requested",0,0,ActivityState.Cancelling);
            request.Cancel();
        }
    }
}

internal sealed class AgentControls : Window
{
    private readonly AgentLink? link;
    private readonly StackPanel rows=Column();
    private readonly DispatcherTimer timer=new(){Interval=TimeSpan.FromMilliseconds(350)};
    private string? last;
    internal AgentControls(StudioWindow host)
    {
        link=host.Link;
        Title="Session controls  ·  Cosmic Studio";
        Background=PanelBg;
        Width=540;Height=620;
        MinHeight=280;MinWidth=380;
        WindowStartupLocation=WindowStartupLocation.CenterOwner;
        rows.Spacing=8;
        Content=Surface(Scroll(rows),PanelBg,18);
        timer.Tick+=(_,_)=>Refresh();
        Closed+=(_,_)=>timer.Stop();
        Refresh();
        timer.Start();
    }
    private void Refresh()
    {
        var info=link?.Describe();
        var running=link?.Requests() ?? [];
        string key=info==null ? "none" : $"{info.Connected} {info.Paused} {info.ClientLabel} {string.Join(',',info.Grants)} "+
            string.Join(',',running.Select(r=>r.Id+"-"+r.Cancelling+"-"+r.Publishing));
        if (key==last) return;
        last=key;
        rows.Children.Clear();
        if (link==null || info?.Connected!=true)
        {
            rows.Children.Add(Label("No MCP session connected",16,Fore,true));
            rows.Children.Add(Label("Previous changes remain in Agent activity.",14,Muted));
            return;
        }
        rows.Children.Add(Label(link.Actor+"   ·   "+(info.Paused ? "Paused" : "Connected"),17,Fore,true));
        rows.Children.Add(Label("Client-supplied label   "+info.ClientLabel,13,Muted));
        rows.Children.Add(Label("Local stdio   ·   "+info.Id,12,Muted));
        rows.Children.Add(Row(
            ActionButton(info.Paused ? "Resume" : "Pause new requests",()=>{link.Pause(!info.Paused);Refresh();}),
            ActionButton("Disconnect",()=>{link.Disconnect();Refresh();})));
        rows.Children.Add(Label("In progress",14,Fore,true));
        if (running.Length==0) rows.Children.Add(Label("No active requests",13,Muted));
        foreach (var request in running)
        {
            var stop=ActionButton(request.Publishing ? "Publishing" : request.Cancelling ? "Cancelling" : "Cancel",()=>{link.Cancel(request.Id);Refresh();});
            stop.IsEnabled=!request.Cancelling && !request.Publishing;
            rows.Children.Add(Across("*,Auto",Column(Label("#"+request.Id+"  "+request.Action),
                Label(request.Scope+"   "+request.Target,12,Muted)),stop));
        }
        rows.Children.Add(Label("Effective permissions",14,Fore,true));
        var note=Label("Revocation stops new calls and cancels eligible work. Already committed changes remain. Relaunch to restore a grant.",13,Muted);
        note.TextWrapping=TextWrapping.Wrap;
        rows.Children.Add(note);
        foreach (var name in info.Grants)
        {
            var permission=Enum.Parse<AgentAccess>(name);
            string title=permission switch
            {
                AgentAccess.Propose=>"Propose changes for local review",
                AgentAccess.Workspace=>"Temporary inspection views",
                AgentAccess.Inspect=>"Read scene and session data",
                AgentAccess.EditorSource=>"Read, write and run editor C#",
                AgentAccess.WriteSource=>"Write game C# and screen files",
                AgentAccess.ReadSource=>"Read game source and diagnostics",
                AgentAccess.Build=>"Build and execute game code",
                AgentAccess.Packages=>"Change project packages without activation",
                AgentAccess.Models=>"Import models",
                AgentAccess.Audio=>"Install game audio from Incoming",
                AgentAccess.Save=>"Save the shared document",
                AgentAccess.Scene=>"Edit scene and selection",
                AgentAccess.Export=>"Build and publish a standalone game",
                AgentAccess.Play=>"Control Play and debugging",
                AgentAccess.Checkpoint=>"Write checkpoint",
                AgentAccess.Copies=>"Create and open scene copies",
                AgentAccess.Prefabs=>"Write prefabs",
                AgentAccess.Levels=>"Edit registered levels",
                _=>name
            };
            rows.Children.Add(Across("*,Auto",Label(title,13.5),
                ActionButton("Revoke",()=>{link.Revoke(permission);Refresh();},"Revoke "+name)));
        }
        rows.Children.Add(Label("Activation of new packages requires local review.",13,Muted));
    }
}
