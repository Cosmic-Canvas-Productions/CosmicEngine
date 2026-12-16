using Cosmic.Tools;
using ModelContextProtocol;
using ModelContextProtocol.Protocol;
using ModelContextProtocol.Server;
using System.Buffers;
using System.ComponentModel;
using System.IO;
using System.Numerics;
using System.Reflection;
using System.Text.Json;
using System.Windows.Threading;

namespace Cosmic.Studio;

internal sealed record ViewCamera(float[] Eye, float[] Target, float[] Up, float VerticalFovRadians);
internal sealed record SessionGrants(bool Authoring,bool Copies,bool Export,bool Levels,bool Prefabs,
    bool Models,bool ReadCheckpoints,bool WriteCheckpoints);
internal sealed record StudioRuntime(string Version,string Channel,string? ContentId,int ScriptAbi,
    int McpSchema,string[] Capabilities,string Selection,SessionGrants Granted)
{
    internal static StudioRuntime Describe(Options options)
    {
        var kit=ProjectVersion.ActiveKit;
        var profile=kit?.Engine ?? ReleaseProfile.Current;
        var pin=options.Workspace==null ? null : ProjectVersion.ReadFor(options.Workspace);
        var selection=options.Workspace==null ? "scene" : pin==null ? "legacy" :
            kit==null ? "development" : pin.Matches(kit) ? "exact" : "compatible-patch";
        return new(profile.Version,profile.Channel,kit?.ContentId,profile.ScriptAbi,profile.McpSchema,
            profile.Capabilities,selection,new(options.AllowProjectAuthoring,options.AllowProjectCopies ||
                (options.Workspace==null && options.Saves!=null),
                options.AllowProjectExport,options.AllowLevelWrites,options.AllowPrefabWrites,options.AllowModelImports,
                options.CheckpointSlot!=null,options.AllowCheckpointWrites));
    }
}
internal sealed record ViewStatus(Snapshot State, string View, bool Game, bool Running, bool Displayed, bool Failed,
    uint Width, uint Height, ViewCamera? Camera, string? Run, string DroppedTicks, bool Modified, bool FilePending,
    string? InspectorTarget,int PendingSections,bool PhysicsPanelOpen,bool PhysicsPending,bool CheckpointPanelOpen,
    bool PrefabPanelOpen,bool PrefabBusy,bool ModelPanelOpen,bool ModelBusy,bool ModelReviewOpen)
{
    [System.Text.Json.Serialization.JsonIgnore(Condition=System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingNull)]
    public StudioRuntime? Runtime { get; init; }
}
internal sealed record ViewHit(ViewStatus Status, string Id);

public partial class Shell
{
    private readonly string viewSession=Guid.NewGuid().ToString("N");
    private ulong displayedVersion, nextProbe;
    private Query? query;
    private int reading;
    // Acquire allows one reader. Registration and observation both run
    // on the dispatcher, so a completion cannot slip between checking
    // the displayed stamp and subscribing for the next change.
    private TaskCompletionSource? awaitingView;
    private Task WaitForView()
    {
        var wait=new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        Volatile.Write(ref awaitingView,wait);
        RequestView();
        return wait.Task;
    }

    private void SignalView()
    {
        if (Volatile.Read(ref awaitingView)!=null)
            Interlocked.Exchange(ref awaitingView,null)?.TrySetResult();
    }

    private void ReleaseReader()
    {
        Interlocked.Exchange(ref awaitingView,null);
        Volatile.Write(ref reading,0);
    }

    private sealed class Query(ulong id,Vector2 point)
    {
        internal readonly ulong Id=id;
        internal readonly Vector2 Point=point;
        internal bool Submitted;
        internal ulong? Result;
    }
    // The dispatcher drops the slot on each bitmap write. An encoder
    // finishing after that write can only fill its own detached slot.
    private sealed class FrameCache { internal volatile byte[]? Png; }
    private FrameCache? frameCache;
    private sealed record Captured(ViewStatus Status,FrameCache Slot,uint[]? Data);

    internal IEnumerable<McpServerTool> StudioTools()
    {
        var calls=new StudioCommands(this);
        foreach (var method in typeof(StudioCommands).GetMethods(BindingFlags.Instance|BindingFlags.Public))
            if (method.GetCustomAttribute<McpServerToolAttribute>()!=null &&
                (method.Name!=nameof(StudioCommands.Animations) || options.Workspace?.Animation!=null) &&
                (method.Name!=nameof(StudioCommands.Open) || tools.CanSave))
                yield return McpServerTool.Create(method,calls);
        if (options.Workspace is { } library)
        {
            var levels=new LevelCommands(this);
            foreach (var method in typeof(LevelCommands).GetMethods(BindingFlags.Instance|BindingFlags.Public))
                if (method.GetCustomAttribute<McpServerToolAttribute>()!=null &&
                    (options.AllowLevelWrites || method.Name==nameof(LevelCommands.Inspect)))
                    yield return McpServerTool.Create(method,levels);
            foreach (var tool in tools.PrefabTools(library,options.AllowPrefabWrites)) yield return tool;
            if (library.EditableLibrary)
                foreach (var tool in tools.ModelTools(library,options.AllowModelImports)) yield return tool;
        }
        if (options.AllowProjectExport && options.Workspace!=null)
        {
            var export=new ExportCommands(this);
            foreach (var method in typeof(ExportCommands).GetMethods(BindingFlags.Instance|BindingFlags.Public))
                if (method.GetCustomAttribute<McpServerToolAttribute>()!=null)
                    yield return McpServerTool.Create(method,export);
        }
        if (options.AllowProjectAuthoring && options.Workspace is { } workspace)
        {
            var authoring=new ProjectCommands(workspace,tools,
                result=>Dispatcher.InvokeAsync(()=>{ if (!closed) ReportBuild(result); }));
            foreach (var tool in authoring.Tools()) yield return tool;
        }
    }

    private ViewStatus ViewState()
    {
        var status=tools.Status();
        bool displayed=gesture==null && bitmap!=null && shown.Stamp==project.State.Revision && displayedVersion==cameraVersion &&
            !failed;
        var pose=shown.Camera;
        static float[] V(Vector3 v) => [v.X,v.Y,v.Z];
        var run=player.Stream.RunFor(state.Revision);
        return new(status,$"{viewSession}.{cameraVersion:x}",game,run!=null,displayed,failed,
            (uint)(bitmap?.PixelWidth ?? 0),(uint)(bitmap?.PixelHeight ?? 0),displayed ?
            new(V(pose.Eye),V(pose.Target),V(pose.Up),pose.Fov) : null,run,
            state.Playing ? Number(player.Stream.DroppedFor(state.Revision)) : "0",Unsaved,filePending,DraftTarget,dirtySections,
            PhysicsPanelOpen,PhysicsPending,CheckpointPanelOpen,PrefabPanelOpen && !ModelPanelOpen,
            PrefabBusy && !ModelPanelOpen,ModelPanelOpen,ModelPanelOpen && prefabForm!.Busy,
            ModelPanelOpen && prefabForm!.ReviewingModel);
    }

    internal sealed partial class StudioCommands(Shell shell)
    {
        // Immutable session metadata. No file reads in the UI or play loop.
        private readonly StudioRuntime runtime=StudioRuntime.Describe(shell.options);
        // Marshal to the UI before taking the command gate. No lock is
        // held while waiting for a frame, encoding it or using stdio.
        private Task<T> OnUI<T>(Func<ViewStatus,T> action,CancellationToken cancel,
            string? revision=null,string? view=null)
        {
            return shell.Dispatcher.InvokeAsync(() =>
            {
                cancel.ThrowIfCancellationRequested();
                lock (shell.tools.Commands)
                {
                    if (shell.closed) throw new McpException("Studio is closing");
                    if (shell.state!=shell.project.State) shell.RefreshScene(false);
                    var status=shell.ViewState();
                    if (revision!=null && (revision!=status.State.Revision || view!=status.View))
                        throw new McpException("Stale scene or camera. Read studio_status before retrying.");
                    return action(status);
                }
            },DispatcherPriority.Background,cancel).Task;
        }

        [McpServerTool(Name="studio_status", ReadOnly=true, OpenWorld=false, UseStructuredContent=true)]
        [Description("Inspect the shared Studio window. The scene revision includes the play tick. View identifies the camera settings. Displayed identifies a frame matching both tokens. During continuous play use run to pause. DroppedTicks counts skipped ticks since the last resume. PendingSections counts local inspector drafts on InspectorTarget. PhysicsPanelOpen shows the scene physics dialog. PhysicsPending marks unapplied solver settings. CheckpointPanelOpen means the operator is reviewing local progress. PrefabPanelOpen and PrefabBusy describe the local library and its active operation. Drafts are excluded from authored state, play and saved copies.")]
        public Task<ViewStatus> Status(CancellationToken cancellationToken) =>
            OnUI(status=>status with { Runtime=runtime },cancellationToken);

        [McpServerTool(Name="studio_open_copy", Destructive=true, OpenWorld=false, UseStructuredContent=true)]
        [Description("Switch the shared Studio window to one of this session's 32 most recent scene_save_copy files. Supply the returned file name, and the current clean edit revision with no pending inspector fields. Validates the exact saved bytes before replacing the scene, selection, undo and diagnostic history. Cannot open other paths or write back to a source file.")]
        public async Task<ViewStatus> Open(string revision,string file,CancellationToken cancellationToken)
        {
            try
            {
                return await OnUI(status=>
                {
                    if (revision!=status.State.Revision) throw new McpException("Stale scene revision");
                    return shell.OpenCopy(shell.tools.Copy(file),cancellationToken);
                },cancellationToken).Unwrap();
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException)
            {
                throw new McpException("Could not verify the saved scene copy",e);
            }
            catch (Exception e) when (e is InvalidOperationException or ArgumentException)
            {
                throw new McpException(e.Message,e);
            }
        }

        [McpServerTool(Name="studio_pause", Destructive=false, OpenWorld=false, UseStructuredContent=true)]
        [Description("Pause this continuous Studio run at a fixed update boundary. Supply run from studio_status. An earlier token cannot pause a new run. Use the returned state.revision for exact stepping or inspection.")]
        public Task<ViewStatus> Pause(string run,CancellationToken cancellationToken) => OnUI(status =>
        {
            if (!status.Running || run!=status.Run) throw new McpException("Stale Studio run. Read studio_status before pausing.");
            shell.player.Pause();
            shell.RefreshScene(false);
            shell.ButtonStates();
            shell.SignalView();
            shell.RequestView();
            shell.Note("MCP","Paused at tick "+status.State.Tick);
            return shell.ViewState();
        },cancellationToken);

        [McpServerTool(Name="studio_resume", Destructive=false, OpenWorld=false, UseStructuredContent=true)]
        [Description("Resume continuous 120 Hz play from this exact paused revision. Start with play_begin first. This shares the human’s running game and returns a fresh run token. Use play_step for deterministic advancement.")]
        public Task<ViewStatus> Resume(string revision,CancellationToken cancellationToken) => OnUI(status =>
        {
            if (status.FilePending || !status.State.Playing || status.Running || status.State.Revision!=revision)
                throw new McpException("Supply the current paused play revision from studio_status");
            if (shell.player.Stream.Running) shell.player.Pause(); // A manual step won the last batch.
            shell.player.Resume(revision);
            shell.SignalView();
            shell.ButtonStates();
            shell.Note("MCP","Resumed continuous play");
            return shell.ViewState();
        },cancellationToken);

        private static void Check(string? revision,string? view)
        {
            if (string.IsNullOrEmpty(revision) || string.IsNullOrEmpty(view))
                throw new McpException("Supply both tokens from studio_status");
        }

        [McpServerTool(Name="studio_camera", Destructive=false, OpenWorld=false, UseStructuredContent=true)]
        [Description("Set the shared inspection camera in edit mode. Mode game uses the first scene camera, reset restores the default scene view, focus frames the selected object, and orbit requires eye, target, up and verticalFovRadians. This changes the human viewport without editing the saved scene.")]
        public Task<ViewStatus> Camera(string revision,string view,string mode,CancellationToken cancellationToken,
            ViewCamera? orbit=null)
        {
            Check(revision,view);
            static Vector3 V(float[] source)
            {
                if (source is not { Length:3 } || source.Any(n=>!float.IsFinite(n) || Math.Abs(n)>1_000_000))
                    throw new McpException("Specify three finite camera coordinates");
                return new(source[0],source[1],source[2]);
            }
            return OnUI(status=>
            {
                if (status.State.Playing) throw new McpException("Stop play before moving the inspection camera");
                if ((mode=="orbit")!=(orbit!=null)) throw new McpException("Use orbit settings only with orbit mode");
                if (shell.drag!=null || shell.gesture!=null) throw new McpException("A viewport gesture is in progress");
                switch (mode)
                {
                    case "game": shell.SetMode(true); break;
                    case "reset": shell.orbit=null; shell.SetMode(false); break;
                    case "focus":
                        if (!status.Displayed || shell.selected==0) throw new McpException("Display the scene and select an object first");
                        shell.FrameSelected();
                        break;
                    case "orbit":
                        var eye=V(orbit!.Eye);
                        var target=V(orbit.Target);
                        var up=V(orbit.Up);
                        if (!(orbit.VerticalFovRadians is >.025f and <3.12f) || up.Length()<.0001f ||
                            Vector3.Distance(eye,target)<.001f ||
                            Vector3.Cross(Vector3.Normalize(target-eye),Vector3.Normalize(up)).Length()<.001f)
                            throw new McpException("Invalid camera direction, up or field of view");
                        shell.orbit=new Pose(eye,target,Vector3.Normalize(up),orbit.VerticalFovRadians);
                        shell.SetMode(false);
                        break;
                    default: throw new McpException("Use game, reset, focus or orbit mode");
                }
                return shell.ViewState();
            },cancellationToken,revision,view);
        }

        private CancellationTokenSource Acquire(string revision,string view,CancellationToken cancel)
        {
            Check(revision,view);
            if (Interlocked.CompareExchange(ref shell.reading,1,0)!=0)
                throw new McpException("Another viewport read is in progress");
            try
            {
                var stop=CancellationTokenSource.CreateLinkedTokenSource(cancel,shell.stop.Token);
                stop.CancelAfter(TimeSpan.FromSeconds(90));
                return stop;
            }
            catch { shell.ReleaseReader(); throw; }
        }
        private async Task<T> ReadWhenReady<T>(string revision,string view,Func<ViewStatus,T?> read,CancellationToken cancel)
            where T:class
        {
            while (true)
            {
                Task? next=null;
                var value=await OnUI(status=>
                {
                    RequireFrame(status);
                    var result=status.Displayed ? read(status) : null;
                    if (result==null) next=shell.WaitForView();
                    return result;
                },cancel,revision,view).ConfigureAwait(false);
                if (value!=null) return value;
                await next!.WaitAsync(cancel).ConfigureAwait(false);
            }
        }

        private static void RequireFrame(ViewStatus status)
        {
            if (status.Failed) throw new McpException("The viewport is unavailable");
            if (status.Running) throw new McpException("Pause real-time play to inspect an exact tick");
        }

        [McpServerTool(Name="studio_frame", ReadOnly=true, OpenWorld=false)]
        [Description("Get the displayed Vulkan viewport as PNG with the exact scene revision and camera token. Includes scene content only. Does not capture the desktop, UI, inspector or other windows. Waits for that scene if needed. Pause real-time play first.")]
        public async Task<CallToolResult> Frame(string revision,string view,CancellationToken cancellationToken)
        {
            using var stop=Acquire(revision,view,cancellationToken);
            uint[]? pixels=null;
            try
            {
                var frame=await ReadWhenReady<Captured>(revision,view,status=>
                {
                    var slot=shell.frameCache??=new();
                    if (slot.Png!=null) return new Captured(status,slot,null);
                    int width=(int)status.Width,height=(int)status.Height;
                    var data=ArrayPool<uint>.Shared.Rent(checked(width*height));
                    try
                    {
                        shell.bitmap!.CopyPixels(data,width*4,0);
                        return new Captured(status,slot,data);
                    }
                    catch { ArrayPool<uint>.Shared.Return(data); throw; }
                },stop.Token).ConfigureAwait(false);
                pixels=frame.Data;
                byte[] png;
                if (frame.Slot.Png is { } cached) png=cached;
                else
                {
                    png=await Task.Run(()=>ViewportPng.Encode(frame.Data!,(int)frame.Status.Width,
                        (int)frame.Status.Height,stop.Token),stop.Token).ConfigureAwait(false);
                    frame.Slot.Png=png;
                }
                stop.Token.ThrowIfCancellationRequested();
                return new()
                {
                    Content=[
                        new TextContentBlock { Text=JsonSerializer.Serialize(frame.Status,JsonSerializerOptions.Web) },
                        ImageContentBlock.FromBytes(png,"image/png")
                    ]
                };
            }
            catch (OperationCanceledException) when (!cancellationToken.IsCancellationRequested)
            { throw new McpException("Studio frame wait ended"); }
            finally
            {
                if (pixels!=null) ArrayPool<uint>.Shared.Return(pixels);
                shell.ReleaseReader();
            }
        }

        [McpServerTool(Name="studio_pick", ReadOnly=true, OpenWorld=false, UseStructuredContent=true)]
        [Description("Read the persistent object ID at a displayed viewport position. Use normalized u,v from the top left, both in [0,1). A miss returns 0. Selection stays unchanged. Use scene_select separately in edit mode.")]
        public async Task<ViewHit> Pick(string revision,string view,float u,float v,CancellationToken cancellationToken)
        {
            if (!(u>=0 && v>=0 && u<1 && v<1)) throw new McpException("Pick outside viewport");
            using var stop=Acquire(revision,view,cancellationToken);
            Query? request=null;
            try
            {
                return await ReadWhenReady<ViewHit>(revision,view,status=>
                {
                    if (request==null) shell.query=request=new(++shell.nextProbe,new(u,v));
                    return request.Result is ulong id ? new(status,Number(id)) : null;
                },stop.Token).ConfigureAwait(false);
            }
            catch (OperationCanceledException) when (!cancellationToken.IsCancellationRequested)
            { throw new McpException("Studio pick wait ended"); }
            finally
            {
                if (request!=null) Interlocked.CompareExchange(ref shell.query,null,request);
                shell.ReleaseReader();
            }
        }
    }
}
