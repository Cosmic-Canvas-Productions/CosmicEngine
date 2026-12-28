using System.Collections.ObjectModel;
using System.Diagnostics;
using Avalonia.Controls.ApplicationLifetimes;
using Avalonia.Media.Imaging;
using Avalonia.Platform.Storage;
using Cosmic.Tools;

namespace Cosmic.Studio;

internal sealed partial class StudioWindow : Window, IDisposable
{
    internal readonly Session Session;
    internal readonly DockWorkspace Dock;
    internal readonly RenderQueue Queue;
    internal readonly ExtensionService Extensions;
    internal readonly PackageManager Packages;
    internal readonly PackagePane PackagePane;
    internal readonly WorkspaceService Workspaces;
    internal readonly PreferencesPane Preferences;
    internal readonly ActivityPane Activity,Agents;
    internal AgentLink? Link {get;set;}
    internal readonly TreePane Tree;
    internal readonly InspectorPane Inspector;
    internal readonly ProjectPane ProjectPane;
    internal readonly StoragePane Storage;
    internal readonly LevelsPane Levels;
    internal readonly PrefabPane Prefabs;
    internal readonly DebuggerPane Debugger;
    private SoundMonitor? audio;
    internal readonly MaterialPane Materials;
    internal readonly HealthPane Health;
    internal readonly BuildPanel Builds;
    internal readonly ProfilerPanel Profiler;
    internal readonly GuidePane Guide;
    internal readonly SourcePane Scripts;
    internal readonly TimelinePane Timeline;
    internal readonly PhysicsPane Physics;
    internal readonly LightingPane Lighting;
    internal readonly DesignerPane Designer;
    internal readonly WorldView Scene,Game;
    internal readonly Button Play,Pause,Step;
    internal readonly Grid Shell;
    internal readonly Button RecoverScene;
    private readonly TextBlock recoveryCaption=Label("",13,Warn);
    private readonly Border recoveryStrip;
    private bool recoveryShown;
    internal readonly Dictionary<string,Command> Commands=new();
    private readonly ObservableCollection<string> log=[];
    private readonly Menu menu=new(){Background=Brushes.Transparent};
    private readonly TextBlock mode=Label("Edit",13,Fore,true);
    private readonly TextBlock state=Label("",13,Muted);
    private readonly TextBlock notification=Label("",12,Muted);
    private readonly TextBlock file=Label("",13);
    private readonly DispatcherTimer timer=new(){Interval=TimeSpan.FromMilliseconds(500)};
    private bool closing,reviewing,disposed;
    internal readonly long CreatingAt=Stopwatch.GetTimestamp();
    internal long OpenedAt {get;set;}
    internal long ServicesAt {get;set;}
    internal StudioWindow(Session s)
    {
        Session=s;
        Title="Cosmic Studio  ·  "+s.Title;
        Width=1660;
        Height=982;
        MinWidth=950;
        MinHeight=610;
        WindowStartupLocation=WindowStartupLocation.CenterScreen;
        Background=Black;
        Foreground=Fore;
        FontSize=13;
        FontFamily=new("Segoe UI");
        s.Feedback+=Note;
        Actions=new(this);
        Preferences=new(this);
        Queue=new(s);
        Dock=new(this,s);
        Extensions=new(this);
        Extensions.ReadInspectorDefaults();
        Packages=new(this);
        PackagePane=new(this);
        Tree=new(s);
        ProjectPane=new(this);
        Inspector=new(s,"inspector",ProjectPane.Pictures);
        Storage=new(this);
        Levels=new(this);
        Prefabs=new(this);
        Debugger=new(this);
        Materials=new(this);
        Scene=new(s,Queue,"scene",false,ProjectPane);
        Game=new(s,Queue,"game",true);
        Timeline=new(this);
        Physics=new(this);
        Lighting=new(this);
        Designer=new(this);
        Health=new(this);
        Scripts=new(this);
        Builds=new(this);
        Profiler=new(this);
        Guide=new(this);
        Dock.Register(new("hierarchy","Hierarchy","tree",Tree.Root,Owner:Tree));
        Dock.Register(new("inspector","Inspector","inspect",Inspector.Root,Inspector.Header,Inspector));
        Dock.Register(new("project","Project","folder",ProjectPane.Root,Owner:ProjectPane));
        Dock.Register(new("storage","Storage","layers",Storage.Root));
        Dock.Register(new("levels","Levels","tree",Levels.Root,Owner:Levels));
        Dock.Register(new("prefabs","Prefabs","layers",Prefabs.Root,Owner:Prefabs));
        Dock.Register(new("debugger","Play debugger","play",Debugger.Root,Owner:Debugger));
        Dock.Register(new("materials","Material graph","material",Materials.Root,Owner:Materials));
        Dock.Register(new("timeline","Animation","play",Timeline.Root,Owner:Timeline));
        Dock.Register(new("physics","Physics","cube",Physics.Root,Owner:Physics));
        Dock.Register(new("lighting","Lighting","light",Lighting.Root,Owner:Lighting));
        Dock.Register(new("designer","UI Designer","grid",Designer.Root,Owner:Designer));
        Dock.Register(new("scene","Scene","cube",Scene.Root,Owner:Scene));
        Dock.Register(new("game","Game","game",Game.Root,Owner:Game));
        Dock.Register(new("console","Console","console",new ListBox {ItemsSource=log,Background=PanelBg}));
        Dock.Register(new("packages","Package Manager","cube",PackagePane.Root));
        Dock.Register(new("health","Project health","inspect",Health.Root));
        Dock.Register(new("settings","Project settings","inspect",Builds.Root,Owner:Builds));
        Dock.Register(new("profiler","Profiler","layers",Profiler.Root,Owner:Profiler));
        Dock.Register(new("scripts","C# scripts","script",Scripts.Root,Owner:Scripts));
        Dock.Register(new("preferences","Preferences","inspect",Preferences.Root));
        Dock.Register(new("guide","Studio guide","guide",Guide.Root));
        Activity=new(this);
        Agents=new(this,true);
        Dock.Register(new("activity","Activity","console",Activity.Root,Owner:Activity));
        Dock.Register(new("agents","Agent activity","console",Agents.Root,Owner:Agents));
        s.Activity.StorageIssue+=message=>Note(message,true);
        s.Activity.Changed+=OnActivity;
        notification.PointerPressed+=(_,_)=>s.Try(()=>Dock.Show("activity","console"));
        SelectionContext(Tree.List,"hierarchy");
        SelectionContext(Scene.Area,"scene");
        Workspaces=new(this);
        Dock.Render();
        RegisterCommands();
        RegisterViewActions();
        Actions.Changed+=()=>SizeCommands(ClientSize.Width,true);
        Actions.Reindex();
        Play=IconButton("play","Play or Stop  F5",()=>Invoke("play"),21);
        Pause=IconButton("pause","Pause or resume  F7",()=>Invoke("pause"),18);
        Step=IconButton("step","Step one tick  F6",()=>Invoke("step"),18);
        var playbar=Row(Play,Pause,Step);
        playbar.Spacing=0;
        foreach (var b in new[]{Play,Pause,Step}) {b.Width=46;b.Height=31;}
        var brand=Row(Ui.Icon("orbit",31),Label("Cosmic Studio",17,Fore,true));
        brand.Spacing=10;
        brand.Margin=new(15,0,20,0);
        var left=Across("Auto,Auto,*",brand,menu,leftPins);
        left.ClipToBounds=true;
        var palette=ActionButton(Row(Ui.Icon("search",17),Label("Search commands…       Ctrl K",13,Muted)),
            Palette,"Command palette  Ctrl+K");
        palette.Background=Inset;
        palette.Height=31;
        var layout=ActionButton(Row(Ui.Icon("layers",17),layoutTitle,Ui.Icon("down",13)),Layouts);
        layoutButton=layout;
        Workspaces.Changed+=RefreshLayoutTitle;
        var right=Row(rightPins,palette,layout);
        right.Spacing=16;
        right.HorizontalAlignment=HorizontalAlignment.Right;
        right.Margin=new(0,0,14,0);
        var transport=Surface(playbar,Group,0,6);
        transport.Height=35;
        var top=Surface(Across("*,138,*",left,transport,right),Inset);
        top.BorderBrush=Rule;
        top.BorderThickness=new(0,0,0,1);
        var bottom=Across("Auto,Auto,*,Auto",mode,state,notification,file);
        state.Margin=new(18,0,20,0);
        notification.Margin=new(0,0,12,0);
        bottom.Margin=new(14,0);
        var status=Surface(bottom,Inset);
        status.BorderBrush=Rule;
        status.BorderThickness=new(0,1,0,0);
        RecoverScene=ActionButton("Restore as copy",()=>Invoke("restore"));
        recoveryStrip=Surface(Across("*,Auto,Auto",recoveryCaption,RecoverScene,
            ActionButton("Later",HideRecovery,"File → Restore interrupted scene remains available.")),Group,6);
        recoveryStrip.IsVisible=false;
        Shell=Down("52,Auto,*,32",top,recoveryStrip,Dock.Host,status);
        Content=Shell;
        ConnectWindow(this);
        s.Changed+=Refresh;
        s.Edits.DraftChanged+=Refresh;
        s.Edits.Tools.Changed+=Refresh;
        timer.Tick+=(_,_)=>s.Try(Poll);
        timer.Start();
        Closing+=ClosingWindow;
        SizeChanged+=(_,_)=>
        {
            brand.IsVisible=ClientSize.Width>1440;
            palette.IsVisible=ClientSize.Width>1240;
            SizeCommands(ClientSize.Width);
        };
        Refresh();
    }

    private void RegisterCommands()
    {
        void Add(string id,string group,string title,Action execute,string? key=null,Func<bool>? can=null)
            =>Commands.Add(id,new(id,group,title,execute,key!=null ? KeyGesture.Parse(key) : null,can));
        var s=Session;
        bool Editing()=>s.Ready && !s.State.Playing;
        bool Selected()=>Editing() && s.Selection.Count>0;
        void Async(Func<Task> action)=>_=s.TryAsync(action);
        Add("project.start","File","New or open project…",()=>StartRequest.NewWindow(s.Options,Extensions.Safe),"Ctrl+Shift+O");
        Add("health","File","Inspect project health",()=>{Dock.Show("health");Async(()=>Health.Inspect(false));},can:()=>s.Game!=null);
        Add("open","File","Open Scene…",()=>Async(async ()=>
        {
            if (await Pick(this,"Open scene","*.json") is {} path) await SwitchDocument(path);
        }),"Ctrl+O",Editing);
        Add("new","File","New Scene",()=>Async(()=>SwitchDocument(null)),"Ctrl+Shift+N",Editing);
        Add("save","File","Save Scene",()=>Async(()=>Save(false)),"Ctrl+S",Editing);
        Add("saveAs","File","Save Scene As…",()=>Async(()=>Save(true)),"Ctrl+Shift+S",Editing);
        Add("levels","File","Project levels",()=>Dock.Show("levels","scene"),"Ctrl+L",()=>s.Game!=null);
        Add("prefabs","File","Prefab library",()=>Dock.Show("prefabs","scene"),"Ctrl+P",()=>s.Game!=null);
        Add("restore","File","Restore interrupted scene",RestoreInterrupted,
            can:()=>Editing() && s.Recovery?.Previous!=null);
        Add("close","File","Close Studio",Close);
        Add("undo","Edit","Undo",()=>s.Edit((t,r)=>t.Undo(r)),"Ctrl+Z",()=>Editing() && s.State.CanUndo);
        Add("redo","Edit","Redo",()=>s.Edit((t,r)=>t.Redo(r)),"Ctrl+Y",()=>Editing() && s.State.CanRedo);
        Add("edit.history","Edit","Scene and undo limits…",()=>Async(()=>new HistoryWindow(s).ShowDialog(this)),can:Editing);
        Add("edit.pending","Edit","Review pending input…",()=>Async(ReviewPending),can:()=>s.Edits.AllPending>0);
        Add("duplicate","Edit","Duplicate",()=>s.Branches(s.Tools.Status().Revision,s.Selection.ToArray(),true),"Ctrl+D",Selected);
        Add("delete","Edit","Delete selection",()=>s.Branches(s.Tools.Status().Revision,s.Selection.ToArray(),false),"Delete",Selected);
        BranchCommands();
        Add("visibility","Edit","Toggle visibility in Scene",()=>s.ToggleVisibility(s.Selection.ToArray()),"H",Selected);
        Add("visibleAll","Edit","Show all in Scene",s.RevealAll,"Shift+H",()=>Editing() && s.HasHidden);
        Add("preferences","Edit","Preferences…",()=>Customize(null,panelContext),"Ctrl+OemComma");
        Add("settings","Edit","Project settings",()=>Dock.Show("settings"),can:()=>s.Game!=null);
        Add("importModel","Assets","Import model…",()=>Async(ProjectPane.Import),can:()=>ProjectPane.CanImport);
        Add("importModelOptions","Assets","Import model with options…",()=>Async(ProjectPane.ImportWithOptions),can:()=>ProjectPane.CanImport);
        Add("importAudio","Assets","Manage game audio…",()=>Async(ProjectPane.ImportAudio),
            can:()=>Editing() && s.Game!=null && !Extensions.Safe);
        Add("sounds","Assets","Sound bank…",ProjectPane.SoundPicker,can:()=>s.Project.Sounds!=null);
        Add("audio","Tools","Audio monitor",()=>
        {
            if (audio!=null) {audio.Activate();return;}
            var monitor=new SoundMonitor(s.Project,s.Tools,s.Player.Stream);
            monitor.Closed+=(_,_)=>audio=null;
            monitor.Show(this);
            audio=monitor;
        },can:()=>s.Project.Sounds!=null);
        Add("refresh","Assets","Reimport assets",()=>Async(()=>ProjectPane.Operations.Reload(s.Token)),can:Editing);
        Add("dependencies","Assets","Preview and dependencies",ProjectPane.Details,can:()=>ProjectPane.Current!=null);
        Add("checkSources","Assets","Check source files",()=>Async(ProjectPane.Check),can:()=>s.Game?.EditableLibrary==true);
        Add("verifySources","Assets","Verify source content",()=>Async(ProjectPane.Verify),can:()=>s.Game?.EditableLibrary==true);
        Add("storage","Assets","Manage storage",()=>Dock.Show("storage","scene"));
        Add("materials","Assets","Material graph",()=>Dock.Show("materials"),"Ctrl+Shift+M");
        Add("timeline","Tools","Animation timeline",()=>Dock.Show("timeline","project"),"Ctrl+Shift+T");
        Add("physics","Tools","Physics and contacts",()=>Dock.Show("physics","inspector"),"Ctrl+Shift+P");
        Add("lighting","Tools","Scene lighting and exposure",()=>Dock.Show("lighting","inspector"));
        Add("designer","Tools","UI Designer",()=>Dock.Show("designer"),"Ctrl+Shift+U");
        Add("scripts","Tools","Edit C# scripts",()=>Dock.Show("scripts"),"Ctrl+Alt+S",()=>s.Game!=null);
        Add("scripts.review","Tools","Review script bindings…",()=>Async(ReviewBindings),can:Editing);
        Add("empty","Create","Empty object",()=>s.Edit((t,r)=>t.Create(r,"Object")),"Insert",Editing);
        Add("child","Create","Child object",()=>s.Edit((t,r)=>t.Create(r,"Object",s.Selection[^1].ToString())),can:Selected);
        Add("play","Tools","Play or Stop",TogglePlay,"F5",()=>s.Ready && (!Packages.Busy || s.State.Playing));
        Add("pause","Tools","Pause or resume",s.PauseResume,"F7",()=>s.State.Playing);
        Add("step","Tools","Advance one tick",s.Step,"F6",()=>s.State.Playing);
        Add("debug","Tools","Play debugger",()=>Dock.Show("debugger","project"),"Ctrl+F7");
        Add("profiler","Tools","Profiler",()=>Dock.Show("profiler","console"));
        Add("restart","Tools","Restart Play",()=>Async(s.Debugger.Restart),"Shift+F5",
            ()=>s.State.Playing && !s.Compiling && s.CompileIssue==null);
        Add("palette","Tools","Command palette",Palette,"Ctrl+K");
        Add("extensions","Tools","Local editor permissions…",()=>Async(Extensions.Manage),can:()=>s.Game!=null);
        Add("editorReload","Tools","Reload editor scripts",()=>Async(()=>Extensions.Reload(true)),
            can:()=>!Extensions.Safe && !s.State.Playing && !Extensions.Busy);
        Add("compile","Build","Build C# scripts",()=>Async(s.Compile),"Ctrl+Shift+B",()=>s.Ready && s.Game!=null && !s.Compiling && !Extensions.Safe && !Packages.Busy);
        Add("profiles","Build","Windows build profiles",()=>Dock.Show("settings"),can:()=>s.Game!=null);
        Add("export","Build","Export Windows player",()=>Async(Export),"Ctrl+Shift+E",()=>Editing() && s.Game!=null && !Extensions.Safe);
        foreach (var p in Dock.Panels) Add("show."+p.Id,"Window",p.Title,()=>Dock.Show(p.Id));
        Add("return","Window","Bring all windows back",Dock.BringBack);
        Add("reset","Window","Reset layout",()=>Workspaces.Revert(true));
        RegisterWorkspaceCommands();
        Add("guide","Help","Studio guide",()=>{Dock.Show("guide");Guide.Find();},"F1");
        Add("about","Help","About Cosmic Studio",()=>Async(()=>Ask(this,"Cosmic Studio",
            $"Orbit Dark · Avalonia {typeof(Application).Assembly.GetName().Version}\n{ReleaseProfile.Current.Version}  ·  Windows x64\n{s.Title}\n{s.Options.Scene}","Close")));
    }

    internal void ApplyExtensions(bool inspectorChanged)
    {
        Health.Providers();
        Actions.Reindex();
        if (inspectorChanged)
            foreach (var pane in Dock.Panels)
                if (pane.Owner is InspectorPane inspector) inspector.RefreshProviders();
        if (Dock.Panels.Any(p=>p.Id.StartsWith("extension.",StringComparison.Ordinal) && Dock.Find(p.Id)!=null))
            Dock.Render();
    }

    private void Layouts()
    {
        var items=new ContextMenu();
        void Item(string text,Action action)
        {
            var item=new MenuItem{Header=text};
            item.Click+=(_,_)=>Session.Try(action);
            items.Items.Add(item);
        }
        foreach (var name in Workspaces.NamesAvailable) Item((Workspaces.Active==name ? "✓  " : "    ")+name,()=>Workspaces.Switch(name));
        items.Items.Add(new Separator());
        foreach (var id in new[]{"layout.save","layout.update","layout.rename","layout.revert","layout.undo","layout.lock",
            "layout.export","layout.import","layout.reuse","return","layout.displays","reset"})
        {
            var command=Commands[id];
            var item=new MenuItem{Header=id=="layout.lock" && Dock.Locked ? "Unlock layout" : command.Title,IsEnabled=command.Enabled};
            item.Click+=(_,_)=>Invoke(id);
            items.Items.Add(item);
        }
        items.Open(layoutButton);
    }

    internal void Invoke(string id)=>Session.Try(()=>Execute(new(Commands[id],Origin())));
    internal void Customize(Command? command,string? target)
    {
        Dock.Show("preferences");
        Preferences.Edit(command,target);
    }
    private void TogglePlay()
    {
        Session.PlayStop();
        if (Session.State.Playing)
        {
            Dock.Show("game");
            Game.Area.Focus();
        }
        else Dock.Show("scene");
    }

    internal async Task Save(bool separate)
    {
        if (separate || Session.Document==null)
        {
            if (await Pick(this,"Save a new scene","*.scene.json",true,"World.scene.json") is {} path) await Session.Save(path);
        }
        else await Session.Save();
    }
    private async Task Export()
    {
        var s=Session;
        var game=s.Game!;
        var path=game.NextExport();
        await ExportTo(path,s.Token);
        s.Report("Exported "+path);
    }
    internal Task<ExportedGame> ExportTo(string path,CancellationToken cancel,string? expected=null,string? sources=null,
        GameStreaming? streaming=null,AgentLink? agent=null,string? profile=null,Action<ExportStep>? progress=null)
    {
        var s=Session;
        if (Extensions.Safe) throw new InvalidOperationException("Reopen in normal mode before exporting.");
        var game=s.Game ?? throw new InvalidOperationException("Open a trusted game.");
        if (Builds.Dirty || Scripts.Dirty || Scripts.Busy || Designer.Dirty || Materials.Dirty || Timeline.Dirty || Physics.Dirty || s.Edits.AllPending>0)
            throw new InvalidOperationException("Finish pending edits before exporting.");
        var saved=s.Dirty ? null : s.Document;
        var revision=expected ?? s.Tools.Status().Revision;
        s.Tools.RequireEditing(revision);
        return s.Activity.Run("Export Windows player",
            job=>game.Export(s.Tools,revision,sources,path,job.Token,step=>
            {
                if (step==ExportStep.Publish) agent?.Publishing();
                progress?.Invoke(step);
                job.Export(step);
            },streaming,profile,saved),cancel,actor:agent?.Actor ?? "Studio",target:path,parent:agent?.Parent,
            estimate:256L<<20,exclusive:true,revision:revision,
            summary:result=>$"Verified  ·  {result.Files} files  ·  {result.Bytes/(1024.0*1024):F1} MiB");
    }

    private void OnActivity()
    {
        var current=Session.Activity.Entries().FirstOrDefault();
        if (current==null || current.Issue || Session.State.Playing && Preferences.Values.QuietPlay) return;
        notification.Foreground=Muted;
        notification.Text=current.Title+"    "+current.Stage;
        ToolTip.SetTip(notification,"Open Activity");
    }

    private void Note(string message,bool failed)
    {
        if (failed || !Session.State.Playing || !Preferences.Values.QuietPlay)
        {
            notification.Foreground=failed ? ErrorBrush : Muted;
            notification.Text=message.Split('\n')[0];
            ToolTip.SetTip(notification,message);
        }
        log.Add($"{DateTime.Now:T}    {message}");
        while (log.Count>500) log.RemoveAt(0);
    }
    private void HideRecovery()=>recoveryStrip.IsVisible=false;
    private void RestoreInterrupted()
    {
        async Task Open(DiskScene previous)
        {
            await SwitchDocument(previous.FileName,previous);
            if (Session.Document==null && Session.Dirty) HideRecovery();
        }
        var offers=Session.Recovery!.Offers;
        if (offers.Length==1) _=Session.TryAsync(()=>Open(offers[0].Scene));
        else new Picker<DiskScene>("Choose an interrupted scene",()=>offers.Select(offer=>
        {
            var time=new DateTime(RecoveryStore.Time(offer.Scene),DateTimeKind.Utc).ToLocalTime();
            return new Choice<DiskScene>(offer.Name,$"{time:G}    ·    {offer.Scene.Digest[..12]}",offer.Scene,"scene");
        }),disk=>_=Session.TryAsync(()=>Open(disk))).Show(ActiveWindow());
    }
    private void Poll()
    {
        var s=Session;
        s.Poll();
        if (s.Recovery?.Previous is not {} previous) return;
        RecoverScene.IsEnabled=s.Ready && !s.Writing && !s.State.Playing;
        if (recoveryShown || !RecoverScene.IsEnabled) return;
        recoveryShown=true;
        var stamp=new DateTime(RecoveryStore.Time(previous),DateTimeKind.Utc).ToLocalTime();
        var offers=s.Recovery.Offers;
        RecoverScene.Content=offers.Length>1 ? "Choose a copy…" : "Restore as copy";
        recoveryCaption.Text=offers.Length>1 ? $"{offers.Length} interrupted sessions    ·    Choose a scene to restore as a copy." :
            $"Interrupted session    ·    {offers[0].Name}    ·    {stamp:g}    ·    Restore a copy and keep the original.";
        recoveryCaption.Hint(previous.FileName);
        recoveryStrip.IsVisible=true;
    }

    internal void Refresh()
    {
        var s=Session;
        var playing=s.State.Playing;
        mode.Text=!s.Ready ? "Opening…" : playing ? s.Player.Stream.Running ? "Playing" : "Paused" : "Edit";
        if (playing && s.Debugger.Frozen) mode.Text+="   ·   "+(s.Debugger.Recording ? "Rec" : s.Debugger.Replaying ? "Replay" : "Reference");
        mode.Foreground=playing ? Warn : Fore;
        state.Text=s.Game==null ? s.Title : s.Title+"    /    "+s.SceneTitle;
        state.MaxWidth=Math.Max(130,ClientSize.Width*.29);
        ToolTip.SetTip(state,s.Document?.FileName ?? s.Title);
        file.Text=(s.Edits.AllPending>0 || Scripts.Dirty ? "Drafts pending     " : "")+(s.Writing ? "Saving…" : s.Dirty ? "●  Modified" :
            s.Document==null ? "Scene copy" : "✓  Saved");
        Play.Content=Ui.Icon(playing ? "stop" : "play",20);
        Play.IsEnabled=s.Ready;
        Pause.IsEnabled=Step.IsEnabled=playing;
        Pause.Background=playing && !s.Player.Stream.Running ? Active : Brushes.Transparent;
    }

    private async void ClosingWindow(object? sender,WindowClosingEventArgs e)
    {
        if (closing || Session.Options.Check!=null) return;
        e.Cancel=true;
        if (reviewing) return;
        reviewing=true;
        try
        {
            var s=Session;
            if (s.Writing || s.Compiling || Packages.Busy || s.Activity.Busy || Scripts.Busy || Builds.Busy)
            {Note("Wait for the active operation to finish or cancel it in Activity.",true);return;}
            if (s.State.Playing)
            {
                if (await Ask(this,"Play is running","Stop the current session to close Studio?","Keep playing","Stop and close")!=2) return;
                if (s.State.Playing) s.PlayStop();
                await s.Activation;
            }
            if (Extensions.Drafts.Count>0 && await Ask(this,"Unfinished tool input","Discard the pending tool input?","Keep editing","Discard")!=2) return;
            if (Materials.Dirty && await Ask(this,"Unpublished graph","Discard the material graph changes?","Keep editing","Discard")!=2) return;
            if (Timeline.Dirty && await Ask(this,"Unsaved take","Discard the animation changes?","Keep editing","Discard")!=2) return;
            if (Physics.Dirty && await Ask(this,"Pending physics input","Discard the physics changes?","Keep editing","Discard")!=2) return;
            if (Designer.Dirty && await Ask(this,"Pending UI edits","Discard the UI document and property drafts?","Keep editing","Discard")!=2) return;
            if (Builds.Dirty && await Ask(this,"Unsaved build profile","Discard the pending project settings?","Keep editing","Discard")!=2) return;
            if (!await Scripts.Review()) return;
            long sourceRevision=Scripts.Version;
            var revision=s.Project.State.Revision;
            if (s.Edits.Pending>0 && await Ask(this,"Unfinished fields","Discard the pending field changes?","Keep editing","Discard")!=2) return;
            if (s.Dirty)
            {
                int answer=await Ask(this,"Unsaved scene","Save the current scene before closing?","Cancel","Discard","Save");
                if (answer<2) return;
                if (answer==3) {await Save(false);if (s.Dirty) return;}
            }
            lock (s.Tools.Commands)
            {
                if (!s.Project.State.Playing && revision!=s.Project.State.Revision || Scripts.Version!=sourceRevision)
                {Note("The scene or script changed during review.",true);return;}
                s.Tools.SealSession();
                Scripts.ClearCheckpoint();
                if (s.Recovery!=null) s.Recovery.DiscardOnClose=true;
                closing=true;
            }
            Dispatch.UIThread.Post(Close);
        }
        catch (Exception ex) {Session.Error(ex);}
        finally {reviewing=false;}
    }

    internal static void Capture(Control control,string path,double scale=1)
    {
        TopLevel.GetTopLevel(control)?.UpdateLayout();
        var bounds=control.Bounds.Size;
        if (bounds.Width<1 || bounds.Height<1)
            throw new InvalidOperationException("The selected control has no visible capture area.");
        using var bitmap=new RenderTargetBitmap(PixelSize.FromSize(bounds,scale),new(96*scale,96*scale));
        bitmap.Render(control);
        using var file=new FileStream(path,FileMode.CreateNew);
        bitmap.Save(file,PngBitmapEncoderOptions.Default);
    }

    public void Dispose()
    {
        if (disposed) return;
        disposed=true;
        try
        {
            timer.Stop();
            Session.Activity.Changed-=OnActivity;
            audio?.Close();
            Workspaces.Dispose();
            Extensions.Dispose();
            Dock.Dispose();
        }
        finally {Queue.Dispose();}
    }
}
