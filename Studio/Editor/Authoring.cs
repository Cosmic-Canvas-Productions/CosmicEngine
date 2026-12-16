using Cosmic.Tools;
using Microsoft.Win32;
using System.Diagnostics;
using System.IO;
using System.Numerics;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;

namespace Cosmic.Studio;

public partial class Shell
{
    private void Authoring()
    {
        NewProject.Click+=(_,_)=>CreateProject();
        OpenProject.Click+=(_,_)=>ChooseProject();
        if (options.Workspace==null) return;
        LevelsMenu.Visibility=Visibility.Visible;
        LevelsMenu.Click+=(_,_)=>OpenLevelDirectory();
        ExportMenu.Visibility=Visibility.Visible;
        ExportMenu.Click+=(_,_)=>OpenExport();
        ScriptRule.Visibility=NewBehaviour.Visibility=CodeMenu.Visibility=BuildMenu.Visibility=Visibility.Visible;
        Reload.Content="Build C#";
        Reload.ToolTip="Compile and apply the project scripts   Ctrl+Shift+B";
        AddCode.Click+=async (_,_)=>await NewScript();
        EditCode.Click+=async (_,_)=>await OpenCode();
        NewBehaviour.Click+=async (_,_)=>await NewScript();
        CodeMenu.Click+=async (_,_)=>await OpenCode();
        BuildMenu.Click+=async (_,_)=>await ReloadProject(true);
    }

    private bool ProjectShortcut(ModifierKeys mod,Key key,bool repeat)
    {
        switch (mod,key)
        {
            case (ModifierKeys.Control|ModifierKeys.Shift,Key.G): if (!repeat) OpenGameProgress(); break;
            case (ModifierKeys.Control,Key.L) when options.Workspace!=null:
                if (!repeat && LevelsMenu.IsEnabled) OpenLevelDirectory();
                break;
            case (ModifierKeys.Control,Key.I) when options.Workspace?.EditableLibrary==true:
                if (!repeat && ModelMenu.IsEnabled) OpenPrefabs(models:true);
                break;
            case (ModifierKeys.Control,Key.P) when options.Workspace!=null:
                if (!repeat && PrefabMenu.IsEnabled) OpenPrefabs();
                break;
            case (ModifierKeys.Control,Key.N): if (!repeat) CreateProject(); break;
            case (ModifierKeys.Control|ModifierKeys.Shift,Key.O): if (!repeat) ChooseProject(); break;
            case (ModifierKeys.Control,Key.E) when options.Workspace!=null: if (!repeat) _=OpenCode(); break;
            case (ModifierKeys.Control|ModifierKeys.Shift,Key.E) when options.Workspace!=null:
                if (!repeat) OpenExport();
                break;
            case (ModifierKeys.Control|ModifierKeys.Shift,Key.B) when options.Workspace!=null:
                if (!repeat) _=ReloadProject(true);
                break;
            default: return false;
        }
        return true;
    }

    internal static ProcessStartInfo ProjectStart(Options origin,GameWorkspace game)
    {
        // This is a separate trusted local session. Never carry the current
        // window's transport or MCP authoring permissions across projects.
        var start=new ProcessStartInfo(Path.Combine(AppContext.BaseDirectory,"Cosmic.Studio.exe"))
        {
            UseShellExecute=false, WorkingDirectory=AppContext.BaseDirectory, CreateNoWindow=true
        };
        start.ArgumentList.Add("--project");
        start.ArgumentList.Add(game.Manifest);
        start.ArgumentList.Add("--trust-project");
        if (origin.LaunchCache is { } cache)
        {
            start.ArgumentList.Add("--cache");
            start.ArgumentList.Add(cache);
        }
        return start;
    }

    private void LaunchProject(GameWorkspace game)
    {
        using var child=Process.Start(ProjectStart(options,game)) ??
            throw new IOException("Unable to start Cosmic Studio");
    }

    private void ChooseProject()
    {
        try
        {
            var owner=Window.GetWindow(this);
            var dialog=new OpenFileDialog { Filter="Cosmic project|Game.cosmicproject",Title="Open a Cosmic project" };
            if (dialog.ShowDialog(owner)!=true) return;
            var next=GameWorkspace.OpenForUse(dialog.FileName);
            if (MessageBox.Show(owner,"Only open projects from a source you trust.\n\n"+
                next.Manifest+"\n\nStudio can run build commands and C# code from this project with your account's permissions.",
                "Trust and open this project?",MessageBoxButton.YesNo,MessageBoxImage.Warning,MessageBoxResult.No)==MessageBoxResult.Yes)
                LaunchProject(next);
        }
        catch (Exception error) { Error(error); }
    }

    private ProjectForm? creating;

    private void CreateProject()
    {
        if (creating!=null || closed) return;
        try
        {
            using var view=new ProjectForm();
            creating=view;
            var dialog=Popup(view,"New Cosmic project",568,488);
            view.Connect(dialog,LaunchProject,stop.Token);
            dialog.ShowDialog();
        }
        catch (Exception error) { Error(error); }
        finally { creating=null; }
    }

    private void OpenLevelDirectory()
    {
        if (WarnDraft()) return;
        try
        {
            using var form=new LevelForm(this);
            var dialog=Popup(form,"Game levels",856,568,true);
            form.Connect(dialog);
            dialog.ShowDialog();
        }
        catch (Exception error) { if (!closed) Error(error); }
    }

    private Window Popup(FrameworkElement view,string heading,double width,double height,bool resizable=false)
    {
        var available=SystemParameters.WorkArea;
        return new Window
        {
            Content=view,Title=heading,Owner=Window.GetWindow(this),Background=(Brush)FindResource("Pane"),
            Width=Math.Min(width,available.Width*.96),Height=Math.Min(height,available.Height*.96),
            MinWidth=resizable ? Math.Min(635,available.Width*.96) : 0,
            MinHeight=resizable ? Math.Min(410,available.Height*.96) : 0, ShowInTaskbar=false,
            WindowStartupLocation=WindowStartupLocation.CenterOwner,
            ResizeMode=resizable ? ResizeMode.CanResize : ResizeMode.NoResize
        };
    }

    private bool CanEditCode=>options.Workspace!=null && !closed && !reloadPending && !filePending &&
        gesture==null && !project.State.Playing;

    private async Task NewScript()
    {
        if (!CanEditCode) return;
        try
        {
            string revision=tools.Status().Revision;
            var target=inspected;
            var all=await Task.Run(()=>options.Workspace!.Capture(stop.Token),stop.Token);
            if (closed) return;
            var prompt=new ScriptForm();
            if (target!=null) prompt.Attach.Content="Attach to "+target.Name+" after the build";
            else { prompt.Attach.IsChecked=false; prompt.Attach.IsEnabled=false; }
            var window=Popup(prompt,"Create C# script",460,308);
            prompt.Submit.Click+=(_,_)=>
            {
                try
                {
                    string name=prompt.ClassName.Text.Trim();
                    GameWorkspace.CheckName(name);
                    if (all.Files.Any(file=>Path.GetFileNameWithoutExtension(file.Path).Equals(name,StringComparison.OrdinalIgnoreCase)))
                        throw new IOException("A script with this name already exists.");
                    prompt.ClassName.Text=name;
                    window.DialogResult=true;
                }
                catch (Exception e) { prompt.Issue.Text=e.Message; }
            };
            if (window.ShowDialog()!=true) return;
            await CreateCode(prompt.ClassName.Text,prompt.Attach.IsChecked==true ? target?.Id : null,
                revision,all.Digest,stop.Token);
        }
        catch (Exception error) { if (!closed) Error(error); }
    }

    internal async Task<ScriptDraft> CreateCode(string name,ulong? attach,string expected,
        string sources,CancellationToken cancel)
    {
        if (!CanEditCode) throw new InvalidOperationException("Return to edit mode before creating a script");
        var workspace=options.Workspace!;
        tools.RequireEditing(expected);
        if (attach!=null && project.State.Selection!=attach.Value)
            throw new InvalidOperationException("The selected object changed");
        reloadPending=true;
        ButtonStates();
        try
        {
            var added=await Task.Run(()=>workspace.NewScript(name,sources,cancel,()=>tools.RequireEditing(expected)),cancel);
            Note("C#","Created "+added.Path+"   ·   Building scripts…");
            var index=await Task.Run(()=>workspace.Capture(cancel),cancel);
            if (!index.Files.Any(item=>item.Path==added.Path && item.Digest==added.Digest))
                throw new IOException("The new script changed before it could be built");
            var built=await workspace.Build(tools,expected,index.Digest,cancel);
            if (closed) return added;
            ReportBuild(built);
            if (built.Succeeded && built.Active!=null)
            {
                SetTab(1);
                if (attach is { } id)
                {
                    lock (tools.Commands)
                    {
                        tools.RequireEditing(built.State.Revision);
                        var current=project.Find(id);
                        tools.Scripts(built.State.Revision,Number(id),current.Scripts.Select(Number).Append(added.Id).ToArray());
                        RefreshScene(false);
                        Note("Scripts","Attached "+name+" to "+current.Name+"   ·   Ctrl+Z to detach");
                    }
                }
            }
            return added;
        }
        finally { reloadPending=false; if (!closed) ButtonStates(); }
    }

    internal async Task<ProjectBuild> BuildCode(CancellationToken cancel,bool force=false,string? expected=null,ScriptText? source=null)
    {
        if (!CanEditCode) throw new InvalidOperationException("Finish the current operation and return to edit mode");
        var workspace=options.Workspace!;
        string revision=expected ?? tools.Status().Revision;
        tools.RequireEditing(revision);
        reloadPending=true;
        ButtonStates();
        Note("C#","Building project scripts…");
        try
        {
            var inputs=await Task.Run(()=>workspace.Capture(cancel),cancel);
            if (source!=null && !inputs.Files.Any(entry=>entry.Path==source.Path && entry.Digest==source.Digest))
                throw new IOException("The current script changed on disk. Reload it before building");
            var built=await workspace.Build(tools,revision,inputs.Digest,cancel,force);
            if (!closed) ReportBuild(built);
            return built;
        }
        finally { reloadPending=false; if (!closed) ButtonStates(); }
    }

    private void ReportBuild(ProjectBuild result)
    {
        RefreshScene(false);
        if (result.Issue!=null)
        {
            foreach (var line in result.Output.Split('\n').Where(line=>line.Contains("error ",StringComparison.OrdinalIgnoreCase))
                .Select(line=>line.Trim()).Distinct().Take(25)) Note("Compiler",line,true);
            Note("C#",result.Issue,true);
        }
        else
        {
            string action=result.Cached ? "Scripts up to date" : result.Changed ? "Loaded project scripts" : "Build succeeded";
            Note("C#",$"{action}   ·   {result.Milliseconds:N0} ms");
        }
        ReportMigration(result.Migration);
    }

    private void ReportMigration(ScriptMigration migration)
    {
        if (migration.Fields!=0)
            Note("C#",$"Migrated {migration.Fields:N0} saved values across {migration.Objects:N0} objects. Review before saving.");
        if (migration.HistoryValues!=0)
            Note("History",$"Updated {migration.HistoryValues:N0} stored values in undo and redo.");
    }

    private async Task OpenCode()
    {
        if (!CanEditCode) return;
        try
        {
            var workspace=options.Workspace!;
            var list=await Task.Run(()=>workspace.Capture(stop.Token),stop.Token);
            if (closed) return;
            if (list.Files.Count==0) { await NewScript(); return; }
            var current=inspected?.Scripts.FirstOrDefault();
            var wanted=current is >0 && scripts.TryGetValue(current.Value,out string? type) ? type.Split('.').Last() : null;
            if (tab==1 && Browser.SelectedItem is ResourceRow row && row.Action=="C#") wanted=row.Label;
            var file=list.Files.FirstOrDefault(item=>Path.GetFileNameWithoutExtension(item.Path)==wanted) ?? list.Files[0];
            using var editor=new SourceEditor(this,workspace,tools,list,stop.Token);
            if (!await editor.ShowSource(file.Path) || closed) return;
            var window=Popup(editor,"C#   |   "+workspace.Name,1090,835,true);
            editor.Connect(window);
            activeSource=editor;
            try { window.ShowDialog(); }
            finally { activeSource=null; }
        }
        catch (Exception error) { if (!closed) Error(error); }
    }
}
