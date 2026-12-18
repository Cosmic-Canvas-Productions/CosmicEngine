using Avalonia;
using Cosmic.Studio;
using Cosmic.Tools;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static void UiEditor(string root,string output,string cache)
    {
        int result=Cosmic.Studio.Program.Launch(["--project",root,"--trust-project","--check",output,
            "--validation","--raster","--cache",cache,"--profile",output+".profile","--no-user-packages"],async shell=>
        {
            var s=shell.Session;
            var tools=s.Tools;
            var project=s.Project;
            using var timeout=new CancellationTokenSource(TimeSpan.FromSeconds(60));
            string Now()=>tools.Status().Revision;
            void Picture(string name)=>StudioWindow.Capture(shell.Shell,Path.Combine(output,name+".png"));
            var viewport=shell.Scene;
            int Hit(double x=125,double y=516)
            {
                var size=viewport.Area.Bounds;
                double scale=Math.Min(size.Width/1280,size.Height/720);
                return viewport.ButtonAt(new Point(size.Width*.5+(x-640)*scale,size.Height*.5+(y-360)*scale));
            }
            async Task Display(bool game,int? action=null)
            {
                s.Refresh();
                shell.Dock.Show(game ? "game" : "scene");
                viewport=game ? shell.Game : shell.Scene;
                while (!viewport.Loaded || viewport.Shown.Stamp!=project.State.Revision ||
                       viewport.Displayed!=viewport.CameraVersion || action.HasValue && Hit()!=action.Value)
                {
                    Require(!viewport.Failed,"Game interface failed to render");
                    await Task.Delay(20,timeout.Token);
                }
            }
            tools.Select(Now(),"1");
            await Display(false,0);
            var original=project.WorldDigest(project.State.Revision);
            tools.Play(Now());
            tools.Step(Now(),160);
            await Display(true,1);
            Require(Hit(220)==64 && Hit(206)==0 && Hit(350)==0 && Hit(400,0)==0,"UI hit or letterbox error");
            Picture("Active");

            // Drive the shipping clock at known tick boundaries between rendered samples.
            using var clock=new PlayStream(project,tools);
            void Open()=>clock.Resume(Now());
            uint Step()
            {
                var batch=clock.Advance(8_333_334);
                Require(batch.Count==1 && batch.Dropped==0,"UI test clock drift");
                return (uint)System.Numerics.BitOperations.PopCount(batch.Sample.Buttons.Pulses);
            }
            ulong origin=viewport.Shown.Stamp.Generation;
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
            await Display(true,1);
            Picture("Paused");
            tools.Step(Now(),1);
            await Display(false);
            Require(Hit()==0 && Hit(270)==0,"Scene controls captured game input");
            Picture("Scene");
            tools.Step(Now(),1,taps:["Power"]);
            await Display(true,1);
            Require(tools.GameInterface(Now(),0,32).Commands[10].Text=="59°","Resume failed");
            tools.Stop(Now());
            await Display(false,0);
            Require(project.WorldDigest(project.State.Revision)==original && !s.Dirty &&
                project.ScriptAllocatedBytes==0,"UI dirtied the edit scene or allocated during a tick");
            Console.WriteLine("Studio game UI passed two buttons, stale generations, cancel, pause, viewport and edit recovery");
        });
        Require(result==0 && Host.cosmic_view_errors()==0,"Game UI checks failed");
    }
}
