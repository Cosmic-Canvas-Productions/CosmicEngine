using Cosmic.Tools;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Numerics;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Threading;
using Microsoft.Win32;

namespace Cosmic.Studio;

internal sealed record ResourceRow(ulong Id, string Label, string Detail, string Action, string Glyph, string Color, string Tip);

public partial class Shell : UserControl, IDisposable
{
    private static readonly CultureInfo Inv = CultureInfo.InvariantCulture;
    private static string Number(ulong id) => id.ToString(Inv);
    private readonly Options options;
    private readonly Project project;
    private readonly SceneTools tools;
    private readonly RealTimePlayer player;
    private readonly RenderWorker renderer;
    private readonly DispatcherTimer timer;
    private readonly Action deliverFrame;
    private int frameQueued;
    private readonly CancellationTokenSource stop = new();
    private Outline index=null!;
    private NodeMap objects => index.Objects;
    private Hierarchy hierarchy=null!;
    private NameSearch? pendingSearch;
    internal Task Filtered { get; private set; }=Task.CompletedTask;
    private (ulong Content,ulong LastId) saved;
    private SceneObject? inspected;
    private ulong assetVersion;
    private IReadOnlyList<ScriptType>? scriptTypes;
    private readonly List<AssetInfo> assets = [];
    private readonly Dictionary<ulong,string> scripts = [];
    private readonly NoticeList notices = [];
    private readonly List<Notice> incoming = new(257);
    private HashSet<ulong> collapsed = new(ObjectIdComparer.Instance);
    private readonly string title;
    private SceneState state;
    private Snapshot stamp = null!;
    private ulong selected;
    private readonly DiagnosticEntry[] logPage = new DiagnosticEntry[Project.MaxDiagnosticPage];
    private ulong cursor;
    private int tab;
    private bool switching, reloadPending;
    private volatile bool closed,automatic;
    private static readonly TimeSpan Housekeeping=TimeSpan.FromMilliseconds(125);
    private static readonly TimeSpan RetryUpdate=TimeSpan.FromMilliseconds(4);
    private long refreshed;
    private ulong messageCount;
    private bool registeredCopy;
    internal bool Unsaved { get; private set; }
    internal void Disconnected() => SessionLabel.Text="MCP disconnected    /    Windows x64    /    Vulkan";
    internal void CancelInput() { player.Stream.Cancel(); CancelGesture(); }

    // WPF pumps messages in both dialogs. An agent can edit the scene even
    // while the owner window is disabled. Compare the actual document, then
    // block further remote commits before giving WPF permission to close.
    internal async Task<bool> ConfirmClose(Func<MessageBoxResult> ask)
    {
        if (reloadPending || filePending || PhysicsPanelOpen || CheckpointPanelOpen || PrefabPanelOpen || WarnDraft()) return false;
        (ulong Content,ulong LastId) expected;
        lock (tools.Commands)
        {
            expected=Outline.Read(project).SavedState;
            if (expected==saved) return FinishClose();
        }
        var choice=ask();
        if (choice is not (MessageBoxResult.Yes or MessageBoxResult.No)) return false;
        lock (tools.Commands)
        {
            if (Outline.Read(project).SavedState!=expected) return ChangedWhileClosing();
            if (choice==MessageBoxResult.No) return FinishClose();
            RefreshScene(false);
            if (state.Playing) End();
        }
        try
        {
            filePending=true;
            ButtonStates();
            if (!await SaveCurrent(state.Revision,false,null)) return false;
        }
        catch (Exception error) { Error(error); return false; }
        finally { FinishFile(); }
        lock (tools.Commands)
            return Outline.Read(project).SavedState==saved ? FinishClose() : ChangedWhileClosing();

        bool FinishClose()
        {
            automatic=false;
            timer.Stop();
            player.Pause();
            tools.SealSession();
            if (recovery!=null) recovery.DiscardOnClose=true;
            return true;
        }
        bool ChangedWhileClosing()
        {
            RefreshScene(false);
            Note("Scene changed","Another edit arrived. Review it before closing.",true);
            return false;
        }
    }
    internal event Action? Presented;
    internal event Action<Exception>? Failed;
    internal string ReadyMessage => Feedback.Text;

    internal const uint ViewWidth=1280,ViewHeight=720;
    internal bool Preparing { get; private set; }

    internal Shell(Options options, Project project, SceneTools tools, bool periodicUpdates=true,bool prepareProject=false)
    {
        this.options = options;
        this.project = project;
        this.tools = tools;
        InitializeComponent();
        title = options.Workspace?.Name ?? Path.GetFileNameWithoutExtension(options.Scripts) ?? Path.GetFileNameWithoutExtension(options.Scene);
        TitleText.Text = title;
        TitleText.ToolTip = options.Scene;
        SessionLabel.Text = (options.Stdio ? "MCP connected" : "Local session") + "    /    Windows x64    /    Vulkan";
        Journal.ItemsSource = notices;
        deliverFrame = DeliverFrame;
        player = new(project,tools,error => Dispatcher.InvokeAsync(() => Error(error)),QueueFrame);
        if (project.Sounds!=null)
        {
            SoundButton.Visibility=SoundMenu.Visibility=Visibility.Visible;
            SoundButton.Click+=(_,_)=>OpenSounds();
            SoundMenu.Click+=(_,_)=>OpenSounds();
            player.Stream.AllowOutput=periodicUpdates && options.Check==null && !options.Stdio;
            if (player.Stream.AllowOutput) player.Stream.EnableOutput(true);
        }
        renderer = new(options,project,Dispatcher,Present,ViewError,prepareProject);
        timer = new(DispatcherPriority.Background,Dispatcher) { Interval=Housekeeping };
        timer.Tick+=TickUI;
        Wire();
        if (project.State is { Selection:0, Count:>0, Playing:false } initial)
            project.Select(initial.Revision,project.At(0).Id);
        if (prepareProject)
        {
            Preparing=true;
            IsEnabled=false;
            Opening.Visibility=Visibility.Visible;
            OpeningProgress.IsIndeterminate=true;
            OpeningName.Text=title;
            Feedback.Text="Checking project scripts and preparing the viewport…";
        }
        else StartSession(periodicUpdates,null);
    }

    internal void ProjectReady(string? warning)
    {
        if (!Preparing || closed) throw new InvalidOperationException("Unexpected project activation");
        StartSession(true,warning);
        Preparing=false;
        OpeningProgress.IsIndeterminate=false;
        Opening.Visibility=Visibility.Collapsed;
        IsEnabled=true;
    }

    private void StartSession(bool periodicUpdates,string? warning)
    {
        RefreshScene(true);
        Note("Scene opened",Path.GetFileName(options.Scene) + "   ·   " + state.Count + " objects");
        if (options.Workspace?.Last is { } initialBuild) ReportBuild(initialBuild);
        else ReportMigration(project.LastScriptMigration);
        if (warning!=null) Note("Scripts",warning,true);
        if (periodicUpdates)
        {
            automatic=true;
            tools.Invalidated+=RequestView;
            timer.Start();
            RequestView();
        }
    }

    private void Wire()
    {
        if (options.Workspace!=null)
        {
            PrefabButton.Visibility=PrefabMenu.Visibility=Visibility.Visible;
            PrefabButton.Click+=(_,_)=>OpenPrefabs();
            PrefabMenu.Click+=(_,_)=>OpenPrefabs();
            if (options.Workspace.EditableLibrary)
            {
                ModelMenu.Visibility=Visibility.Visible;
                ModelMenu.Click+=(_,_)=>OpenPrefabs(models:true);
                ModelButton.Click+=(_,_)=>OpenPrefabs(models:true);
            }
            Checkpoints.Visibility=Visibility.Visible;
            Checkpoints.Click+=(_,_)=>OpenCheckpoints();
        }
        tools.PlayingContinuously=()=>player.Stream.Running;
        tools.StudioLevel=AgentLevel;
        LevelButton.Click+=async (_,_)=>await RequestLevel();
        Play.Click += (_,_) => Begin();
        Pause.Click += (_,_) => PausePlay();
        Stop.Click += (_,_) => End();
        Step.Click += (_,_) => Single();
        TrackInspector();
        Documents();
        Authoring();
        Add.Click += (_,_) => Create(false);
        Child.Click += (_,_) => Create(true);
        Delete.Click += (_,_) => Remove();
        Duplicate.Click += (_,_) => Change(() => tools.Duplicate(stamp.Revision,Number(selected)),"Duplicated subtree");
        Undo.Click += (_,_) => Change(() => tools.Undo(stamp.Revision),"Undid edit");
        Redo.Click += (_,_) => Change(() => tools.Redo(stamp.Revision),"Redid edit");
        Reload.Click += async (_,_) => await ReloadProject(true);
        RefreshAssets.Click += async (_,_) => await ReloadProject(false);
        AssetTab.Click += (_,_) => SetTab(0);
        ScriptTab.Click += (_,_) => SetTab(1);
        ConsoleTab.Click += (_,_) => SetTab(2);
        TimingButton.Click += (_,_) => OpenTiming();
        ProbeButton.Click += (_,_) => OpenProbe();
        ProbeMenu.Click += (_,_) => OpenProbe();
        TimingMenu.Click += (_,_) => OpenTiming();
        ProgressMenu.Click += (_,_) => OpenGameProgress();
        Browser.MouseDoubleClick += (_,_) => UseResource();
        Browser.KeyDown += (_,e) => { if (e.Key == Key.Enter) UseResource(); };
        Journal.MouseDoubleClick += (_,_) => FollowLog();
        Journal.KeyDown += (_,e) => { if (e.Key==Key.Enter) FollowLog(); };
        Search.TextChanged += (_,_) => { if (!switching) RebuildTree(); };
        Search.PreviewKeyDown+=SearchKey;
        SceneTree.SelectionChanged += (_,_) =>
        {
            if (!switching && SceneTree.SelectedItem is TreeRow row && row.Id!=selected) SelectObject(row.Id);
        };
        SceneTree.PreviewMouseLeftButtonDown += (_,e) =>
        {
            if (e.OriginalSource is HierarchyCell { DataContext:TreeRow row } cell && row.Arrow.Length!=0 &&
                cell.Disclosure(e.GetPosition(cell)))
            {
                if (!collapsed.Add(row.Id)) collapsed.Remove(row.Id);
                RebuildTree();
                e.Handled = true;
            }
        };
        SceneTree.MouseDoubleClick += (_,e) =>
        {
            if (e.OriginalSource is HierarchyCell cell && !cell.Disclosure(e.GetPosition(cell))) FrameSelected();
        };
        WireView();
        PreviewKeyDown += OnKeyDown;
        PreviewKeyUp += OnKeyUp;
    }

    private void RequestView()
    {
        if (automatic) QueueFrame();
    }

    // The clock, camera and scene commands share one wake-up. The UI
    // cannot queue an unbounded stream of work when a modal window,
    // a slow display or a background operation delays it.
    private void QueueFrame()
    {
        if (!closed && Interlocked.Exchange(ref frameQueued,1)==0)
            Dispatcher.InvokeAsync(deliverFrame,DispatcherPriority.Background);
    }

    private void DeliverFrame()
    {
        Volatile.Write(ref frameQueued,0);
        TickUI(null,EventArgs.Empty);
    }

    private void TickUI(object? sender, EventArgs e)
    {
        if (closed || (sender!=null && player.Stream.Running)) return;
        try
        {
            if (!Monitor.TryEnter(tools.Commands))
            {
                // A worker can still own an outer lock when a coalesced
                // wake arrives. Retry once it releases, without blocking
                // input or submitting a job with the previous state.
                if (automatic && !player.Stream.Running && timer.Interval!=RetryUpdate)
                    timer.Interval=RetryUpdate;
                return;
            }
            try
            {
                if (automatic && timer.Interval!=Housekeeping) timer.Interval=Housekeeping;
                if (project.State != state) RefreshScene(false);
                if (sender!=null || Stopwatch.GetElapsedTime(refreshed)>=Housekeeping)
                {
                    ReadLogs();
                    UpdateTiming();
                    if (gameProgressWindow?.WindowState!=WindowState.Minimized) gameProgressForm?.Collect();
                    if (soundWindow?.WindowState!=WindowState.Minimized) monitor?.Collect();
                    if (state.Playing) ReadLive();
                    recovery?.Poll(active,Unsaved,state.Revision,Environment.TickCount64);
                    ButtonStates();
                    refreshed = Stopwatch.GetTimestamp();
                }
            }
            finally { Monitor.Exit(tools.Commands); }
            timingForm?.Display();
            gameProgressForm?.Display();
            monitor?.Display();
            ScheduleView();
        }
        catch (Exception error) { Error(error); }
    }

    internal Outline CurrentOutline=>index;
    internal void RefreshScene(bool force,Outline? prepared=null)
    {
        lock (tools.Commands)
        {
            var next = project.State;
            bool changed = force || next.Revision.Edit!=state.Revision.Edit || next.Playing!=state.Playing ||
                next.Revision.Generation!=state.Revision.Generation;
            // An incoming document can have the same object IDs and
            // outline counter as a different play generation.
            bool levelChanged=(state.InLevel || next.InLevel) &&
                next.Revision.Generation!=state.Revision.Generation;
            var oldSelection = selected;
            int oldRow=SceneTree.SelectedIndex;
            bool rebuildTree = false, reconcileTree = false, refreshMetadata = false, rebuildResources = false;
            if (changed)
            {
                // The picker shares the live outline. Detach before a range
                // edit changes ranks or reuses slots in its backing arrays.
                prefabForm?.InvalidateScene();
                if (gesture!=null && next.Revision!=preview.Expected) CancelGesture();
                var version = Outline.Read(project);
                active=version.SavedState;
                // An explicitly migrated file differs from its disk copy at
                // the first frame. Keep the saved marker outside the history.
                if (force) saved = project.LastScriptMigration.Fields==0
                    ? version.SavedState : (ulong.MaxValue,ulong.MaxValue);
                Unsaved = version.SavedState!=saved;
                if (force || levelChanged || version.Outline!=index.Version.Outline && !index.Refresh(project,version))
                {
                    pendingSearch?.Cancel();
                    switching=true;
                    try { SceneTree.SelectedIndex=-1; }
                    finally { switching=false; }
                    if (levelChanged) prepared=SwitchHierarchy(next,version,prepared,force);
                    bool incremental=!force && !levelChanged;
                    bool ready=incremental && pendingSearch==null && Search.Text.Length==0 &&
                        hierarchy.Prepare(checked((int)next.Count));
                    bool sameSlots=incremental && index.Objects.Count==next.Count;
                    bool range=incremental && index.RefreshRange(project,version);
                    refreshMetadata=incremental && !range && index.RefreshPatch(project,version);
                    if (!range && !refreshMetadata)
                    {
                        index=prepared ?? Outline.Load(project);
                        if (prepared!=null) index.Adopt(version);
                        parentChoices=null;
                    }
                    else
                    {
                        reconcileTree=ready;
                        if (!sameSlots || refreshMetadata) parentChoices=null;
                    }
                    rebuildTree=!reconcileTree;
                    collapsed.RemoveWhere(id=>!index.HasChildren(id));
                }
                else if (index.Version==version && !index.Modified.IsEmpty)
                {
                    // This delta can only affect labels and icons. A text
                    // filter can gain or lose matches after a rename.
                    switching=true;
                    try
                    {
                        rebuildTree=Search.Text.Length!=0;
                        foreach (int slot in index.Modified)
                        {
                            if (!rebuildTree) hierarchy.Items.Update(hierarchy.Find(index.At(slot).Id));
                            parentChoices?.Update(slot+1);
                        }
                        index.Consumed();
                    }
                    finally { switching=false; }
                }
                if (force || !ReferenceEquals(scriptTypes,project.ScriptTypes))
                {
                    scripts.Clear();
                    scriptTypes=project.ScriptTypes;
                    poolSizes=null;
                    foreach (var script in scriptTypes)
                    {
                        scripts.Add(script.Id,script.Name);
                        if (script.PoolSize>0)
                            (poolSizes??=new(ObjectIdComparer.Instance)).Add(script.Id,script.PoolSize);
                    }
                    rebuildResources=true;
                }
                if (force || version.Assets!=assetVersion)
                {
                    assets.Clear();
                    for (uint i=0; i<next.AssetCount; ++i) assets.Add(project.AssetAt(i));
                    assetVersion=version.Assets;
                    rebuildResources=true;
                }
                selected = next.Selection;
                if (next.Playing != state.Playing)
                {
                    if (next.Playing) { previousGame = game; SetMode(true); }
                    else SetMode(previousGame);
                }
            }
            if (state.Revision!=next.Revision) SignalView();
            state = next;
            SyncProbe();
            if (changed)
            {
                stamp = tools.Status();
                if (selected!=oldSelection || (reconcileTree || rebuildTree) && oldRow>=0)
                    rebuildTree|=RevealAncestors();
                if (rebuildTree) RebuildTree();
                else if (reconcileTree)
                {
                    switching=true;
                    try
                    {
                        hierarchy.Reconcile(refreshMetadata);
                        ObjectCount.Text=Number((ulong)objects.Count);
                        SceneTree.SelectedIndex=hierarchy.Find(selected);
                    }
                    finally { switching=false; }
                }
                else ReflectSelection();
                if (force || selected!=oldSelection || oldRow!=SceneTree.SelectedIndex) SceneTree.RevealSelection();
                if (rebuildResources) SetTab(tab);
                BuildInspector();
                if (oldSelection != selected && !InspectorPending) PropertiesScroll.ScrollToTop();
                ButtonStates();
            }
            if (!changed && state.Playing && player.Stream.Running &&
                Stopwatch.GetElapsedTime(refreshed).TotalMilliseconds<125) return;
            var dropped=state.Playing ? player.Stream.DroppedFor(state.Revision) : 0;
            var localTick=state.Revision.Tick;
            Tick.Text = state.Playing ? (state.LevelId.HasValue || state.RestoredTick.HasValue ?
                "Game "+state.GameTick.ToString("N0",Inv)+(state.LevelId.HasValue ? "  ·  Local " : "  ·  Session ")+
                localTick.ToString("N0",Inv) :
                "Tick "+localTick.ToString("N0",Inv))+"  /  120 Hz"+
                (dropped==0 ? "" : $"  ·  {dropped} dropped") : "Edit";
        }
    }

    private bool RevealAncestors()
    {
        if (collapsed.Count==0 || selected==0 || Search.Text.Length!=0) return false;
        bool opened=false;
        for (ulong id=selected;objects.TryGetValue(id,out var node) && node.Parent!=0;id=node.Parent)
            opened|=collapsed.Remove(node.Parent);
        return opened;
    }

    private void ReflectSelection()
    {
        switching=true;
        try
        {
            SceneTree.SelectedIndex=hierarchy.Find(selected);
        }
        finally { switching=false; }
    }

    private void ButtonStates()
    {
        bool edit = !state.Playing, running = player.Stream.Running;
        SyncProbe();
        Undo.IsEnabled = state.CanUndo;
        Redo.IsEnabled = state.CanRedo;
        PlayLabel.Text = edit ? "Play" : running ? "Playing" : "Resume";
        Play.IsEnabled = !running && !reloadPending && !filePending;
        Checkpoints.IsEnabled=CanCheckpoint(state) && !Preparing && !reloadPending && !filePending && !CheckpointPanelOpen;
        LevelButton.Visibility=edit ? Visibility.Collapsed : Visibility.Visible;
        Save.Visibility=Reload.Visibility=edit ? Visibility.Visible : Visibility.Collapsed;
        LevelButton.IsEnabled=!edit && !Preparing && !reloadPending && !CheckpointPanelOpen &&
            (!filePending || levelCancellation is { IsCancellationRequested:false });
        LevelLabel.Text=levelCancellation!=null ? "Cancel load" : "Load level…";
        Pause.IsEnabled = running;
        Step.IsEnabled = !edit && !running;
        Stop.IsEnabled = !edit;
        Add.IsEnabled=edit;
        Save.IsEnabled=FilePicker.IsEnabled=edit && !filePending && !reloadPending;
        SaveLabel.Text=currentFile==null ? "Save as…" : "Save";
        RestoreScene.IsEnabled=AvailableRecovery!=null;
        MoveTool.IsEnabled = TurnTool.IsEnabled = PointerTool.IsEnabled = edit;
        ScaleTool.IsEnabled=edit && inspected?.Body==null;
        ColliderTool.IsEnabled=edit;
        if (edit && tool==Tool.Scale && !ScaleTool.IsEnabled) Choose(Tool.Select);
        Reload.IsEnabled = options.Reload && edit && !reloadPending && !filePending;
        NewBehaviour.IsEnabled=AddCode.IsEnabled=EditCode.IsEnabled=CodeMenu.IsEnabled=BuildMenu.IsEnabled=Reload.IsEnabled;
        RefreshAssets.IsEnabled = edit && !reloadPending && !filePending;
        PhysicsMenu.IsEnabled=FilePicker.IsEnabled && !Preparing;
        PrefabMenu.IsEnabled=PrefabButton.IsEnabled=PhysicsMenu.IsEnabled && !PrefabPanelOpen;
        ModelMenu.IsEnabled=ModelButton.IsEnabled=PrefabMenu.IsEnabled && options.Workspace?.EditableLibrary==true;
        ExportMenu.IsEnabled=edit && !filePending && !reloadPending && !Exporting;
        LevelsMenu.IsEnabled=ExportMenu.IsEnabled && !Preparing && options.Workspace!=null &&
            !PrefabPanelOpen && !ModelPanelOpen && !CheckpointPanelOpen && !PhysicsPanelOpen;
        bool copy=state.EditLevelId.HasValue && currentFile!=null && options.Workspace!=null &&
            (state.EditLevelId!=0 || string.Equals(options.Scene,currentFile.FileName,StringComparison.OrdinalIgnoreCase));
        if (registeredCopy!=copy)
        {
            registeredCopy=copy;
            SaveSceneAs.Header=copy ? "Save _a copy…" : "Save _as…";
        }
        Duplicate.IsEnabled = Delete.IsEnabled = Child.IsEnabled = edit && selected!=0;
        Properties.IsEnabled=!filePending;
        var text=Unsaved || InspectorPending ? (captionWithStar??=caption+"  *") : caption;
        if (state.InLevel) text=levelTitle ?? text;
        if (text!=TitleText.Text)
        {
            TitleText.Text=text;
            if (Window.GetWindow(this) is { } window) window.Title="Cosmic Studio   |   "+text;
        }
        Hints.Text = (state.Playing && game,running,title) switch
        {
            (false,_,_) => "Click  select     Right drag  orbit     Middle drag  pan     Wheel  zoom     F  focus",
            (_,false,_) => "Paused    •    F5  resume    •    F6  step    •    Esc  stop",
            (_,_,"Relay") => "WASD  roll     Space  brake     R  reset     Esc  stop",
            _ => "Click view for game input    •    F7  pause    •    Esc  stop"
        };
    }

    private void RebuildTree()
    {
        pendingSearch?.Cancel();
        pendingSearch=null;
        Filtered=Task.CompletedTask;
        string query=Search.Text.Trim();
        FindHint.Visibility=Search.Text.Length==0 ? Visibility.Visible : Visibility.Collapsed;
        if (objects.Count>=8192 && query.Length!=0 && !Hierarchy.IsExact(query,out _))
        {
            // A structural edit invalidates all old rank and slot numbers.
            // Text edits alone can keep the last valid view during typing.
            if (hierarchy==null || !hierarchy.Uses(index)) ShowTree("");
            ObjectCount.Text="Searching…";
            var search=pendingSearch=new NameSearch(index,query);
            Filtered=FilterTree(search);
            return;
        }
        ShowTree(query);
    }

    private async Task FilterTree(NameSearch search)
    {
        VisibleRanks? results=null;
        Exception? failure=null;
        var ui=Dispatcher;
        try { results=await Task.Run(search.Run).ConfigureAwait(false); }
        catch (Exception error) { failure=error; }
        if (results==null && failure==null) return;
        // Input takes priority over results which may already be obsolete.
        try
        {
            await ui.InvokeAsync(()=>
            {
                if (closed || search!=pendingSearch) return;
                pendingSearch=null;
                if (failure==null)
                {
                    try { ShowTree(search.Query,results); return; }
                    catch (Exception error) { failure=error; }
                }
                ObjectCount.Text="Search failed";
                Error(failure);
            },DispatcherPriority.Background).Task.ConfigureAwait(false);
        }
        catch (OperationCanceledException) when (ui.HasShutdownStarted) { }
    }

    private void ShowTree(string query,VisibleRanks? results=null)
    {
        bool previousMatch=SceneTree.SelectedIndex>=0;
        switching=true;
        try
        {
            // WPF can search the whole replacement list for the old
            // selected value. Clear it while events are suppressed, then
            // look up the persistent ID by rank in the new view.
            SceneTree.SelectedIndex=-1;
            hierarchy=new(index,collapsed,query,hierarchy?.Items,results);
            ObjectCount.Text=query.Length==0 ? Number((ulong)objects.Count) : $"{hierarchy.Items.Count}/{objects.Count}";
            if (SceneTree.ItemsSource==null) SceneTree.ItemsSource=hierarchy.Items;
            SceneTree.SelectedIndex=hierarchy.Find(selected);
            if (!previousMatch) SceneTree.RevealSelection();
        }
        finally { switching=false; }
    }

    private void SelectObject(ulong id)
    {
        if (state.Playing)
        {
            selected=id;
            lock (tools.Commands)
            {
                if (project.State.Playing)
                {
                    if (RevealAncestors()) RebuildTree();
                    ReflectSelection();
                    SyncProbe();
                    SceneTree.RevealSelection();
                    BuildInspector();
                }
                else RefreshScene(false);
            }
            return;
        }
        Act(() =>
        {
            lock (tools.Commands)
            {
                tools.Select(stamp.Revision,Number(id));
                RefreshScene(false);
            }
        });
    }

    private void Create(bool child) =>
        Change(() => tools.Create(stamp.Revision,"New object",child ? Number(selected) : "0"),"Created object");
    private void Remove() =>
        Change(() => tools.Delete(stamp.Revision,Number(selected)),"Deleted subtree   ·   Ctrl+Z to undo");

    private void Act(Action action)
    {
        try { action(); }
        catch (Exception error)
        {
            Error(error);
            if (!closed && project.State!=state) RefreshScene(false);
        }
    }

    private void Change(Func<Snapshot> apply, string text)
    {
        if (state.Playing) return;
        Act(() =>
        {
            apply();
            RefreshScene(false);
            Note("Edit",text);
        });
    }

    private void Begin() => Act(() =>
    {
        var next = state.Playing ? tools.Status() : tools.Play(stamp.Revision);
        RefreshScene(false);
        SetMode(true);
        Viewport.Focus();
        player.Resume(next.Revision);
        ButtonStates();
        if (player.Stream.OutputError is { } problem) Note("Audio","Continuing offline. "+problem,true);
        else Note("Play","Running the game at 120 Hz");
    });
    private void PausePlay() => Act(() =>
    {
        player.Pause();
        RefreshScene(false);
        ButtonStates();
        SignalView();
        RequestView();
        Note("Pause",$"Paused at tick {state.Revision.Tick}    ·    F6 to step");
    });
    private void Single() => Act(() =>
    {
        player.Pause();
        tools.Step(tools.Status().Revision);
        RefreshScene(false);
        lock (tools.Commands) ReadLive();
    });
    private void End() => Act(() =>
    {
        levelCancellation?.Cancel();
        player.Pause();
        tools.Stop(tools.Status().Revision);
        RefreshScene(false);
        ReadLogs();
        Note("Edit","Play stopped. Authored transforms restored.");
    });

    private async Task ReloadProject(bool code)
    {
        if (reloadPending || filePending || state.Playing) return;
        if (code && options.Workspace!=null)
        {
            try { await BuildCode(stop.Token); }
            catch (Exception error) { if (!closed) Error(error); }
            return;
        }
        reloadPending=true;
        ButtonStates();
        try
        {
            var revision = stamp.Revision;
            if (code)
            {
                var info = await tools.ScriptStatus(stop.Token);
                if (info.Issue!=null) throw new InvalidOperationException(info.Issue);
                var result = await tools.ReloadScripts(revision,info.OnDisk!,stop.Token);
                Note("Scripts",result.Changed ? "Loaded updated game assembly" : "The loaded C# build is current");
                ReportMigration(result.Migration);
            }
            else
            {
                await tools.ReloadAssets(revision,stop.Token);
                Note("Assets","Reloaded the asset catalog");
            }
            RefreshScene(false);
        }
        catch (Exception error) { if (!closed) Error(error); }
        finally { reloadPending=false; if (!closed) ButtonStates(); }
    }

    private void Note(string source,string text,bool failure=false)
    {
        if (closed) return;
        Feedback.Text = text.ReplaceLineEndings(" ");
        Feedback.ToolTip = text;
        Dot.Fill = failure ? Brushes.Coral : (Brush)FindResource("Mint");
        notices.Append(new Notice(source,text,failure ? "#FF9385" : "#79DBBF"));
        ShowLatest(1);
        if (failure) SetTab(2);
    }
    private void FollowLog()
    {
        if (Journal.SelectedItem is Notice { ObjectId:>0 } line && objects.ContainsKey(line.ObjectId))
            SelectObject(line.ObjectId);
    }

    private void ShowLatest(int count)
    {
        messageCount+=(ulong)count;
        if (tab==2) { Journal.ScrollIntoView(notices[^1]); ItemCount.Text=Number(messageCount); }
    }
    private void Error(Exception error)
    {
        if (closed) return;
        Console.Error.WriteLine(error);
        Note("Error",error.Message,true);
        Failed?.Invoke(error);
    }

    private void ReadLogs()
    {
        for (int i=0; i<8; ++i)
        {
            var page = project.ReadDiagnostics(cursor,logPage);
            cursor=page.Next;
            if (page.Missed!=0) incoming.Add(new("History",page.Missed+" earlier log messages expired","#F5CF81"));
            foreach (ref readonly var line in logPage.AsSpan(0,(int)page.Count))
            {
                var location=line.ObjectId==0 ? line.Category : $"#{line.ObjectId}  {scripts.GetValueOrDefault(line.Script) ?? Number(line.Script)}";
                string color=line.Failed || line.Level==LogLevel.Error ? "#FF9385" :
                    line.Level==LogLevel.Warning ? "#F5CF81" : "#ACBEDB";
                incoming.Add(new($"{line.Tick}  {line.Level}",
                    $"{location}  {line.Phase}   {line.Message.ReplaceLineEndings(" ")}{(line.Truncated ? "…" : "")}",color,line.ObjectId));
            }
            if (!page.More) break;
        }
        if (incoming.Count==0) return;
        notices.Append(incoming);
        ShowLatest(incoming.Count);
        incoming.Clear();
    }

    public void Dispose()
    {
        if (closed) return;
        closed=true;
        automatic=false;
        tools.Invalidated-=RequestView;
        tools.StudioLevel=null;
        tools.PlayingContinuously=null;
        pendingSearch?.Cancel();
        pendingSearch=null;
        timer.Stop();
        stop.Cancel();
        probeWindow?.Close();
        timingWindow?.Close();
        gameProgressWindow?.Close();
        soundWindow?.Close();
        FinishExport();
        creating?.Dispose();
        checkpointJob.Finish();
        prefabJob.Finish();
        player.Dispose();
        recovery?.Dispose();
        renderer.Dispose();
        stop.Dispose();
    }
}
