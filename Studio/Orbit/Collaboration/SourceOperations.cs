using Cosmic.Tools;
using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;
using System.Security.Cryptography;
using System.Text;

namespace Cosmic.Studio;
internal sealed record AgentProject(string Name,Guid Project,Snapshot State,string? Sources,string? Active,string? Accepted,
    bool EditableModels,bool TrustedCode,bool Safe,string Document);
internal sealed record EditorInventory(string Digest,ScriptFile[] Files,string[] Tools,bool Building,string? Diagnostics);
internal sealed record EditorReload(bool Succeeded,EditorInventory Status);
internal sealed record StageReceipt(bool Succeeded,string Sources,string? Compiled,double Milliseconds,string? Error,string? Output);

internal sealed partial class Session
{
    internal async Task<T> AgentBuild<T>(string revision,AgentLink agent,Func<ActivityJob,Task<T>> build,
        Func<T,bool> success,CancellationToken cancel)
    {
        if (!Ready || Writing || Compiling || Extensions?.Safe==true || Tools.Status().Revision!=revision || Game==null)
            throw new InvalidOperationException("Stale revision or a build is already active.");
        Compiling=true;
        try
        {
            return await Activity.Run("Build game scripts",job=>
            {
                job.Update("Compiling C#");
                return build(job);
            },cancel,actor:agent.Actor,target:Game.Scripts,estimate:64L<<20,exclusive:true,revision:revision,
                summary:result=>success(result) ? "Compiled game scripts" : "Build failed · inspect diagnostics",
                success:success,parent:agent.Parent);
        }
        finally {Compiling=false;Refresh();}
    }
}

internal sealed partial class OrbitAgent
{
    private static readonly UTF8Encoding StrictText=new(false,true);
    private static string Digest(byte[] bytes)=>Convert.ToHexString(SHA256.HashData(bytes));
    private static string? Clip(string? text,int max=16384)=>text?.Length>max ? text[..max] : text;
    private static async Task<T> SourceWork<T>(Func<T> action,CancellationToken cancel)
    {
        try {return await Task.Run(action,cancel);}
        catch (Exception e) when (e is IOException or InvalidOperationException or UnauthorizedAccessException or ArgumentException or InvalidDataException)
        {throw new McpException(e.Message,e);}
    }
    [McpServerTool(Name="studio_project",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Inspect project identity, document and active game. Build permission exposes the aggregate source digest. Reading files requires separate authorization.")]
    public async Task<AgentProject> ProjectStatus(CancellationToken cancellationToken)
    {
        var game=ProjectGame;
        string? sources=Link.Has(AgentAccess.Build) || Link.Has(AgentAccess.ReadSource)
            ? await SourceWork(()=>game.Capture(cancellationToken).Digest,cancellationToken) : null;
        return await Ui(()=>new AgentProject(game.Name,game.Id,Session.Tools.Status(),sources,Session.ActiveCode,game.AcceptedSources,
            game.EditableLibrary,!host.Extensions.Safe,host.Extensions.Safe,Session.SceneTitle),cancellationToken);
    }

    [McpServerTool(Name="studio_write_script",Destructive=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Replace a listed C# file by exact project path and byte digest. Requires a stopped revision or an exact paused Play revision. While playing the project watcher can compile this code for activation after Stop.")]
    public Task<ScriptSave> WriteCode(string revision,string path,string digest,string content,CancellationToken cancellationToken)=>
        SourceWork(()=>
        {
            void Check()
            {
                host.Scripts.RequireNoDraft(path);
                lock(Session.Tools.Commands)
                {
                    var state=Session.Tools.Status();
                    if (state.Revision!=revision || state.Playing && (!Link.Has(AgentAccess.Play) || Session.Player.Stream.Running))
                        throw new McpException("Use a fresh stopped revision or pause this Play session with Play permission.");
                }
            }
            Check();
            var value=ProjectGame.WriteScript(path,digest,content,cancellationToken,Check);
            Link.Published(value.Path);
            return value;
        },cancellationToken);

    [McpServerTool(Name="studio_build_scripts",Destructive=true,OpenWorld=true,UseStructuredContent=true)]
    [Description("Build and activate trusted game C# in Edit. Use the exact revision and source digest from studio_project. Failed builds leave the current runtime available. Compiler text requires source permission.")]
    public async Task<ProjectBuild> BuildScripts(string revision,string sources,CancellationToken cancellationToken,bool force=false)
    {
        var task=await Ui(()=>
        {
            var game=Editable(false);
            Session.Tools.RequireEditing(revision);
            return Session.AgentBuild(revision,Link,
                job=>game.Build(Session.Tools,revision,sources,job.Token,force),result=>result.Succeeded,cancellationToken);
        },cancellationToken);
        var value=await task;
        return Link.Has(AgentAccess.ReadSource) ? value : value with {Output="",Issue=value.Succeeded ? null : "Compilation failed."};
    }

    [McpServerTool(Name="studio_stage_scripts",Destructive=false,OpenWorld=true,UseStructuredContent=true)]
    [Description("Compile a specific trusted game source digest for the current Play generation. Activation requires a compatible stopped document and unchanged source. Source permission is required for compiler output.")]
    public async Task<StageReceipt> Stage(string revision,string sources,CancellationToken cancellationToken)
    {
        var task=await Ui(()=>
        {
            if (!Session.State.Playing) throw new McpException("Begin Play before staging code.");
            var run=Session.Tools.RunIdentity;
            return Session.AgentBuild(revision,Link,
                job=>ProjectGame.Stage(Session.Tools,run,sources,job.Token),result=>result.Succeeded,cancellationToken);
        },cancellationToken);
        var result=await task;
        bool read=Link.Has(AgentAccess.ReadSource);
        return new(result.Succeeded,result.Sources,result.Compiled,result.Milliseconds,read ? result.Error :
            result.Succeeded ? null : "Compilation failed.",read ? Clip(result.Output,65536) : null);
    }

    private EditorSnapshot Local(CancellationToken cancel)
    {
        if (!Link.Has(AgentAccess.EditorSource)) throw new McpException("Editor source access is disabled.");
        return host.Scripts.Files.Local(cancel);
    }

    [McpServerTool(Name="studio_editor_status",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("List trusted local Editor C# files, exact SHA-256 digests, registered tool IDs and compilation diagnostics. Package sources are excluded.")]
    public async Task<EditorInventory> EditorStatus(CancellationToken cancellationToken)
    {
        var inventory=await SourceWork(()=>
        {
            var snapshot=Local(cancellationToken);
            return (snapshot.Digest,files:snapshot.Sources.Select(p=>new ScriptFile("Editor/"+p.Key,p.Value.Length,Digest(p.Value))).ToArray());
        },cancellationToken);
        return await Ui(()=>new EditorInventory(inventory.Digest,inventory.files,
            host.Extensions.Tools.Where(x=>x.Origin=="local").Select(x=>x.Id).ToArray(),
            host.Extensions.Busy,Clip(host.Extensions.Diagnostics)),cancellationToken);
    }

    [McpServerTool(Name="studio_editor_source",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Read one local UTF-8 Editor C# file, using an exact relative path and digest from studio_editor_status. Pages contain up to 32768 UTF-16 code units.")]
    public Task<ScriptSourcePage> EditorSource(string path,string digest,CancellationToken cancellationToken,int offset=0,int limit=16384)=>
        SourceWork(()=>
        {
            var snapshot=Local(cancellationToken);
            if (!path.StartsWith("Editor/",StringComparison.Ordinal) || !snapshot.Sources.TryGetValue(path[7..],out var bytes) || digest!=Digest(bytes))
                throw new McpException("Editor source changed or unknown. Inspect studio_editor_status.");
            string text=StrictText.GetString(bytes).TrimStart('\ufeff');
            if (offset<0 || offset>text.Length || limit is <2 or >32768 || offset<text.Length && char.IsLowSurrogate(text[offset]))
                throw new McpException("Use a valid source offset and limit.");
            int end=Math.Min(text.Length,offset+limit);
            if (end<text.Length && char.IsLowSurrogate(text[end])) --end;
            return new ScriptSourcePage(path,digest,offset,text.Length,end==text.Length ? null : end,text[offset..end]);
        },cancellationToken);

    [McpServerTool(Name="studio_write_editor",Destructive=true,OpenWorld=true,UseStructuredContent=true)]
    [Description("Write Editor/<Name>.cs. This grants full in-process code execution. Requires the exact edit revision and source digest, or 'absent' for a new file. Use a simple type name starting with A–Z. Local tool reload can run automatically.")]
    public Task<ScriptSave> WriteEditor(string revision,string name,string digest,string content,CancellationToken cancellationToken)=>
        SourceWork(()=>
        {
            GameWorkspace.CheckName(name);
            string relative="Editor/"+name+".cs";
            void Check()
            {
                if (!Link.Has(AgentAccess.EditorSource)) throw new McpException("Editor source access is disabled.");
                host.Scripts.RequireNoDraft(relative);
                Session.Tools.RequireEditing(revision);
            }
            Check();
            var value=host.Scripts.Files.WriteTool(relative,digest,content,cancellationToken,Check);
            Link.Published(relative);
            return value;
        },cancellationToken);

    [McpServerTool(Name="studio_reload_editor",Destructive=true,OpenWorld=true,UseStructuredContent=true)]
    [Description("Compile and activate the inspected local editor snapshot. This executes trusted code. Use its aggregate digest from studio_editor_status. Keep the prior registrations on a failed build.")]
    public async Task<EditorReload> ReloadEditor(string revision,string digest,CancellationToken cancellationToken)
    {
        var snapshot=await SourceWork(()=>Local(cancellationToken),cancellationToken);
        if (snapshot.Digest!=digest) throw new McpException("Stale editor snapshot.");
        var task=await Ui(()=>
        {
            Session.Tools.RequireEditing(revision);
            return host.Extensions.Reload(cancel:cancellationToken);
        },cancellationToken);
        bool applied=await task;
        cancellationToken.ThrowIfCancellationRequested();
        var result=await EditorStatus(cancellationToken);
        if (result.Digest!=digest) throw new McpException("Editor source changed during compilation.");
        return new(applied && result.Diagnostics==null && !result.Building,result);
    }
}
