using Cosmic.Tools;
using Cosmic.Studio;
using System.IO;
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task MigrationEditor(Shell shell,GameWorkspace game,Project project,SceneTools tools,
        Func<string?,Task> display,CancellationToken cancel)
    {
        string Stamp()=>tools.Status().Revision;
        void Set(float value)=>tools.SetScriptFields(Stamp(),"1","1",[new Setting(1,Number:value)]);
        float Current(uint key)
        {
            var fields=project.GetScriptFields(1,1);
            Require(fields.Length==1 && fields[0].Id==key && fields[0].Kind==ScriptFieldKind.Float,
                "Unexpected key in the open document");
            return fields[0].Number;
        }
        Set(60);
        await display(null);
        Require(await shell.Document(Shell.FileAction.Save) && !shell.Unsaved,"Could not save the old schema");
        var disk=SceneStorage.Read(game.Scene).Scene;
        Set(85);
        tools.Undo(Stamp());
        await display(null);
        Require(!shell.Unsaved && Current(1)==60 && project.State.CanRedo,"Test lost the old save point");
        var script=game.ReadScript("Scripts/Rotor.cs");
        string revised=script.Text.Replace("[Expose(1,","[FormerField(1)]\n    [Expose(10,");
        Require(revised!=script.Text,"Missing original speed declaration");
        game.WriteScript(script.Path,script.Digest,revised);
        var build=await shell.BuildCode(cancel);
        await display("Migrated");
        Require(build.Succeeded && build.Migration is { Fields:1,Objects:1,HistoryValues:>=3,States:2 } &&
                shell.Unsaved && Current(10)==60 && SceneStorage.Matches(disk),
                "A script migration failed, silently rewrote the project or appeared clean. "+build.Issue);
        tools.Redo(Stamp());
        await display(null);
        Require(Current(10)==85 && shell.Unsaved,"Redo restored an obsolete script field");
        tools.Undo(Stamp());
        await display(null);
        Require(Current(10)==60 && shell.Unsaved,"Undo restored the old save identity");
        string modern=Path.Combine(Path.GetDirectoryName(game.Scene)!,"Upgraded.scene.json");
        Require(await shell.Document(Shell.FileAction.SaveAs,modern) && !shell.Unsaved &&
                SceneStorage.Matches(disk),"A Save As overwrote the old document");
        Require(await shell.Document(Shell.FileAction.Open,game.Scene) && shell.Unsaved &&
                Current(10)==60 && project.LastScriptMigration.Fields==1,"An upgraded document opened as clean");
        bool asked=false;
        Require(!await shell.Document(Shell.FileAction.Open,modern,()=>{asked=true; return MessageBoxResult.Cancel;}) &&
                asked && shell.Unsaved && shell.CurrentPath==game.Scene,"Switch discarded the upgraded document");
        Require(await shell.Document(Shell.FileAction.Open,modern,()=>MessageBoxResult.No) &&
                !shell.Unsaved && Current(10)==60 && project.LastScriptMigration==default,"Canonical data migrated twice");
        await display(null);
        Console.WriteLine("Studio retained old scene bytes, migrated undo and redo, prompted before switching and saved current keys");
    }

    private static async Task ExportEditor(Shell shell,GameWorkspace game,SceneTools tools,Options options,
        Action<FrameworkElement,string,int,int> picture,CancellationToken cancel)
    {
        Decline(()=>Options.Read(["--project",game.Root,"--trust-project","--allow-project-export"]));
        Decline(()=>Options.Read(["--project",game.Root,"--stdio","--allow-project-export"]));
        Decline(()=>Options.Read(["--scene",game.Scene,"--catalog",game.Assets,"--stdio","--allow-project-export"]));
        Decline(()=>Options.Read(["--project",game.Root,"--stdio","--trust-project",
            "--allow-project-export","--allow-project-export"]));
        var trusted=Options.Read(["--project",game.Root,"--trust-project","--stdio","--allow-project-export"]);
        Require(trusted.AllowProjectExport && !trusted.AllowProjectAuthoring && !trusted.AllowProjectCopies &&
            !options.AllowProjectExport && !Shell.ProjectStart(trusted,game).ArgumentList.Contains("--allow-project-export"),
            "Game export leaked into another capability or window");
        Require(shell.ExportMenu.Visibility==Visibility.Visible && shell.ExportMenu.IsEnabled,
            "The Windows export command is missing");
        var snapshot=File.ReadAllBytes(game.Scene);
        using var form=new ExportForm(shell,game);
        await form.Prepare();
        Require(form.Submit.IsEnabled && form.ParentFolder.Text==game.ExportFolder && !Directory.Exists(game.ExportFolder),
            "Reviewing an export wrote to the project");
        form.FolderName.Text="../unwanted";
        await form.Write();
        Require(form.Game==null && !Directory.Exists(game.ExportFolder) && form.Message.Text.Contains("folder"),
            "Invalid game name passed the export dialog");
        string revision=tools.Status().Revision;
        form.FolderName.Text="Windows game Ω";
        tools.Rename(revision,"1","An applied change");
        shell.RefreshScene(false);
        await form.Write();
        Require(form.Game==null && !Directory.Exists(game.ExportFolder) && form.Submit.Content as string=="Refresh",
            "The project changed after review but Studio exported an old revision");
        await form.Prepare();
        Require(form.SceneTitle.Text.Contains("Applied changes"),"An unsaved export was not identified");
        picture(form,"Export",650,448);
        string folder=Path.Combine(game.ExportFolder,form.FolderName.Text);
        var guard=await shell.PlanExport(cancel);
        var first=form.Write();
        Require(form.Busy && shell.Exporting && !shell.ExportMenu.IsEnabled,"No progress state during export");
        Decline(()=>shell.ExportGame(guard.Revision,guard.Sources,folder,cancel));
        while (form.Busy && form.Step!=ExportStep.Scripts) await Task.Delay(10,cancel);
        Require(form.Busy && form.Step==ExportStep.Scripts,"Export did not show the script compilation phase");
        picture(form,"Compiling",650,448);
        form.Cancel();
        await first;
        Require(!form.Busy && !shell.Exporting && form.Game==null && !Directory.Exists(folder) &&
            !Directory.EnumerateFileSystemEntries(game.ExportFolder).Any() &&
            !File.Exists(Path.Combine(game.Root,".authoring.cosmic-lock")) && form.Message.Text.Contains("canceled"),
            "A canceled export left a build, a lock or a disabled UI");
        await form.Write();
        Require(form.Game?.Directory==folder && form.Step==ExportStep.Publish &&
            File.Exists(Path.Combine(folder,"Play.exe")) && form.Submit.Content as string=="Open folder",
            "Missing exported game. "+form.Message.Text);
        picture(form,"Published",650,448);
        using (var published=new Project(Path.Combine(folder,"Assets","Game.scene.json"),
            catalogFile:Path.Combine(folder,"Assets","Game.assets.json")))
            Require(published.Find(1).Name=="An applied change","Export selected the saved copy");
        Require(File.ReadAllBytes(game.Scene).SequenceEqual(snapshot) && shell.Unsaved &&
            tools.Status().Revision==guard.Revision && game.Capture().Digest==guard.Sources,
            "Export changed project files or the shared revision");
        tools.Undo(guard.Revision);
        shell.RefreshScene(false);
        Require(!shell.Unsaved,"Undo after export failed");
        static IEnumerable<InspectorValue> Find(DependencyObject target)
        {
            for(int i=0;i<VisualTreeHelper.GetChildrenCount(target);i++)
            {
                var child=VisualTreeHelper.GetChild(target,i);
                if (child is InspectorValue input) yield return input;
                foreach(var nested in Find(child)) yield return nested;
            }
        }
        shell.UpdateLayout();
        var nameBox=Find(shell.Properties).Single(n=>System.Windows.Automation.AutomationProperties.GetName(n)=="Object name");
        nameBox.BeginEdit().Text="Local draft";
        Require(shell.InspectorPending,"Name did not enter the pending state");
        Reject(()=>shell.ExportGame(tools.Status().Revision,guard.Sources,null,cancel),"draft");
        shell.DiscardInspector();
        Require(!shell.InspectorPending && !shell.Unsaved,"Export altered draft handling");
        var start=tools.Play(tools.Status().Revision);
        Decline(()=>shell.ExportGame(start.Revision,guard.Sources,null,cancel));
        tools.Stop(start.Revision);
        shell.RefreshScene(false);
        Console.WriteLine("Export dialog, changed revision, compiler cancellation, live scene, draft guard and undo passed");
    }

    private static void EditorPicture(string output,FrameworkElement element,string name,int width,int height)
    {
        element.Measure(new Size(width,height));
        element.Arrange(new Rect(0,0,width,height));
        element.UpdateLayout();
        var bitmap=new RenderTargetBitmap(width,height,96,96,PixelFormats.Pbgra32);
        bitmap.Render(element);
        var encoder=new PngBitmapEncoder();
        encoder.Frames.Add(BitmapFrame.Create(bitmap));
        using var file=File.Open(Path.Combine(output,name+".png"),FileMode.CreateNew);
        encoder.Save(file);
    }

    private static void EditorTest(string output,string cache,bool prefabs=false,bool levels=false,bool progress=false)
    {
        if (Directory.Exists(output)) throw new IOException("Choose a fresh editor test folder");
        Directory.CreateDirectory(output);
        var game=GameWorkspace.Create(Path.Combine(output,"Fan & Ω"),"Workshop",ProjectTemplate.DeskFan);
        if (prefabs) AddPrefabProbe(game);
        if (progress) AddProgressProbe(game);
        Decline(()=>Options.Read(["--project",game.Root]));
        Decline(()=>Options.Read(["--project",game.Root,"--trust-project","--allow-project-authoring"]));
        Decline(()=>Options.Read(["--scene",game.Scene,"--catalog",game.Assets,"--stdio","--allow-project-authoring"]));
        Decline(()=>Options.Read(["--project",game.Root,"--trust-project","--scripts","Game.dll"]));
        var options=Options.Read(["--project",game.Root,"--trust-project","--check",output,
            "--validation","--cache",cache]) with { Workspace=game,MainFile=SceneStorage.Read(game.Scene).Scene };
        using var source=new ScriptSource(game.AssemblyPath,deferred:true);
        using var project=source.Open(game.Scene,game.Assets,null,game.Id);
        var tools=new SceneTools(project,game.Saves,null,project.Actions,null,source){ExternalScriptTools=false};
        var build=game.Start(tools).GetAwaiter().GetResult();
        Require(build.Succeeded,build.Issue??"Bad initial project");
        var app=new Application { ShutdownMode=ShutdownMode.OnExplicitShutdown };
        using var shell=new Shell(options,project,tools);
        using var deadline=new CancellationTokenSource(TimeSpan.FromSeconds(220));
        var token=deadline.Token;
        Exception? failure=null;
        Task<ExportedGame>? closing=null;
        string last=Path.Combine(game.ExportFolder,"Closing game");
        void Picture(FrameworkElement element,string name,int width,int height)=>
            EditorPicture(output,element,name,width,height);
        async Task Display(string? capture=null)
        {
            while (!shell.ImageReady || shell.CurrentFrame.Stamp!=project.State.Revision)
                await Task.Delay(20,token);
            if (capture!=null) Picture(shell,capture,1600,945);
        }
        string Revision()=>tools.Status().Revision;
        shell.Measure(new Size(1600,945));
        shell.Arrange(new Rect(0,0,1600,945));
        shell.UpdateLayout();
        shell.Failed+=error=>{ failure=error; app.Shutdown(1); };
        app.Startup+=async (_,_) =>
        {
            try
            {
                Require(shell.CurrentPath==game.Scene && !shell.Unsaved,"Project should begin on its own clean scene");
                await Display("Initial");
                if (progress)
                {
                    await InspectGameProgress(shell,game,project,tools,Picture,Display,token);
                    app.Shutdown();
                    return;
                }
                if (levels)
                {
                    await ProjectLevelsEditor(shell,game,project,tools,Picture,Display,token);
                    app.Shutdown();
                    return;
                }
                if (prefabs)
                {
                    await PrefabEditor(shell,game,project,tools,Picture,Display,token);
                    app.Shutdown();
                    return;
                }
                await CheckpointEditor(shell,game,project,tools,Picture,Display,token);
                await ExportEditor(shell,game,tools,options,Picture,token);
                using var newProject=new ProjectForm { ProjectTitle={ Text="Workshop" }, ParentFolder={ Text=output } };
                Picture(newProject,"NewProject",505,410);
                var script=new ScriptForm { ClassName={ Text="Turntable" } };
                Picture(script,"NewScript",444,269);
                var rotor=game.ReadScript("Scripts/Rotor.cs");
                using var editor=new SourceEditor(shell,game,tools,game.Capture(token),token);
                Require(await editor.ShowSource(rotor.Path) && editor.Source.Text==rotor.Text && !editor.Modified,
                    "Editor did not show the source file");
                Picture(editor,"Code",1090,820);
                string updated=rotor.Text.Replace(" = 45;"," = 75;");
                editor.Source.Text=updated;
                editor.Source.IsModified=true;
                Require(!await editor.ShowSource(rotor.Path,true,()=>MessageBoxResult.Cancel) &&
                    editor.Source.Text==updated,"A canceled reload discarded edits");
                game.WriteScript(rotor.Path,rotor.Digest,rotor.Text+"// External change\n");
                Require(!await editor.SaveFile() && editor.Modified &&
                    editor.Result.Text.Contains("changed") && editor.Source.Text==updated,"An external edit was overwritten");
                Require(await editor.ShowSource(rotor.Path,true,()=>MessageBoxResult.No) &&
                    editor.Source.Text.Contains("External change"),"Unable to recover an external file");
                editor.Source.Document.Insert(0,"#error Enforced test failure\n");
                Require(editor.Modified,"Typing did not set the dirty flag");
                string revision=Revision();
                var rejected=await editor.Compile();
                Require(rejected is { Succeeded:false } && rejected.Active==build.Active && Revision()==revision,
                    "A compiler error replaced the running scripts. "+editor.Result.Text);
                int number=editor.Log.Document.Lines.First(line=>editor.Log.Document.GetText(line).Contains("error CS")).LineNumber;
                Require(await editor.Follow(number) && editor.Source.TextArea.Caret.Line==1,"Cannot locate a diagnostic");
                Picture(editor,"Diagnostic",1090,820);
                editor.Source.Document.Replace(0,editor.Source.Document.TextLength,updated);
                var next=await editor.Compile();
                Require(next is {Succeeded:true,Changed:true} && next.Active!=build.Active && !editor.Modified &&
                    !shell.Unsaved,"C# save, rebuild and reload failed. "+editor.Result.Text);
                await Display();
                tools.Play(Revision());
                tools.Step(Revision(),120);
                Require(Math.Abs(project.Find(1).Local.M11-Math.Cos(75*Math.PI/180))<.0001,"Built script did not change motion");
                await Display("Play");
                tools.Stop(Revision());
                await Display();
                var before=game.Capture(token);
                var added=await shell.CreateCode("Turntable",1,Revision(),before.Digest,token);
                await Display("Attached");
                Require(project.Find(1).Scripts.Length==2 && project.Find(1).Scripts[1].ToString()==added.Id &&
                    shell.Unsaved,"New script was not attached");
                tools.Undo(Revision());
                await Display();
                Require(project.Find(1).Scripts.Length==1 && !shell.Unsaved,"Undo did not restore the clean authored version");
                tools.Redo(Revision());
                await Display();
                Require(await shell.Document(Shell.FileAction.Save) && !shell.Unsaved && shell.CurrentPath==game.Scene,
                    "Project Save did not update its own document");
                using (var read=new Project(game.Scene,catalogFile:game.Assets))
                    Require(read.Find(1).Scripts.Length==2,"Saved attachment missing from reopened file");
                var backup=Directory.GetFiles(Path.GetDirectoryName(game.Scene)!,"*.bak").Single();
                Require(SceneStorage.Matches(options.MainFile! with { FileName=backup }),"The previous scene was lost");
                await MigrationEditor(shell,game,project,tools,Display,token);
                var final=await shell.PlanExport(token);
                closing=shell.ExportGame(final.Revision,final.Sources,last,token);
                Require(await shell.ConfirmClose(()=>throw new InvalidOperationException("Unexpected dirty prompt")),
                    "Closing a saved project failed");
                Console.WriteLine("Studio project, permissions, source conflict, compiler diagnostics, repaired angle, new attachment, undo and scene backup passed.");
                app.Shutdown();
            }
            catch (Exception error) { failure=error; app.Shutdown(1); }
        };
        app.Run();
        if (failure!=null) System.Runtime.ExceptionServices.ExceptionDispatchInfo.Capture(failure).Throw();
        shell.Dispose();
        if (levels || progress)
        {
            Require(Host.cosmic_view_errors()==0 && !File.Exists(Path.Combine(game.Root,".authoring.cosmic-lock")),
                "Level editor validation or cleanup failed");
            return;
        }
        if (prefabs)
        {
            Require(Host.cosmic_view_errors()==0 && !shell.PrefabBusy,"Validation failure or prefab task leaked");
            return;
        }
        Require(closing is { IsCompleted:true, IsCompletedSuccessfully:false } && !Directory.Exists(last) &&
            !File.Exists(Path.Combine(game.Root,".authoring.cosmic-lock")),
            "Shutdown failed to join a canceled export");
        Require(Host.cosmic_view_errors()==0,"Viewport validation error in the project editor");
    }
}
