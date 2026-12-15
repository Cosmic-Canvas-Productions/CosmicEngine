using Cosmic.Tools;
using Cosmic.Studio;
using ModelContextProtocol;
using System.IO;
using System.Text;
using System.Windows;
using System.Windows.Controls;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Use real script instances, WPF controls and the Vulkan host. The
    // scene runs offscreen just like the other Studio integration checks.
    private static void LevelPanel(string output,string cache)
    {
        if (Directory.Exists(output)) throw new IOException("Choose a fresh level test directory");
        Directory.CreateDirectory(output);
        var game=GameWorkspace.Create(Path.Combine(output,"Workshop"),"Workshop",ProjectTemplate.DeskFan);
        File.WriteAllText(Path.Combine(game.Scripts,"Lifecycle.cs"),"""
            using Cosmic;
            [Script(2)]
            public sealed class Refuse : Behaviour
            {
                public override void OnStart(ScriptContext item) => throw new InvalidOperationException("Rejected arrival");
            }
            [Script(3)]
            public sealed class Reluctant : Behaviour
            {
                public override void OnStop() => throw new InvalidOperationException("Failed departure");
            }
            """);
        string wide=Path.Combine(output,"Hall.scene.json");
        using (var file=new StreamWriter(new FileStream(wide,FileMode.CreateNew),new UTF8Encoding(false)))
        {
            file.Write("""{"cosmicScene":2,"lastId":"16384","objects":[""");
            for (int i=1;i<=16384;++i)
            {
                if (i>1) file.Write(',');
                file.Write($$"""{"id":"{{i}}","parent":"0","name":"Chair {{i}}","local":[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]}""");
            }
            file.Write("]}");
        }
        var app=new Application { ShutdownMode=ShutdownMode.OnExplicitShutdown };
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(3));
        Exception? failure=null;
        app.Startup+=async (_,_) =>
        {
            try
            {
                var token=limit.Token;
                var options=Options.Read(["--project",game.Root,"--trust-project","--check",output,
                    "--validation","--cache",cache]) with { Workspace=game,MainFile=SceneStorage.Read(game.Scene).Scene };
                using var source=new ScriptSource(game.AssemblyPath,deferred:true);
                using var project=source.Open(game.Scene,game.Assets,null,game.Id);
                var tools=new SceneTools(project,game.Saves,null,project.Actions,null,source)
                    { ExternalScriptTools=false };
                var build=await game.Start(tools);
                Require(build.Succeeded,"Level scripts failed to compile. "+build.Issue+build.Output);
                Revision Now()=>project.State.Revision;
                string Stamp()=>tools.Status().Revision;
                string Save(string title)
                {
                    string path=Path.Combine(output,title+".scene.json");
                    project.SaveNew(Now(),path);
                    return path;
                }
                project.Rename(Now(),1,"Evening fan");
                var camera=project.Find(2).Local;
                camera.M41+=.77f;
                project.Transform(Now(),2,0,camera);
                string evening=Save("Evening");
                project.Undo(Now());
                project.Undo(Now());
                project.Rename(Now(),1,"Daylight fan");
                string day=Save("Daylight");
                project.SetScripts(Now(),2,[2]);
                string failurePath=Save("Refuse");
                project.Undo(Now());
                project.SetScripts(Now(),2,[3]);
                string warning=Save("Departure");
                project.Undo(Now());
                project.Undo(Now());
                project.Select(Now(),1);
                using var shell=new Shell(options,project,tools);
                shell.Failed+=error=>{failure=error;limit.Cancel();};
                shell.Measure(new Size(1660,982));
                shell.Arrange(new Rect(0,0,1660,982));
                shell.UpdateLayout();
                var commands=new Shell.StudioCommands(shell);
                var tree=(ListBox)shell.FindName("SceneTree");
                var search=(TextBox)shell.FindName("Search");
                var title=(TextBlock)shell.FindName("TitleText");
                Button ButtonFor(string id)=>(Button)shell.FindName(id);
                void Click(string id)
                {
                    var b=ButtonFor(id);
                    Require(b.IsEnabled && b.Visibility==Visibility.Visible,"Disabled button "+id);
                    b.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                }
                async Task Frame(string name)
                {
                    shell.RefreshScene(false);
                    await shell.Filtered;
                    while (!shell.ImageReady || shell.CurrentFrame.Stamp!=Now())
                        await Task.Delay(12,token);
                    shell.UpdateLayout();
                    if (name.Length>0) EditorPicture(output,shell,name,1660,982);
                }
                async Task Reject(Task operation,string reason)
                {
                    try { await operation; }
                    catch (OperationCanceledException) when (reason=="cancel") { return; }
                    catch (Exception issue) when ((issue is InvalidOperationException or McpException) &&
                                                issue.Message.Contains(reason,StringComparison.OrdinalIgnoreCase)) { return; }
                    throw new Exception("Expected rejection "+reason);
                }
                project.Rename(Now(),1,"Home unsaved");
                await Frame("");
                search.Text="Home unsaved";
                await Frame("Home");
                Require(shell.Unsaved && tree.Items.Count==1 && tree.SelectedItem is TreeRow { Id:1 } &&
                    ButtonFor("LevelButton").Visibility==Visibility.Collapsed,"Bad initial edit view");
                string homeTitle=title.Text;
                ulong edit=project.WorldDigest(Now());
                tools.Play(Stamp());
                await Frame("");
                var initial=project.State;
                var stored=shell.CurrentOutline;
                await Reject(shell.LoadPlayScene(failurePath,token),"Rejected arrival");
                Require(project.State==initial && shell.CurrentOutline==stored && title.Text==homeTitle &&
                    search.Text=="Home unsaved","Rejected startup changed the editor");
                var canceled=shell.LoadPlayScene(wide,token);
                Click("LevelButton");
                await Reject(canceled,"cancel");
                Require(project.State==initial && !(await commands.Status(token)).FilePending,
                    "Canceled load changed the current tick or left a busy window");
                var stale=shell.LoadPlayScene(wide,token);
                await Reject(shell.LoadPlayScene(day,token),"Finish");
                tools.Step(Stamp(),1);
                await Reject(stale,"Stale");
                Require(Now().Tick==1 && !project.State.InLevel,"The paused load consumed a concurrent step");
                var first=await shell.LoadPlayScene(evening,token);
                await Frame("Evening");
                Require(first.State.InLevel && first.State.Tick=="0" && !first.CleanupFailed && shell.Unsaved &&
                    shell.CurrentOutline.Objects[1].Name=="Evening fan" && title.Text.Contains("Evening") &&
                    search.Text.Length==0 && !ButtonFor("Checkpoints").IsEnabled &&
                    ButtonFor("Save").Visibility==Visibility.Collapsed && project.Find(2).Local==camera,
                    "Scene caption, camera, filter or controls did not follow the new play generation");
                try
                {
                    using var unexpected=shell.BeginCheckpointForm();
                    throw new Exception("A transient play session opened the project's checkpoint slot");
                }
                catch (InvalidOperationException error) when (error.Message.Contains("starting scene")) { }
                int objects=tree.Items.Count;
                ulong firstGeneration=Now().Generation;
                search.Text="Evening";
                await shell.Filtered;
                await shell.LoadPlayScene(day,token);
                await Frame("Daylight");
                Require(Now().Generation!=firstGeneration && shell.CurrentOutline.Objects[1].Name=="Daylight fan" &&
                    tree.Items.Count==objects && search.Text.Length==0 && project.Find(2).Local!=camera &&
                    title.Text.Contains("Daylight"),"The previous hierarchy or camera leaked across identical IDs");
                await shell.LoadPlayScene(warning,token);
                var withWarning=await shell.LoadPlayScene(evening,token);
                Require(withWarning.CleanupFailed && project.State.InLevel && shell.CurrentOutline.Objects[1].Name=="Evening fan",
                    "An outgoing failure was invisible or rolled back a successful activation");

                Click("Play");
                var running=await commands.Status(token);
                Require(running.Running && running.Run!=null,"The play button did not resume the level");
                await Reject(shell.LoadPlayScene(failurePath,token),"Rejected arrival");
                var continued=await commands.Status(token);
                Require(continued.Running && continued.Run==running.Run,"A rejected live level paused the current run");
                while (Now().Tick<4) await Task.Delay(10,token);
                var live=await shell.LoadPlayScene(day,token);
                var ongoing=await commands.Status(token);
                Require(ongoing.Running && ongoing.Run!=running.Run && live.State.Tick=="0",
                    "Continuous play did not follow the replacement scene");
                await Reject(commands.Pause(running.Run!,token),"Stale");
                while (Now().Tick<5) await Task.Delay(10,token);
                Click("Pause");
                var paused=await commands.Status(token);
                Require(!paused.Running && paused.State.InLevel && !paused.FilePending,"Pause lost the live level");
                await Frame("Paused");
                var delayed=shell.LoadPlayScene(wide,token);
                Click("Stop");
                await Reject(delayed,"cancel");
                await Frame("Restored");
                Require(!project.State.Playing && !project.State.InLevel && shell.Unsaved && title.Text==homeTitle &&
                    search.Text=="Home unsaved" && tree.Items.Count==1 && tree.SelectedItem is TreeRow { Id:1 } &&
                    project.WorldDigest(Now())==edit && project.Find(1).Name=="Home unsaved" &&
                    ButtonFor("Save").Visibility==Visibility.Visible && ButtonFor("Checkpoints").IsEnabled,
                    "The edit scene, unsaved marker, selection, filter, controls or world hash changed");
                search.Clear();
                project.Undo(Now());
                await Frame("");
                Require(!shell.Unsaved && project.Find(1).Name=="Rotor","Undo did not reach the saved document");
                project.Redo(Now());
                await Frame("");
                Require(shell.Unsaved && project.Find(1).Name=="Home unsaved","Redo lost the unsaved edit");
                Console.WriteLine($"Studio level changes. {objects} matching IDs, two cancellations, rejected startups, " +
                    "stale changes, new run, cleanup warning, checkpoints, camera and undo recovery passed");
            }
            catch (Exception issue) { failure??=issue; }
            finally { app.Shutdown(); }
        };
        app.Run();
        if (failure!=null) throw failure;
        Require(Host.cosmic_view_errors()==0,"Vulkan errors during level transitions");
    }
}
