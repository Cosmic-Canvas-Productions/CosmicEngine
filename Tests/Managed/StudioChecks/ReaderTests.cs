using Cosmic.Tools;
using Cosmic.Studio;
using ModelContextProtocol;
using System.IO;
using System.Windows;
using System.Windows.Threading;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Deliberately hold back the renderer. The production dispatcher,
    // revision checks, camera, commands and cancellation paths are live.
    private static void ReaderTest(string root,string bin)
    {
        var scene=Path.Combine(root,"Samples","Games","Relay","Assets","Game.scene.json");
        var catalog=Path.Combine(root,"Samples","Games","Orbit","Orbit.assets.json");
        var dll=Path.Combine(bin,"Relay",Cosmic.Tools.GameWorkspace.HostConfiguration,"Relay.dll");
        using var source=new ScriptSource(dll);
        using var project=source.Open(scene,catalog,null);
        var tools=new SceneTools(project,null,null,project.Actions,null,source);
        var options=new Options(scene,catalog,null,dll,true,null,null,null,null,true,true,false);
        var app=new Application { ShutdownMode=ShutdownMode.OnExplicitShutdown };
        using var shell=new Shell(options,project,tools,periodicUpdates:false);
        var commands=new Shell.StudioCommands(shell);
        using var deadline=new CancellationTokenSource(TimeSpan.FromSeconds(30));
        var cancel=deadline.Token;
        Exception? failure=null;
        using var watchdog=cancel.Register(()=>app.Dispatcher.InvokeAsync(()=>app.Shutdown(1)));

        async Task Rejected(Task task,string part)
        {
            try { await task.WaitAsync(cancel); }
            catch (McpException e) when (e.Message.Contains(part,StringComparison.OrdinalIgnoreCase)) { return; }
            throw new InvalidOperationException("Expected "+part);
        }

        // A dispatcher barrier uses the same priority as the command.
        // No timers or delays decide which operation joins the wait.
        async Task Blocked(Task task)
        {
            var status=await commands.Status(cancel);
            Require(!status.Displayed && !task.IsCompleted,"A viewport wait completed without a display");
            await Rejected(commands.Pick(status.State.Revision,status.View,.5f,.5f,cancel),"in progress");
        }

        async Task Run()
        {
            for (int i=0;i<64;i++)
            {
                var current=await commands.Status(cancel);
                string revision=current.State.Revision,view=current.View;
                using var stop=CancellationTokenSource.CreateLinkedTokenSource(cancel);
                Task request=(i&1)==0 ? commands.Pick(revision,view,.5f,.5f,stop.Token) :
                                        commands.Frame(revision,view,stop.Token);
                await Blocked(request);
                switch (i/2%4)
                {
                    case 0:
                        await stop.CancelAsync();
                        try { await request; throw new InvalidOperationException("A cancelled wait succeeded"); }
                        catch (OperationCanceledException) when (!cancel.IsCancellationRequested) { }
                        break;
                    case 1:
                        await commands.Camera(revision,view,"reset",cancel);
                        await Rejected(request,"stale");
                        break;
                    case 2:
                        await Task.Run(()=>tools.Rename(revision,"1","Test "+i),cancel);
                        var changed=await commands.Status(cancel);
                        Require(revision!=changed.State.Revision,"Edit did not change the stamp");
                        await Rejected(request,"stale");
                        break;
                    case 3:
                        using (var preempted=new CancellationTokenSource())
                        {
                            preempted.Cancel();
                            await stop.CancelAsync();
                            try { await request; throw new InvalidOperationException("Wait was not interrupted"); }
                            catch (OperationCanceledException) when (!cancel.IsCancellationRequested) { }
                            try
                            {
                                await commands.Frame(revision,view,preempted.Token);
                                throw new InvalidOperationException("A pre-cancelled reader succeeded");
                            }
                            catch (OperationCanceledException) when (!cancel.IsCancellationRequested) { }
                        }
                        break;
                }
            }
            var last=await commands.Status(cancel);
            var pending=commands.Frame(last.State.Revision,last.View,cancel);
            await Blocked(pending);
            shell.Dispose();
            await Rejected(pending,"wait ended");
        }

        app.Dispatcher.InvokeAsync(async ()=>
        {
            try { await Run(); app.Shutdown(0); }
            catch (Exception error) { failure=error; app.Shutdown(1); }
        });
        int code=app.Run();
        if (failure!=null) throw failure;
        Require(code==0 && !cancel.IsCancellationRequested,"Studio reader test timed out");
        Console.WriteLine("Studio reads handled 65 contended waits, 48 cancellations, 32 stale revisions or views and shutdown.");
    }
}
