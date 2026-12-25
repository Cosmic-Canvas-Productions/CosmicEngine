using System.Security.Cryptography;
using Avalonia.Threading;
using Cosmic.Tools;
using UIThread = Avalonia.Threading.Dispatcher;

namespace Cosmic.Studio;

// Both frontends enter the same production project and command layer. The UI
// never owns a mirror of the scene, an independent undo stack or a play timer.
internal sealed partial class Session : IDisposable
{
    internal Options Options { get; private set; }
    internal Project Project { get; }
    internal SceneTools Tools { get; }
    internal RealTimePlayer Player { get; }
    internal StudioPlay Debugger {get;}
    internal GameWatch? Watch {get; private set;}
    internal GameWorkspace? Game => Options.Workspace;
    internal StudioProfile Profile {get;}
    internal ActivityService Activity {get;}
    internal ExtensionService? Extensions {get;set;}
    internal PendingBuild? PendingCode=>Game?.Staged;
    internal string? ActiveCode=>Game?.Last?.Active;
    internal string? QueuedCode=>PendingCode?.Compiled;
    internal string? CompileIssue=>PendingCode?.Error ?? Game?.Last?.Issue;
    internal string? CompilerOutput=>PendingCode?.Output ?? Game?.Last?.Output;
    internal readonly CancellationTokenSource Stop = new();
    internal CancellationToken Token => Stop.Token;
    internal bool Ready { get; private set; }
    internal string? StartupIssue { get; private set; }
    internal bool Closed { get; private set; }
    internal bool Writing { get; private set; }
    internal bool Compiling {get; private set;}
    internal Task Activation {get; private set;}=Task.CompletedTask;
    internal DiskScene? Document { get; private set; }
    internal Recovery? Recovery { get; }
    internal readonly EditService Edits;
    internal readonly PlacementBook Placements;
    internal readonly List<ulong> Selection = [];
    private ulong[] editSelection=[];
    private ulong selectedRun;
    internal Outline Tree { get; private set; }
    internal SceneState State { get; private set; }
    internal Versions Versions { get; private set; }
    internal IReadOnlyList<AssetInfo> Assets { get; private set; } = [];
    internal IReadOnlyDictionary<ulong,MaterialVariantSet> MaterialVariants {get;private set;} =
        new Dictionary<ulong,MaterialVariantSet>();
    internal string Title => Game?.Name ?? Path.GetFileNameWithoutExtension(Options.Scripts) ?? Path.GetFileName(Options.Scene);
    internal bool Dirty => saved != Versions.SavedState;
    internal event Action? Changed;
    internal event Action? SceneReplaced;
    internal event Action<string,string>? InspectorScopeSaved;
    internal string InspectorScope {get;private set;}="";
    private string ScopeFor(DiskScene? disk)
    {
        // Unsaved documents never share an identity. A path alone is also
        // insufficient when a checkout replaces a scene between sessions.
        if (disk==null) return Guid.NewGuid().ToString("N");
        var path=Path.GetFullPath(disk.FileName).ToUpperInvariant();
        return Convert.ToHexString(SHA256.HashData(System.Text.Encoding.UTF8.GetBytes(
            $"{Game?.Id:N}\n{path}\n{disk.Digest}")));
    }
    internal event Action? Tick;
    internal event Action<string,bool>? Feedback;
    private readonly IDisposable? prefabs;
    private readonly ScriptSource? source;
    internal string[] ScreenControls()=>Options.Safe || Extensions?.Safe==true ? [] : source?.ScreenControls() ?? [];
    internal byte[] InstantiateScreen(string name)
    {
        if (Game==null || !Ready || Project.State.Playing || Compiling || Options.Safe || Extensions?.Safe==true ||
            Game.AcceptedSources!=Game.Capture(Token).Digest || source==null)
            throw new InvalidOperationException("Stop Play and build the current trusted scripts first.");
        return source.InstantiateScreen(name);
    }
    private (ulong Content,ulong LastId) saved;
    private int refreshPending, framePending;
    private Task<ProjectBuild>? starting;
    private readonly Action repaint, refresh;

    internal Session(Options options)
    {
        Options = options;
        Profile=new(options);
        Activity=new(this);
        if (Game!=null) Game.StudioProfileRoot=Profile.Root;
        prefabs = Game?.ReusePrefabs();
        try
        {
            source = options.Reload ? new ScriptSource(options.Scripts!, deferred:Game!=null) : null;
            using var main = File.OpenRead(options.Scene);
            var original=new DiskScene(options.Scene,Convert.ToHexString(SHA256.HashData(main)));
            if (Game!=null) Document=original;
            InspectorScope=ScopeFor(original);
            Project = source?.Open(options.Scene,options.Catalog,options.Library,Game?.Id ?? default,
                Game is {EditableLibrary:true} ? Game.Cache : null, Game?.Animation!=null ? Game.Motion : null,
                Game?.Animation?.MotionMiB ?? 256, Game?.Animation?.Slots ?? 0,
                characterSource:Game is { Animation:not null,EditableLibrary:true })
                ?? new Project(options.Scene, options.Scripts==null ? null :
                    ScriptImage.LoadTrusted(options.Scripts),
                    catalogFile:options.Catalog,libraryFile:options.Library);
            main?.Dispose();
            RestoreHistory();
            Game?.LoadSounds(Project);
            LaunchControls=ControlOverrides.Open(options.Bindings);
            InputControls=LaunchControls;
            var actions = Game!=null ? Project.Actions : InputControls.Resolve(Project.Actions);
            Tools = new SceneTools(Project,Game!=null && !options.AllowProjectCopies ? null : options.Saves,
                null,actions,null,source,InputControls.Resolve)
            {
                ExternalScriptTools=Game==null,LevelEditing=Game!=null,LateAudio=Game!=null && options.AllowAudio,
                LateReplay=true,
                Checkpoints=options.CheckpointSlot is { } slot ? Game!.Checkpoints(slot,options.AllowCheckpointWrites) : null
            };
            Edits=new(this);
            Placements=new(this);
            Tools.PlacedPrefab+=Placements.Added;
            Tools.CaptureCopyMetadata=Placements.CaptureCopy;
            Placements.Replace(Placements.Read(Document).Records);
            Tree=Outline.Load(Project);
            Versions=Tree.Version;
            saved=Versions.SavedState;
            State=Project.State;
            ReadAssets();
            SyncSelection();
            refresh=()=>{if (Volatile.Read(ref refreshPending)!=0) Refresh();};
            repaint=OnFrame;
            Player=new(Project,Tools,e=>UIThread.UIThread.Post(()=>Error(e)),RequestFrame);
            Tools.LiveControls=Player.Stream.Controls;
            Debugger=new(this,source);
            Tools.PlayingContinuously=()=>Player.Stream.Running;
            ConfigureSoundOutput();
            Tools.Invalidated+=Invalidate;
            if (Options.Saves!=null && options.Check==null)
            {
                Recovery=new(Project,Options,Token,Report,Placements);
                Recovery.Start();
            }
            Ready=Game==null;
        }
        catch
        {
            Player?.Dispose();
            Project?.Dispose();
            source?.Dispose();
            prefabs?.Dispose();
            throw;
        }
    }

    internal async Task Start()
    {
        if (Game!=null)
        {
            try
            {
                if (!Options.Safe && Extensions?.Safe!=true)
                {
                    starting=Game.Start(Tools,Token);
                    var result=await starting;
                    if (!result.Succeeded)
                    {
                        StartupIssue=result.Issue ?? "Scripts need repair";
                        Report(StartupIssue+" "+result.Output,true);
                    }
                }
                else Report("Safe mode · project compilation and optional tools disabled");
            }
            catch (Exception e) when (e is IOException or InvalidOperationException or InvalidDataException or System.Text.Json.JsonException)
            {
                StartupIssue=e.Message;
                Report("Project opened for repair · "+e.Message,true);
            }
            if (Closed) return;
            Ready=true;
            if (!Options.Safe && Extensions?.Safe!=true)
            {
                try { Watch=new(this,Game); }
                catch (Exception ex) {Report("Use Build C# manually. "+ex.Message,true);}
            }
            Refresh();
        }
    }

    internal void Report(string message,bool failed=false)=>Report(message,failed,true);
    private void Report(string message,bool failed,bool record)
    {
        if (failed) Console.Error.WriteLine(message);
        void Publish()
        {
            if (Closed) return;
            if (failed && record) Activity.Record("Studio","Attention",message,ActivityState.Failed,combine:true);
            Feedback?.Invoke(message,failed);
        }
        if (UIThread.UIThread.CheckAccess()) Publish();
        else UIThread.UIThread.Post(Publish);
    }
    internal void Error(Exception error) => Report(error.GetBaseException().Message,true,!Activity.ConsumeFailure(error));
    internal void Try(Action action)
    {
        try { action(); } catch (Exception ex) { Error(ex); }
    }
    internal async Task TryAsync(Func<Task> action)
    {
        try { await action(); }
        catch (OperationCanceledException) { Report("Cancelled"); }
        catch (Exception ex) { Error(ex); }
    }

    internal void Invalidate()
    {
        if (Interlocked.Exchange(ref refreshPending,1)==0) UIThread.UIThread.Post(refresh);
    }
    private void RequestFrame()
    {
        if (Interlocked.Exchange(ref framePending,1)==0) UIThread.UIThread.Post(repaint,DispatcherPriority.Render);
    }
    private void OnFrame()
    {
        Interlocked.Exchange(ref framePending,0);
        if (Closed) return;
        var state=Project.State;
        if (State.Revision.Generation!=state.Revision.Generation || State.Playing!=state.Playing ||
            State.LevelId!=state.LevelId || State.Count!=state.Count) Refresh();
        else { State=state; Tick?.Invoke(); }
    }
    private void ReadAssets(bool keepMatching=false)
    {
        var items=new AssetInfo[State.AssetCount];
        var groups=new Dictionary<ulong,MaterialVariantSet>();
        for (uint i=0;i<items.Length;i++)
        {
            var asset=items[i]=Project.AssetAt(i);
            if (asset.Kind!=AssetKind.Mesh) continue;
            var set=Project.MaterialVariants(asset.Id);
            if (set.Group!=0) groups.Add(asset.Id,set);
        }
        MaterialVariants=groups;
        // A Play generation can switch to a different catalogue. Compare
        // entries before retaining the Project browser and its previews.
        // An import advances the asset revision even when every display
        // name and ID stays the same, so that path must always invalidate.
        if (keepMatching && items.Length==Assets.Count && items.SequenceEqual(Assets)) return;
        Assets=items;
    }
    private void SyncSelection(SceneState previous=default)
    {
        if (State.Playing)
        {
            if (!previous.Playing) editSelection=Selection.ToArray();
            bool newRun=selectedRun!=Tools.RunIdentity;
            selectedRun=Tools.RunIdentity;
            if (newRun || previous.Revision.Generation!=State.Revision.Generation)
            {
                Selection.Clear();
                if (!State.InLevel && newRun && editSelection.LastOrDefault()==State.Selection)
                    Selection.AddRange(editSelection);
                else if (State.Selection!=0) Selection.Add(State.Selection);
            }
            Selection.RemoveAll(id=>!Tree.Objects.TryGetValue(id,out _));
            return;
        }
        if (previous.Playing)
        {
            Selection.Clear();
            Selection.AddRange(editSelection);
            editSelection=[];
        }
        if (Selection.Count>0 && Selection[^1]==State.Selection && Selection.All(id=>Tree.Objects.TryGetValue(id,out _))) return;
        Selection.Clear();
        if (State.Selection!=0) Selection.Add(State.Selection);
    }

    internal void Refresh()
    {
        Interlocked.Exchange(ref refreshPending,0);
        if (Closed) return;
        lock (Tools.Commands)
        {
            var previous=State;
            State=Project.State;
            var versions=Outline.Read(Project);
            bool world=previous.Revision.Generation!=State.Revision.Generation;
            if (world || versions.Outline!=Tree.Version.Outline)
            {
                if (world || !Tree.Refresh(Project,versions)) Tree=Outline.Load(Project);
            }
            if (world || Versions.Assets!=versions.Assets) ReadAssets(Versions.Assets==versions.Assets);
            Versions=versions;
            SyncSelection(previous);
            Debugger.Sync(State);
        }
        CheckVisibility(false);
        if (!State.Playing && Game?.Staged is {Succeeded:true} queued && !Compiling)
            Activation=TryAsync(()=>Publish(queued.Session));
        Changed?.Invoke();
        Tree.Consumed();
    }

    // Only the selection command can certify that a new edit revision
    // describes the same pixels. Capture both sides under the command
    // lock. A queued edit before Refresh breaks the match automatically.
    private (Revision Before,Revision After)? selectionChange;
    private void SelectInEditor(ulong id)
    {
        var before=Project.State.Revision;
        Tools.Select(Tools.Status().Revision,id.ToString());
        var after=Project.State.Revision;
        selectionChange=after==(before with {Edit=before.Edit+1}) ? (before,after) : null;
    }
    internal bool OnlySelectionChanged(Revision previous)=>
        selectionChange is {} pair && pair.Before==previous && pair.After==State.Revision && !State.Playing;

    internal void Select(ulong id,bool extend=false)
    {
        lock (Tools.Commands)
        {
            if (Project.State.Playing)
            {
                if (id!=0) _=Project.Find(id);
                if (!extend) Selection.Clear();
                if (id!=0 && !Selection.Remove(id))
                {
                    Selection.Add(id);
                }
                Tick?.Invoke();
                Changed?.Invoke();
                return;
            }
            var next=extend ? new List<ulong>(Selection) : [];
            if (id!=0 && !next.Remove(id)) next.Add(id);
            SelectInEditor(next.LastOrDefault());
            Selection.Clear();
            Selection.AddRange(next);
        }
        Refresh();
    }

    internal void Edit(Func<SceneTools,string,Snapshot> operation)
    {
        lock (Tools.Commands)
        {
            if (!Ready || Project.State.Playing) throw new InvalidOperationException("Return to Edit mode first.");
            operation(Tools,Tools.Status().Revision);
        }
        Refresh();
    }

    internal void Position(ulong id,float x,float y,float z)=>
        Edit((tools,revision)=>tools.Position(revision,id.ToString(),x,y,z));

    internal void PlayStop()
    {
        lock (Tools.Commands)
        {
            if (!Ready || !Activation.IsCompleted) throw new InvalidOperationException("Waiting for project activation.");
            if (Project.State.Playing)
            {
                Player.Pause();
                Tools.Stop(Tools.Status().Revision);
            }
            else
            {
                var state=Tools.Play(Tools.Status().Revision);
                try { Player.Resume(state.Revision); }
                catch { Tools.Stop(Tools.Status().Revision); throw; }
            }
        }
        Refresh();
    }

    internal void PauseResume()
    {
        lock (Tools.Commands)
        {
            if (Player.Stream.Running) Player.Pause();
            else Player.Resume(Tools.Status().Revision);
        }
        Refresh();
    }
    internal async Task Compile()
    {
        if (Options.Safe || Extensions?.Safe==true) throw new InvalidOperationException("Safe mode · compilation disabled.");
        var game=Game ?? throw new InvalidOperationException("Open a trusted game first.");
        if (Compiling || !Ready) throw new InvalidOperationException("A build is in progress.");
        Compiling=true;
        SceneState state;
        string revision;
        ulong run;
        lock (Tools.Commands)
        {
            state=Project.State;
            revision=Tools.Status().Revision;
            run=Tools.RunIdentity;
        }
        var token=Token;
        try
        {
            await Activity.Run("Build game scripts",async job=>
            {
                job.Update("Inspecting source files");
                var index=await Task.Run(()=>game.Capture(job.Token),job.Token);
                job.Update("Compiling C#");
                if (state.Playing)
                {
                    var build=await game.Stage(Tools,run,index.Digest,job.Token);
                    Report(build.Succeeded ? "C# compiled · queued for Stop" : build.Error+" "+build.Output,!build.Succeeded);
                    return build.Succeeded;
                }
                var result=await game.Build(Tools,revision,index.Digest,job.Token);
                Report(result.Succeeded ? "Built C# scripts" : result.Issue+" "+result.Output,!result.Succeeded);
                return result.Succeeded;
            },token,target:game.Scripts,estimate:64L<<20,exclusive:true,revision:revision,
                summary:ok=>ok ? state.Playing ? "Compiled · applies after Stop" : "Build activated" : "Compilation failed · see Console",
                success:ok=>ok);
        }
        finally { Compiling=false; Refresh(); }
    }

    private async Task Publish(ulong generation)
    {
        Compiling=true;
        bool activated=false;
        try
        {
            var result=await Game!.PublishStopped(Tools,generation,Tools.Status().Revision,Token);
            activated=true;
            Report(result.Issue ?? "Latest gameplay build active · "+result.Active?[..12]);
        }
        finally { Compiling=false; if (activated) Refresh(); }
    }
    internal void Step()
    {
        lock (Tools.Commands)
        {
            Player.Pause();
            if (Debugger.Replaying) Tools.Replay(Tools.Status().Revision,1);
            else Tools.Step(Tools.Status().Revision);
        }
        Refresh();
    }
    internal void Poll()
    {
        if (!Ready || Closed || Recovery==null) return;
        lock (Tools.Commands)
        {
            var current=Project.State;
            if (!current.Playing && current.Revision==State.Revision)
                Recovery.Poll(Versions.SavedState,Dirty,current.Revision,Environment.TickCount64);
        }
    }

    public void Dispose()
    {
        if (Closed) return;
        Closed=true;
        Controllers?.Dispose();
        Controllers=null;
        Watch?.Dispose();
        Stop.Cancel();
        Activity.Dispose();
        Tools.Invalidated-=Invalidate;
        Tools.PlacedPrefab-=Placements.Added;
        Tools.PlayingContinuously=null;
        Debugger.Dispose();
        Player.Dispose();
        if (starting!=null && !starting.IsCompleted)
            try { starting.GetAwaiter().GetResult(); } catch (Exception e) { Console.Error.WriteLine(e.Message); }
        Recovery?.Dispose();
        Project.Dispose();
        source?.Dispose();
        prefabs?.Dispose();
        Stop.Dispose();
    }
}
