using Avalonia.Controls.Templates;
using Cosmic.Tools;

namespace Cosmic.Studio;
internal sealed class LevelsPane : IDisposable
{
    internal sealed record RowData(uint Id,string Name,bool Pinned);
    private readonly StudioWindow host;
    private readonly Session s;
    private readonly Button load,save,create,copy,rename;
    internal readonly TextBox Name=Entry(hint:"Level name");
    internal readonly ListBox List=new(){Background=Inset,BorderThickness=new(0)};
    internal readonly TextBlock Detail=Label("",13,Muted);
    private readonly TextBlock title=Label("Project levels",15,Fore,true);
    private string? membership;
    private uint? active;
    internal bool Busy {get;private set;}
    internal RowData? Current=>List.SelectedItem as RowData;
    internal readonly Control Root;
    internal LevelsPane(StudioWindow host)
    {
        this.host=host;
        s=host.Session;
        Name.Width=204;
        List.ItemTemplate=new FuncDataTemplate<RowData>((item,_)=>
        {
            if (item==null) return null;
            bool here=item.Id==active;
            var id=Label("#"+item.Id,12,here ? Fore : Dim);
            var icon=Icon(here ? "eye" : "file",16,here ? Fore : Muted);
            var label=Label(item.Name,13.5,here ? Fore : Muted,here);
            var row=Across("28,*,Auto,65",icon,label,Label(item.Pinned ? "Pinned   " : "",12,Warn),id);
            row.Height=32;
            return row;
        });
        List.SelectionChanged+=(_,_)=>Details();
        List.DoubleTapped+=(_,_)=>_=s.TryAsync(Open);
        List.KeyDown+=(_,e)=>{if (e.Key==Key.Return) {e.Handled=true;_=s.TryAsync(Open);}};
        load=ActionButton("Open level",()=>_=s.TryAsync(Open));
        save=ActionButton("Save current",()=>_=s.TryAsync(()=>host.Save(false)));
        create=ActionButton("New level",()=>_=s.TryAsync(()=>Publish(true)));
        copy=ActionButton("Copy current",()=>_=s.TryAsync(()=>Publish(false)));
        rename=ActionButton("Rename",()=>_=s.TryAsync(()=>Publish(false,Current?.Id)));
        Detail.TextWrapping=TextWrapping.Wrap;
        Detail.TextTrimming=TextTrimming.None;
        var actions=new WrapPanel();
        actions.Children.AddRange([load,save]);
        var edit=new WrapPanel();
        edit.Children.AddRange([Name,create,copy,rename]);
        foreach (var b in edit.Children.Concat(actions.Children)) b.Margin=new(0,0,6,6);
        var head=Column(title,Detail,actions);
        var bottom=Column(Label("Add a level or rename the selected entry",12,Muted),edit);
        head.Spacing=9;
        var body=Down("Auto,*,Auto",head,List,bottom);
        bottom.Margin=new(0,12,0,0);
        Root=Surface(body,PanelBg,12);
        Root.AttachedToVisualTree+=(_,_)=>s.Try(Refresh);
        s.Changed+=Changed;
    }
    private void Changed()
    {
        if (TopLevel.GetTopLevel(Root)!=null) s.Try(Refresh);
    }
    internal void Refresh()
    {
        var index=s.Project.RegisteredLevels;
        var game=s.Game;
        var level=s.State.EditLevelId ?? 0;
        uint? current=game!=null && s.Document!=null && GameWorkspace.SameFile(
            s.Document.FileName,level==0 ? game.Scene : index!.FileName(level)) ? level : null;
        if (membership!=(index?.Digest ?? "none") || active!=current)
        {
            uint? selected=Current?.Id;
            active=current;
            membership=index?.Digest ?? "none";
            var rows=new List<RowData>{new(0,"Start",false)};
            if (index!=null) rows.AddRange(index.Levels.Select(e=>new RowData(e.Id,e.Name,index.Get(e.Id).Sha256!=null)));
            List.ItemsSource=rows;
            List.SelectedItem=rows.FirstOrDefault(e=>e.Id==selected) ?? rows.FirstOrDefault(e=>e.Id==current) ?? rows[0];
        }
        Details();
    }
    private void Details()
    {
        var selected=Current;
        bool edit=s.Ready && !s.Writing && s.Game!=null && !Busy && !s.State.Playing && s.Extensions?.Safe!=true;
        load.IsEnabled=edit && selected!=null;
        save.IsEnabled=edit && s.Dirty;
        rename.IsEnabled=edit && selected is {Id:>0};
        create.IsEnabled=copy.IsEnabled=Name.IsEnabled=edit;
        title.Text=s.Game==null ? "Levels require a trusted project" : "Editing    /    "+s.SceneTitle+(s.Dirty ? "    •" : "");
        Detail.Text=s.Game==null ? "Project levels are unavailable for loose scenes." :
            s.State.Playing ? "Stop Play to edit registered levels." :
            (selected is {Pinned:true} ? "Pinned document. Copy the current scene to edit it. " : "")+
            "Play starts in the open level. Exports start in Start. Copy current includes committed edits.";
        if (selected!=null && s.Game!=null && !s.State.Playing)
        {
            var editLevel=new LevelEdit(s.State.Revision,s.Project.RegisteredLevels,s.Project.EditLevel);
            ToolTip.SetTip(List,s.Game.LevelFile(editLevel,selected.Id));
        }
    }

    internal async Task<LevelWritten> Publish(bool blank,uint? renameId=null)
    {
        if (Busy || s.Writing || !s.Ready || s.Game is not { } game || s.State.Playing || s.Extensions?.Safe==true)
            throw new InvalidOperationException("Open a trusted editable game and finish the current operation.");
        string name=Name.Text?.Trim() ?? "";
        if (name.Length==0) throw new InvalidDataException("Enter a level name first.");
        Busy=true;
        try
        {
            string revision;
            LevelEdit edit;
            PlacementBook.Record[] capture;
            lock (s.Tools.Commands)
            {
                revision=s.Tools.Status().Revision;
                edit=s.Tools.EditLevels(game.Id,revision,membership);
                capture=!blank && renameId==null ? s.Placements.Snapshot() : [];
            }
            Details();
            string title=renameId.HasValue ? "Rename level" : blank ? "Create level" : "Copy level";
            var changed=await s.Activity.Run(title,job=>
            {
                job.Update("Checking the level list and scene");
                return renameId.HasValue ? game.RenameLevel(s.Tools,revision,edit.Version,renameId.Value,name,job.Token) :
                    game.CreateLevel(s.Tools,revision,edit.Version,name,blank,job.Token);
            },s.Token,target:Path.Combine(game.Root,"Assets","Levels"),estimate:blank || renameId!=null ? 65536 : 8L<<20,
                exclusive:true,revision:revision,summary:r=>name+"    #"+r.Id);
            s.Refresh();
            Refresh();
            List.SelectedItem=List.Items.OfType<RowData>().Single(x=>x.Id==changed.Id);
            if (changed.Warning!=null) s.Report(changed.Warning,true);
            else if (capture.Length!=0)
            {
                var current=s.Tools.EditLevels(game.Id,changed.State.Revision,changed.Version);
                var disk=await Task.Run(()=>game.ReadLevel(current,changed.Id).Scene);
                await s.Placements.Remember(disk,capture,changed.Id);
            }
            if (Name.Text?.Trim()==name) Name.Text="";
            return changed;
        }
        finally {Busy=false;Details();}
    }
    internal async Task Open()
    {
        if (!load.IsEnabled || s.Game is not { } game || Current is not { } data)
            throw new InvalidOperationException("Choose a level to open.");
        string path=game.LevelFile(s.Tools.EditLevels(game.Id,s.Tools.Status().Revision,membership),data.Id);
        await host.SwitchDocument(path);
        if (s.Document!=null && GameWorkspace.SameFile(path,s.Document.FileName)) host.Dock.Show("scene");
    }
    public void Dispose()=>s.Changed-=Changed;
}
