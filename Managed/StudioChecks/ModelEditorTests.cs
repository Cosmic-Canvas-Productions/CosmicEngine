using Cosmic.Tools;
using Cosmic.Studio;
using System.IO;
using System.Windows;
using System.Windows.Controls;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static void ModelEditor(string model,string output,string cache,bool library=false)
    {
        if (Directory.Exists(output)) throw new IOException("Use a fresh model editor folder");
        Directory.CreateDirectory(output);
        var app=new Application { ShutdownMode=ShutdownMode.OnExplicitShutdown };
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(4));
        var cancel=limit.Token;
        Exception? failure=null;
        app.Startup+=async (_,_) =>
        {
            try
            {
                var game=library ?
                    (await GameWorkspace.FromModel(Path.Combine(output,"Clock Ω"),"Clock",
                        new(Path.Combine(model,"Meridian.gltf"),128,12,0,false,["Walnut instrument case","Engraved bezel"]),cancel))
                        .Workspace : await ProjectDialog(model,output,cancel);
                var options=Options.Read(["--project",game.Root,"--trust-project","--check",output,
                    "--validation","--cache",cache]) with { Workspace=game,MainFile=SceneStorage.Read(game.Scene).Scene };
                var launch=Shell.ProjectStart(options,game);
                Require(launch.ArgumentList.Contains(game.Manifest) && launch.ArgumentList.Contains("--trust-project") &&
                        !launch.ArgumentList.Contains("--stdio"),"Invalid project launch");
                using var source=new ScriptSource(game.AssemblyPath,deferred:true);
                using var project=source.Open(game.Scene,null,game.Assets,game.Id,game.Cache);
                Require(project.Library.Cache is {State:LibraryCacheState.Hit,AcceptedBytes:>0,WrittenBytes:0,WriteFailed:false}
                        && project.Library is {ChartsBaked:0,DecodedImages:0},"Model editor missed primed import");
                var tools=new SceneTools(project,game.Saves,null,project.Actions,null,source){ExternalScriptTools=false};
                var build=await game.Start(tools);
                Require(build.Succeeded,build.Issue??"Bad initial project");
                using var shell=new Shell(options,project,tools);
                shell.Failed+=error=>{failure=error;limit.Cancel();};
                void Picture(string name)=>EditorPicture(output,shell,name,1600,945);
                async Task Display()
                {
                    while (!shell.ImageReady || shell.CurrentFrame.Stamp!=project.State.Revision)
                        await Task.Delay(20,cancel);
                }
                shell.Measure(new Size(1600,945));
                shell.Arrange(new Rect(0,0,1600,945));
                shell.UpdateLayout();
                await Display();
                Picture("Scene");
                if (library)
                {
                    await ModelLibrary(shell,game,project,tools,model,output,Picture,Display,cancel);
                    return;
                }
                string Current()=>tools.Status().Revision;
                var mesh=Enumerable.Range(0,(int)project.State.AssetCount).Select(n=>project.AssetAt((uint)n))
                    .Single(item=>item.Name=="Solar dial" && item.Kind==AssetKind.Mesh);
                var dial=Enumerable.Range(0,(int)project.State.Count).Select(n=>project.At((uint)n))
                    .First(row=>row.Mesh?.Asset==mesh.Id);
                string target=dial.Id.ToString();
                tools.Select(Current(),target);
                tools.Scripts(Current(),target,["1"]);
                shell.RefreshScene(false);
                await Display();
                Picture("Script");
                ulong edit=project.WorldDigest(project.State.Revision);
                tools.Play(Current());
                tools.Step(Current(),60,.5f);
                shell.RefreshScene(false);
                await Display();
                Picture("Playing");
                Require(Math.Abs(project.Find(dial.Id).Local.M41-dial.Local.M41-.25f)<.0001f,"Imported object did not move");
                tools.Stop(Current());
                shell.RefreshScene(false);
                await Display();
                Require(project.WorldDigest(project.State.Revision)==edit,"Stop changed an imported scene");
                tools.Undo(Current());
                Require(project.Find(dial.Id).Scripts.Length==0,"Undo left a script on the dial");
                Console.WriteLine($"Editor opened {game.Name}, imported {project.State.Count} objects, script on dial {target}, 60 ticks and undo passed");
            }
            catch (Exception error) {failure??=error;}
            finally {app.Shutdown(failure==null ? 0 : 1);}
        };
        app.Run();
        if (failure!=null) System.Runtime.ExceptionServices.ExceptionDispatchInfo.Capture(failure).Throw();
        Require(Host.cosmic_view_errors()==0,"Viewport validation error after project creation");
    }

    private static async Task<GameWorkspace> ProjectDialog(string model,string output,CancellationToken cancel)
    {
        using var view=new ProjectForm();
        GameWorkspace? launched=null;
        void Launch(GameWorkspace result)=>launched=result;
        Task<bool> Submit()=>view.Apply(Launch,cancel);
        view.ParentFolder.Text=output;
        view.ProjectTitle.Text="Meridian";
        EditorPicture(output,view,"Template",552,449);
        view.Templates.SelectedItem=view.ImportChoice;
        view.SourceFile.Text=model;
        view.TextureSize.Text="128";
        view.Density.Text="12";
        view.MeshNames.Text="Solar dial\r\nLunar dial";
        view.SceneIndex.Text="0";
        EditorPicture(output,view,"Import",552,755);
        EditorPicture(output,view,"Compact",482,440);
        Require(view.Scroll.ScrollableHeight>0 && view.Submit.IsEnabled,"Missing small-screen layout");
        Require(view.ModelName.Text==Path.GetFileName(model),"A long source path hid the model name");
        view.TextureSize.Text="40960";
        Require(!await Submit() && view.Issue.Text.Contains("4096"),"Truncated texture size");
        view.TextureSize.Text="128";
        view.SceneIndex.Text="-1";
        Require(!await Submit() && view.Issue.Text.Contains("index"),"Bad scene index accepted");
        view.SceneIndex.Text="0";
        view.ProjectTitle.Text=new string('a',81);
        Require(!await Submit() && view.Issue.Text.Contains("80"),"Long title accepted");
        view.ProjectTitle.Text="Meridian";
        view.MeshNames.Text="Bad selection";
        Require(!await Submit() && view.Issue.Text.Length>0 && view.Created==null,"Missing mesh published a project");
        Require(launched==null && view.MeshNames.Text=="Bad selection" && view.Submit.IsEnabled,"Failure lost the draft");
        EditorPicture(output,view,"Rejected",552,755);
        view.MeshNames.Text="";
        var busy=Submit();
        Require(view.Busy && !view.Submit.IsEnabled && !await Submit(),"Setup accepted concurrent requests");
        view.CancelBuild();
        Require(!await busy && view.Created==null && !view.Busy && view.Issue.Text.Contains("Canceled") &&
                !Directory.Exists(Path.Combine(output,"Meridian")),"Cancellation published a project");
        Require(!await Submit() && launched==null && view.Created is {Imported:true} &&
                view.MeshCount.Text=="13" && view.MaterialCount.Text=="16" && view.TexturePixels.Text=="128 px",
                "Import review failed. "+view.Issue.Text);
        EditorPicture(output,view,"Created",552,493);
        Require(!await view.Apply(_=>throw new IOException("Launch refused"),cancel) &&
                view.Issue.Text.Contains("Launch refused") && view.Created!=null,"Missing launch recovery");
        Require(await Submit() && launched?.Id==view.Created?.Id && !File.Exists(launched!.AssemblyPath),
                "Opening the finished project created it twice or compiled prematurely");
        // A template ID survives sorting and additions to the gallery. Use
        // the actual ComboBox entries and submit every option in the kit.
        var identities=new HashSet<Guid> { launched!.Id };
        foreach (var template in GameStarter.All)
        {
            using var form=new ProjectForm { ParentFolder={Text=output},ProjectTitle={Text=template.Name} };
            var option=form.Templates.Items.OfType<ComboBoxItem>()
                .Single(item=>item.Tag is GameStarter choice && choice.Id==template.Id);
            Require(option.IsEnabled && form.Templates.Items.Count==GameStarter.All.Count+2,
                    "Missing gallery option "+template.Id+" "+option.ToolTip);
            form.Templates.SelectedItem=option;
            GameWorkspace? opened=null;
            Require(await form.Apply(game=>opened=game,cancel) && form.Created is { } created &&
                    opened==created && created.Imported==(template.Catalog==null) && identities.Add(created.Id) &&
                    File.Exists(created.Scene) && !File.Exists(created.AssemblyPath),
                    "Could not create "+template.Id+" from the project dialog. "+form.Issue.Text);
        }
        Require(!Directory.EnumerateDirectories(output,".cosmic-create-*").Any(),"Setup left staging data");
        Console.WriteLine("New project, import failure, cancel, busy guard, review, retry and every template passed");
        return launched!;
    }
}
