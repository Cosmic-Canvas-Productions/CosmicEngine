using Cosmic.Tools;
using Cosmic.Studio;
using System.IO;
using System.Diagnostics;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static void Documents(string root,string bin,string output)
    {
        if (Directory.Exists(output)) throw new IOException("Choose a fresh document test directory");
        Directory.CreateDirectory(output);
        string scene=Path.Combine(root,"Samples","Games","Relay","Assets","Game.scene.json");
        string catalog=Path.Combine(root,"Samples","Games","Orbit","Orbit.assets.json");
        string dll=Path.Combine(bin,"Relay",Cosmic.Tools.GameWorkspace.HostConfiguration,"Relay.dll");
        using var source=new ScriptSource(dll);
        using var project=source.Open(scene,catalog,null);
        var tools=new SceneTools(project,output,null,project.Actions,null,source);
        var options=new Options(scene,catalog,null,dll,true,null,output,Path.Combine(output,"Cache"),null,false,true,false);
        var app=new Application { ShutdownMode=ShutdownMode.OnExplicitShutdown };
        var original=SceneStorage.Read(scene);
        using var observer=new RecoveryStore(options);
        using (var interrupted=new RecoveryStore(options))
            interrupted.Write(s=>s.Write(original.Bytes),default);
        using var shell=new Shell(options,project,tools);
        const int w=1420,h=840;
        shell.Measure(new Size(w,h));
        shell.Arrange(new Rect(0,0,w,h));
        shell.UpdateLayout();
        string path=Path.Combine(output,"Test & level Ω.scene.json");
        string invalid=Path.Combine(output,"Broken.scene.json");
        File.WriteAllText(invalid,"{");
        string empty=Path.Combine(output,"Empty.scene.json");
        File.WriteAllText(empty,"""{"cosmicScene":1,"lastId":"0","objects":[]}""");
        string other=Path.Combine(output,"Unbound.scene.json");
        File.WriteAllText(other,"""
            {"cosmicScene":1,"lastId":"1","objects":[{"id":"1","parent":"0","name":"Missing",
            "local":[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1],"scripts":["9876543210"]}]}
            """);
        Exception? failure=null;
        using var deadline=new CancellationTokenSource(TimeSpan.FromSeconds(150));
        async Task Until(Func<bool> ready)
        {
            while (!ready()) await Task.Delay(20,deadline.Token);
        }
        async Task Display(string? capture=null)
        {
            await Until(()=>shell.ImageReady && shell.CurrentFrame.Stamp==project.State.Revision);
            if (capture==null) return;
            shell.UpdateLayout();
            var bitmap=new RenderTargetBitmap(w,h,96,96,PixelFormats.Pbgra32);
            bitmap.Render(shell);
            var encoder=new PngBitmapEncoder();
            encoder.Frames.Add(BitmapFrame.Create(bitmap));
            using var file=File.Open(Path.Combine(output,capture+".png"),FileMode.CreateNew);
            encoder.Save(file);
        }
        static MessageBoxResult Discard()=>MessageBoxResult.No;
        async Task Refuse(Func<Task> action,string reason)
        {
            var start=project.State;
            try { await action(); }
            catch (Exception e) when (e is IOException or InvalidOperationException or ArgumentException or
                ModelContextProtocol.McpException)
            {
                Require(start==project.State,"Refused operation changed the world. "+reason);
                Console.Error.WriteLine("Refused "+reason+"   "+e.Message);
                return;
            }
            throw new InvalidOperationException("Accepted "+reason);
        }

        shell.Failed+=error=>{ failure=error; app.Shutdown(1); };
        app.Startup+=async (_,_) =>
        {
            try
            {
                await Display("Source");
                await Until(()=>shell.AvailableRecovery!=null);
                Require(shell.CurrentPath==null && !shell.Unsaved,"Unprotected source");
                var search=(TextBox)shell.FindName("Search");
                search.Text="Marble";
                Require(await shell.Document(Shell.FileAction.New),"New scene refused");
                await Display("New");
                Require(project.State.Count==1 && project.Find(1).Camera!=null && search.Text=="" &&
                    !project.State.CanUndo && shell.Unsaved,"New scene did not reset the hierarchy");
                Require(!await shell.Document(Shell.FileAction.Open,scene,()=>MessageBoxResult.Cancel),
                    "Canceled open replaced the new scene");
                Require(await shell.Document(Shell.FileAction.SaveAs,path),"Save As refused");
                Require(shell.CurrentPath==path && !shell.Unsaved,"Missing document identity after Save As");
                var previous=SceneStorage.Read(path);
                tools.Rename(tools.Status().Revision,"1","Camera Ω");
                await Display();
                Require(shell.Unsaved && await shell.Document(Shell.FileAction.Save),"Tracked Save failed");
                Require(!shell.Unsaved && !SceneStorage.Matches(previous.Scene),"Save did not publish new bytes");
                var backup=Directory.GetFiles(output,"*.bak").Single();
                Require(File.ReadAllBytes(backup).SequenceEqual(previous.Bytes),"Save lost the previous scene");
                await Refuse(()=>shell.Document(Shell.FileAction.SaveAs,path),"overwrite through Save As");
                tools.Undo(tools.Status().Revision);
                await Display();
                Require(shell.Unsaved,"Undo went past the save point unnoticed");
                tools.Redo(tools.Status().Revision);
                await Display();
                Require(!shell.Unsaved,"Redo did not reach the save point");
                tools.Rename(tools.Status().Revision,"1","Local work");
                await Display("Dirty");
                await Refuse(()=>shell.Document(Shell.FileAction.Open,invalid,Discard),"broken JSON");
                await Refuse(()=>shell.Document(Shell.FileAction.Open,other,Discard),"missing script");
                Require(project.State.CanUndo && shell.Unsaved && project.Find(1).Name=="Local work",
                    "History lost after invalid opens");
                try
                {
                    await shell.Document(Shell.FileAction.Open,scene,()=>
                    {
                        Task.Run(()=>tools.Rename(tools.Status().Revision,"1","Agent change")).GetAwaiter().GetResult();
                        return MessageBoxResult.No;
                    });
                    throw new Exception("Stale discard replaced an edit");
                }
                catch (Exception e) when (e is InvalidOperationException or ModelContextProtocol.McpException) { }
                Require(project.Find(1).Name=="Agent change" && project.State.CanUndo,"Missed a racing edit");
                await Display();
                // Observe a real debounced save. A second window must not
                // offer it for recovery while this one is still editing.
                await Until(()=>Directory.GetFiles(observer.Folder,"*.scene.json").Length==2);
                Require(SceneStorage.Read(observer.Latest(default)!.FileName).Scene.Digest==original.Scene.Digest,
                    "Live recovery superseded interrupted work");
                var current=Directory.GetFiles(observer.Folder,"*.scene.json")
                    .Select(file=>SceneStorage.Read(file).Scene).Single(item=>item.Digest!=original.Scene.Digest);
                using (var read=new Project(current.FileName))
                    Require(read.Find(1).Name=="Agent change","Autosave missed the latest agent edit");
                File.WriteAllText(path,"external edit");
                await Refuse(()=>shell.Document(Shell.FileAction.Save),"external file change");
                Require(shell.Unsaved && File.ReadAllText(path)=="external edit","External work was overwritten");
                Require(await shell.Document(Shell.FileAction.Restore,null,Discard),"Restore refused");
                await Display("Recovered");
                Require(project.State.Count==126 && shell.Unsaved && shell.CurrentPath==null && !project.State.CanUndo,
                    "Recovery should load a protected unsaved scene");
                string copy=Path.Combine(output,"Recovered.scene.json");
                Require(await shell.Document(Shell.FileAction.SaveAs,copy),"Restored file save failed");
                Require(await shell.Document(Shell.FileAction.Open,empty),"Empty scene refused");
                await Display("Empty");
                Require(project.State.Count==0 && project.State.Selection==0 && !shell.Unsaved,"Bad empty scene state");
                Require(await shell.Document(Shell.FileAction.Open,copy),"Re-open refused");
                await Display("Reopened");
                Require(project.State.Count==126 && shell.CurrentPath==copy,"Re-open failed");
                var play=tools.Play(tools.Status().Revision);
                var tick=tools.Step(play.Revision,12);
                await Display();
                Require(project.State.Playing && project.State.Revision.Tick==12,"Reopened game did not run");
                await Refuse(()=>shell.Document(Shell.FileAction.Open,empty),"open during play");
                tools.Stop(tick.Revision);
                await Display();
                Require(await shell.Document(Shell.FileAction.Open,scene),"Source refused");
                await Display();
                Require(shell.CurrentPath==null && !shell.Unsaved && SceneStorage.Matches(original.Scene),
                    "Launch source became writable or changed");
                Require(await shell.ConfirmClose(()=>throw new InvalidOperationException("Unexpected dirty prompt")),
                    "Could not close clean scene");
                app.Shutdown();
            }
            catch (Exception error) { failure=error; app.Shutdown(1); }
        };
        app.Run();
        if (failure!=null) System.Runtime.ExceptionServices.ExceptionDispatchInfo.Capture(failure).Throw();
        shell.Dispose();
        Require(Host.cosmic_view_errors()==0 && Directory.GetFiles(observer.Folder,"*.scene.json").Length==1,
            "Unexpected GPU validation error or abandoned recovery file");
        Console.Error.WriteLine("Studio File tests passed. New, open, zero objects, Save As, save point, conflict, failed opens, stale discard, background recovery, restored play and clean close.");
    }
}
