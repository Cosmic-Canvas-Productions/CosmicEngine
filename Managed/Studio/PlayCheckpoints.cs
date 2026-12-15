using Cosmic.Tools;

namespace Cosmic.Studio;

internal sealed record CheckpointReview(CheckpointStore Slot,CheckpointInfo File,Snapshot Scene,
    int Participants,ulong GameTick,IReadOnlyList<GameLevel> Levels,int GameStates=0)
{
    internal string? NameOf(string? id)
    {
        if (Levels.Count==0) return null;
        if (id==null || id=="0") return "Start";
        uint number=CheckpointStore.Parse(id);
        foreach (var level in Levels) if (level.Id==number) return level.Name;
        return null;
    }
}

public partial class Shell
{
    private CheckpointForm? checkpointForm;
    private uint? recentSlot;
    private readonly ProjectJob checkpointJob=new();
    internal bool CheckpointPanelOpen=>checkpointForm!=null;

    private void OpenCheckpoints() => Act(()=>
    {
        using var form=BeginCheckpointForm();
        var dialog=Popup(form,"Play checkpoints",590,442,true);
        form.Connect(dialog);
        dialog.ShowDialog();
    });

    private static bool CanCheckpoint(SceneState state)=>
        !state.EnteringLevel.HasValue && (!state.InLevel || state.LevelId.HasValue);

    private GameWorkspace CheckLocalSlot()
    {
        Dispatcher.VerifyAccess();
        if (closed || Preparing || options.Workspace is not { } game || game.Id!=project.GameId)
            throw new InvalidOperationException("Open a trusted game project to use checkpoints");
        if (!CanCheckpoint(project.State))
            throw new InvalidOperationException("Finish entering a registered level or return to the starting scene first");
        if (filePending || reloadPending || draftReview || gesture!=null || PhysicsPanelOpen || PrefabPanelOpen)
            throw new InvalidOperationException("Finish the current operation before managing checkpoints");
        if (activeSource is { Modified:true } or { Busy:true } || InspectorPending)
            throw new InvalidOperationException("Apply or discard the current draft before managing checkpoints");
        if (checkpointJob.Busy)
            throw new InvalidOperationException("A local checkpoint request is still in progress");
        return game;
    }

    internal CheckpointForm BeginCheckpointForm()
    {
        var game=CheckLocalSlot();
        if (checkpointForm!=null) throw new InvalidOperationException("Play checkpoints are already open");
        if (player.Stream.Running)
        {
            player.Pause();
            RefreshScene(false);
            SignalView();
            RequestView();
            Note("Pause","Paused to review play checkpoints");
        }
        var form=new CheckpointForm(this,game.Name,recentSlot ?? options.CheckpointSlot ?? 0);
        checkpointForm=form;
        ButtonStates();
        return form;
    }

    internal void EndCheckpointForm(CheckpointForm form)
    {
        Dispatcher.VerifyAccess();
        if (checkpointForm!=form) return;
        checkpointForm=null;
        if (!closed) ButtonStates();
    }

    // Only the operator can choose a local slot. The MCP methods must
    // use the separate grant supplied when the host was started.
    internal Task<CheckpointReview> InspectCheckpoint(CheckpointForm form,uint number,CancellationToken cancel)
    {
        recentSlot=number;
        return CheckpointWork(form,async (game,token)=>
        {
            var slot=game.Checkpoints(number,true);
            var file=await tools.InspectSlot(slot,token).ConfigureAwait(false);
            lock (tools.Commands)
            {
                token.ThrowIfCancellationRequested();
                var scene=tools.Status();
                if (player.Stream.Running) throw new InvalidOperationException("Pause play before reviewing a checkpoint");
                return new CheckpointReview(slot,file,scene,project.SaveParticipants,project.State.GameTick,
                    project.GameLevels,project.State.Playing ? project.GameStates.Count : 0);
            }
        },cancel);
    }

    internal Task<CheckpointWrite> WriteCheckpoint(CheckpointForm form,CheckpointReview review,
        CancellationToken cancel) =>
        CheckpointWork(form,(_,token)=>tools.SaveToSlot(review.Slot,review.Scene.Revision,review.File.Version,token),cancel);

    internal Task<CheckpointPlay> ReadCheckpoint(CheckpointForm form,CheckpointReview review,
        CancellationToken cancel) =>
        CheckpointWork(form,(_,token)=>tools.RestoreFromSlot(review.Slot,review.Scene.Revision,review.File.Version,token),cancel);

    private Task<T> CheckpointWork<T>(CheckpointForm form,Func<GameWorkspace,CancellationToken,Task<T>> action,
        CancellationToken cancel)
    {
        var game=CheckLocalSlot();
        if (checkpointForm!=form) throw new InvalidOperationException("Reopen play checkpoints");
        return checkpointJob.Start(game,action,cancel,stop.Token);
    }

    internal void CheckpointMessage(CheckpointForm form,string text,bool failed)
    {
        Dispatcher.VerifyAccess();
        if (closed || checkpointForm!=form) return;
        if (project.State!=state) RefreshScene(false);
        Note("Checkpoint",text,failed);
    }
}
