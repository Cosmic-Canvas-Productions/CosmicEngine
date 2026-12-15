using Cosmic.Tools;
using Cosmic.Studio;
using System.IO;
using System.Text.Json;
using System.Windows;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Use real model data with a numbered scene open. The primary export
    // scene on disk must remain the entry level after staging the live edits.
    private static void StreamingEditor(string output,string cache)
    {
        if (Directory.Exists(output)) throw new IOException("Choose a new export review directory");
        Directory.CreateDirectory(output);
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(3));
        var cancel=limit.Token;
        var game=GameStarter.Find("highline").Create(Path.Combine(output,"Model & Ω"),"Evening",cancel)
            .GetAwaiter().GetResult();
        var home=File.ReadAllBytes(game.Scene);
        using var source=new ScriptSource(game.AssemblyPath,deferred:true);
        using var project=Project.OpenEditable(game.Id,game.Scene,game.Assets,game.Cache);
        var tools=new SceneTools(project,game.Saves,null,project.Actions,null,source){ExternalScriptTools=false};
        var build=game.Start(tools).GetAwaiter().GetResult();
        Require(build.Succeeded,build.Issue??"Bad initial project");
        var level=game.CreateLevel(tools,tools.Status().Revision,"none","Twilight",false,cancel)
            .GetAwaiter().GetResult();
        Require(level.Id==1,"Unexpected first level");
        string path=Path.Combine(game.Root,"Assets","Levels","1.scene.json");
        var saved=File.ReadAllBytes(path);
        var options=Options.Read(["--project",game.Root,"--trust-project","--check",output,
            "--validation","--cache",cache]) with { Workspace=game,MainFile=SceneStorage.Read(game.Scene).Scene };
        var app=new Application { ShutdownMode=ShutdownMode.OnExplicitShutdown };
        using var shell=new Shell(options,project,tools);
        Exception? failure=null;
        shell.Failed+=error=>{ failure=error;limit.Cancel(); };
        async Task View()
        {
            shell.RefreshScene(false);
            while (!shell.ImageReady || shell.CurrentFrame.Stamp!=project.State.Revision)
                await Task.Delay(20,cancel);
        }
        app.Startup+=async (_,_) =>
        {
            try
            {
                shell.Measure(new Size(1420,860));
                shell.Arrange(new Rect(0,0,1420,860));
                shell.UpdateLayout();
                await View();
                Require(await shell.Document(Shell.FileAction.Open,path) && project.State.EditLevelId==1,
                    "The registered document did not open");
                tools.Rename(tools.Status().Revision,"1","Late shift");
                await View();
                using var form=new ExportForm(shell,game);
                await form.Prepare();
                Require(form.StreamPanel.Visibility==Visibility.Visible && !form.Limits.IsEnabled &&
                    form.Submit.IsEnabled && form.SceneTitle.Text.Contains("Applied changes"),
                    "Missing controls for a multi-level game. "+form.Message.Text);
                form.FolderName.Text="Windows evening";
                form.StreamEnabled.IsChecked=true;
                await form.Measuring;
                Require(form.Limits.IsEnabled && form.StreamHint.Text.Contains("Preload at launch") &&
                    form.StreamHint.Text.Contains("Minimum CPU") && form.StreamHint.ToolTip!=null,
                    "No asset estimate. "+form.StreamHint.Text);
                EditorPicture(output,form,"Preload",650,590);
                string target=Path.Combine(game.ExportFolder,form.FolderName.Text);
                foreach (string value in new[] { "0", "65537", "1.5", "-1", "" })
                {
                    form.AssetBudget.Text=value;
                    await form.Write();
                    Require(form.Game==null && !form.Busy && !form.Submit.IsEnabled && !Directory.Exists(target) &&
                        form.StreamHint.Text.Contains("MiB"),"Invalid budget reached the compiler");
                }
                form.AssetBudget.Text="1";
                await form.Write();
                Require(!form.Submit.IsEnabled && form.StreamHint.Text.Contains("Set CPU assets") && form.Step==null &&
                    !Directory.Exists(target),"An insufficient CPU limit reached the compiler");
                EditorPicture(output,form,"Insufficient",650,590);
                form.AssetBudget.Text="256";
                form.UploadBudget.Text="1";
                await form.Write();
                Require(!form.Submit.IsEnabled && form.StreamHint.Text.Contains("Set Upload") && form.Step==null &&
                    !Directory.Exists(target),"An insufficient upload limit reached the compiler");
                form.UploadBudget.Text="180";
                form.PreloadBudget.Text="0";
                await form.Prepare();
                Require(form.Submit.IsEnabled && form.StreamHint.Text.Contains("Load on demand") && form.StreamHint.ToolTip!=null,
                    "Changing the preload ceiling did not refresh the estimate");
                EditorPicture(output,form,"Stream",650,590);
                EditorPicture(output,form,"Compact",615,370);
                Require(form.Submit.ActualHeight>=25 && form.Message.ActualHeight>=45,
                    "Export or error controls are clipped");
                await form.Write();
                Require(form.Game?.Directory==target && File.Exists(Path.Combine(target,"Assets","Game.cindex")),
                    "Indexed export failed. "+form.Message.Text);
                EditorPicture(output,form,"Published",650,590);
                var manifest=JsonSerializer.Deserialize<JsonElement>(File.ReadAllBytes(Path.Combine(target,"Game.cosmicbuild")));
                var config=manifest.GetProperty("streaming");
                Require(manifest.GetProperty("cosmicBuild").GetInt32()==3 &&
                    config.GetProperty("assetMiB").GetInt32()==256 && config.GetProperty("uploadMiB").GetInt32()==180 &&
                    config.GetProperty("gpuMiB").GetInt32()==2048 && config.GetProperty("preloadMiB").GetInt32()==0,
                    "The player did not receive the selected limits");
                Require(File.ReadAllBytes(Path.Combine(target,"Assets","Game.scene.json")).SequenceEqual(home) &&
                    File.ReadAllText(Path.Combine(target,"Assets","Levels","1.scene.json")).Contains("Late shift") &&
                    File.ReadAllBytes(game.Scene).SequenceEqual(home) && File.ReadAllBytes(path).SequenceEqual(saved) &&
                    shell.Unsaved && project.State.EditLevelId==1,"The wrong level or revision was exported");
                Console.WriteLine("Streamed export passed five malformed and two undersized budgets, compact layout, applied level edits, "+
                    "start scene pinning, source retention and player verification.");
            }
            catch (Exception error) { failure??=error; }
            finally { app.Shutdown(); }
        };
        app.Run();
        if (failure!=null) throw new InvalidOperationException("Streamed game export failed",failure);
        shell.Dispose();
        Require(Host.cosmic_view_errors()==0 && !File.Exists(Path.Combine(game.Root,".authoring.cosmic-lock")),
            "Export leaked a lock or failed Vulkan validation");
    }
}
