using Cosmic.Tools;
using Avalonia.VisualTree;
using Cosmic.Editor.UI;
using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;

namespace Cosmic.Studio;
internal sealed record AgentPanel(string Id,string Title,bool Open,bool Visible,bool Floating,string? View,
    int? Width,int? Height,bool? Locked,string? Target);
internal sealed record AgentCommand(string Id,string Title,string Owner,string Menu,string Scope,bool Available,
    bool Protected,string? Tool);
internal sealed record AgentCommands(string Revision,int Count,AgentCommand[] Commands);
internal sealed record AgentPanels(string Revision,AgentPanel[] Panels);
internal sealed partial class WorldView
{
    internal readonly string Instance=Guid.NewGuid().ToString("N");
    internal bool HasActiveInput=>Navigating || gesture!=null || boxStart!=null || pick!=null || surfaceSnap || Capturing ||
        (Game && session.TransformSource!=null);
}

internal sealed partial class OrbitAgent
{
    [McpServerTool(Name="studio_profile_summary",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Read the current or most recent Studio Profiler capture. Start Record in the Profiler panel first. Frame times are ms, fixed costs ns, memory bytes. The fixed tick ring and both primary view rings each retain 2048 entries. Fixed ticks run at 120 Hz.")]
    public Task<SessionCapture> ProfileSummary(CancellationToken cancellationToken)=>
        Ui(host.Profiler.Capture.Read,cancellationToken);

    [McpServerTool(Name="studio_profile_frames",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Read one primary view (scene or game) in a Studio Profiler capture. Get the ID from studio_profile_summary. Pass next as after, checking missed for overwritten frames. IntervalMs tracks continuous Play deliveries. Delivery.Cadence distinguishes target-limited ticks, missed samples, clock drops and bitmap reuse. Delivery.Ui.Drawn is false if replaced and null while unknown. InputToCompositionMs ends at the Avalonia compositor, before physical scan-out. Read recent frames again after Stop for late UI results. This cannot start or alter profiling.")]
    public Task<FramePage> ProfileFrames(string view,string capture,CancellationToken cancellationToken,long after=0,int limit=16)=>
        Ui(()=>host.Profiler.Capture.Page(view,capture,after,limit),cancellationToken);

    private static bool Visible(WorldView v)=>v.Root.IsEffectivelyVisible && v.Root.IsAttachedToVisualTree();
    private IEnumerable<Pane> PublicPanels()=>host.Dock.Panels.Where(x=>!x.Id.StartsWith("extension.",StringComparison.Ordinal) ||
        host.Commands.TryGetValue(x.Id,out var command) && PublicCommand(command));
    private static bool PublicCommand(Command command)=>!command.Owner.StartsWith("User/",StringComparison.OrdinalIgnoreCase);
    private string ViewKey(WorldView v)=>$"{prefix}.{Session.Project.State.Revision.Generation:x}.{v.Instance}.{v.CameraVersion:x}";
    private WorldView Resolve(string key)
    {
        var panel=host.Dock.Panels.Select(x=>x.Owner).OfType<WorldView>().FirstOrDefault(v=>ViewKey(v)==key);
        if (panel==null || !Visible(panel) || panel.HasActiveInput) throw new McpException("Stale, hidden or busy view.");
        return panel;
    }
    private static ulong Numeric(string value)
    {
        if (!ulong.TryParse(value,out var key) || key.ToString()!=value) throw new McpException("Expected a decimal ID.");
        return key;
    }

    [McpServerTool(Name="studio_panels",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Inspect panel instance IDs, open and floating state, visible view tokens and Inspector locks. Source text and pending input stay private.")]
    public Task<AgentPanels> Panels(CancellationToken cancellationToken)=>Ui(()=>
    {
        var dock=host.Dock;
        var panels=PublicPanels().Select(p=>
        {
            var v=p.Owner as WorldView;
            var inspector=p.Owner as InspectorPane;
            var group=dock.Find(p.Id);
            bool visible=p.Content.IsEffectivelyVisible && p.Content.IsAttachedToVisualTree();
            return new AgentPanel(p.Id,p.Title,group!=null,visible,group!=null && dock.Layout.Floating.Any(x=>x.Root.Leaves().Contains(group)),
                v==null || !visible ? null : ViewKey(v),v?.Settings.Pixels.Width,v?.Settings.Pixels.Height,
                inspector?.Locked,inspector?.Target.ToString());
        }).ToArray();
        return new AgentPanels(Session.Tools.Status().Revision,panels);
    },cancellationToken);

    [McpServerTool(Name="studio_commands",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("List Studio and shared extension commands. Tool gives the window ID accepted by studio_workspace_tool. Listing a command grants no access to invoke it.")]
    public Task<AgentCommands> Commands(CancellationToken cancellationToken,string? search=null,int offset=0,int limit=64)=>Ui(()=>
    {
        if (search?.Length>128 || limit is <1 or >128 || offset<0) throw new McpException("Choose a short query and a page of 1–128 commands.");
        bool Match(string value)=>value.Contains(search ?? "",StringComparison.OrdinalIgnoreCase);
        var rows=host.Commands.Values.Where(c=>PublicCommand(c) && (Match(c.Id) || Match(c.Title) || Match(c.Group)))
            .OrderBy(x=>x.Key,StringComparer.Ordinal).ToArray();
        var tools=host.Extensions.Tools.Where(x=>x.Provider is IEditorWindow)
            .ToDictionary(x=>ExtensionService.PanelId(x.Id),x=>x.Id);
        return new AgentCommands(Session.Tools.Status().Revision,rows.Length,rows.Skip(offset).Take(limit).Select(c=>
            new AgentCommand(c.Id,c.Title,c.Owner,c.Group,c.Scope,c.Enabled,c.Protected,tools.GetValueOrDefault(c.Id))).ToArray());
    },cancellationToken);

    [McpServerTool(Name="studio_camera",Destructive=false,OpenWorld=false,UseStructuredContent=true)]
    [Description("Change the exact visible shared Scene camera in edit mode. Use focus on selection, game or reset to follow the scene's own camera, or orbit with eye, target, up and verticalFovRadians. Prefer studio_workspace for private inspection.")]
    public Task<OrbitStatus> Camera(string revision,string view,string mode,CancellationToken cancellationToken,AgentCamera? orbit=null)=>Ui(()=>
    {
        var target=Resolve(view);
        if (Session.Tools.Status().Revision!=revision || Session.State.Playing || target.Game || (mode=="orbit")!=(orbit!=null))
            throw new McpException("Use a current edit Scene and orbit settings only in orbit mode.");
        switch(mode)
        {
            case "game" or "reset": target.SetCamera(null);break;
            case "focus" when target.Loaded && Session.Selection.Count>0: target.FrameSelected();break;
            case "orbit": target.SetCamera(orbit!.Pose());break;
            default: throw new McpException("Choose reset, orbit or focus with a selection.");
        }
        return Describe(target);
    },cancellationToken);

    [McpServerTool(Name="studio_pick",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Inspect a surface without selecting it. Choose a visible edit Scene view and one normalized coordinate pair, x,y or u,v, from the top left. Values must be at least zero and less than one.")]
    public async Task<AgentHit> Pick(string revision,string view,CancellationToken cancellationToken,
        float? x=null,float? y=null,float? u=null,float? v=null)
    {
        var point=(x,y,u,v) switch
        {
            (float a,float b,null,null)=>new System.Numerics.Vector2(a,b),
            (null,null,float a,float b)=>new System.Numerics.Vector2(a,b),
            _=>throw new McpException("Supply exactly one x,y or u,v pair.")
        };
        using var limit=CancellationTokenSource.CreateLinkedTokenSource(cancellationToken,Session.Token);
        limit.CancelAfter(TimeSpan.FromSeconds(15));
        if (!(point.X>=0 && point.X<1 && point.Y>=0 && point.Y<1))
            throw new McpException("Pick inside the image.");
        // An acknowledged scene edit may still be queued for rendering.
        // Wait just like studio_frame, validating the original tokens on
        // every pass so a camera move or edit can never retarget the pick.
        Task<SurfaceHit>? job;
        while ((job=await Ui(()=>
        {
            var scene=Resolve(view);
            if (Session.Tools.Status().Revision!=revision || scene.Game || Session.State.Playing)
                throw new McpException("Use the current Scene revision.");
            if (scene.Failed) throw new McpException("The view could not render.");
            return scene.Loaded && scene.Displayed==scene.CameraVersion && scene.Shown.Stamp==Session.Project.State.Revision
                ? scene.Probe(point,true) : null;
        },limit.Token))==null)
            await Task.Delay(20,limit.Token);
        var hit=await job.WaitAsync(limit.Token);
        return await Ui(()=>
        {
            if (hit.Stamp!=Session.Project.State.Revision || Resolve(view).CameraVersion!=hit.Camera ||
                Session.Tools.Status().Revision!=revision) throw new McpException("Stale surface.");
            return Link.Hit(revision,view,hit.Object,hit.Point) with {Status=Describe(Resolve(view))};
        },limit.Token);
    }

    [McpServerTool(Name="studio_branches",Destructive=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Edit disjoint Hierarchy branches together. Choose duplicate, delete, group with name or parent with parent ID, preserving world pose. Each operation is a single undo step.")]
    public Task<Created> Branches(string revision,string operation,string[] ids,CancellationToken cancellationToken,
        string? name=null,string parent="0")=>Ui(()=>
    {
        if (ids is not {Length:>=1 and <=1024}) throw new McpException("Choose 1 to 1024 branch roots.");
        var keys=ids.Select(Numeric).ToArray();
        string[] created=[];
        switch(operation)
        {
            case "duplicate": case "delete":
                created=Session.Branches(revision,keys,operation=="duplicate").Select(x=>x.ToString()).ToArray();
                break;
            case "group" when name!=null:
                Session.Group(revision,keys,name);
                created=[Session.Tools.Status().Selection];
                break;
            case "parent": Session.Parent(revision,keys,Numeric(parent));break;
            default: throw new McpException("Choose duplicate, delete, group with name, or parent.");
        }
        return new Created(Session.Tools.Status(),created);
    },cancellationToken);

    [McpServerTool(Name="studio_assign",Destructive=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Assign an Inspector reference using decimal ID strings. Choose material with zero-based index, mesh with matching slots, or object or sound with script and field. Target zero clears an object or sound reference.")]
    public Task<Snapshot> Assign(string revision,string id,string kind,string target,CancellationToken cancellationToken,
        int index=0,string script="0",uint field=0)=>Ui(()=>
    {
        var type=kind switch {"mesh"=>RefKind.Mesh,"material"=>RefKind.Material,"object"=>RefKind.Object,
            "sound"=>RefKind.Sound,_=>throw new McpException("Choose mesh, material, object or sound.")};
        ulong key=Numeric(id);
        if (type==RefKind.Material && (index<0 || Session.Project.Find(key).Mesh is not {} mesh || index>=mesh.Materials.Length))
            throw new McpException("Choose an existing material slot.");
        Session.Edits.Assign(new(key,revision,type,index,Numeric(script),field),new(type,Numeric(target),""));
        return Session.Tools.Status();
    },cancellationToken);
}
