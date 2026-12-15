using Cosmic.Tools;
using Microsoft.Win32;
using System.IO;
using System.Windows;
using System.Windows.Input;

namespace Cosmic.Studio;

public partial class Shell
{
    internal enum FileAction { New, Open, Save, SaveAs, Restore }
    private Recovery? recovery;
    private DiskScene? currentFile;
    private string caption="";
    private string? captionWithStar;
    private bool filePending;
    private (ulong Content,ulong LastId) active;
    internal string? CurrentPath=>currentFile?.FileName;
    internal DiskScene? AvailableRecovery=>recovery?.Previous;

    private void Documents()
    {
        caption=title;
        currentFile=options.MainFile;
        if (options.Saves!=null && options.Check==null)
        {
            recovery=new(project,options,stop.Token,ReportRecovery);
            recovery.Start();
        }
        FilePicker.Click+=(_,_)=>Menu();
        PhysicsMenu.Click+=(_,_)=>OpenPhysics();
        NewScene.Click+=async (_,_)=>await RequestFile(FileAction.New);
        OpenScene.Click+=async (_,_)=>await RequestFile(FileAction.Open);
        SaveScene.Click+=async (_,_)=>await RequestFile(FileAction.Save);
        SaveSceneAs.Click+=async (_,_)=>await RequestFile(FileAction.SaveAs);
        RestoreScene.Click+=async (_,_)=>await RequestFile(FileAction.Restore);
        Save.Click+=async (_,_)=>await RequestFile(FileAction.Save);
    }

    private void Menu()
    {
        if (!FilePicker.IsEnabled) return;
        FilePicker.ContextMenu.PlacementTarget=FilePicker;
        FilePicker.ContextMenu.IsOpen=true;
    }

    private void ReportRecovery(string message,bool failed)=>Note("Recovery",message,failed);

    private bool FileKey(Key key,bool repeat)
    {
        if (gesture!=null) return false;
        var mod=Keyboard.Modifiers;
        if (state.Playing)
        {
            if (mod!=ModifierKeys.Control || key!=Key.O) return false;
            if (!repeat && LevelButton.IsEnabled) _=RequestLevel();
            return true;
        }
        if (mod==ModifierKeys.Alt && key==Key.F) { if (!repeat) Menu(); return true; }
        if (FilePicker.IsEnabled && ProjectShortcut(mod,key,repeat)) return true;
        FileAction? action=(mod,key) switch
        {
            (ModifierKeys.Control,Key.S)=>FileAction.Save,
            (ModifierKeys.Control,Key.O)=>FileAction.Open,
            (ModifierKeys.Control|ModifierKeys.Shift,Key.S)=>FileAction.SaveAs,
            (ModifierKeys.Control|ModifierKeys.Shift,Key.N)=>FileAction.New,
            _=>null
        };
        if (action==null) return false;
        if (!repeat && FilePicker.IsEnabled) _=RequestFile(action.Value);
        return true;
    }

    private static string ShortName(string path)
    {
        string file=Path.GetFileName(path);
        string name=file.EndsWith(".scene.json",StringComparison.OrdinalIgnoreCase) ? file[..^11] :
            Path.GetFileNameWithoutExtension(file);
        return string.IsNullOrWhiteSpace(name) ? "Scene" : name;
    }

    private string DirectoryHint=>Path.GetDirectoryName(currentFile?.FileName) ?? options.Saves ??
        Path.GetDirectoryName(options.Scene)!;

    private string? ChooseSavePath()
    {
        var dialog=new SaveFileDialog { Filter="Cosmic scene|*.scene.json",DefaultExt=".scene.json",
            FileName=caption+(currentFile!=null || caption==title ? " copy" : "")+".scene.json",
            InitialDirectory=DirectoryHint,Title="Save scene to a new file",OverwritePrompt=false };
        if (dialog.ShowDialog(Window.GetWindow(this))!=true) return null;
        if (File.Exists(dialog.FileName)) throw new IOException("Choose a new file name. Save As keeps existing files intact.");
        return dialog.FileName;
    }

    private string? ChooseOpenPath(bool play=false)
    {
        var dialog=new OpenFileDialog { Filter="Cosmic scene|*.scene.json|Scene JSON|*.json",
            InitialDirectory=DirectoryHint,Title=play ? "Load a level for this play session" : "Open a scene in this project",
            CheckFileExists=true };
        return dialog.ShowDialog(Window.GetWindow(this))==true ? dialog.FileName : null;
    }

    private void BeginFile()
    {
        if (PrefabPanelOpen) throw new InvalidOperationException("Close the prefab library first");
        if (PhysicsPanelOpen) throw new InvalidOperationException("Close scene physics first");
        if (InspectorPending || draftReview)
            throw new InvalidOperationException("Apply or discard the inspector draft first");
        if (closed || filePending || reloadPending || gesture!=null || project.State.Playing)
            throw new InvalidOperationException("Finish the current operation and return to edit mode");
        RefreshScene(false);
        filePending=true;
        ButtonStates();
    }

    private void FinishFile()
    {
        filePending=false;
        if (!closed) ButtonStates();
    }

    // The chosen file, modal decision and prepared graph all belong to
    // the same revision. WPF continues dispatching MCP calls in dialogs.
    internal async Task<bool> Document(FileAction action,string? path=null,Func<MessageBoxResult>? ask=null)
    {
        Revision expected;
        bool dirty;
        lock (tools.Commands)
        {
            BeginFile();
            expected=state.Revision;
            dirty=Unsaved;
        }
        try
        {
            if (action is FileAction.Save or FileAction.SaveAs)
                return await SaveCurrent(expected,action==FileAction.SaveAs,path);
            DiskScene? restore=null;
            if (action==FileAction.Open)
            {
                path??=ChooseOpenPath();
                if (path==null) return false;
            }
            if (action==FileAction.Restore)
                restore=AvailableRecovery ?? throw new InvalidOperationException("No interrupted session available");
            if (dirty)
            {
                var choice=ask?.Invoke() ?? MessageBox.Show(Window.GetWindow(this),
                    "Save your edits before switching scenes?","Unsaved scene",
                    MessageBoxButton.YesNoCancel,MessageBoxImage.Question);
                if (choice is not (MessageBoxResult.Yes or MessageBoxResult.No)) return false;
                if (choice==MessageBoxResult.Yes && !await SaveCurrent(expected,false,null)) return false;
            }
            await LoadDocument(expected,path,restore,action==FileAction.Restore,stop.Token);
            return true;
        }
        finally { FinishFile(); }
    }

    private async Task RequestFile(FileAction action)
    {
        if (WarnDraft()) return;
        try { await Document(action); }
        catch (Exception error) { if (!closed) Error(error); }
    }

    private async Task<bool> SaveCurrent(Revision expected,bool saveAs,string? path)
    {
        var original=saveAs ? null : currentFile;
        path=original?.FileName ?? path ?? ChooseSavePath();
        if (path==null) return false;
        var cancel=stop.Token;
        bool detached=false;
        if (options.Workspace is { } game)
        {
            string revision;
            LevelEdit edit;
            uint? selected;
            lock (tools.Commands)
            {
                revision=tools.Status().Revision;
                edit=tools.EditLevels(game.Id,revision);
                if (edit.Revision!=expected) throw new InvalidOperationException("The scene changed before capture");
                selected=game.RegisteredDocument(edit,currentFile?.FileName);
            }
            if (edit.Index!=null && selected==edit.Document)
            {
                if (original!=null)
                {
                    var written=await SaveRegistered(game,edit,revision,original,cancel);
                    return !closed && written.Warning==null && !Unsaved;
                }
                // Save As writes a detached copy. Keep the current registered
                // scene (and unsaved marker) attached to its project ID.
                detached=true;
            }
        }
        (ulong Content,ulong LastId) version;
        SceneCopyHandle source;
        lock (tools.Commands)
        {
            version=Outline.Read(project).SavedState;
            source=project.BeginDocument(expected);
        }
        var result=await Task.Run(()=>
        {
            void Write(Stream stream)=>project.WriteDocument(source,stream,cancel);
            using (source)
                return original==null ? new WrittenScene(SceneStorage.Create(path,Write,cancel)) :
                    SceneStorage.Update(original,Write,cancel);
        });
        if (detached)
        {
            if (!closed) Note("Saved a copy",result.Scene.FileName);
            return !closed;
        }
        return AcceptSave(result,version,null);
    }

    private async Task<WrittenScene> SaveRegistered(GameWorkspace game,LevelEdit edit,string revision,
        DiskScene file,CancellationToken cancel)
    {
        (ulong Content,ulong LastId) version;
        lock (tools.Commands)
        {
            tools.EditLevels(game.Id,revision,edit.Version);
            version=Outline.Read(project).SavedState;
        }
        var result=await Task.Run(()=>game.SaveLevel(tools,revision,edit.Version,edit.Document,file,cancel),cancel);
        AcceptSave(result,version,edit.Document==0 ? title : edit.Index!.Get(edit.Document).Name);
        return result;
    }

    private bool AcceptSave(WrittenScene result,(ulong Content,ulong LastId) version,string? name)
    {
        if (closed) return false;
        lock (tools.Commands)
        {
            RefreshScene(false);
            if (result.Warning!=null)
            {
                // Publication may have succeeded but the displaced file
                // could not be verified. Preserve edits and require Save As.
                currentFile=null;
                saved=(ulong.MaxValue,ulong.MaxValue);
                Unsaved=true;
                Note("Save conflict",result.Warning,true);
                return false;
            }
            currentFile=result.Scene;
            caption=name ?? ShortName(currentFile.FileName);
            captionWithStar=null;
            TitleText.ToolTip=currentFile.FileName;
            saved=version;
            Unsaved=active!=saved;
            if (!Unsaved) recovery?.Reset();
            Note("Saved",Unsaved ? "Saved an earlier revision. New edits are still unsaved." : currentFile.FileName);
            return !Unsaved;
        }
    }

    // A client may only request bytes from the host's recent copies. A
    // successful remote open is protected from later in-place saves.
    private async Task<ViewStatus> OpenCopy(DiskScene entry,CancellationToken cancel)
    {
        BeginFile();
        try
        {
            if (Unsaved) throw new InvalidOperationException("Save or undo local edits before opening a scene copy");
            var result=await LoadDocument(state.Revision,null,entry,false,cancel);
            return result with { FilePending=false };
        }
        finally { FinishFile(); }
    }

    private async Task<ViewStatus> LoadDocument(Revision expected,string? path,DiskScene? verified,
        bool recover,CancellationToken cancel,string? registryRevision=null)
    {
        var game=options.Workspace;
        LevelEdit? edit=null;
        if (game!=null && path!=null && verified==null)
        {
            lock (tools.Commands)
            {
                registryRevision??=tools.Status().Revision;
                edit=tools.EditLevels(game.Id,registryRevision);
                if (edit.Revision!=expected) throw new InvalidOperationException("The scene changed before open");
            }
        }
        var staged=await Task.Run(()=>
        {
            cancel.ThrowIfCancellationRequested();
            uint? document=edit==null ? null : game!.RegisteredDocument(edit,path);
            var image=verified!=null ? SceneStorage.Read(verified.FileName,verified.Digest) :
                document.HasValue ? game!.ReadLevel(edit!,document.Value) :
                path==null ? null : SceneStorage.Read(path);
            var pending=image==null ? project.PrepareScene(expected,GameWorkspace.BlankScene,cancel) :
                project.PrepareScene(expected,image.Bytes,cancel);
            try { return (Pending:pending,Scene:image?.Scene,Document:document,Index:Outline.Prepare(pending,cancel)); }
            catch { pending.Dispose(); throw; }
        },cancel);
        try
        {
            lock (tools.Commands)
            {
                cancel.ThrowIfCancellationRequested();
                if (closed || gesture!=null || InspectorPending || draftReview || PhysicsPanelOpen || PrefabPanelOpen)
                    throw new InvalidOperationException("Scene switch canceled");
                if (edit!=null) tools.EditLevels(game!.Id,registryRevision!,edit.Version);
                tools.InstallScene(staged.Pending,staged.Document ?? 0);
                var target=staged.Scene;
                currentFile=verified!=null || (options.Workspace==null &&
                    string.Equals(target?.FileName,options.Scene,StringComparison.OrdinalIgnoreCase)) ?
                    null : target;
                caption=recover ? "Recovered" : target==null ? "Untitled" :
                    staged.Document is not uint level ? ShortName(target.FileName) :
                    level==0 ? title : edit!.Index!.Get(level).Name;
                captionWithStar=null;
                TitleText.ToolTip=target?.FileName ?? "New scene";
                cursor=messageCount=0;
                incoming.Clear();
                notices.Clear();
                collapsed.Clear();
                switching=true;
                try { Search.Clear(); }
                finally { switching=false; }
                selected=0;
                drag=null;
                orbit=null;
                Viewport.ReleaseMouseCapture();
                previousGame=false;
                SetMode(false);
                recovery?.Reset();
                if (project.State is { Count:>0 } first) project.Select(first.Revision,project.At(0).Id);
                RefreshScene(true,staged.Index);
                if (recover || target==null)
                {
                    saved=(ulong.MaxValue,ulong.MaxValue);
                    Unsaved=true;
                }
                Note("Scene",recover ? "Recovered a scene. Save As to keep your changes." :
                    $"{caption}   ·   {state.Count} {(state.Count==1 ? "object" : "objects")}");
                ReportMigration(project.LastScriptMigration);
                return ViewState();
            }
        }
        finally
        {
            // On success this releases the PREVIOUS edit graph and undo
            // history. A large document must not stall the UI on disposal.
            await Task.Run(staged.Pending.Dispose);
        }
    }
}
