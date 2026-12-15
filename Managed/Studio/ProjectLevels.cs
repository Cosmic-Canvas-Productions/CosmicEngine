using Cosmic.Tools;
using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;
using System.Globalization;
using System.IO;
using System.Windows;
using System.Windows.Threading;

namespace Cosmic.Studio;

internal sealed record LevelRow(string Id,string Name,bool Pinned);
internal sealed record LevelDirectory(string Revision,string Version,string? ActiveId,string? SavedDigest,
    bool Modified,bool CanSave,LevelRow[] Entries);
internal enum LevelOperation { Create, Rename, Open, Save }
internal sealed record LevelRequest(LevelOperation Operation,string Revision,string Version,
    uint Id=0,string Name="",bool Blank=false,string? SavedDigest=null);
internal sealed record LevelReceipt(string Id,string Revision,string Version,string? SavedDigest,bool Warning);

public partial class Shell
{
    private static string LevelNumber(uint id)=>id.ToString(CultureInfo.InvariantCulture);

    private GameWorkspace LevelProject()
    {
        Dispatcher.VerifyAccess();
        if (closed || Preparing || options.Workspace==null)
            throw new InvalidOperationException("Open a trusted game project first");
        return options.Workspace;
    }

    internal LevelDirectory ProjectLevels()
    {
        var game=LevelProject();
        lock (tools.Commands)
        {
            if (filePending) throw new InvalidOperationException("A document operation is pending");
            string revision=tools.Status().Revision;
            var edit=tools.EditLevels(game.Id,revision);
            var active=game.RegisteredDocument(edit,currentFile?.FileName);
            if (active!=edit.Document) active=null;
            bool pinned=active is >0 && edit.Index!.Get(active.Value).Sha256!=null;
            var entries=new LevelRow[1+(edit.Index?.Levels.Count ?? 0)];
            entries[0]=new("0","Start",false);
            if (edit.Index!=null)
            {
                int next=1;
                foreach (var level in edit.Index.Levels)
                    entries[next++]=new(LevelNumber(level.Id),level.Name,edit.Index.Get(level.Id).Sha256!=null);
            }
            return new(revision,edit.Version,active.HasValue ? LevelNumber(active.Value) : null,
                active.HasValue ? currentFile!.Digest : null,Outline.Read(project).SavedState!=saved,
                active.HasValue && !pinned,entries);
        }
    }

    // Only the dispatcher changes currentFile. The tools gate serializes
    // scene edits from the UI and MCP. No await or modal UI runs under it.
    internal async Task<LevelReceipt> ChangeLevel(LevelRequest request,CancellationToken cancel,
        Func<MessageBoxResult>? ask=null)
    {
        var game=LevelProject();
        string revision=request.Revision;
        string version=request.Version;
        uint id=request.Id;
        if (string.IsNullOrEmpty(version)) throw new McpException("Supply the inspected level list version");
        using var lifetime=CancellationTokenSource.CreateLinkedTokenSource(stop.Token,cancel);
        var token=lifetime.Token;
        token.ThrowIfCancellationRequested();
        LevelEdit edit;
        lock (tools.Commands)
        {
            if (Exporting || CheckpointPanelOpen || ModelPanelOpen || activeSource is { Modified:true } or { Busy:true })
                throw new InvalidOperationException("Finish the current operation before editing levels");
            edit=tools.EditLevels(game.Id,revision,version);
            BeginFile();
        }
        try
        {
            switch (request.Operation)
            {
            case LevelOperation.Open:
            {
                var path=game.LevelFile(edit,id);
                if (Unsaved)
                {
                    if (ask==null) throw new McpException("Save or undo edits before opening another level");
                    var answer=ask();
                    if (answer is not (MessageBoxResult.Yes or MessageBoxResult.No))
                        throw new OperationCanceledException();
                    if (answer==MessageBoxResult.Yes && !await SaveCurrent(edit.Revision,false,null))
                        throw new OperationCanceledException();
                }
                var opened=await LoadDocument(edit.Revision,path,null,false,token,revision);
                return new(LevelNumber(id),opened.State.Revision,version,currentFile!.Digest,false);
            }
            case LevelOperation.Save:
            {
                var file=currentFile;
                if (file==null || edit.Document!=id || game.RegisteredDocument(edit,file.FileName)!=id ||
                    request.SavedDigest!=file.Digest)
                    throw new McpException("Inspect the active level and its saved digest before writing");
                var write=await SaveRegistered(game,edit,revision,file,token);
                return new(LevelNumber(id),revision,version,write.Scene.Digest,write.Warning!=null);
            }
            case LevelOperation.Rename:
            case LevelOperation.Create:
            {
                bool rename=request.Operation==LevelOperation.Rename;
                if (rename && id==0) throw new McpException("Start keeps its name");
                var written=rename ?
                    await game.RenameLevel(tools,revision,version,id,request.Name,token) :
                    await game.CreateLevel(tools,revision,version,request.Name,request.Blank,token);
                if (!closed)
                {
                    RefreshScene(false);
                    if (rename && edit.Document==id && currentFile!=null)
                    {
                        caption=request.Name;
                        captionWithStar=null;
                    }
                    if (written.Warning!=null) Note("Level conflict",written.Warning,true);
                    else Note(rename ? "Renamed level" : "Created level",
                        request.Name+"   ·   ID "+LevelNumber(written.Id));
                }
                return new(LevelNumber(written.Id),written.State.Revision,written.Version,null,written.Warning!=null);
            }
            default: throw new ArgumentOutOfRangeException(nameof(request));
            }
        }
        finally { FinishFile(); }
    }

    // These tools operate only on canonical project IDs. No arbitrary
    // paths, pre-existing scene copies or recovery files can be written.
    internal sealed class LevelCommands(Shell shell)
    {
        private static uint Parse(string id)
        {
            if (!uint.TryParse(id,NumberStyles.None,CultureInfo.InvariantCulture,out uint value) ||
                id!=LevelNumber(value) || value==uint.MaxValue)
                throw new McpException("Supply a level ID from studio_levels");
            return value;
        }

        private async Task<T> OnUI<T>(Func<Task<T>> action,CancellationToken cancel)
        {
            try
            {
                return await shell.Dispatcher.InvokeAsync(action,DispatcherPriority.Background,cancel)
                    .Task.Unwrap().ConfigureAwait(false);
            }
            catch (McpException) { throw; }
            catch (OperationCanceledException) { throw; }
            catch (Exception error)
            {
                // In particular, IO exceptions include machine paths and
                // compiler or script diagnostics can contain source text.
                if (!shell.closed)
                    _=shell.Dispatcher.InvokeAsync(()=>{ if (!shell.closed) shell.Note("Levels",error.Message,true); });
                throw new McpException("Level operation failed. Inspect studio_levels and the Studio console.");
            }
        }

        private Task<LevelReceipt> Change(LevelRequest request,CancellationToken cancel)
        {
            if (!shell.options.AllowLevelWrites) throw new McpException("Level editing is disabled");
            return OnUI(()=>shell.ChangeLevel(request,cancel),cancel);
        }

        [McpServerTool(Name="studio_levels",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
        [Description("Inspect the trusted project's level list in edit mode. Start has ID 0. activeId and savedDigest are absent for an untitled scene, recovery or a copy. canSave describes the document. Writing requires permission. Reinspect after each change.")]
        public Task<LevelDirectory> Inspect(CancellationToken cancellationToken)=>
            OnUI(()=>Task.FromResult(shell.ProjectLevels()),cancellationToken);

        [McpServerTool(Name="studio_create_level",Destructive=false,OpenWorld=false,UseStructuredContent=true)]
        [Description("Create a registered level using the applied scene, or a blank scene with a camera when blank is true. Supply a unique name and revision and version from studio_levels. Keeps the current scene open. Existing checkpoints from a single scene will reopen in Start.")]
        public Task<LevelReceipt> Create(string revision,string version,string name,bool blank,
            CancellationToken cancellationToken)=>
            Change(new(LevelOperation.Create,revision,version,Name:name,Blank:blank),cancellationToken);

        [McpServerTool(Name="studio_rename_level",Destructive=false,OpenWorld=false,UseStructuredContent=true)]
        [Description("Rename a registered level without changing its ID or file. Use revision, version and a nonzero id from studio_levels. Start keeps its name.")]
        public Task<LevelReceipt> Rename(string revision,string version,string id,string name,
            CancellationToken cancellationToken)=>
            Change(new(LevelOperation.Rename,revision,version,Parse(id),name),cancellationToken);

        [McpServerTool(Name="studio_open_level",Destructive=true,OpenWorld=false,UseStructuredContent=true)]
        [Description("Open a registered level for editing and reset scene undo history. Refuses unsaved edits and local drafts. Use revision, version and id from studio_levels. Play begins in the opened level. Exports start at ID 0.")]
        public Task<LevelReceipt> Open(string revision,string version,string id,CancellationToken cancellationToken)=>
            Change(new(LevelOperation.Open,revision,version,Parse(id)),cancellationToken);

        [McpServerTool(Name="studio_save_level",Destructive=true,OpenWorld=false,UseStructuredContent=true)]
        [Description("Replace the open level's saved scene after checking its disk bytes. Supply revision, version, activeId as id and savedDigest from studio_levels. Cannot save copies, recoveries or pinned levels. A warning means inspect the local backup before continuing.")]
        public Task<LevelReceipt> Save(string revision,string version,string id,string savedDigest,
            CancellationToken cancellationToken)=>
            Change(new(LevelOperation.Save,revision,version,Parse(id),SavedDigest:savedDigest),cancellationToken);
    }
}
