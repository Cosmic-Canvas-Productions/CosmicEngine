using System.Text.Json;

namespace Cosmic.Studio;

internal sealed class WorkspaceService : IDisposable
{
    private readonly StudioWindow host;
    private readonly Session s;
    private DockWorkspace Dock=>host.Dock;
    private readonly Dictionary<string,SavedLayout> defaults=new(StringComparer.OrdinalIgnoreCase)
    {
        ["General"]=SavedLayout.Default,
        ["UI Design"]=new(new(){Root=DockNode.Split(DockNode.Group("designer","game","scene"),
            DockNode.Group("hierarchy","project","inspector","activity"),.82)},new()),
        ["Animation"]=new(new(){Root=DockNode.Split(DockNode.Split(DockNode.Group("scene","game"),
            DockNode.Group("timeline","project"),.66,true),DockNode.Group("hierarchy","inspector","physics"),.77)},new()),
        ["Materials"]=new(new(){Root=DockNode.Split(DockNode.Group("materials","scene","game"),
            DockNode.Group("project","hierarchy","inspector"),.78)},new()),
        ["Level Design"]=new(new(){Root=DockNode.Split(DockNode.Group("hierarchy","project"),
            DockNode.Split(DockNode.Group("scene","game"),DockNode.Group("inspector"),.71),.18)},new()),
        ["Programming"]=new(new(){Root=DockNode.Split(DockNode.Group("hierarchy","project"),
            DockNode.Split(DockNode.Split(DockNode.Group("game","scene","scripts"),DockNode.Group("console","activity"),.64,true),
                DockNode.Group("inspector"),.73),.16)},new()),
        ["Profiling"]=new(new(){Root=DockNode.Split(DockNode.Split(DockNode.Group("game","scene"),
            DockNode.Group("profiler","console","activity"),.6,true),DockNode.Group("debugger","inspector"),.77)},new()),
        ["Review"]=new(new(){Root=DockNode.Split(DockNode.Group("scene","game"),
            DockNode.Group("activity","console","inspector"),.68)},new())
    };
    private WorkingSet work=new(1,"General",new());
    private WorkingSet? starting;
    private Dictionary<string,SavedLayout> presets=new(StringComparer.OrdinalIgnoreCase);
    private readonly HashSet<string> packageNames=new(StringComparer.OrdinalIgnoreCase);
    private readonly DispatcherTimer timer=new(){Interval=TimeSpan.FromMilliseconds(850)};
    private SavedLayout? undo;
    private bool ready,applying,pending,damaged,safe,disposed;
    private string Local=>Path.Combine(s.Profile.Workspace,"Workspace.json");
    private string Names=>Path.Combine(s.Profile.Root,"Layouts.json");
    internal string Active=>work.Active;
    internal bool Modified {get;private set;}
    internal bool CanUndo=>undo!=null;
    internal bool CanUpdate=>presets.ContainsKey(Active);
    internal bool Recovered {get;private set;}
    internal int Writes {get;private set;}
    internal IEnumerable<string> NamesAvailable=>defaults.Keys.Concat(presets.Keys.Order(StringComparer.CurrentCultureIgnoreCase));
    internal event Action? Changed;
    internal WorkspaceService(StudioWindow host)
    {
        this.host=host;
        s=host.Session;
        // The temporary default Scene can have a different renderer, camera
        // and even tab from the saved layout. Compiling it first can block
        // the visible Game for a whole extra Vulkan initialization. A new
        // workspace can still overlap preparation with script compilation.
        host.Queue.RestoringLayout=File.Exists(Local) || File.Exists(Local+".previous");
        timer.Tick+=(_,_)=>{timer.Stop();s.Try(Flush);};
        Dock.Changed+=Schedule;
        s.InspectorScopeSaved+=SavedDocument;
        Observe(host.Scene);
        Observe(host.Game);
        Observe(host.Inspector);
    }
    // Carry locks forward on a save of this live document, including the
    // inactive arrangements. Opening a different file never runs this path.
    private void SavedDocument(string before,string after)
    {
        void Rebind(SavedLayout layout)
        {
            foreach (var (id,state) in layout.Panels.ToArray())
                if (state.LockScope==before) layout.Panels[id]=state with {LockScope=after};
        }
        foreach (var layout in work.Copies.Values) Rebind(layout);
        if (undo!=null) Rebind(undo);
        Schedule();
    }
    private void Observe(IDisposable owner)
    {
        if (owner is WorldView view) view.SettingsChanged+=Schedule;
        if (owner is InspectorPane pane) pane.SettingsChanged+=Schedule;
    }
    private void Schedule()
    {
        if (applying || !ready || safe || disposed) return;
        pending=true;
        timer.Stop();
        timer.Start();
    }
    private static void ValidateSet(WorkingSet set)
    {
        if (set.Version!=1 || set.Copies is not {Count:<=64}) throw new InvalidDataException("Invalid workspace version or count.");
        SavedLayout.RequireName(set.Active);
        ValidateLayouts(set.Copies);
    }
    private static void ValidateLayouts(Dictionary<string,SavedLayout> values)
    {
        if (values.Count>64 || values.Keys.Distinct(StringComparer.OrdinalIgnoreCase).Count()!=values.Count)
            throw new InvalidDataException("Too many presets or repeated names.");
        foreach (var (name,preset) in values)
        {
            SavedLayout.RequireName(name);
            if (preset==null) throw new InvalidDataException("Missing layout.");
            preset.Validate();
        }
    }
    private SavedLayout Preset(string name)=>defaults.GetValueOrDefault(name) ?? presets.GetValueOrDefault(name)
        ?? throw new InvalidOperationException("The saved layout is unavailable.");
    private void Warn(string message)=>s.Report(message,true);
    internal void PackageTemplates(IEnumerable<LayoutFile> templates)
    {
        foreach (var name in packageNames) defaults.Remove(name);
        packageNames.Clear();
        foreach (var template in templates.OrderBy(t=>t.Name,StringComparer.Ordinal))
        {
            if (packageNames.Count>=32) break;
            if (presets.ContainsKey(template.Name) || !defaults.TryAdd(template.Name,template.Preset)) continue;
            packageNames.Add(template.Name);
        }
        if (ready) UpdateLabel();
    }

    internal void Start()
    {
        if (ready) return;
        try {OpenWorkspace();}
        finally {ResumeViews();}
    }
    private WorkingSet ReadLocal()=>StudioProfile.Recover(Local,()=>new WorkingSet(1,"General",new()),
        ValidateSet,Warn,out damaged);

    // Only the validated local working copy selects a starting camera.
    // Package panels, additional views and floating windows are resolved
    // during normal restoration, after their owners and displays are known.
    internal static (string Id,ViewOptions Settings)? InitialViewport(SavedLayout layout,Func<string,bool> known)
    {
        if (layout.Dock.Floating.Count!=0 || layout.Ids().Any(id=>!known(id))) return null;
        // A saved diagnostic or parallel Game view would make restoration
        // fail, even if the invalid tab is currently behind Scene.
        try {layout.Panels.GetValueOrDefault("game")?.View?.Settings?.Check(true);}
        catch (InvalidDataException) {return null;}
        (string Id,ViewOptions Settings)? result=null;
        foreach (var group in layout.Dock.Root.Leaves())
        {
            if (group.Selected is not ("scene" or "game")) continue;
            if (result!=null) return null;
            var settings=layout.Panels.GetValueOrDefault(group.Selected)?.View?.Settings ?? new();
            result=(group.Selected,settings);
        }
        return result;
    }

    internal void PrepareViewport()
    {
        if (!host.Queue.RestoringLayout || host.Extensions.Safe || ready || disposed || s.Closed || starting!=null) return;
        // Consume this same snapshot in OpenWorkspace. The default Scene
        // remains suspended until the saved tab and pose have been restored.
        starting=ReadLocal();
        if (!starting.Copies.TryGetValue(starting.Active,out var layout) ||
            InitialViewport(layout,id=>Dock.Panels.Any(panel=>panel.Id==id)) is not {} first) return;
        (first.Id=="game" ? host.Game : host.Scene).PrepareDisplay(first.Settings);
    }
    private void ResumeViews()
    {
        if (!host.Queue.RestoringLayout) return;
        host.Queue.RestoringLayout=false;
        foreach (var panel in Dock.Panels)
            if (panel.Owner is WorldView view) view.Schedule();
    }
    private void OpenWorkspace()
    {
        host.Screens.Changed+=DisplaysChanged;
        safe=host.Extensions.Safe;
        if (!safe)
        {
            var named=StudioProfile.Recover(Names,()=>new Dictionary<string,SavedLayout>(),ValidateLayouts,Warn,out bool badNames);
            foreach (var (id,layout) in named)
            {
                if (packageNames.Remove(id)) defaults.Remove(id);
                if (!defaults.ContainsKey(id)) presets[id]=layout.Portable();
            }
            work=starting ?? ReadLocal();
            starting=null;
            Recovered=badNames || damaged;
            if (!NamesAvailable.Contains(Active))
            {
                Warn("The preset is missing. Its working layout is still available for Save As.");
                if (!work.Copies.ContainsKey(Active)) work=work with {Active="General"};
            }
            if (work.Copies.TryGetValue(Active,out var layoutToOpen))
            {
                try {Apply(layoutToOpen);}
                catch (Exception e)
                {
                    damaged=Recovered=true;
                    Warn("Workspace could not open · "+e.Message);
                    Dock.Reset();
                }
            }
            if (Dock.OffersDisplayRestore) ScheduleAfterRestore();
        }
        ready=true;
        UpdateLabel();
    }
    private void DisplaysChanged(object? sender,EventArgs args)=>s.Try(Dock.EnsureVisible);
    private void ScheduleAfterRestore()=>Dispatch.UIThread.Post(Schedule,DispatcherPriority.Background);

    private Pane Ensure(string id)
    {
        var current=Dock.Panels.FirstOrDefault(x=>x.Id==id);
        if (current!=null) return current;
        string[] pieces=id.Split('.');
        bool instance=pieces.Length==2 && int.TryParse(pieces[1],out var number) && number is >=2 and <=64;
        Pane panel;
        if (instance && pieces[0] is "scene" or "game")
        {
            var view=new WorldView(s,host.Queue,id,pieces[0]=="game",host.ProjectPane);
            if (!view.Game) host.SelectionContext(view.Area,id);
            panel=new(id,(view.Game ? "Game " : "Scene ")+pieces[1],view.Game ? "game" : "cube",view.Root,Owner:view);
        }
        else if (instance && pieces[0]=="inspector")
        {
            var inspector=new InspectorPane(s,id,host.ProjectPane.Pictures);
            panel=new(id,"Inspector "+pieces[1],"inspect",inspector.Root,inspector.Header,inspector);
        }
        else
        {
            var repair=Column(Label("Panel unavailable",16,Fore,true),Label(id,13,Ui.Warn),
                Label("Restore its package or close this tab."),ActionButton("Open Package Manager",()=>Dock.Show("packages")));
            panel=new(id,"Unavailable","script",Surface(repair,PanelBg,18));
        }
        if (panel.Owner!=null) Observe(panel.Owner);
        Dock.Register(panel);
        return panel;
    }
    internal Pane Add(string kind,string? near=null,string? provider=null,string edge="right")
    {
        if (Dock.Locked) throw new InvalidOperationException("Unlock the layout before adding a panel.");
        if (kind is not ("scene" or "game" or "inspector")) throw new ArgumentException("Unknown panel type.");
        int max=kind=="inspector" ? 13 : 4;
        string? id=Enumerable.Range(2,max-1).Select(i=>kind+"."+i).FirstOrDefault(name=>Dock.Find(name)==null);
        if (id==null) throw new InvalidOperationException("Close another "+kind+" panel first.");
        var pane=Ensure(id);
        if (pane.Owner is InspectorPane inspector) inspector.ChooseProvider(provider);
        Dock.Dock(id,near ?? kind,edge);
        return pane;
    }
    internal SavedLayout Capture()
    {
        var states=new Dictionary<string,PanelState>();
        var current=new SavedLayout(StudioProfile.Copy(Dock.Layout),states,Dock.Locked);
        foreach (var id in current.Ids())
        {
            var panel=Dock.Panels.Single(x=>x.Id==id);
            if (panel.Owner is WorldView view) states[id]=new(View:view.Snapshot());
            else if (panel.Owner is InspectorPane inspector) states[id]=inspector.Snapshot();
        }
        current.Validate();
        return current;
    }
    internal void Apply(SavedLayout layout)
    {
        layout.Validate();
        var copy=layout.Copy();
        var previous=Capture();
        applying=true;
        bool held=host.Queue.RestoringLayout;
        host.Queue.RestoringLayout=true;
        try
        {
            void Prepare(SavedLayout next)
            {
                foreach (var id in next.Ids())
                {
                    var p=Ensure(id);
                    host.Extensions.LoadWindow(id);
                    var state=next.Panels.GetValueOrDefault(id) ?? new();
                    if (p.Owner is InspectorPane inspector) inspector.Restore(state);
                    else if (p.Owner is WorldView view) view.Restore(state.View ?? new());
                }
                Dock.Restore(next.Dock,next.Locked);
            }
            try {Prepare(copy);}
            catch {Prepare(previous);throw;}
        }
        finally
        {
            applying=false;
            if (!held) ResumeViews();
        }
    }
    private void UpdateLabel()
    {
        Modified=!NamesAvailable.Contains(Active) || Capture().Shape()!=Preset(Active).Shape();
        Changed?.Invoke();
    }
    internal void Flush()
    {
        timer.Stop();
        if (!ready || safe || !pending) return;
        var state=Capture();
        var copies=new Dictionary<string,SavedLayout>(work.Copies) {[Active]=state};
        var next=work with {Copies=copies};
        ValidateSet(next);
        // A corrupt primary must never become the last known good copy.
        StudioProfile.Store(Local,next,damaged ? Local+".damaged" : null);
        damaged=false;
        work=next;
        pending=false;
        Writes++;
        UpdateLabel();
    }
    private void SaveNow()
    {
        pending=true;
        Flush();
        if (safe) UpdateLabel();
    }
    internal void Switch(string name)
    {
        var saved=Preset(name);
        if (Active==name) return;
        var previous=Capture();
        var prior=work;
        Apply(work.Copies.GetValueOrDefault(name) ?? saved);
        work=work with {Active=name,Copies=new(work.Copies){[Active]=previous}};
        try {SaveNow();undo=null;}
        catch
        {
            work=prior;
            Apply(previous);
            throw;
        }
    }
    private void StorePresets(Dictionary<string,SavedLayout> next)
    {
        if (safe) throw new InvalidOperationException("Reopen in normal mode to save personal presets.");
        ValidateLayouts(next);
        StudioProfile.Store(Names,next);
        presets=next;
    }
    private string NewName(string name)
    {
        if (NamesAvailable.Contains(SavedLayout.RequireName(name),StringComparer.OrdinalIgnoreCase))
            throw new InvalidOperationException("A layout already has that name.");
        return name;
    }
    internal void SaveAs(string name,SavedLayout? imported=null,bool rename=false)
    {
        NewName(name);
        if (rename && !CanUpdate) throw new InvalidOperationException("Built-in and package templates are read-only.");
        var layout=imported ?? Capture();
        layout.Validate();
        SaveNow();
        var next=new Dictionary<string,SavedLayout>(presets,StringComparer.OrdinalIgnoreCase)
        {
            [name]=rename ? presets[Active] : layout.Portable()
        };
        if (rename) next.Remove(Active);
        var previous=Capture();
        if (imported!=null) Apply(layout.Portable());
        try {StorePresets(next);}
        catch {if (imported!=null) Apply(previous);throw;}
        if (rename) work.Copies.Remove(Active);
        work=work with {Active=name};
        undo=null;
        SaveNow();
    }
    internal void Update()
    {
        if (!CanUpdate) throw new InvalidOperationException("Use Save As for read-only templates.");
        StorePresets(new(presets,StringComparer.OrdinalIgnoreCase){[Active]=Capture().Portable()});
        UpdateLabel();
    }
    internal void Revert(bool general=false)
    {
        var previous=Capture();
        Apply(general ? SavedLayout.Default : Preset(Active));
        undo=previous;
        SaveNow();
    }
    internal void UndoLayout()
    {
        Apply(undo ?? throw new InvalidOperationException("No previous layout."));
        undo=null;
        SaveNow();
    }
    internal void Export(string path)
    {
        if (Path.Exists(path)) throw new IOException("Use a new layout filename.");
        StudioProfile.Store(path,new LayoutFile(1,Active,Capture().Portable()));
    }
    internal static LayoutFile Inspect(string path)
    {
        if (StudioProfile.Read<LayoutFile>(path) is not {Version:1,Preset:not null} value)
            throw new InvalidDataException("Unknown layout format.");
        SavedLayout.RequireName(value.Name);
        value.Preset.Validate();
        return value with {Preset=value.Preset.Portable()};
    }
    internal IEnumerable<(string Id,string File)> OtherCopies()
    {
        if (s.Game==null) yield break;
        string root=Path.GetDirectoryName(s.Profile.Workspace)!;
        if (!Directory.Exists(root)) yield break;
        foreach (string directory in Directory.EnumerateDirectories(root,s.Game.Id.ToString("N")+"-*").Take(120))
        {
            if (directory==s.Profile.Workspace) continue;
            var file=Path.Combine(directory,"Workspace.json");
            if (File.Exists(file)) yield return (Path.GetFileName(directory)[^12..],file);
        }
    }
    internal static SavedLayout ReadCopy(string path)
    {
        var state=StudioProfile.Read<WorkingSet>(path) ?? throw new IOException("Workspace missing.");
        ValidateSet(state);
        return state.Copies[state.Active].Portable();
    }
    public void Dispose()
    {
        timer.Stop();
        Dock.Changed-=Schedule;
        s.InspectorScopeSaved-=SavedDocument;
        host.Screens.Changed-=DisplaysChanged;
        if (ready && !safe) s.Try(Flush);
        disposed=true;
    }
}
