using Cosmic.Tools;
using ModelContextProtocol;
using ModelContextProtocol.Protocol;
using ModelContextProtocol.Server;
using System.ComponentModel;
using System.Reflection;
using System.Text.Json;

namespace Cosmic.Studio;

internal sealed record OrbitStatus(Snapshot State,string View,bool Game,bool Running,bool Displayed,string? Run,
    string DroppedTicks,bool Modified,bool FilePending,string? InspectorTarget,int PendingSections,string[] Panels,
    int Width,int Height,AgentCamera? Camera,bool Failed,bool Visible,StudioRuntime Runtime,
    bool PhysicsPanelOpen,bool PhysicsPending,bool CheckpointPanelOpen,bool PrefabPanelOpen,bool PrefabBusy,
    bool ModelPanelOpen,bool ModelBusy,bool ModelReviewOpen);
internal sealed record GameplayStatus(Snapshot State,string? Active,string? Pending,string? PendingSources,
    string? Error,bool Building,bool Watching,bool Ready,string Next,string Clock,string? RecordedTicks,
    string? World,string? Result,bool Frozen);
internal sealed partial class OrbitAgent(StudioWindow host)
{
    private Session Session=>host.Session;
    private AgentLink Link=>host.Link ?? throw new McpException("MCP is disconnected.");
    private readonly string prefix=Guid.NewGuid().ToString("N");
    internal IEnumerable<McpServerTool> Registrations()
    {
        foreach (var method in typeof(OrbitAgent).GetMethods(BindingFlags.Instance|BindingFlags.Public))
            if (method.GetCustomAttribute<McpServerToolAttribute>()!=null &&
                (method.Name!=nameof(Open) || Session.Tools.CanSave))
                yield return McpServerTool.Create(method,this);
        if (Session.Game is not { } game) yield break;
        var options=Session.Options;
        foreach (var tool in Session.Tools.PrefabTools(game,options.AllowPrefabWrites)) yield return tool;
        if (game.EditableLibrary)
            foreach (var tool in Session.Tools.ModelTools(game,options.AllowModelImports)) yield return tool;
        if (options.AllowSourceRead || options.AllowBuild)
        {
            var api=new ProjectCommands(game,Session.Tools,build=>Dispatch.UIThread.Post(()=>
                Session.Report(build.Issue ?? "Scripts built",!build.Succeeded)));
            foreach (var tool in api.Tools())
                if (tool.ProtocolTool.Name is not ("studio_build_scripts" or "studio_write_script")) yield return tool;
        }
    }

    private async Task<T> Ui<T>(Func<T> action,CancellationToken cancel)
        =>await Dispatch.UIThread.InvokeAsync(Link.Bind(()=>
        {
            cancel.ThrowIfCancellationRequested();
            lock (Session.Tools.Commands)
            {
                if (Session.Closed) throw new McpException("Studio closed");
                if (Session.State!=Session.Project.State) Session.Refresh();
                return action();
            }
        }),DispatcherPriority.Background,cancel);

    private WorldView View=>Session.State.Playing ? host.Game : host.Scene;
    private OrbitStatus Describe()=>Describe(View);
    private OrbitStatus Describe(WorldView v)
    {
        var s=Session;
        var state=s.Tools.Status();
        var run=s.Player.Stream.RunFor(s.Project.State.Revision);
        bool visible=Visible(v);
        // Existing clients poll Displayed for a complete frame before
        // requesting its PNG. A detached tab can present a paused bitmap
        // on demand. Visible separately reports the actual docked surface.
        bool displayed=!v.HasActiveInput && !v.Failed &&
            (v.Game && state.Playing && run==null && !s.Player.Stream.Running
                ? v.PausedGameFrame()
                : visible && v.Loaded && v.Displayed==v.CameraVersion && v.Shown.Stamp==s.Project.State.Revision);
        return new(state,ViewKey(v),v.Game,run!=null,displayed,
            run,s.Player.Stream.DroppedFor(s.Project.State.Revision).ToString(),s.Dirty,s.Writing,
            host.Inspector.Target==0 ? null : host.Inspector.Target.ToString(),s.Edits.AllPending,PublicPanels().Select(x=>x.Id).ToArray(),
            v.Settings.Pixels.Width,v.Settings.Pixels.Height,v.Loaded ? AgentCamera.From(v.Shown.Camera) : null,
            v.Failed,visible,Link.Runtime(),host.Dock.Find("physics")!=null,host.Physics.Dirty,
            host.Dock.Find("debugger")!=null,host.Dock.Find("prefabs")!=null,host.Prefabs.Busy,
            host.Dock.Find("project")!=null && host.ProjectPane.Category==Shelf.Models,
            host.ProjectPane.Importing,host.ProjectPane.Reviewing);
    }
    [McpServerTool(Name="studio_status",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Inspect the shared editor, camera token, clock, file status and pending draft count. Displayed means an exact frame is ready. Visible describes the tab. The default token follows Game during Play. Use studio_panels for other visible views. Draft contents are private.")]
    public Task<OrbitStatus> Status(CancellationToken cancellationToken)=>Ui(Describe,cancellationToken);

    [McpServerTool(Name="studio_animations",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description(AnimationQuery.Description)]
    public Task<AnimationPage> Animations(string revision,CancellationToken cancellationToken,
        string? id=null,int offset=0,int limit=16,int partOffset=0)
        =>Ui(()=>AnimationQuery.Read(Session.Project,Session.Tree.Objects.ContainsKey,Session.Tools.Status().Revision,
            revision,id,offset,limit,partOffset),cancellationToken);

    [McpServerTool(Name="studio_debug",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Inspect active gameplay, pending source and assembly digests, compilation errors, activation policy, clock and recording state. A queued assembly is checked after an explicit Stop. Source changes never restart Play.")]
    public Task<GameplayStatus> Debug(CancellationToken cancellationToken)=>Ui(()=>
    {
        var s=Session;
        var debug=s.Debugger;
        string? error=s.CompileIssue;
        if (error!=null && Link.Has(AgentAccess.ReadSource) && s.CompilerOutput is {} details)
            error+="\n"+details[..Math.Min(details.Length,8192)];
        return new GameplayStatus(s.Tools.Status(),s.ActiveCode,s.QueuedCode,s.PendingCode?.Sources,
            error,s.Compiling,s.Watch?.Enabled==true,s.Ready && s.Activation.IsCompleted,
            s.Compiling ? "Wait for Build" : error!=null ? "Correct sources and rebuild" : s.QueuedCode!=null ?
            "Stop to validate and activate" : "Active",debug.Replaying ? "replay" : debug.Recording ? "record" :
            debug.Reference ? "reference" : s.State.Playing ? "play" : "edit",
            debug.Recording ? debug.RecordedTicks.ToString() : debug.Trace?.Ticks.ToString(),
            debug.Trace?.ExpectedWorld.ToString("x16"),debug.RecordingError ?? debug.ReplayResult,debug.Frozen);
    },cancellationToken);

    [McpServerTool(Name="studio_pause",Destructive=false,OpenWorld=false,UseStructuredContent=true)]
    [Description("Pause the exact running clock identified by studio_status.run.")]
    public Task<OrbitStatus> Pause(string run,CancellationToken cancellationToken)=>Ui(()=>
    {
        var status=Describe();
        if (run!=status.Run || !status.Running) throw new McpException("Stale Studio run");
        Session.PauseResume();
        return Describe();
    },cancellationToken);

    [McpServerTool(Name="studio_resume",Destructive=false,OpenWorld=false,UseStructuredContent=true)]
    [Description("Resume continuous 120 Hz Play from this exact paused scene revision.")]
    public Task<OrbitStatus> Resume(string revision,CancellationToken cancellationToken)=>Ui(()=>
    {
        var status=Describe();
        if (status.State.Revision!=revision || !status.State.Playing || status.Running)
            throw new McpException("Supply the latest paused revision");
        Session.PauseResume();
        return Describe();
    },cancellationToken);

    [McpServerTool(Name="studio_open_copy",Destructive=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Open a verified copy from scene_save_copy in this clean editor session.")]
    public async Task<OrbitStatus> Open(string revision,string file,CancellationToken cancellationToken)
    {
        var work=await Ui(()=>
        {
            if (Session.Tools.Status().Revision!=revision) throw new McpException("Stale revision");
            var copy=Session.Tools.Copy(file);
            return Session.Open(copy.FileName,cancel:cancellationToken,copyDigest:copy.Digest);
        },cancellationToken);
        await work;
        return await Status(cancellationToken);
    }

    [McpServerTool(Name="studio_frame",ReadOnly=true,OpenWorld=false)]
    [Description("Read the Vulkan frame matching the exact stopped or paused revision and camera. The paused Game token includes the game UI even when its tab is hidden. No desktop capture.")]
    public async Task<CallToolResult> Frame(string revision,string view,CancellationToken cancellationToken)
    {
        using var limit=CancellationTokenSource.CreateLinkedTokenSource(cancellationToken,Session.Token);
        limit.CancelAfter(TimeSpan.FromSeconds(15));
        while (true)
        {
            var data=await Ui(()=>
            {
                bool game=Session.State.Playing && view==ViewKey(host.Game);
                var target=game ? host.Game : Resolve(view);
                var status=Describe(target);
                if (status.Running || status.View!=view || status.State.Revision!=revision) throw new McpException("Stale or running view");
                if (target.HasActiveInput) throw new McpException("The view has active input.");
                if (status.Failed) throw new McpException("The view could not render.");
                if (!status.Displayed) return null;
                using var buffer=new MemoryStream();
                target.SaveImage(buffer);
                return new CallToolResult { Content=[new TextContentBlock{Text=JsonSerializer.Serialize(status,JsonSerializerOptions.Web)},
                    ImageContentBlock.FromBytes(buffer.ToArray(),"image/png")] };
            },limit.Token);
            if (data!=null) return data;
            await Task.Delay(20,limit.Token);
        }
    }
}
