using Cosmic.Tools;
using Cosmic.Studio;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using Avalonia.Input;
using Avalonia.Controls;
using Avalonia.VisualTree;

namespace Cosmic.OrbitChecks;
internal static partial class Checks
{
    private static async Task<int> CodeTests(string repo,string output)
    {
        if (Path.Exists(output)) throw new IOException("Use a new C# workspace.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        var game=GameWorkspace.NewStudioProject(At("Code"),"Code");
        string[] options=[Assembly.GetExecutingAssembly().Location,"--source-host",output,"--project",game.Root,
            "--trust-project","--raster","--cache",Path.Combine(repo,"out","Phase3","Cache"),"--validation",
            "--stdio","--allow-project-authoring","--allow-editor-authoring","--trust-editor-code","--no-user-packages",
            "--profile",At("Profile"),"--check",At("Evidence")];
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(3));
        await using var a=await AgentDriver.Connect("dotnet",options,output,limit.Token);
        async Task Wait(string name)
        {
            await Until(()=>File.Exists(At(name)) || File.Exists(At("Failure.txt")),"Source host waiting for "+name,80);
            if (File.Exists(At("Failure.txt"))) throw new InvalidOperationException(File.ReadAllText(At("Failure.txt")));
        }
        await Wait("Draft.ready");
        var disk=game.ReadScript("Scripts/Beacon.cs");
        await a.Call("studio_write_script",new{revision=await a.Revision(),path=disk.Path,digest=disk.Digest,content="public class Unexpected {}"},true);
        Require(game.ReadScript(disk.Path)==disk,"Agent overwrote the local draft.");
        File.WriteAllText(At("Checked.ready"),"OK");
        await Wait("Tool.ready");
        var original=File.ReadAllBytes(At("Code/Editor/ReportWindow.cs"));
        await a.Call("studio_write_editor",new{revision=await a.Revision(),name="ReportWindow",
            digest=Convert.ToHexString(SHA256.HashData(original)),content="public class Unexpected {}"},true);
        Require(File.ReadAllBytes(At("Code/Editor/ReportWindow.cs")).AsSpan().SequenceEqual(original),"Agent replaced editor source.");
        File.WriteAllText(At("ToolChecked.ready"),"OK");
        await Wait("Done.json");
        Console.WriteLine("Passed Studio source editing, compiler navigation, conflict review, agent draft protection, editor discovery and activation after Stop.");
        return 0;
    }
    private static async Task WithSource(StudioWindow host,string output)
    {
        string At(string name)=>Path.Combine(output,name);
        try
        {
            var pane=host.Scripts;
            var s=host.Session;
            var game=s.Game!;
            host.Workspaces.Switch("Programming");
            host.Invoke("scripts");
            await pane.Create("Beacon");
            var editor=pane.Input;
            string initial=editor.Text;
            var file=pane.Current!;
            Require(editor.SyntaxHighlighting!=null && initial.Contains("DegreesPerSecond") && !pane.Dirty,"Runtime template or highlighter.");
            editor.Text=initial.Replace("= 60;","= 47;");
            Require(pane.Dirty,"No runtime draft.");
            File.WriteAllText(At("Draft.ready"),"OK");
            await Until(()=>File.Exists(At("Checked.ready")),"No source response.");
            var disk=game.ReadScript(file);
            var prior=disk.Text.Replace("= 60;","= 39;");
            game.WriteScript(file,disk.Digest,prior);
            await pane.InspectDisk();
            await Until(()=>pane.Conflict!=null,"Missing external edit conflict.");
            Require(editor.Text.Contains("= 47;") && pane.Dirty,"Lost human work.");
            await Flush();StudioWindow.Capture(host.Shell,At("Conflict.png"));
            var review=pane.Conflict!;
            long before=pane.Version;
            var update=game.WriteScript(file,review.Digest,prior+"\n// Independent change\n");
            try {await pane.Choose(review,before,true);throw new Exception("Stale conflict accepted.");}
            catch(IOException) {}
            await pane.InspectDisk();
            await Until(()=>pane.Conflict?.Digest==update.Digest,"Stale comparison.");
            await pane.Choose(pane.Conflict!,pane.Version,true);
            editor.Text+="\n// Independent change\n";
            await pane.Save(true);
            Require(!pane.Dirty && game.Last?.Succeeded==true && s.Project.ScriptTypes.Any(t=>t.Name=="Beacon"),
                "No gameplay activation. "+s.CompilerOutput);
            string? last=s.ActiveCode;
            var good=editor.Text;
            editor.Text=good.Replace("= 47;","= MissingName;");
            await pane.Save(true);
            File.WriteAllText(At("Diagnostics.txt"),s.CompilerOutput);
            Require(s.ActiveCode==last && s.CompileIssue!=null && pane.Messages.ItemCount>0,"Build diagnostics unavailable.");
            pane.Messages.SelectedIndex=0;
            editor.CaretOffset=0;
            await pane.Jump();
            Require(editor.TextArea.Caret.Line>3,"Compiler location was not navigable.");
            await Flush();
            StudioWindow.Capture(host.Shell,At("CompileError.png"));
            editor.Text=good;
            await pane.Save(true);
            Require(s.CompileIssue==null && s.Project.ScriptTypes.Count>0,"Build did not recover.");
            var code=s.ActiveCode;
            s.Debugger.Begin(continuous:false);
            s.Refresh();
            editor.Text=good.Replace("= 47;","= 41;");
            await pane.Save(true);
            Require(s.ActiveCode==code && s.QueuedCode!=null,"Play code changed before Stop.");
            s.PlayStop();
            await s.Activation;
            await Until(()=>!s.Compiling && s.ActiveCode!=code,"No activation at Stop.");
            await pane.Create("ReportWindow",true);
            editor.Text=editor.Text.Replace("Selected objects","Scene selection");
            Require(pane.Dirty,"Missing editor draft.");
            File.WriteAllText(At("Tool.ready"),"OK");
            await Until(()=>File.Exists(At("ToolChecked.ready")),"No editor response.");
            await Until(()=>!host.Extensions.Busy,"Local extension watcher.");
            await pane.Save(true);
            await Until(()=>host.Extensions.Tools.Any(t=>t.Id=="local.reportwindow"),"No registration: "+host.Extensions.Diagnostics);
            await Flush();
            StudioWindow.Capture(host.Shell,At("Tool.png"));
            host.Invoke("show.scripts");
            await pane.Open(file);
            editor.Text+="\n// keyboard save\n";
            editor.TextArea.RaiseEvent(new KeyEventArgs {RoutedEvent=InputElement.KeyDownEvent,Source=editor.TextArea,Key=Key.S,KeyModifiers=KeyModifiers.Control});
            await Until(()=>!pane.Busy && !pane.Dirty,"Ctrl+S did not save code.");
            Require(game.ReadScript(file).Text.EndsWith("// keyboard save\n") && !s.Dirty,"Scene shortcut captured the code action.");
            File.WriteAllText(At("Done.json"),JsonSerializer.Serialize(new{last,code,active=s.ActiveCode,
                files=pane.Files.List(s.Token),tools=host.Extensions.Tools.Select(x=>x.Id)},Json));
        }
        catch(Exception e)
        {
            File.WriteAllText(At("Failure.txt"),e.ToString());
            throw;
        }
    }

    private static int OrbitRecovery(string repo,string output,string pass)
    {
        if (pass is not ("interrupt" or "restore")) throw new ArgumentException("Choose interrupt or restore.");
        bool writing=pass=="interrupt";
        string At(string name)=>Path.Combine(output,name);
        if (writing)
        {
            if (Path.Exists(output)) throw new IOException("A fresh recovery test is required.");
            Directory.CreateDirectory(output);
            GameWorkspace.NewStudioProject(At("Harbour"),"Harbour");
        }
        else if (!File.Exists(At("Crash.json")) || Path.Exists(At("Restored.json"))) throw new IOException("Use only an interrupted fixture.");
        return Program.Launch(["--project",At("Harbour"),"--trust-project","--raster","--cache",Path.Combine(repo,"out","Phase3","Cache"),
            "--validation","--profile",At("Profile"),"--no-user-packages"],async host=>
        {
            var s=host.Session;
            var game=s.Game!;
            var pane=host.Scripts;
            string initial=SceneStorage.Read(game.Scene).Scene.Digest;
            Require(s.Options.Check==null && s.Recovery!=null && s.Ready && s.Project.State.Count==0,"Start recovery under normal options.");
            string name="Scripts/Keel.cs";
            if (writing)
            {
                host.Invoke("scripts");
                await pane.Create("Keel");
                pane.Input.Text+="\n// private unsaved draft\n";
                s.Tools.CreateBatch(s.Tools.Status().Revision,[new("Reef"),new("Mooring")]);
                s.Refresh();
                var store=new RecoveryStore(s.Options);
                await Until(()=>Directory.Exists(store.Folder) && Directory.EnumerateFiles(store.Folder,"*.scene.json").Any() &&
                    !s.Recovery!.Busy && pane.CheckpointFile!=null,"No recovery data was captured.",40);
                Require(store.Latest(default)==null,"Running session visible as abandoned.");
                store.Dispose();
                await Flush();
                StudioWindow.Capture(host.Shell,At("Before.png"));
                File.WriteAllText(At("Crash.json"),JsonSerializer.Serialize(new{initial,code=game.ReadScript(name).Digest,draft=pane.CheckpointFile},Json));
                // No closing event, Dispose, application exit, or recovery cleanup.
                // This is the child test process, in a newly-created workspace.
                Environment.Exit(73);
            }
            else
            {
                var before=JsonSerializer.Deserialize<JsonElement>(File.ReadAllText(At("Crash.json")));
                string digest=StringOf(before,"code");
                string checkpoint=StringOf(before,"draft");
                Require(digest==game.ReadScript(name).Digest && initial==StringOf(before,"initial"),"Crash changed originals.");
                await Until(()=>s.Recovery!.Previous!=null && host.RecoverScene.IsEffectivelyVisible,"Recovery unavailable.");
                var copy=s.Recovery!.Previous!;
                await Flush();
                StudioWindow.Capture(host.Shell,At("Offer.png"));
                PressButton(host.RecoverScene);
                await Until(()=>!s.Writing && s.Dirty && s.Document==null && s.Project.State.Count==2,"Restore did not detach from the original.");
                Require(s.Project.Find(2).Name=="Mooring","Unexpected recovered scene.");
                string destination=At("Harbour/Scenes/Restored.scene.json");
                await s.Save(destination);
                host.Invoke("scripts");
                await pane.Restore(checkpoint);
                Require(pane.Dirty && pane.Input.Text.Contains("private unsaved draft") && game.ReadScript(name).Digest==digest,
                    "C# recovery changed the source on disk.");
                await Flush();
                StudioWindow.Capture(host.Shell,At("Recovered.png"));
                Require(initial==SceneStorage.Read(game.Scene).Scene.Digest && SceneStorage.Matches(copy) &&
                    File.Exists(checkpoint) && copy.Digest==SceneStorage.Read(destination).Scene.Digest,"Original or recovery data changed.");
                await pane.Save(false);
                Require(game.ReadScript(name).Text.Contains("private unsaved draft"),"Reviewed recovery save failed.");
                var renamed=At("Moved.cs.txt");
                var source=Path.Combine(game.Root,name);
                File.Move(source,renamed);
                try
                {
                    await pane.Restore(checkpoint);
                    Require(pane.Detached && pane.Dirty && pane.Input.Text.Contains("private unsaved draft") &&
                        !File.Exists(source),"A renamed source prevented independent draft recovery.");
                    string restored=At("Recovered.cs.txt");
                    await pane.SaveRecovered(restored);
                    Require(!pane.Dirty && File.ReadAllText(restored)==pane.Input.Text && File.Exists(checkpoint) &&
                        !File.Exists(source),"Recovered text overwrote the missing source or lost the private draft.");
                }
                finally {File.Move(renamed,source);}
                File.WriteAllText(At("Restored.json"),JsonSerializer.Serialize(new{initial,copy,checkpoint,digest,
                    after=game.ReadScript(name).Digest,destination},Json));
                Console.WriteLine("Passed interrupted scene and script recovery, explicit save as a separate document and preservation of original recovery bytes.");
                host.Close();
            }
        });
    }
}
