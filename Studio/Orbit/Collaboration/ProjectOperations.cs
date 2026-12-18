using Cosmic.Tools;
using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;

namespace Cosmic.Studio;
internal sealed record LevelRow(string Id,string Name,bool Pinned);
internal sealed record LevelDirectory(string Revision,string Version,string? ActiveId,string? SavedDigest,
    bool Modified,bool CanSave,LevelRow[] Entries);
internal sealed record LevelReceipt(string Id,string Revision,string Version,string? SavedDigest,bool Warning);
internal sealed record ExportPlan(string Name,string Revision,string Sources,bool Modified,bool Packed,int Levels,
    string EditLevelId,StreamEstimate? StreamingCosts,GameAnimation? Animation=null,string? AudioHash=null,
    WindowsProfile? Profile=null,string? SettingsDigest=null,string? Problem=null)
{
    public GameStreaming? StreamingDefaults=>Packed && Animation==null && Levels>0 ? GameStreaming.Default : null;
}
internal sealed record ExportReceipt(string Directory,string Name,string Revision,string Sources,string Manifest,
    int Files,long Bytes,bool Packed,bool Physics,double Milliseconds,GameStreaming? Streaming,GameAnimation? Animation=null,string? AudioHash=null,
    string? Profile=null,string? Settings=null);

internal sealed partial class OrbitAgent
{
    private GameWorkspace ProjectGame=>Session.Game ?? throw new McpException("Open a trusted game project first.");
    private GameWorkspace Editable(bool guardDrafts)
    {
        if (Session.Writing || Session.Compiling || !Session.Ready || Session.Project.State.Playing ||
            host.Packages.Busy || host.Levels.Busy || host.Extensions.Safe)
            throw new McpException("Stop Play and finish active operations first.");
        if (guardDrafts && (Session.Edits.Pending>0 || host.Extensions.Drafts.Count>0 || host.Materials.Dirty ||
            host.Designer.Dirty || host.Timeline.Dirty || host.Physics.Dirty || host.Scripts.Dirty || host.Scripts.Busy ||
            host.Builds.Dirty || host.Builds.Busy))
            throw new McpException("Review pending drafts in Studio before continuing.");
        return ProjectGame;
    }

    private LevelDirectory LevelStatus()
    {
        var game=ProjectGame;
        if (Session.Writing) throw new McpException("Wait for the current file operation.");
        string revision=Session.Tools.Status().Revision;
        var edit=Session.Tools.EditLevels(game.Id,revision);
        var active=game.RegisteredDocument(edit,Session.Document?.FileName);
        if (active!=edit.Document) active=null;
        bool pinned=active is >0 && edit.Index!.Get(active.Value).Sha256!=null;
        var list=new List<LevelRow>{new("0","Start",false)};
        if (edit.Index!=null) foreach (var level in edit.Index.Levels)
            list.Add(new(level.Id.ToString(),level.Name,edit.Index.Get(level.Id).Sha256!=null));
        return new(revision,edit.Version,active?.ToString(),active.HasValue ? Session.Document?.Digest : null,
            Session.Dirty,active.HasValue && !pinned,list.ToArray());
    }
    private LevelEdit LevelsAt(string revision,string version,bool guardDrafts=false)
    {
        if (string.IsNullOrEmpty(version)) throw new McpException("Supply the inspected level list version.");
        return Session.Tools.EditLevels(Editable(guardDrafts).Id,revision,version);
    }

    [McpServerTool(Name="studio_levels",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Inspect registered levels at the current edit revision. Start is 0. Supply both revision and version on level operations and refresh after each change.")]
    public Task<LevelDirectory> Levels(CancellationToken cancellationToken)=>Ui(LevelStatus,cancellationToken);

    private async Task<LevelReceipt> PublishLevel(string revision,string version,uint? id,string name,bool blank,CancellationToken cancel)
    {
        var call=await Ui(()=>
        {
            var edit=LevelsAt(revision,version,!blank && id==null);
            if (id==0) throw new McpException("Start keeps its name.");
            if (!blank && id==null) Link.ConfirmSave(revision);
            var game=ProjectGame;
            var provenance=id==null && !blank ? Session.Placements.Snapshot() : [];
            Link.Target("Assets/Levels");
            var work=Session.Activity.Run(id!=null ? "Rename level" : blank ? "Create level" : "Copy level",
                job=>id.HasValue ? game.RenameLevel(Session.Tools,revision,edit.Version,id.Value,name,job.Token) :
                    game.CreateLevel(Session.Tools,revision,edit.Version,name,blank,job.Token),cancel,Link.Actor,
                target:Path.Combine(game.Root,"Assets","Levels"),estimate:blank || id!=null ? 65536 : 8L<<20,
                exclusive:true,revision:revision,summary:r=>"Registered level #"+r.Id,parent:Link.Parent);
            return (work,provenance);
        },cancel);
        var change=await call.work;
        Link.Published("Assets/Levels · #"+change.Id);
        if (change.Warning==null && call.provenance.Length>0)
        {
            var edit=Session.Tools.EditLevels(ProjectGame.Id,change.State.Revision,change.Version);
            var disk=await Task.Run(()=>ProjectGame.ReadLevel(edit,change.Id).Scene,cancel);
            await Session.Placements.Remember(disk,call.provenance);
        }
        return new(change.Id.ToString(),change.State.Revision,change.Version,null,change.Warning!=null);
    }

    [McpServerTool(Name="studio_create_level",Destructive=false,OpenWorld=false,UseStructuredContent=true)]
    [Description("Register a new level without switching documents. Blank creates a level with a camera. Otherwise copy the committed scene after checking local edits.")]
    public Task<LevelReceipt> CreateLevel(string revision,string version,string name,bool blank,CancellationToken cancellationToken)=>
        PublishLevel(revision,version,null,name,blank,cancellationToken);

    [McpServerTool(Name="studio_rename_level",Destructive=false,OpenWorld=false,UseStructuredContent=true)]
    [Description("Rename a nonzero registered level, preserving its file and ID.")]
    public Task<LevelReceipt> RenameLevel(string revision,string version,string id,string name,CancellationToken cancellationToken)=>
        PublishLevel(revision,version,checked((uint)Numeric(id)),name,false,cancellationToken);

    [McpServerTool(Name="studio_open_level",Destructive=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Open a registered level when the current scene is saved and local drafts are clear. Resets scene undo history. Play starts here, exports start at 0.")]
    public async Task<LevelReceipt> OpenLevel(string revision,string version,string id,CancellationToken cancellationToken)
    {
        var task=await Ui(()=>
        {
            var edit=LevelsAt(revision,version,true);
            string path=ProjectGame.LevelFile(edit,checked((uint)Numeric(id)));
            Link.Target(Path.GetFileName(path));
            return Session.Open(path,cancel:cancellationToken);
        },cancellationToken);
        await task;
        var now=await Levels(cancellationToken);
        return new(id,now.Revision,now.Version,now.SavedDigest,false);
    }

    [McpServerTool(Name="studio_save_level",Destructive=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Save the active registered level after checking revision, version, level ID and the saved digest from studio_levels. Local unsaved work and pinned levels are protected.")]
    public async Task<LevelReceipt> SaveLevel(string revision,string version,string id,string savedDigest,CancellationToken cancellationToken)
    {
        var task=await Ui(()=>
        {
            _=LevelsAt(revision,version);
            var now=LevelStatus();
            if (!now.CanSave || now.ActiveId!=id || now.SavedDigest!=savedDigest)
                throw new McpException("Stale saved digest or level. Inspect studio_levels.");
            Link.ConfirmSave(revision);
            Link.Target("Level #"+id);
            return Session.Save(cancel:cancellationToken,remote:true);
        },cancellationToken);
        await task;
        Link.Published("Level #"+id);
        var saved=await Levels(cancellationToken);
        return new(id,revision,version,saved.SavedDigest,false);
    }

    private readonly SemaphoreSlim plans=new(1,1);
    [McpServerTool(Name="studio_export_info",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Inspect exact revision and saved source digest for a Windows build, including registered levels and the sound bank. Optionally estimate streaming requirements. No build is started.")]
    public async Task<ExportPlan> InspectExport(CancellationToken cancellationToken,bool measureStreaming=false,string? profile=null)
    {
        await plans.WaitAsync(cancellationToken);
        try
        {
            return await Ui(()=>
            {
                _=Editable(true);
                return host.ReviewExport(profile,measureStreaming,cancellationToken);
            },cancellationToken).Unwrap();
        }
        finally {plans.Release();}
    }

    [McpServerTool(Name="studio_export_game",Destructive=false,OpenWorld=true,UseStructuredContent=true)]
    [Description("Compile, verify and publish a fresh Windows x64 game under Builds. This executes trusted game build logic. Use exact revision and sources from studio_export_info. Output cannot replace existing builds.")]
    public async Task<ExportReceipt> Export(string revision,string sources,CancellationToken cancellationToken,GameStreaming? streaming=null,string? profile=null)
    {
        if (string.IsNullOrWhiteSpace(sources)) throw new McpException("Supply the inspected source digest.");
        streaming?.Validate();
        ExportStep? phase=null;
        try
        {
            var task=await Ui(()=>
            {
                var game=Editable(true);
                Link.ConfirmSave(revision);
                var path=game.NextExport();
                Link.Target("Builds/"+Path.GetFileName(path));
                return host.ExportTo(path,cancellationToken,revision,sources,streaming,Link,profile,
                    Session.Options.Check==null ? null : step=>phase=step);
            },cancellationToken);
            var result=await task;
            string relative="Builds/"+Path.GetFileName(result.Directory);
            Link.Published(relative);
            return new(relative,result.Name,result.Revision,result.Sources,result.Manifest,result.Files,result.Bytes,
                result.Packed,result.Physics,result.Milliseconds,result.Streaming,result.Animation,result.AudioHash,result.Profile,result.Settings);
        }
        catch (McpException) {throw;}
        catch (OperationCanceledException) {throw;}
        catch (Exception e)
        {
            // Diagnostics may contain source text and local paths. The test
            // transcript gets only the phase and the numeric failure code.
            if (phase.HasValue) Console.Error.WriteLine($"Export check failed during {phase} (0x{e.HResult:X8})");
            throw new McpException("Windows export failed. Check Activity in Studio.");
        }
    }

    [McpServerTool(Name="studio_build_profiles",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Inspect named Windows export profiles and their exact saved digest, or defaults when absent.")]
    public Task<WindowsSettingsFile> Profiles(CancellationToken cancellationToken)=>
        SourceWork(()=>GameWorkspace.ReadProfiles(ProjectGame.Root),cancellationToken);

    [McpServerTool(Name="studio_write_profiles",Destructive=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Replace shared Windows profiles at the current edit revision and settings digest. Requires a separate shared settings grant. Existing builds are never changed.")]
    public Task<WindowsSettingsFile> WriteProfiles(string revision,string digest,WindowsSettings settings,CancellationToken cancellationToken)=>
        Ui(()=>
        {
            _=Editable(true);
            if (settings==null) throw new McpException("Provide build profiles.");
            Link.Target(GameWorkspace.WindowsFile);
            return host.Builds.AgentWrite(settings,digest,revision,cancellationToken,Link);
        },cancellationToken).Unwrap();
}
