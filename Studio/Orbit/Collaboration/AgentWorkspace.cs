using Avalonia.Media.Imaging;
using Cosmic.Editor.UI;
using ModelContextProtocol;
using ModelContextProtocol.Protocol;
using ModelContextProtocol.Server;
using System.ComponentModel;
using System.Numerics;
using System.Text.Json;

namespace Cosmic.Studio;
internal sealed record AgentCamera(float[] Eye,float[] Target,float[] Up,float VerticalFovRadians,
    float NearClip=.05f,float FarClip=150,float OrthographicHeight=0,float AspectRatio=0)
{
    internal static float[] Point(Vector3 value)=>[value.X,value.Y,value.Z];
    internal static AgentCamera From(Pose value)=>new(Point(value.Eye),Point(value.Target),Point(value.Up),value.Fov,
        value.NearClip,value.FarClip,value.OrthographicHeight,value.AspectRatio);
    internal Pose Pose()
    {
        static Vector3 Vector(float[] data)
        {
            if (data is not {Length:3} || data.Any(x=>!float.IsFinite(x) || Math.Abs(x)>1_000_000))
                throw new McpException("Supply three finite coordinates per vector.");
            return new(data[0],data[1],data[2]);
        }
        var eye=Vector(Eye);
        var target=Vector(Target);
        var up=Vector(Up);
        var pose=new Pose(eye,target,Vector3.Normalize(up),VerticalFovRadians,NearClip,FarClip,OrthographicHeight,AspectRatio);
        if (!pose.ValidProjection || up.Length()<.0001f || Vector3.Distance(eye,target)<=1e-10f ||
            Vector3.Cross(Vector3.Normalize(target-eye),pose.Up).Length()<.001f)
            throw new McpException("Invalid camera direction, up or projection.");
        return pose;
    }
}
internal sealed record AgentView(string? Token,string Revision,int Width,int Height,bool Game,bool Parallel,
    string Shading,AgentCamera? Camera);
internal sealed record AgentHit(string Revision,string View,string Id,float[]? Point,float[]? Vertex,uint? MaterialSlot,
    string? Mesh,string? Material,OrbitStatus? Status=null);
internal sealed record AgentImage(AgentView View,AgentHit? Pick,uint[] Data,double DrawMs,double TotalMs);

internal sealed partial class AgentLink
{
    // One graphics channel per connection. Never join the user's dock tree,
    // drive Play, synthesize input, or persist the temporary view in a preset.
    private sealed class Workspace(AgentView view,Pose? camera,ViewOptions settings,ulong serial)
    {
        internal readonly AgentView View=view;
        internal readonly Pose? Camera=camera;
        internal readonly ViewOptions Settings=settings;
        internal readonly ulong Serial=serial;
        internal RenderQueue.Channel Channel=null!;
        internal TaskCompletionSource<AgentImage>? Pending;
    }
    private Workspace? workspace;
    private ulong serial;
    internal bool OwnsWorkspace=>workspace!=null;
    private void CloseWorkspace()
    {
        if (workspace is not {} previous) return;
        workspace=null;
        previous.Pending?.TrySetCanceled();
        host.Queue.Release(previous.Channel);
    }
    internal AgentView ConfigureView(string action,string? token,int width,int height,bool game,bool parallel,
        string shading,AgentCamera? camera)
    {
        if (action=="begin")
        {
            if (workspace!=null || token!=null) throw new McpException("Close or configure the existing view first.");
        }
        else if (action is "close" or "configure" or "inspect") RequireView(token);
        else throw new McpException("Choose begin, configure, inspect or close.");
        string revision=s.Tools.Status().Revision;
        if (action=="close") {CloseWorkspace();return new(null,revision,0,0,false,false,"",null);}
        if (action=="inspect") return workspace!.View with {Revision=revision};
        if (width is <64 or >2048 || height is <64 or >2048 || width*height>1920*1080 ||
            game && camera!=null || parallel && camera==null)
            throw new McpException("Choose 64–2048 pixels per side, up to 2,073,600 total. Parallel requires a Scene camera.");
        var pose=camera?.Pose();
        parallel|=pose is {OrthographicHeight:>0};
        if (!Enum.TryParse<Shading>(shading,true,out var mode) || !Enum.IsDefined(mode))
            throw new McpException("Unknown shading mode.");
        var settings=new ViewOptions(mode,Parallel:parallel);
        settings.Check(game);
        if (workspace?.Channel.Busy==true) throw new McpException("Finish the current frame before reconfiguring.");
        CloseWorkspace();
        var view=new AgentView(Guid.NewGuid().ToString("N"),revision,width,height,game,parallel,mode.ToString(),camera);
        var state=workspace=new Workspace(view,pose,settings,++serial);
        state.Channel=new(frame=>Complete(state,frame),error=>state.Pending?.TrySetException(error));
        return view;
    }
    internal AgentView RequireView(string? token,string? revision=null)
    {
        if (workspace==null || workspace.View.Token!=token) throw new McpException("Stale temporary workspace.");
        if (revision!=null && (s.Tools.Status().Revision!=revision || s.Player.Stream.Running))
            throw new McpException("Use the latest stopped or paused revision.");
        return workspace.View;
    }
    internal AgentHit Hit(string revision,string view,ulong id,SurfacePoint point)
    {
        if (id==0) return new(revision,view,"0",null,null,null,null,null);
        var mesh=s.Project.Find(id).Mesh;
        return new(revision,view,id.ToString(),AgentCamera.Point(point.World),point.HasVertex==0 ? null : AgentCamera.Point(point.Vertex),
            point.MaterialSlot,mesh?.Asset.ToString(),mesh!=null && point.MaterialSlot<mesh.Materials.Length ?
                mesh.Materials[point.MaterialSlot].ToString() : null);
    }
    private void Complete(Workspace state,RenderQueue.Presentation frame)
    {
        var pending=state.Pending;
        if (pending==null || pending.Task.IsCompleted) return;
        lock(s.Tools.Commands)
        {
            if (state!=workspace || frame.Request.Camera!=state.Serial || s.Player.Stream.Running ||
                frame.Frame.Stamp!=s.Project.State.Revision || frame.Request.World!=frame.Frame.Stamp)
                throw new McpException("Stale workspace frame. Capture again.");
            var revision=s.Tools.Status().Revision;
            var view=state.View with {Revision=revision,Camera=AgentCamera.From(frame.Frame.Camera)};
            var pick=frame.Request.Probe==null ? null : Hit(revision,view.Token!,frame.Frame.Picked,frame.Point);
            pending.TrySetResult(new(view,pick,pick==null ? frame.Pixels.ToArray() : [],frame.DrawMs,frame.TotalMs));
        }
    }
    internal Task<AgentImage> Render(string token,string revision,Vector2? uv)
    {
        var info=RequireView(token,revision);
        var state=workspace!;
        if (state.Channel.Busy) throw new McpException("A workspace frame is pending.");
        if (uv is {} p && (!(p.X>=0 && p.X<1 && p.Y>=0 && p.Y<1) || info.Game))
            throw new McpException("Pick inside a temporary Scene view with normalized coordinates.");
        uint flags=DisplayRequest.Cut | (s.Project.State.Playing ? DisplayRequest.Snapshot : 0u) |
            (state.Camera!=null ? DisplayRequest.Free : 0u) | (info.Parallel ? DisplayRequest.Orthographic : 0u) |
            (uv!=null ? DisplayRequest.Pick : 0u);
        var request=new DisplayRequest((uint)info.Width,(uint)info.Height,flags,
            state.Settings.Shading==Shading.Lit ? 8u : 1u,state.Camera.GetValueOrDefault(),uv.GetValueOrDefault());
        state.Pending=new(TaskCreationOptions.RunContinuationsAsynchronously);
        host.Queue.Submit(state.Channel,new(request,s.Project.State.Revision,state.Serial,info.Game,default,state.Settings.Style,
            Probe:uv==null ? null : new ViewProbe(true)));
        return state.Pending.Task;
    }
}

internal sealed partial class ExtensionService
{
    internal byte[] InspectTool(string id,int width,int height,CancellationToken cancel)
    {
        if (closed || Safe || Busy || !tools.TryGetValue(id,out var entry) ||
            entry.Origin.StartsWith("User/",StringComparison.OrdinalIgnoreCase) || entry.Provider is not IEditorWindow)
            throw new McpException("Choose a loaded standard editor window from studio_commands.");
        using var lifetime=CancellationTokenSource.CreateLinkedTokenSource(modules[entry.Origin].Lifetime,cancel);
        // A fresh object, separate input map and unpublished context prevent
        // inspection from changing the open panel, submitting input or picking.
        ++callbacks;
        try
        {
            var tool=(IEditorWindow)Activator.CreateInstance(entry.Provider.GetType())!;
            try
            {
                var context=new EditorContext(s,lifetime.Token,true);
                var view=new ToolView(s,id,new(),lifetime.Token);
                tool.Draw(context,view);
                lifetime.Token.ThrowIfCancellationRequested();
                var body=Surface(view.Finish(),PanelBg);
                body.Width=width;body.Height=height;
                var layer=new Canvas{Opacity=0,IsHitTestVisible=false,Children={body}};
                host.Shell.Children.Add(layer);
                try
                {
                    body.Measure(new(width,height));
                    body.Arrange(new Rect(0,0,width,height));
                    using var image=new RenderTargetBitmap(new(width,height),new(96,96));
                    image.Render(body);
                    using var stream=new MemoryStream();
                    image.Save(stream,PngBitmapEncoderOptions.Default);
                    return stream.ToArray();
                }
                finally {host.Shell.Children.Remove(layer);}
            }
            finally
            {
                lifetime.Cancel();
                (tool as IDisposable)?.Dispose();
            }
        }
        finally {--callbacks;}
    }
}

internal sealed partial class OrbitAgent
{
    [McpServerTool(Name="studio_workspace",Destructive=false,OpenWorld=false,UseStructuredContent=true)]
    [Description("Begin a private view, or inspect, configure or close it using its token. Configuration replaces the token. Independent Scene camera or game view. Shading Lit, Albedo, Normals, Surface, Depth, Triangles, DirectLight or Wireframe. Parallel requires a Scene camera. A positive camera orthographicHeight sets the vertical span in world units.")]
    public Task<AgentView> Workspace(string action,CancellationToken cancellationToken,string? token=null,
        int width=960,int height=540,bool game=false,bool parallel=false,string shading="Lit",AgentCamera? camera=null)=>
        Ui(()=>Link.ConfigureView(action,token,width,height,game,parallel,shading,camera),cancellationToken);

    private async Task<AgentImage> CapturePrivate(string token,string revision,Vector2? pick,CancellationToken cancellationToken)
    {
        using var limit=CancellationTokenSource.CreateLinkedTokenSource(Session.Token,cancellationToken);
        limit.CancelAfter(TimeSpan.FromSeconds(30));
        var job=await Ui(()=>Link.Render(token,revision,pick),limit.Token);
        return await job.WaitAsync(limit.Token);
    }

    [McpServerTool(Name="studio_workspace_frame",ReadOnly=true,OpenWorld=false)]
    [Description("Capture the private Vulkan view at an exact stopped or paused revision. The response includes the camera and image, excluding the desktop.")]
    public async Task<CallToolResult> WorkspaceFrame(string token,string revision,CancellationToken cancellationToken)
    {
        var data=await CapturePrivate(token,revision,null,cancellationToken);
        var png=await Task.Run(()=>ViewportPng.Encode(data.Data,data.View.Width,data.View.Height,cancellationToken),cancellationToken);
        await Ui(()=>Link.RequireView(token,revision),cancellationToken);
        return new(){Content=[new TextContentBlock{Text=JsonSerializer.Serialize(new{data.View,data.DrawMs,data.TotalMs},JsonSerializerOptions.Web)},
            ImageContentBlock.FromBytes(png,"image/png")]};
    }

    [McpServerTool(Name="studio_workspace_pick",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Pick a surface and nearest vertex in a private Scene frame. Supply normalized coordinates from its upper left. Does not select or move anything.")]
    public async Task<AgentHit> WorkspacePick(string token,string revision,float x,float y,CancellationToken cancellationToken)=>
        (await CapturePrivate(token,revision,new(x,y),cancellationToken)).Pick!;

    [McpServerTool(Name="studio_workspace_tool",ReadOnly=true,OpenWorld=false)]
    [Description("Capture a new instance of an approved standard C# window in the private workspace. Pass its tool ID from studio_commands. No live drafts, native desktop pixels or input.")]
    public Task<CallToolResult> WorkspaceTool(string token,string revision,string id,CancellationToken cancellationToken)=>Ui(()=>
    {
        var view=Link.RequireView(token,revision);
        var png=host.Extensions.InspectTool(id,view.Width,view.Height,cancellationToken);
        Link.RequireView(token,revision);
        return new CallToolResult {Content=[new TextContentBlock{Text=JsonSerializer.Serialize(new{id,revision,view.Width,view.Height},JsonSerializerOptions.Web)},
            ImageContentBlock.FromBytes(png,"image/png")]};
    },cancellationToken);
}
