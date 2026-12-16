using Cosmic.Studio;
using Cosmic.Tools;
using System.IO;
using System.Runtime.Loader;
using System.Windows;
using System.Windows.Controls;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static void UiEditor(string root,string output,string cache)
    {
        Require(!Path.Exists(output),"Choose a fresh game UI check directory");
        Directory.CreateDirectory(output);
        var app=new Application { ShutdownMode=ShutdownMode.OnExplicitShutdown };
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(3));
        var cancel=limit.Token;
        Exception? failure=null;
        app.Startup+=async (_,_) =>
        {
            try
            {
                var game=GameWorkspace.Open(root);
                var options=Options.Read(["--project",game.Root,"--trust-project","--check",output,
                    "--validation","--cache",cache]) with { Workspace=game,MainFile=SceneStorage.Read(game.Scene).Scene };
                var assembly=AssemblyLoadContext.Default.LoadFromAssemblyPath(game.AssemblyPath);
                using var project=new Project(game.Id,game.Scene,assembly,true,catalogFile:game.Assets);
                var tools=new SceneTools(project,game.Saves,null,project.Actions,null);
                string Now()=>tools.Status().Revision;
                tools.Select(Now(),"1");
                using var shell=new Shell(options,project,tools);
                shell.Failed+=error=>{failure=error;limit.Cancel();};
                void Picture(string name)=>EditorPicture(output,shell,name,1472,884);
                int Hit(double x=125,double y=516)
                {
                    var viewport=shell.Viewport;
                    double w=viewport.ActualWidth,h=viewport.ActualHeight;
                    double scale=Math.Min(w/1280,h/720);
                    return shell.ButtonAt(new Point(w*.5+(x-640)*scale,h*.5+(y-360)*scale));
                }
                async Task Display(int? action=null)
                {
                    shell.RefreshScene(false);
                    while (!shell.ImageReady || shell.CurrentFrame.Stamp!=project.State.Revision ||
                           (action.HasValue && Hit()!=action.Value)) await Task.Delay(20,cancel);
                }
                shell.Measure(new Size(1472,884));
                shell.Arrange(new Rect(0,0,1472,884));
                shell.UpdateLayout();
                await Display(0);
                var original=project.WorldDigest(project.State.Revision);
                tools.Play(Now());
                tools.Step(Now(),160);
                await Display(1);
                Require(Hit(220)==64 && Hit(206)==0 && Hit(350)==0 && Hit(400,0)==0,"UI hit or letterbox error");
                Picture("Active");

                // Drive the real input clock directly so WPF scheduling cannot
                // choose the duration. Route the actions shown in this picture.
                using var clock=new PlayStream(project,tools);
                void Open()=>clock.Resume(Now());
                uint Step()
                {
                    var batch=clock.Advance(8_333_334);
                    Require(batch.Count==1 && batch.Dropped==0,"UI test clock drift");
                    return (uint)System.Numerics.BitOperations.PopCount(batch.Sample.Buttons.Pulses);
                }
                ulong origin=shell.CurrentFrame.Stamp.Generation;
                Open();
                clock.Tap(origin,Hit());
                Require(clock.Advance(0).Count==0 && Step()==1 && Step()==0,"Lost or repeated a UI tap");
                clock.Tap(origin,Hit(270));
                Require(Step()==1,"High action did not fire");
                clock.Tap(origin,Hit());
                clock.Cancel();
                Require(Step()==0,"Canceled action still fired");
                clock.Tap(origin+1,Hit());
                Require(Step()==0,"A different generation fired an action");
                clock.Tap(origin,Hit());
                clock.Pause();
                Open();
                Require(Step()==0,"Pause retained a pending click");
                clock.Pause();

                var page=tools.GameInterface(Now(),0,32);
                Require(page.Commands[10].Text=="60°" && page.Commands[12].Text=="Reverse rotation" &&
                        page.Commands[14].Text=="Resume","Pointer input and inspection disagree");
                await Display(1);
                Picture("Paused");
                shell.SceneMode.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                tools.Step(Now(),1);
                await Display();
                Require(Hit()==0 && Hit(270)==0,"Scene controls captured game input");
                Picture("Scene");
                shell.GameMode.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                tools.Step(Now(),1,taps:["Power"]);
                await Display(1);
                Require(tools.GameInterface(Now(),0,32).Commands[10].Text=="59°","Resume failed");
                tools.Stop(Now());
                await Display(0);
                Require(project.WorldDigest(project.State.Revision)==original && !shell.Unsaved &&
                    project.ScriptAllocatedBytes==0,"UI dirtied the edit scene or allocated during a tick");
                Console.WriteLine("Studio game UI passed two buttons, stale generations, cancel, pause, viewport and edit recovery");
            }
            catch (Exception error) {failure??=error;}
            finally {app.Shutdown(failure==null ? 0 : 1);}
        };
        app.Run();
        if (failure!=null) System.Runtime.ExceptionServices.ExceptionDispatchInfo.Capture(failure).Throw();
        Require(Host.cosmic_view_errors()==0,"Viewport validation error in UI checks");
    }
}
