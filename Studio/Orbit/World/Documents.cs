using Cosmic.Tools;

namespace Cosmic.Studio;
internal sealed class UnresolvedLevel(string revision,LevelEdit edit,uint? previous) :
    InvalidOperationException(previous is { } id ? $"The copy's level #{id} is no longer registered." :
        "This copy has no verified level identity. Choose a level for Play and export.")
{
    internal string Revision=>revision;
    internal LevelEdit Edit=>edit;
}

internal sealed partial class Session
{
    internal string SceneTitle
    {
        get
        {
            if (Game is not { } game) return Document==null ? "Scene copy" : Path.GetFileName(Document.FileName);
            uint level=State.EditLevelId ?? 0;
            if (level!=0 && Project.RegisteredLevels is { } index && index.Contains(level))
                return index.Get(level).Name+(Document!=null && GameWorkspace.SameFile(index.FileName(level),Document.FileName) ? "" : " (copy)");
            if (Document==null) return "Scene copy";
            return GameWorkspace.SameFile(game.Scene,Document.FileName) ? "Start" : Path.GetFileName(Document.FileName);
        }
    }

    internal bool Saved((ulong Content,ulong LastId) stamp)=>saved==stamp;

    internal async Task Save(string? newFile=null,CancellationToken cancel=default,bool remote=false)
    {
        if (Writing || !Ready) throw new InvalidOperationException("Wait for the current file operation.");
        var original=newFile==null ? Document : null;
        var path=newFile ?? original?.FileName ?? throw new InvalidOperationException("Choose a new file for this scene.");
        Writing=true;
        using var lifetime=CancellationTokenSource.CreateLinkedTokenSource(Token,cancel);
        var token=lifetime.Token;
        try
        {
            var game=Game;
            string revision;
            LevelEdit? level;
            bool registered;
            SceneCopyHandle? source;
            (ulong Content,ulong LastId) version;
            PlacementBook.Metadata provenance;
            lock (Tools.Commands)
            {
                if (Project.State.Playing) throw new InvalidOperationException("Stop Play before saving.");
                revision=Tools.Status().Revision;
                level=game==null ? null : Tools.EditLevels(game.Id,revision);
                registered=level?.Index!=null && game!.RegisteredDocument(level,Document?.FileName)==level.Document;
                version=Outline.Read(Project).SavedState;
                provenance=Placements.Capture();
                source=registered && original!=null ? null : Project.BeginDocument(Project.State.Revision);
            }
            var result=await Task.Run(()=>
            {
                if (source==null) return game!.SaveLevel(Tools,revision,level!.Version,level.Document,original!,token);
                void Write(Stream stream)=>Project.WriteDocument(source,stream,token);
                using (source)
                    return original==null ? new WrittenScene(SceneStorage.Create(path,Write,token)) :
                        SceneStorage.Update(original,Write,token);
            });
            if (Closed) return;
            if (result.Warning!=null)
            {
                Document=null;
                saved=(ulong.MaxValue,ulong.MaxValue);
                throw new IOException(result.Warning+" Use Save As to preserve your version.");
            }
            bool detached=registered && original==null;
            if (!detached)
            {
                string before=InspectorScope;
                Document=result.Scene;
                InspectorScope=ScopeFor(Document);
                if (before!=InspectorScope) InspectorScopeSaved?.Invoke(before,InspectorScope);
                saved=version;
                if (Outline.Read(Project).SavedState==version) Recovery?.Reset();
            }
            await Placements.Remember(result.Scene,provenance);
            string label=detached ? "Saved a separate copy" : "Saved scene";
            Report(label+" · "+path);
            if (!remote) Activity.Record("Studio",label,Path.GetFileName(path),ActivityState.Saved,revision,path);
        }
        finally {Writing=false;Refresh();}
    }

    internal async Task Open(string? file,DiskScene? recovery=null,string? discardAt=null,CancellationToken cancel=default,
        string? copyDigest=null,uint? asLevel=null)
    {
        if (Writing || !Ready || Project.State.Playing || Edits.AllPending!=0)
            throw new InvalidOperationException("Stop Play and finish pending input before switching scenes.");
        var game=Game;
        Revision expected;
        string revision;
        LevelEdit? edit;
        lock (Tools.Commands)
        {
            expected=Project.State.Revision;
            revision=Tools.Status().Revision;
            edit=game==null ? null : Tools.EditLevels(game.Id,revision);
            if (discardAt!=null && discardAt!=revision || discardAt==null && saved!=Outline.Read(Project).SavedState)
                throw new InvalidOperationException("Save or review the latest changes before opening another scene.");
        }
        Writing=true;
        using var lifetime=CancellationTokenSource.CreateLinkedTokenSource(Token,cancel);
        var token=lifetime.Token;
        try
        {
            var staged=await Task.Run(()=>
            {
                token.ThrowIfCancellationRequested();
                uint? id=edit==null || recovery!=null || copyDigest!=null ? null : game!.RegisteredDocument(edit,file);
                // A verified, previously saved copy has a clean on-disk
                // baseline. A recovery image is always an unsaved draft.
                var image=id.HasValue ? game!.ReadLevel(edit!,id.Value) : file==null ? null :
                    SceneStorage.Read(file,recovery?.Digest ?? copyDigest);
                var links=Placements.Read(image?.Scene,recovery!=null);
                if (edit!=null && id==null && file!=null)
                {
                    // This is a role for Play/export. File write rights still
                    // come exclusively from the document opened below.
                    id=asLevel ?? links.Level;
                    if (id is >0 && edit.Index?.Contains(id.Value)!=true || id==null && edit.Index!=null)
                        throw new UnresolvedLevel(revision,edit,id);
                }
                var value=Project.PrepareScene(expected,image?.Bytes ?? GameWorkspace.BlankScene,token);
                try
                {
                    var tree=Outline.Prepare(value,token);
                    return (Image:image,Scene:value,Index:tree,Id:id,Links:links.Records);
                }
                catch {value.Dispose();throw;}
            },token);
            try
            {
                lock (Tools.Commands)
                {
                    token.ThrowIfCancellationRequested();
                    if (Edits.AllPending!=0 || expected!=Project.State.Revision ||
                        Tools.Status().Revision!=revision) throw new InvalidOperationException("The scene changed during open.");
                    if (edit!=null) Tools.EditLevels(game!.Id,revision,edit.Version);
                    Tools.InstallScene(staged.Scene,staged.Id ?? 0);
                    Document=recovery!=null || (game==null && string.Equals(file,Options.Scene,StringComparison.OrdinalIgnoreCase))
                        ? null : staged.Image?.Scene;
                    InspectorScope=ScopeFor(recovery==null ? staged.Image?.Scene : null);
                    State=Project.State;
                    Versions=Outline.Read(Project);
                    Tree=staged.Index;
                    Tree.Adopt(Versions);
                    saved=recovery==null && file!=null ? Versions.SavedState : (ulong.MaxValue,ulong.MaxValue);
                    Selection.Clear();
                    Placements.Replace(staged.Links);
                    Recovery?.Reset();
                }
                SceneReplaced?.Invoke();
                CheckVisibility(true);
                Report("Opened "+SceneTitle);
            }
            finally {await Task.Run(staged.Scene.Dispose);}
        }
        finally {Writing=false;Refresh();}
    }
}

internal sealed partial class StudioWindow
{
    internal Task ReviewPending()=>new PendingInputs(Session).ShowDialog(ActiveWindow());

    internal async Task SwitchDocument(string? path,DiskScene? recovery=null)
    {
        var s=Session;
        if (s.Edits.AllPending>0)
        {
            await ReviewPending();
            if (s.Edits.AllPending>0) return;
        }
        s.Refresh();
        var revision=s.Tools.Status().Revision;
        bool discard=false;
        if (s.Dirty)
        {
            var choice=await Ask(this,"Switch scenes","Save changes to "+s.SceneTitle+" before continuing?",
                "Cancel","Discard","Save");
            if (choice<2) return;
            if (s.Tools.Status().Revision!=revision) throw new InvalidOperationException("Changes arrived during review. Inspect them first.");
            if (choice==3) {await Save(false);if (s.Dirty) return;}
            else discard=true;
        }
        try {await s.Open(path,recovery,discard ? revision : null);}
        catch (UnresolvedLevel issue)
        {
            var choices=new List<(uint Id,string Name)>{(0,"Start")};
            if (issue.Edit.Index!=null)
                choices.AddRange(issue.Edit.Index.Levels.Select(level=>(level.Id,level.Name)));
            var dialog=new Window {Title="Choose a level for the copy",Width=500,SizeToContent=SizeToContent.Height,
                Background=PanelBg,ShowInTaskbar=false,WindowStartupLocation=WindowStartupLocation.CenterOwner};
            var levels=new ComboBox {ItemsSource=choices.Select(item=>$"#{item.Id}   {item.Name}").ToArray(),
                HorizontalAlignment=HorizontalAlignment.Stretch,PlaceholderText="Choose a level…"};
            var accept=ActionButton("Open copy",()=>dialog.Close(levels.SelectedIndex+1));
            accept.IsEnabled=false;
            levels.SelectionChanged+=(_,_)=>accept.IsEnabled=levels.SelectedIndex>=0;
            var message=ProjectStart.Paragraph(issue.Message+
                " Play and export will use this copy for the selected level. The registered file stays unchanged.");
            dialog.Content=Surface(Column(message,levels,Row(ActionButton("Cancel",()=>dialog.Close(0)),accept)),PanelBg,16);
            int choice=await dialog.ShowDialog<int>(ActiveWindow());
            if (choice>0)
                await s.Open(path,recovery,issue.Revision,asLevel:choices[choice-1].Id);
        }
    }
}
