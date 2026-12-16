using Cosmic.Tools;
using Cosmic.Studio;
using System.IO;
using System.Numerics;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Threading;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static void ShellTest(string root,string bin,string output)
    {
        Directory.CreateDirectory(output);
        var scene = Path.Combine(root,"Samples","Games","Relay","Assets","Game.scene.json");
        var catalog = Path.Combine(root,"Samples","Games","Orbit","Orbit.assets.json");
        var dll = Path.Combine(bin,"Relay",Cosmic.Tools.GameWorkspace.HostConfiguration,"Relay.dll");
        using var source = new ScriptSource(dll);
        using var project = source.Open(scene,catalog,null);
        var tools = new SceneTools(project,output,null,project.Actions,null,source);
        var options = new Options(scene,catalog,null,dll,true,null,output,Path.Combine(output,"Cache"),null,false,true,false);
        var app = new Application { ShutdownMode=ShutdownMode.OnExplicitShutdown };
        using var shell=new Shell(options,project,tools);
        const int w=1420,h=840;
        shell.Measure(new Size(w,h));
        shell.Arrange(new Rect(0,0,w,h));
        shell.UpdateLayout();
        var timeout=new DispatcherTimer { Interval=TimeSpan.FromSeconds(90) };
        Exception? failure=null;
        void Fail(Exception error) { failure=error; app.Shutdown(1); }
        timeout.Tick+=(_,_)=>Fail(new TimeoutException("Timed out waiting for Studio"));
        shell.Failed+=Fail;
        timeout.Start();
        int phase=0;
        Vector2 start=default;
        var before=project.State;
        var marble=project.Find(1);
        var child=project.Find(3);
        void Record(string name)
        {
            shell.UpdateLayout();
            var bitmap=new RenderTargetBitmap(w,h,96,96,PixelFormats.Pbgra32);
            bitmap.Render(shell);
            var encoder=new PngBitmapEncoder();
            encoder.Frames.Add(BitmapFrame.Create(bitmap));
            using var file=File.Open(Path.Combine(output,name+".png"),FileMode.CreateNew);
            encoder.Save(file);
        }
        void Click(string name)
        {
            var button=(Button)shell.FindName(name);
            Require(button.IsEnabled,"Disabled button "+name);
            button.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
        }
        shell.Presented+=()=>
        {
            try
            {
                if (phase==0)
                {
                    Require(!shell.Unsaved && before.Selection==1,"Startup selection is unavailable");
                    Click("MoveTool");
                    var viewport=(Grid)shell.FindName("Viewport");
                    var plane=new CameraPlane(shell.CurrentFrame.Camera,
                        new((float)viewport.ActualWidth/2,(float)viewport.ActualHeight/2),
                        (float)Math.Min(viewport.ActualHeight,viewport.ActualWidth*9/16));
                    start=plane.Project(marble.World.Translation);
                    Require(shell.BeginGesture(start),"Move handle missed the marble origin");
                    for (int i=0;i<60;i++) shell.UpdateGesture(start+new Vector2(2*i+1,0),false);
                    phase=10;
                }
                else if (phase==10)
                {
                    Record("Dragging");
                    Require(project.State==before && project.Find(3).World==child.World && !shell.Unsaved,
                        "Preview changed the authored scene");
                    shell.CommitGesture();
                    Require(project.State.CanUndo && shell.Unsaved && project.Find(3).World!=child.World,"Commit lost child");
                    Click("Undo");
                    Require(!project.State.CanUndo && !shell.Unsaved && project.Find(3).World==child.World,"Drag made extra history");
                    phase=11;
                }
                else if (phase==11 && shell.CurrentFrame.Stamp==project.State.Revision)
                {
                    Require(shell.BeginGesture(start),"Could not drag after undo");
                    shell.UpdateGesture(start+new Vector2(-60,0),false);
                    shell.CancelGesture();
                    Require(project.Find(3).World==child.World && !project.State.CanUndo,"Cancelled drag committed");
                    phase=12;
                }
                else if (phase==12)
                {
                    Require(shell.BeginGesture(start),"Could not drag a second time");
                    shell.UpdateGesture(start+new Vector2(-65,0),false);
                    tools.Rename(tools.Status().Revision,"1","Agent marble");
                    phase=13;
                }
                else if (phase==13 && shell.CurrentFrame.Stamp==project.State.Revision)
                {
                    shell.CommitGesture();
                    Require(project.Find(1).Name=="Agent marble" && project.Find(3).World==child.World,
                        "Stale gesture overwrote an agent edit");
                    Click("Undo");
                    Require(!project.State.CanUndo && !shell.Unsaved,"Stale drag entered undo history");
                    phase=14;
                }
                else if (phase==14 && shell.CurrentFrame.Stamp==project.State.Revision)
                {
                    Record("Restored");
                    Require(shell.CurrentFrame.Stamp==project.State.Revision,"Initial frame mismatch");
                    var tree=(ListBox)shell.FindName("SceneTree");
                    tree.SelectedIndex=1;
                    Require(project.State.Selection==3,"Selection did not reach the engine");
                    Click("Duplicate");
                    Require(project.State.Count==127 && project.State.CanUndo,"Duplicate did not commit");
                    Click("Undo");
                    Require(project.State.Count==126 && project.State.CanRedo,"Undo did not restore the world");
                    Click("Redo");
                    Require(project.State.Count==127,"Redo failed");
                    tools.Undo(tools.Status().Revision);
                    phase=1;
                }
                else if (phase==1 && shell.CurrentFrame.Stamp==project.State.Revision)
                {
                    Require(tools.Status().ObjectCount==126,"External undo missed");
                    Click("Play");
                    phase=2;
                }
                else if (phase==2 && shell.CurrentFrame.Stamp.Tick>=4)
                {
                    Click("Pause");
                    var tick=project.State.Revision.Tick;
                    Click("Step");
                    Require(project.State.Revision.Tick==tick+1,"Single frame step advanced the wrong tick");
                    Click("Stop");
                    Require(!project.State.Playing && project.State.Count==126,"Stop failed to restore the edit world");
                    Click("ConsoleTab");
                    var journal=(ListBox)shell.FindName("Journal");
                    var entry=journal.Items.OfType<Notice>().Single(v=>v.Summary.Contains("Course ready with 6 pads"));
                    Require(entry.ObjectId==1 && entry.Summary.Contains("Marble") && entry.Summary.Contains("Ready"),
                        "A script message lost its source");
                    journal.SelectedItem=entry;
                    journal.RaiseEvent(new System.Windows.Input.MouseButtonEventArgs(System.Windows.Input.Mouse.PrimaryDevice,
                        0,System.Windows.Input.MouseButton.Left) { RoutedEvent=Control.MouseDoubleClickEvent });
                    Require(project.State.Selection==1,"Console link did not select the originating object");
                    phase=3;
                }
                else if (phase==3 && shell.CurrentFrame.Stamp==project.State.Revision)
                {
                    timeout.Stop();
                    tools.Rename(tools.Status().Revision,"1","Pending change");
                    Require(!shell.ConfirmClose(()=>MessageBoxResult.Cancel).GetAwaiter().GetResult(),"Closed before discovering a remote edit");
                    Require(!shell.ConfirmClose(() =>
                    {
                        Task.Run(()=>tools.Rename(tools.Status().Revision,"1","Concurrent change")).GetAwaiter().GetResult();
                        return MessageBoxResult.No;
                    }).GetAwaiter().GetResult(),"Discarded a concurrent edit without asking");
                    Require(shell.Unsaved && project.Find(1).Name=="Concurrent change","Lost a concurrent edit");
                    var last=tools.Status();
                    Require(shell.ConfirmClose(()=>MessageBoxResult.No).GetAwaiter().GetResult(),"Could not close the reviewed document");
                    Reject(()=>tools.Rename(last.Revision,"1","Too late"),"closing");
                    phase=4;
                    app.Shutdown();
                }
            }
            catch (Exception error) { Fail(error); }
        };
        app.Run();
        if (failure!=null) throw failure;
        shell.Dispose();
        Require(phase==4 && Host.cosmic_view_errors()==0,"Studio interaction check failed");
        Console.Error.WriteLine("Studio transform preview, grouped commit, cancellation, stale drag, selection, duplicate, undo, redo, shared edit, play, pause, fixed step, stop, console links and concurrent close passed");
    }
}
