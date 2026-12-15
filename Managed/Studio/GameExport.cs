using Cosmic.Tools;
using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;
using System.IO;
using System.Windows;
using System.Windows.Threading;

namespace Cosmic.Studio;

internal sealed record ExportPlan(string Name,string Revision,string Sources,bool Modified,bool Packed,int Levels,
    string EditLevelId,StreamEstimate? StreamingCosts,GameAnimation? Animation=null,string? AudioHash=null)
{
    public GameStreaming? StreamingDefaults=>Packed && Animation==null && Levels>0 ? GameStreaming.Default : null;
}
internal sealed record ExportReceipt(string Directory,string Name,string Revision,string Sources,string Manifest,
    int Files,long Bytes,bool Packed,bool Physics,double Milliseconds,GameStreaming? Streaming,GameAnimation? Animation=null,string? AudioHash=null);

public partial class Shell
{
    private SourceEditor? activeSource;
    private readonly SemaphoreSlim exportReaders=new(1,1);
    // The task we join at shutdown has no dependency on the dispatcher.
    // The window and the MCP server use the same single writer.
    private Task<ExportedGame>? activeExport;
    internal bool Exporting=>activeExport is { IsCompleted:false };

    private GameWorkspace CheckExport()
    {
        Dispatcher.VerifyAccess();
        if (closed || Preparing || options.Workspace==null)
            throw new InvalidOperationException("Open a trusted game project to export");
        if (Exporting) throw new InvalidOperationException("An export is already running");
        if (activeSource is { Modified:true } or { Busy:true })
            throw new InvalidOperationException("Save or discard the C# draft before exporting");
        if (PhysicsPending)
            throw new InvalidOperationException("Apply or discard the scene physics draft before exporting");
        if (InspectorPending || draftReview)
            throw new InvalidOperationException("Apply or discard the inspector draft before exporting");
        if (!CanEditCode) throw new InvalidOperationException("Finish the current operation and return to edit mode");
        return options.Workspace;
    }

    private void OpenExport()
    {
        try
        {
            var game=CheckExport();
            using var view=new ExportForm(this,game);
            var dialog=Popup(view,"Export game",670,game.EditableLibrary && project.GameLevels.Count>0 ? 640 : 489,true);
            view.Connect(dialog);
            dialog.ShowDialog();
        }
        catch (Exception error) { if (!closed) Error(error); }
    }

    internal async Task<ExportPlan> PlanExport(CancellationToken cancel,bool measureStreaming=false)
    {
        var game=CheckExport();
        string revision;
        bool dirty;
        lock (tools.Commands)
        {
            var status=tools.Status();
            tools.RequireEditing(status.Revision);
            revision=status.Revision;
            dirty=Outline.Read(project).SavedState!=saved;
        }
        using var lifetime=CancellationTokenSource.CreateLinkedTokenSource(stop.Token,cancel);
        var token=lifetime.Token;
        await exportReaders.WaitAsync(token).ConfigureAwait(false);
        try
        {
            var registry=tools.ExportLevels(revision);
            var files=await Task.Run(()=>game.PlanBuild(tools,revision,registry,measureStreaming,token),token)
                .ConfigureAwait(false);
            return new(game.Name,revision,files.Digest,dirty,game.Imported,files.Levels.Length,
                files.Document.ToString(System.Globalization.CultureInfo.InvariantCulture),files.Estimate,game.Animation,files.Audio);
        }
        finally { exportReaders.Release(); }
    }

    internal Task<ExportedGame> ExportGame(string revision,string sources,string? target,
        CancellationToken cancel,Action<ExportStep>? report=null,GameStreaming? streaming=null)
    {
        var game=CheckExport();
        cancel.ThrowIfCancellationRequested();
        tools.RequireEditing(revision);
        ArgumentException.ThrowIfNullOrWhiteSpace(sources);
        var task=Run(game,target ?? game.NextExport(),stop.Token);
        activeExport=task;
        ButtonStates();
        Note("Export","Preparing Windows game…");
        _=Notify(task);
        return task;

        async Task<ExportedGame> Run(GameWorkspace workspace,string path,CancellationToken shutdown)
        {
            using var lifetime=CancellationTokenSource.CreateLinkedTokenSource(cancel,shutdown);
            return await workspace.Export(tools,revision,sources,path,lifetime.Token,report,streaming).ConfigureAwait(false);
        }

        // Send one completion to the local UI. A canceled or stale export
        // never takes publication rights away from a newer request.
        async Task Notify(Task<ExportedGame> work)
        {
            string message;
            bool failed=false;
            try { message="Windows game ready   ·   "+(await work.ConfigureAwait(false)).Directory; }
            catch (OperationCanceledException) { message="Export canceled"; }
            catch (Exception error)
            {
                failed=true;
                message=error.Message;
                // The MCP launcher can read standard error. Keep compiler
                // output in the local console and the operator's dialog.
                if (!options.Stdio && !closed && error is not McpException) Console.Error.WriteLine(error.Message);
            }
            if (closed) return;
            _=Dispatcher.InvokeAsync(()=>
            {
                if (closed || activeExport!=work) return;
                activeExport=null;
                ButtonStates();
                Note("Export",message,failed);
            });
        }
    }

    private void FinishExport()
    {
        var job=activeExport;
        if (job==null) return;
        try { job.GetAwaiter().GetResult(); }
        catch (OperationCanceledException) { }
        // Closing seals the command gate before disposing the UI. A
        // concurrent command may therefore fail before its token fires.
        catch (McpException) { }
        catch (Exception) when (job.IsFaulted) { /* Observed by Notify. */ }
    }

    // Export has its own capability. Never let a client choose a path,
    // pass compiler flags, replace a build or read source through a log.
    internal sealed class ExportCommands(Shell shell)
    {
        private Task<T> OnUI<T>(Func<Task<T>> action,CancellationToken cancel)=>
            shell.Dispatcher.InvokeAsync(action,DispatcherPriority.Background,cancel).Task.Unwrap();

        [McpServerTool(Name="studio_export_info",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
        [Description("Inspect the trusted project's current edit revision and digest of saved C#, registered levels, any character pack and loaded sound bank. Modified means the scene includes applied edits that have not been saved. Finish local drafts and stop play first. editLevelId identifies the scene that includes live edits. The game always starts at ID 0. This tool cannot read individual sources.")]
        public async Task<ExportPlan> Inspect(CancellationToken cancellationToken,
            [Description("Measure CPU and upload requirements for an imported multi-level game. streamingCosts reports exact bytes and minimum whole MiB for any transition and full preload. An estimate does not compile code or create a build. GPU usage depends on the device.")]
            bool measureStreaming=false)
        {
            try { return await OnUI(()=>shell.PlanExport(cancellationToken,measureStreaming),cancellationToken).ConfigureAwait(false); }
            catch (InvalidOperationException e) { throw new McpException(e.Message,e); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException)
            { throw new McpException("Could not read the selected game project",e); }
        }

        [McpServerTool(Name="studio_export_game",Destructive=false,OpenWorld=true,UseStructuredContent=true)]
        [Description("Compile a trusted Windows x64 game from the live committed scene, registered levels and saved C# files. This executes the project build and loads game code during verification. Supply exact revision and sources from studio_export_info. Creates a fresh directory under the project's Builds folder, without changing the open scene. Returns a project-relative directory and manifest SHA-256 digest.")]
        public async Task<ExportReceipt> Export(string revision,string sources,CancellationToken cancellationToken,
            [Description("Optional MiB limits from studio_export_info.streamingDefaults for multi-level model projects. Supply all four values. CPU assets include both levels, upload limits staging, GPU covers renderer allocations. Set preload to zero for on-demand loading. Omit for a regular packed game.")]
            GameStreaming? streaming=null)
        {
            ExportStep? phase=null;
            try
            {
                if (streaming!=null)
                {
                    try { streaming.Validate(); }
                    catch (InvalidDataException error) { throw new McpException(error.Message); }
                }
                var game=await OnUI(()=>shell.ExportGame(revision,sources,null,cancellationToken,
                    shell.options.Check==null ? null : step=>phase=step,streaming),cancellationToken)
                    .ConfigureAwait(false);
                return new("Builds/"+Path.GetFileName(game.Directory),game.Name,game.Revision,game.Sources,
                    game.Manifest,game.Files,game.Bytes,game.Packed,game.Physics,game.Milliseconds,game.Streaming,game.Animation,game.AudioHash);
            }
            catch (McpException) { throw; }
            catch (OperationCanceledException) { throw; }
            catch (Exception error)
            {
                // In check mode the harness can record the failed operation,
                // without logging paths, compiler output or arbitrary messages.
                if (phase.HasValue)
                    Console.Error.WriteLine($"Export check failed during {phase} (0x{error.HResult:X8})");
                // Full build output is visible only to the local operator.
                throw new McpException("Export failed. Inspect studio_export_info and the local Studio console.");
            }
        }
    }
}
