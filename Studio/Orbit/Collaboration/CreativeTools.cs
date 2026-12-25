using Cosmic.Tools;
using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;
using System.Text.Json;

namespace Cosmic.Studio;
internal sealed record MaterialData(string Revision,string Graph,string Digest,string[] Materials,string? ForkOf,
    string? Library=null,long? Bytes=null,int? Side=null,string? Warning=null);
internal sealed record TakeData(string Id,string Name,string Timeline,string Script,string Digest,string? Asset);
internal sealed record TakeSummary(string Id,string Name);
internal sealed record ProjectTakes(TakeSummary[] Timelines);
internal sealed record ControllerReview(string Revision,string Id,string Timeline,string Digest,string Script,string[] Remove,string[] After);

internal sealed partial class OrbitAgent
{
    // Use the same versioned source formats as disk and UI. Never accept a path
    // or a map supplied by the client. A graph may keep its own verified images
    // or receive a fresh snapshot of one existing, cooked surface.
    private static T DecodeAsset<T>(string text,JsonSerializerOptions format) where T:class
    {
        if (string.IsNullOrEmpty(text) || text.Length>1048576 || StrictText.GetByteCount(text)>1048576)
            throw new McpException("Supply a document up to 1 MiB.");
        try {return JsonSerializer.Deserialize<T>(text,format) ?? throw new McpException("Empty asset.");}
        catch (JsonException e) {throw new McpException($"Invalid asset at {e.Path}, line {e.LineNumber+1} · {e.Message}",e);}
    }

    private static MaterialData GraphData(string revision,GraphDocument doc,string? fork=null,SurfacePublication? saved=null)=>
        new(revision,JsonSerializer.Serialize(doc.Graph,SurfaceGraph.Format),doc.Origin?.Digest ?? "absent",
            doc.Graph.Instances.Select(i=>i.Material).ToArray(),fork,saved?.Library.Digest,saved?.Bytes,saved?.Side,saved?.Library.Warning);

    [McpServerTool(Name="studio_material_template",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Create an unsaved material graph JSON template. Fork a material by ID to keep its original images, factors, workflow and channels when available. An instance with material '0' requests a fresh ID on publication.")]
    public Task<MaterialData> MaterialTemplate(string name,CancellationToken cancellationToken,string? forkOf=null)=>SourceWork(()=>
    {
        var revision=Session.Tools.Status().Revision;
        Session.Tools.CheckReview(ProjectGame,revision);
        var label=SurfaceGraph.Name(name);
        using var doc=forkOf==null ? new GraphDocument(SurfaceGraph.New(label),[],null)
            : new GraphLibrary(Session).Fork(Numeric(forkOf),label,cancellationToken);
        Session.Tools.CheckReview(ProjectGame,revision);
        return GraphData(revision,doc,forkOf);
    },cancellationToken);

    [McpServerTool(Name="studio_material",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Read the saved graph, instances and digest of a graph-authored material. Imported materials can be forked with studio_material_template.")]
    public Task<MaterialData> Material(string material,CancellationToken cancellationToken)=>SourceWork(()=>
    {
        string revision=Session.Tools.Status().Revision;
        using var doc=new GraphLibrary(Session).Open(Numeric(material),cancellationToken);
        Session.Tools.CheckReview(ProjectGame,revision);
        return GraphData(revision,doc);
    },cancellationToken);

    [McpServerTool(Name="studio_publish_material",Destructive=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Validate and publish a complete graph. Direct source connections keep original image sizes. Procedural outputs bake at the project texture size. Pass the inspected digest or 'absent' for a new graph. Only supply forkOf for a new graph made from that material. Keeps published IDs. Re-read the scene revision after publishing.")]
    public async Task<MaterialData> PublishMaterial(string revision,string graph,string digest,
        CancellationToken cancellationToken,string? forkOf=null)
    {
        var library=new GraphLibrary(Session);
        using var input=await SourceWork(()=>
        {
            Session.Tools.CheckReview(ProjectGame,revision);
            var value=DecodeAsset<SurfaceGraph>(graph,SurfaceGraph.Format);
            value.Order();
            if (digest=="absent")
            {
                if (value.Instances.Any(i=>i.Material!="0")) throw new McpException("New graphs require unassigned IDs.");
                if (forkOf==null) return new GraphDocument(value,[],null);
                var fork=library.Fork(Numeric(forkOf),value.Instances[0].Name,cancellationToken);
                try {value.CheckWorkflow(fork.Graph);}
                catch {fork.Dispose();throw;}
                return fork with {Graph=value};
            }
            if (!Link.Has(AgentAccess.ReadSource) || forkOf!=null)
                throw new McpException("Use an inspected saved graph and source access to edit existing materials.");
            var prior=library.Open(Numeric(value.Instances[0].Material),cancellationToken);
            if (prior.Origin?.Digest!=digest)
            {
                prior.Dispose();
                throw new McpException("Stale graph. Inspect the saved material again.");
            }
            return prior with {Graph=value};
        },cancellationToken);
        string target="Assets/Materials/"+input.Graph.Id.ToString("N");
        Link.Target(target);
        var result=await Ui(()=>
        {
            Editable(false);
            if (host.Materials.Busy || host.Materials.Document.Graph.Id==input.Graph.Id && host.Materials.Dirty)
                throw new McpException("Ask the creator to finish the open material draft first.");
            return library.Publish(input,revision,cancellationToken,actor:Link.Actor,parent:Link.Parent);
        },cancellationToken).Unwrap();
        Link.Published(target);
        return GraphData(Session.Tools.Status().Revision,result.Document,saved:result);
    }

    private static TakeData DescribeTake(Take take,SavedTake? saved=null)=>
        new(take.Id.ToString("N"),take.Name,JsonSerializer.Serialize(take,Take.Format),
            take.Script.ToString(),saved?.Digest ?? "absent",saved?.Asset);
    private static Guid TimelineId(string id)=>Guid.TryParseExact(id,"N",out var value) && value!=Guid.Empty ?
        value : throw new McpException("Supply a 32-digit timeline identity.");

    [McpServerTool(Name="studio_timeline_template",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Return an unsaved timeline JSON template for root animation or an animated model. For skinned takes, supply a mesh ID from studio_animations as decimal text when multiple models are loaded. Time is 120 Hz. Root keys contain Tick, Position, Rotation, Scale (X,Y,Z) and Ease (Linear, Smooth or Hold).")]
    public Task<TakeData> TimelineTemplate(string name,CancellationToken cancellationToken,bool skinned=false,string? mesh=null)=>Ui(()=>
    {
        var rig=Session.Project.Character;
        if (skinned && rig==null) throw new McpException("No skinned rig in the current game.");
        if (!skinned && mesh!=null) throw new McpException("Set skinned to true to choose a model.");
        if (skinned && mesh==null && rig!.Sources.Count>1)
            throw new McpException("Choose a mesh from studio_animations to identify the animated model.");
        ulong id=mesh==null ? 0 : Numeric(mesh);
        if (mesh!=null && rig?.SourceFor(id)==null) throw new McpException("Choose a mesh from an animated model.");
        var take=Take.New(name,skinned ? rig : null,id);
        take.Validate(rig);
        return DescribeTake(take);
    },cancellationToken);

    [McpServerTool(Name="studio_timelines",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("List saved takes in this trusted project. Local drafts stay private.")]
    public Task<ProjectTakes> Timelines(CancellationToken cancellationToken)=>SourceWork(()=>
        new ProjectTakes(new TakeLibrary(Session).List(cancellationToken)
            .Select(t=>new TakeSummary(t.Value.ToString("N"),t.Name)).ToArray()),cancellationToken);

    [McpServerTool(Name="studio_timeline",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Read validated timeline JSON and matching controller source digest. Modified controllers require local reconciliation.")]
    public Task<TakeData> Timeline(string timeline,CancellationToken cancellationToken)=>SourceWork(()=>
    {
        var saved=new TakeLibrary(Session).Open(TimelineId(timeline),cancellationToken);
        return DescribeTake(saved.Take,saved);
    },cancellationToken);

    [McpServerTool(Name="studio_publish_timeline",Destructive=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Generate a C# gameplay controller and immutable timeline from complete validated JSON. Supply the previous controller digest or 'absent' for a new take. Build scripts before attaching.")]
    public async Task<TakeData> PublishTimeline(string revision,string timeline,string digest,CancellationToken cancellationToken)
    {
        var library=new TakeLibrary(Session);
        var value=DecodeAsset<Take>(timeline,Take.Format);
        string target="Scripts/"+value.Type+".cs";
        Link.Target(target);
        var saved=await Ui(()=>
        {
            Editable(false);
            Session.Tools.RequireEditing(revision);
            if (host.Timeline.Busy || host.Timeline.Value.Id==value.Id && host.Timeline.Dirty)
                throw new McpException("Ask the creator to finish the open timeline draft first.");
            return Session.Activity.Run("Save animation take",job=>Task.Run(()=>
            {
                var prior=digest=="absent" ? null : library.Open(value.Id,job.Token);
                if (prior!=null && prior.Digest!=digest) throw new McpException("Stale controller. Inspect the timeline again.");
                return library.Publish(value,prior,revision,job.Token,()=>
                {
                    job.Committing("Writing controller");
                    Link.Publishing();
                });
            },job.Token),cancellationToken,actor:Link.Actor,target:target,revision:revision,
                estimate:2L<<20,exclusive:true,parent:Link.Parent);
        },cancellationToken).Unwrap();
        Link.Published(saved.Source);
        return DescribeTake(saved.Take,saved);
    }

    [McpServerTool(Name="studio_review_timeline",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Review the current compiled take for an actor. Returns exact script IDs that attaching it would replace.")]
    public Task<ControllerReview> ReviewTimeline(string revision,string id,string timeline,CancellationToken cancellationToken)=>
        SourceWork(()=>
        {
            var library=new TakeLibrary(Session);
            var saved=library.Open(TimelineId(timeline),cancellationToken);
            var change=library.Review(Numeric(id),saved,revision);
            return new ControllerReview(revision,id,timeline,saved.Digest,saved.Take.Script.ToString(),
                change.Remove.Select(i=>i.ToString()).ToArray(),change.After.Select(i=>i.ToString()).ToArray());
        },cancellationToken);

    [McpServerTool(Name="studio_attach_timeline",Destructive=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Attach the reviewed animation in one undo step. Supply the exact controller digest and ordered remove list, including an empty array when keeping all components.")]
    public Task<Snapshot> AttachTimeline(string revision,string id,string timeline,string digest,string[] remove,
        CancellationToken cancellationToken)=>SourceWork(()=>
    {
        var library=new TakeLibrary(Session);
        var saved=library.Open(TimelineId(timeline),cancellationToken);
        var change=library.Review(Numeric(id),saved,revision);
        if (saved.Digest!=digest || remove==null || !change.Remove.Select(i=>i.ToString()).SequenceEqual(remove))
            throw new McpException("Stale attachment. Inspect the exact replacements with studio_review_timeline.");
        library.Attach(saved,change);
        return Session.Tools.Status();
    },cancellationToken);
}
