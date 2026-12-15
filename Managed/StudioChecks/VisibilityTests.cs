using Cosmic.Tools;
using Cosmic.Studio;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Use a clean project with the same pose on every tick. Changes in
    // visibility must reach the inspector, the live Vulkan view and replay
    // even when the transform graph has nothing to publish.
    private static void DisplayPanel(string output,string cache,bool pools=false)
    {
        if (Directory.Exists(output)) throw new IOException("Choose a fresh display test folder");
        Directory.CreateDirectory(output);
        var game=GameWorkspace.Create(Path.Combine(output,"Signal fan"),"Signal fan",ProjectTemplate.DeskFan);
        File.WriteAllText(Path.Combine(game.Scripts,"Rotor.cs"),pools ? """
            using Cosmic;
            using System.Numerics;

            [Script(1,PoolSize=2)]
            public sealed class Rotor : Behaviour,ISpawnListener
            {
                [Expose(1)] public float DegreesPerSecond=45;
                [Observe(2)] public int Starts;
                public void OnSpawn(ScriptContext item) => ++Starts;
                public void OnDespawn(ScriptContext item) { }
                public override void FixedUpdate(ScriptContext item)
                {
                    float angle=DegreesPerSecond*float.Pi/180*item.Spawns.AgeTicks/120;
                    item.Local=Matrix4x4.CreateRotationZ(angle);
                    item.Local.Translation=item.Spawns.StartPosition;
                }
            }

            [Script(2)]
            public sealed class Workshop : Behaviour,IPlayReady
            {
                [Expose(1)] public ObjectReference Rotor;
                private SpawnHandle first;
                private static readonly Vector3 At=new(0,1.87f,.22f);

                public void OnReady(ScriptContext item)
                {
                    if (!item.Spawns.TrySpawn(Rotor,At,Quaternion.Identity,out first,17))
                        throw new InvalidOperationException("No rotor");
                }

                public override void FixedUpdate(ScriptContext item)
                {
                    var book=item.Spawns;
                    if (item.Time.Tick==2 && !book.TryRetire(first))
                        throw new InvalidOperationException("First rotor expired");
                    if (item.Time.Tick==4 &&
                        (!book.TrySpawn(Rotor,At+new Vector3(-1.85f,.17f,0),Quaternion.Identity,out _,20) ||
                         !book.TrySpawn(Rotor,At,Quaternion.Identity,out _,21)))
                        throw new InvalidOperationException("Missing rotor pair");
                }
            }
            """ : """
            using Cosmic;
            [Script(1)]
            public sealed class Rotor : Behaviour
            {
                [Expose(1)] public float DegreesPerSecond=45;
                [Observe(2)] public int Ticks;
                public override void FixedUpdate(ScriptContext item)
                {
                    item.Visible=(++Ticks&4)==0;
                }
            }
            """);
        var app=new Application { ShutdownMode=ShutdownMode.OnExplicitShutdown };
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(3));
        Exception? failure=null;
        app.Startup+=async (_,_) =>
        {
            try
            {
                var options=Options.Read(["--project",game.Root,"--trust-project","--check",output,
                    "--validation","--cache",cache]) with { Workspace=game,MainFile=SceneStorage.Read(game.Scene).Scene };
                using var source=new ScriptSource(game.AssemblyPath,deferred:true);
                using var project=source.Open(game.Scene,game.Assets,null,game.Id);
                var tools=new SceneTools(project,game.Saves,null,project.Actions,null,source){ExternalScriptTools=false};
                var build=await game.Start(tools);
                Require(build.Succeeded,"Signal fan failed to compile. "+build.Issue+build.Output);
                if (pools)
                {
                    project.SetScripts(project.State.Revision,2,[2]);
                    project.SetScriptFields(project.State.Revision,2,2,[ScriptField.Reference(2,1,1)]);
                    project.SaveNew(project.State.Revision,Path.Combine(output,"Pool.scene.json"));
                }
                project.Select(project.State.Revision,pools ? 1ul : 60ul);
                var edit=project.WorldDigest(project.State.Revision);
                using var shell=new Shell(options,project,tools);
                shell.Failed+=error=>{failure=error;limit.Cancel();};
                shell.Measure(new Size(1660,982));
                shell.Arrange(new Rect(0,0,1660,982));
                shell.UpdateLayout();
                static bool Shows(DependencyObject node,string value)
                {
                    if (node is TextBlock block && block.Text==value && block.ActualHeight>0 && block.ActualWidth>0)
                        return true;
                    for (int i=0;i<VisualTreeHelper.GetChildrenCount(node);++i)
                        if (Shows(VisualTreeHelper.GetChild(node,i),value)) return true;
                    return false;
                }
                async Task<int[]> Frame(string name,string? expected=null)
                {
                    shell.RefreshScene(false);
                    var inspector=(StackPanel)shell.FindName("Properties");
                    while (!shell.ImageReady || shell.CurrentFrame.Stamp!=project.State.Revision ||
                           (expected!=null && !Shows(inspector,expected)))
                        await Task.Delay(20,limit.Token);
                    if (name.Length>0) EditorPicture(output,shell,name,1660,982);
                    var image=(BitmapSource)((Image)shell.FindName("Screen")).Source;
                    int stride=image.PixelWidth*4;
                    var pixels=new int[image.PixelWidth*image.PixelHeight];
                    image.CopyPixels(pixels,stride,0);
                    return pixels;
                }
                if (pools)
                {
                    await Frame("Reserve","2 instances");
                    project.Select(project.State.Revision,60);
                    await Frame("");
                    tools.Play(tools.Status().Revision);
                    await Frame("Queued","Queued");
                    var tree=(ListBox)shell.FindName("SceneTree");
                    Require(tree.Items.Count>94 && !shell.Unsaved && project.State.Count==tree.Items.Count,
                            "Expanded hierarchy changed saved state or missed a descendant");
                    tools.Step(tools.Status().Revision);
                    var single=await Frame("Active","#1  ·  tag 17");
                    tools.Step(tools.Status().Revision);
                    await Frame("Retiring","Retiring");
                    tools.Step(tools.Status().Revision);
                    var none=await Frame("Dormant","Dormant");
                    tools.Step(tools.Status().Revision,5);
                    var pair=await Frame("Reused","#2  ·  tag 21");
                    Require(project.Find(60).VisibleInHierarchy && tools.Pools(tools.Status().Revision,"1")
                           is {Total:2,Instances:[{Status:"active",Serial:"2"},{Status:"active",Root:"95"}]},
                           "Wrong live status or instance serial");
                    int appeared=0,expanded=0;
                    for (int i=0;i<none.Length;++i)
                    {
                        if (none[i]!=single[i]) ++appeared;
                        if (pair[i]!=single[i]) ++expanded;
                    }
                    Require(appeared>1000 && expanded>1000,"Live renderer missed pooled geometry");
                    var copy=tree.Items.OfType<TreeRow>().Single(r=>r.Id==95);
                    tree.SelectedItem=copy;
                    await Frame("Second","#1  ·  tag 20");
                    ulong played=project.WorldDigest(project.State.Revision);
                    var recorded=InputReplay.Capture(project.Actions,new TickInput[8],played);
                    recorded.SaveNew(Path.Combine(output,"Pool.creplay"));
                    tools.Stop(tools.Status().Revision);
                    await Frame("Stopped");
                    Require(tree.Items.Count==94 && tree.SelectedItem is TreeRow { Id:60 } &&
                            !shell.Unsaved && project.WorldDigest(project.State.Revision)==edit,
                            "Did not restore authored selection after inspecting a copy");
                    tools.Play(tools.Status().Revision);
                    Require(project.AdvanceReplay(project.State.Revision,recorded)==played,"Spawn replay diverged");
                    await Frame("Replay","#2  ·  tag 21");
                    tools.Stop(tools.Status().Revision);
                    await Frame("");
                    Require(!shell.Unsaved && project.WorldDigest(project.State.Revision)==edit,
                            "Second play leaked a runtime instance");
                    Console.WriteLine($"Studio pooled branch, {appeared} changed pixels on retirement, {expanded} on reuse, replay {played:x16}, selection and stop passed");
                    return;
                }
                await Frame("");
                tools.Play(tools.Status().Revision);
                var initial=await Frame("Initial","Visible");
                tools.Step(tools.Status().Revision,4);
                var hidden=await Frame("Hidden","Hidden by parent");
                ulong hash=project.WorldDigest(project.State.Revision);
                Require(hash!=edit && !project.Find(1).Visible && project.Find(60) is
                        {Visible:true,VisibleInHierarchy:false},"Hierarchy ignored a hidden root");
                var replay=InputReplay.Capture(project.Actions,new TickInput[4],hash);
                replay.SaveNew(Path.Combine(output,"Hidden.creplay"));
                tools.Step(tools.Status().Revision,4);
                var shown=await Frame("Shown","Visible");
                Require(project.WorldDigest(project.State.Revision)==edit && project.Find(60).VisibleInHierarchy,
                        "Display-only changes drifted gameplay");
                int differences=0;
                for (int i=0;i<hidden.Length;++i)
                    if (hidden[i]!=initial[i] && hidden[i]!=shown[i]) ++differences;
                Require(differences>1000,"No visible branch change in the live frame");
                tools.Stop(tools.Status().Revision);
                await Frame("");
                project.Select(project.State.Revision,1);
                tools.Play(tools.Status().Revision);
                Require(project.AdvanceReplay(project.State.Revision,replay)==hash,"Hidden replay diverged");
                await Frame("Owner","Hidden here");
                tools.Stop(tools.Status().Revision);
                await Frame("");
                Require(project.Find(60).VisibleInHierarchy && !shell.Unsaved &&
                        project.WorldDigest(project.State.Revision)==edit,"Runtime visibility dirtied the project");
                Console.WriteLine($"Studio display-only changes, parent and child status, {differences} changed pixels, hidden replay {hash:x16} and stop passed");
            }
            catch (Exception issue) { failure??=issue; }
            finally { app.Shutdown(); }
        };
        app.Run();
        if (failure!=null) throw failure;
        Require(Host.cosmic_view_errors()==0,"Vulkan errors during display-only updates");
    }
}
