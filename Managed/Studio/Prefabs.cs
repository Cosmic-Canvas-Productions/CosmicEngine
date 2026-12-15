using Cosmic.Tools;

namespace Cosmic.Studio;

internal sealed record PrefabScene(string Revision,ulong Root,string Label,uint Count);

public partial class Shell
{
    private PrefabForm? prefabForm;
    private string? recentPrefab;
    private Guid? recentModel;
    internal bool ModelPanelOpen=>prefabForm?.Models==true;
    private readonly ProjectJob prefabJob=new();
    internal bool PrefabPanelOpen=>prefabForm!=null;
    internal bool PrefabBusy=>prefabForm?.Busy==true || prefabJob.Busy;

    private void OpenPrefabs(bool models=false)=>Act(()=>
    {
        using var form=BeginPrefabForm(models);
        var dialog=Popup(form,models ? "Model library" : "Prefab library",924,655,true);
        form.Connect(dialog);
        dialog.ShowDialog();
    });

    private GameWorkspace PrefabProject()
    {
        Dispatcher.VerifyAccess();
        if (closed || Preparing || options.Workspace is not { } game || game.Id!=project.GameId)
            throw new InvalidOperationException("Open a trusted game project to use prefabs");
        if (filePending || reloadPending || draftReview || gesture!=null || CheckpointPanelOpen ||
            PhysicsPanelOpen || project.State.Playing)
            throw new InvalidOperationException("Finish the current operation and return to edit mode");
        if (activeSource is { Modified:true } or { Busy:true } || InspectorPending)
            throw new InvalidOperationException("Apply or discard the current draft before editing prefabs");
        return game;
    }

    internal PrefabForm BeginPrefabForm(bool models=false)
    {
        var game=PrefabProject();
        if (prefabForm!=null || prefabJob.Busy) throw new InvalidOperationException("A project library is already active");
        if (models && !game.EditableLibrary) throw new InvalidOperationException("Models require an imported project");
        var form=new PrefabForm(this,game.Name,recentPrefab,models,recentModel);
        prefabForm=form;
        ButtonStates();
        return form;
    }

    internal void EndPrefabForm(PrefabForm form)
    {
        Dispatcher.VerifyAccess();
        if (prefabForm!=form) return;
        if (form.Models) recentModel=form.Model?.Id;
        else recentPrefab=form.Asset?.Name;
        prefabForm=null;
        if (!closed) ButtonStates();
    }

    internal PrefabScene PrefabSelection(PrefabForm form)
    {
        lock (tools.Commands)
        {
            _=PrefabProject();
            if (form!=prefabForm) throw new InvalidOperationException("Reopen the project library");
            if (project.State!=state) RefreshScene(false);
            return new(stamp.Revision,selected,objects.TryGetValue(selected,out var item) ? item.Label : "",state.Count);
        }
    }

    // Local file actions belong to the operator. They don't grant a
    // connected agent permission to capture or replace project assets.
    internal Task<T> PrefabWork<T>(PrefabForm form,Func<GameWorkspace,SceneTools,CancellationToken,Task<T>> action,
        CancellationToken cancel)
    {
        var game=PrefabProject();
        if (form!=prefabForm) throw new InvalidOperationException("Reopen the project library");
        return prefabJob.Start(game,(workspace,token)=>action(workspace,tools,token),cancel,stop.Token);
    }

    internal void PrefabMessage(PrefabForm form,string text,bool failed)
    {
        Dispatcher.VerifyAccess();
        if (closed || prefabForm!=form) return;
        if (project.State!=state) RefreshScene(false);
        Note(form.Models ? "Models" : "Prefab",text,failed);
    }
}
