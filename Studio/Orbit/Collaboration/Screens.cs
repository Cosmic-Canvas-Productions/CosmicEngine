using Cosmic.Tools;
using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;

namespace Cosmic.Studio;
internal sealed record AgentScreens(string[] Names);
internal sealed record ScreenRevision(string Name,string Fingerprint,string Part,string Relative,string? Digest,
    int Length,int Offset,int? Next,string Content);
internal sealed record ScreenSaved(string Name,string Fingerprint,string File,string Digest,int Controls);
internal sealed record ScreenPublished(string Name,string Fingerprint,string Script,string Path,string Digest,int Bytes,string? Warning);

internal sealed partial class OrbitAgent
{
    private static ScreenPart Part(string value)=>value switch
    {
        "layout"=>ScreenPart.Layout,"styles"=>ScreenPart.Styles,"theme"=>ScreenPart.Theme,
        _=>throw new McpException("Choose layout, styles or theme.")
    };
    [McpServerTool(Name="studio_screens",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("List saved project UI layouts, excluding drafts.")]
    public Task<AgentScreens> Screens(CancellationToken cancellationToken)=>
        SourceWork(()=>new AgentScreens(ProjectGame.ScreenNames()),cancellationToken);

    [McpServerTool(Name="studio_screen_source",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Read the saved layout, styles or theme of a named screen. The fingerprint covers all three sources. A missing file has no digest. Pages use UTF-16 offsets.")]
    public Task<ScreenRevision> ScreenSource(string name,CancellationToken cancellationToken,string part="layout",int offset=0,int limit=16384)=>
        SourceWork(()=>
        {
            var screen=ProjectGame.ReadScreen(name);
            var file=screen[Part(part)];
            string text=file.Text ?? "";
            if (limit is <2 or >32768 || offset<0 || offset>text.Length || offset<text.Length && char.IsLowSurrogate(text[offset]))
                throw new McpException("Use a valid character offset and limit.");
            int end=Math.Min(offset+limit,text.Length);
            if (end<text.Length && char.IsLowSurrogate(text[end])) --end;
            return new ScreenRevision(name,screen.Fingerprint,part,file.Relative,file.Digest,text.Length,offset,
                end==text.Length ? null : end,text[offset..end]);
        },cancellationToken);

    [McpServerTool(Name="studio_write_screen",Destructive=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Validate the complete XML screen and save one layout, styles or theme file by exact revision and fingerprint. Use fingerprint 'absent' only to create a new layout. No generated game code is written here.")]
    public Task<ScreenSaved> WriteScreen(string revision,string name,string fingerprint,string content,
        CancellationToken cancellationToken,string part="layout")=>SourceWork(()=>
    {
        var game=ProjectGame;
        Session.Tools.RequireEditing(revision);
        var screen=game.ReadScreen(name);
        var kind=Part(part);
        if (fingerprint=="absent" ? kind!=ScreenPart.Layout || screen.Layout.Text!=null || screen.Styles.Text!=null ||
            screen.Theme.Text!=null : screen.Fingerprint!=fingerprint)
            throw new McpException("Stale UI sources. Inspect all three parts again.");
        string? Value(ScreenPart key)=>kind==key ? content : screen[key].Text;
        var document=new UiDocument(Value(ScreenPart.Layout) ?? throw new McpException("Create the layout first."),
            screen.Layout.Relative,Value(ScreenPart.Styles),Value(ScreenPart.Theme));
        Link.Target(screen[kind].Relative);
        var written=game.SaveScreen(screen,kind,content,cancellationToken,()=>Session.Tools.RequireEditing(revision));
        Link.Published(written[kind].Relative);
        return new ScreenSaved(name,written.Fingerprint,written[kind].Relative,written[kind].Digest!,document.Component.Count);
    },cancellationToken);

    [McpServerTool(Name="studio_publish_screen",Destructive=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Cook an exact screen for the native player and generate its C# component. Pass the saved fingerprint and current digest of Scripts/Screen_<Name>.cs or 'absent'. Build game scripts before attaching.")]
    public Task<ScreenPublished> PublishScreen(string revision,string name,string fingerprint,string scriptDigest,
        CancellationToken cancellationToken)=>SourceWork(()=>
    {
        Session.Tools.RequireEditing(revision);
        var files=ProjectGame.ReadScreen(name);
        if (files.Fingerprint!=fingerprint) throw new McpException("Stale screen sources.");
        var library=new ScreenLibrary(Session);
        var output=library.Review(files,cancellationToken);
        if (scriptDigest!=(output.Previous ?? "absent")) throw new McpException("Generated script changed. Inspect studio_project_status.");
        Link.Target(files.Script);
        var saved=library.Publish(files,output,revision,cancellationToken);
        Link.Published(saved.Path);
        return new ScreenPublished(name,fingerprint,output.Id.ToString(),saved.Path,saved.Digest,output.Bytes,saved.Warning);
    },cancellationToken);

    [McpServerTool(Name="studio_attach_screen",Destructive=false,OpenWorld=false,UseStructuredContent=true)]
    [Description("Attach the compiled, up-to-date screen component to a scene object. Preserves its other scripts and fields.")]
    public Task<Snapshot> AttachScreen(string revision,string name,string id,CancellationToken cancellationToken)=>SourceWork(()=>
    {
        var files=ProjectGame.ReadScreen(name);
        new ScreenLibrary(Session).Attach(files,Numeric(id),revision);
        return Session.Tools.Status();
    },cancellationToken);
}
