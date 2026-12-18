using Avalonia.Interactivity;

namespace Cosmic.Studio;
internal sealed partial class StudioWindow
{
    private readonly TextBlock layoutTitle=Label("General");
    private readonly Button layoutButton;
    private void RefreshLayoutTitle()
    {
        layoutTitle.MaxWidth=160;
        layoutTitle.Text=Workspaces.Active+(Workspaces.Modified ? " · Modified" : "");
        layoutButton.Hint(Workspaces.Active+(Dock.Locked ? " · Locked" : ""));
    }

    private string? panelContext;
    internal void ConnectWindow(Window window)
    {
        window.KeyDown+=Shortcuts;
        window.Deactivated+=(_,_)=>ReleaseViews(window);
        void Observe(RoutedEventArgs args)
        {
            if (Dock.ContextOf(args.Source as Visual) is { } id) panelContext=id;
        }
        window.AddHandler(InputElement.GotFocusEvent,(_,e)=>Observe(e),RoutingStrategies.Tunnel,true);
        window.AddHandler(InputElement.PointerPressedEvent,(_,e)=>Observe(e),RoutingStrategies.Tunnel,true);
    }
    internal void ReleaseViews(Window? window=null)
    {
        foreach (var pane in Dock.Panels)
            if (pane.Owner is WorldView view && (window==null || TopLevel.GetTopLevel(view.Area)==window))
                view.ReleaseInput();
    }
    private void RegisterWorkspaceCommands()
    {
        void Add(string id,string label,Action action,Func<bool>? enabled=null)
            =>Commands.Add(id,new(id,"Window",label,action,null,enabled));
        void Async(Func<Task> action)=>_=Session.TryAsync(action);
        Add("newSceneView","New Scene view",()=>Workspaces.Add("scene"),()=>!Dock.Locked);
        Add("newGameView","New Game view",()=>Workspaces.Add("game"),()=>!Dock.Locked);
        Add("newInspector","New Inspector",()=>Workspaces.Add("inspector"),()=>!Dock.Locked);
        Add("layout.save","Save layout as…",()=>Async(async ()=>
        {
            if (await Prompt(this,"Save layout as","Preset name","My workspace") is { } name) Workspaces.SaveAs(name);
        }),()=>!Extensions.Safe);
        Add("layout.update","Update preset",Workspaces.Update,()=>Workspaces.CanUpdate);
        Add("layout.rename","Rename preset…",()=>Async(async ()=>
        {
            if (await Prompt(this,"Rename layout","New preset name",Workspaces.Active) is { } name) Workspaces.SaveAs(name,rename:true);
        }),()=>Workspaces.CanUpdate);
        Add("layout.revert","Revert to preset",()=>Workspaces.Revert());
        Add("layout.undo","Undo layout change",Workspaces.UndoLayout,()=>Workspaces.CanUndo);
        Add("layout.lock","Lock layout",()=>{Dock.Locked=!Dock.Locked;Dock.Render();RefreshLayoutTitle();});
        Add("layout.displays","Restore displays",Dock.RestoreDisplays,()=>Dock.OffersDisplayRestore);
        Add("layout.export","Export portable layout…",()=>Async(async ()=>
        {
            if (await Pick(this,"Export layout","*.layout.json",true,Workspaces.Active+".layout.json") is { } path)
                Workspaces.Export(path);
        }));
        async Task Preview(SavedLayout layout,string suggested)
        {
            string summary=string.Join("\n",layout.Dock.Root.Leaves().Select(g=>string.Join("    ·    ",g.Tabs)));
            foreach (var group in layout.Dock.Floating)
                summary+="\nFloating    "+string.Join("    ·    ",group.Root.Leaves().SelectMany(n=>n.Tabs));
            if (await Ask(this,"Review imported layout",summary+"\n\nMissing tools stay inactive. Current drafts stay in memory.",
                "Cancel","Import as…")==2 && await Prompt(this,"Import layout","New preset name",suggested) is { } name)
                Workspaces.SaveAs(name,layout);
        }
        Add("layout.import","Import layout…",()=>Async(async ()=>
        {
            if (await Pick(this,"Choose layout","*.layout.json") is not { } path) return;
            var file=WorkspaceService.Inspect(path);
            await Preview(file.Preset,file.Name);
        }),()=>!Extensions.Safe);
        Add("layout.reuse","Copy layout from another checkout…",()=>
        {
            new Picker<string>("Choose a workspace",()=>Workspaces.OtherCopies()
                .Select(x=>new Choice<string>(x.Id,File.GetLastWriteTime(x.File).ToString("g"),x.File,"layers")),
                path=>Async(()=>Preview(WorkspaceService.ReadCopy(path),"Imported layout"))).Show(this);
        },()=>Session.Game!=null && !Extensions.Safe);
        void Panel(string id,string title,Action<string> action,bool needsUnlock=true)
            =>Add(id,title,()=>action(panelContext!),()=>panelContext!=null && Dock.Find(panelContext)!=null &&
                (!needsUnlock || !Dock.Locked));
        Panel("layout.maximize","Maximize or restore group",Dock.Maximize,false);
        Panel("layout.float","Float current tab",Dock.Float);
        Panel("layout.back","Dock current tab back",Dock.Back);
        Panel("layout.close","Close current tab",Dock.Close);
        Panel("layout.move","Move or split panel…",id=>
        {
            IEnumerable<Choice<Action>> Targets()
            {
                foreach (var pane in Dock.Panels.Where(x=>x.Id!=id && Dock.Find(x.Id)!=null))
                    foreach (var edge in new[]{"center","left","right","top","bottom"})
                        yield return new(pane.Title+" · "+edge,pane.Id,()=>Dock.Dock(id,pane.Id,edge),"layers");
                foreach (var screen in Screens.All)
                    yield return new("Move to display",screen.DisplayName ?? screen.Bounds.ToString(),()=>Dock.ToDisplay(id,screen),"layers");
            }
            new Picker<Action>("Move panel",Targets,Session.Try).Show(this);
        });
    }
}
