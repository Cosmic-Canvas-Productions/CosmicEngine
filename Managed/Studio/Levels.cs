using Cosmic.Tools;
using System.Diagnostics;
using System.Windows.Threading;

namespace Cosmic.Studio;

public partial class Shell
{
    private CancellationTokenSource? levelCancellation;
    private string? levelTitle;
    private (Outline Index,HashSet<ulong> Collapsed,string Query,object? Tip)? homeTree;

    // In-place outline patches are scoped to one document. Keep fold state
    // and name filters with their owner, even for equal IDs in both worlds.
    private Outline? SwitchHierarchy(SceneState next,Versions version,Outline? prepared,bool force)
    {
        if (force)
        {
            homeTree=null;
            levelTitle=null;
            return prepared;
        }
        pendingSearch=null;
        switching=true;
        try
        {
            if (next.InLevel)
            {
                homeTree??=(index,collapsed,Search.Text,TitleText.ToolTip);
                if (next.LevelId is uint id)
                {
                    string name=id==0 ? "Start" : project.GameLevels.First(x=>x.Id==id).Name;
                    levelTitle=caption+(Unsaved ? "  *" : "")+"   /   "+name;
                    TitleText.ToolTip=levelTitle;
                }
                collapsed=new(ObjectIdComparer.Instance);
                Search.Clear();
            }
            else if (homeTree is { } home)
            {
                homeTree=null;
                levelTitle=null;
                TitleText.ToolTip=home.Tip;
                collapsed=home.Collapsed;
                Search.Text=home.Query;
                // The old play outline can include dormant prefab copies.
                // Reuse it only if the editor has precisely the same layout.
                if (home.Index.Version==version && home.Index.Objects.Count==next.Count)
                    prepared=home.Index;
            }
        }
        finally { switching=false; }
        drag=null;
        orbit=null;
        Viewport.ReleaseMouseCapture();
        return prepared;
    }

    private async Task RequestLevel()
    {
        if (levelCancellation!=null)
        {
            levelCancellation.Cancel();
            ButtonStates();
            return;
        }
        try { await SwitchLevel(null,null,null,new(),default); }
        catch (OperationCanceledException) { Note("Level","Level load canceled"); }
        catch (Exception error) { Error(error); }
    }

    private Task<LevelChange> AgentLevel(Revision revision,DiskScene copy,LevelBudget budget,CancellationToken cancel) =>
        Dispatcher.InvokeAsync(()=>SwitchLevel(null,revision,copy,budget,cancel),
            DispatcherPriority.Background,cancel).Task.Unwrap();

    internal Task<LevelChange> LoadPlayScene(string file,CancellationToken cancel=default) =>
        SwitchLevel(file,null,null,new(),cancel);

    private bool CannotSwitch => closed || Preparing || reloadPending || InspectorPending || draftReview ||
        PhysicsPanelOpen || PrefabPanelOpen || CheckpointPanelOpen || gesture!=null;

    private async Task<LevelChange> SwitchLevel(string? path,Revision? requested,DiskScene? verified,
                                               LevelBudget budget,CancellationToken cancel)
    {
        Dispatcher.VerifyAccess();
        Revision origin;
        string? run;
        CancellationTokenSource lifetime;
        lock (tools.Commands)
        {
            cancel.ThrowIfCancellationRequested();
            if (filePending || CannotSwitch) throw new InvalidOperationException("Finish the current operation first");
            RefreshScene(false);
            origin=state.Revision;
            run=player.Stream.RunFor(origin);
            if (!state.Playing || (requested.HasValue && (origin!=requested.Value || player.Stream.Running)))
                throw new InvalidOperationException("Stale play session. Pause play and inspect its revision");
            lifetime=CancellationTokenSource.CreateLinkedTokenSource(stop.Token,cancel);
            levelCancellation=lifetime;
            filePending=true;
        }

        // A live human session can tick during the dialog and all worker
        // preparation. A paused or agent request must still be at its exact
        // tick. Neither kind may survive a stop, replacement or a new run.
        var token=lifetime.Token;
        Revision Current()
        {
            token.ThrowIfCancellationRequested();
            if (CannotSwitch) throw new InvalidOperationException("Level load interrupted");
            var current=project.State;
            var stamp=current.Revision;
            if (!current.Playing || stamp.Generation!=origin.Generation || stamp.Edit!=origin.Edit ||
                (run==null ? stamp!=origin || player.Stream.Running : player.Stream.RunFor(stamp)!=run))
                throw new InvalidOperationException("Stale play session. The game changed during loading");
            return stamp;
        }

        try
        {
            ButtonStates();
            path??=verified?.FileName ?? ChooseOpenPath(play:true);
            if (path==null) throw new OperationCanceledException();
            string name=verified==null ? ShortName(path) : "Saved copy";
            long started=Stopwatch.GetTimestamp();
            Task<PreparedLevel> pending;
            lock (tools.Commands)
            {
                var current=Current();
                pending=verified!=null ? tools.PrepareCopy(current,verified,budget,token)
                    : project.PrepareLevelAsync(current,path,budget,token);
            }
            Note("Level","Loading "+name+"…");
            await using var target=await pending;
            var prepared=await Task.Run(()=>Outline.Prepare(target,token),token);
            lock (tools.Commands)
            {
                var result=tools.CommitLevel(Current(),target,started,token);
                // Publication succeeded. A later host error cannot roll it back.
                levelCancellation=null;
                if (run!=null) player.Pause();
                levelTitle=caption+(Unsaved ? "  *" : "")+"   /   "+name;
                try
                {
                    RefreshScene(false,prepared);
                    TitleText.ToolTip=path;
                    if (run!=null) player.Resume(result.State.Revision);
                    Note("Level",$"{name}   ·   {result.Usage.Objects:N0} objects   ·   " +
                        $"{result.PreparationMilliseconds:F1} ms load   ·   {result.ActivationMilliseconds:F2} ms activation" +
                        (result.CleanupFailed ? "   ·   Previous level shutdown failed" : ""),result.CleanupFailed);
                }
                catch (Exception error) { Error(error); }
                return result;
            }
        }
        finally
        {
            levelCancellation=null;
            lifetime.Dispose();
            FinishFile();
        }
    }
}
