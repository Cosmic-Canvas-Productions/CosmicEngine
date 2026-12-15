using Cosmic.Studio;
using Cosmic.TestAssets;
using Cosmic.Tools;
using System.IO;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Media;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static void CharacterEditor(string output,string? cache,string? mica=null,bool scenery=false)
    {
        Require(!Path.Exists(output),"Choose a fresh character setup directory");
        Directory.CreateDirectory(output);
        var app=new Application { ShutdownMode=ShutdownMode.OnExplicitShutdown };
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(3));
        var cancel=limit.Token;
        Exception? failure=null;
        app.Startup+=async (_,_) =>
        {
            try
            {
                string idle=mica==null ? "Drift Ω" : "Idle";
                string walk=mica==null ? "Turn" : "Walk";
                string wave=mica==null ? "Reach" : "Wave";
                var game=mica==null ? await CharacterDialog(output,cancel,scenery) : await MicaDialog(output,mica,cancel);
                if (cache==null) return;
                var options=Options.Read(["--project",game.Root,"--trust-project","--check",output,
                    "--validation","--cache",cache]) with { Workspace=game,MainFile=SceneStorage.Read(game.Scene).Scene };
                using var source=new ScriptSource(game.AssemblyPath,deferred:true);
                using var project=source.Open(game.Scene,null,game.Assets,game.Id,motion:game.Motion,poseSlots:3);
                var tools=new SceneTools(project,game.Saves,null,project.Actions,null,source){ExternalScriptTools=false};
                var build=await game.Start(tools);
                Require(build.Succeeded,build.Issue??"Bad character build");
                Require(tools.ScriptTypes().Scripts.Single().Animated,"The controller lost its animation marker");
                string Current()=>tools.Status().Revision;
                var performer=Enumerable.Range(0,checked((int)project.State.Count)).Select(i=>project.At((uint)i))
                    .Single(item=>item.Name=="Performer" && item.Mesh?.Asset==project.Character!.Mesh);
                tools.Select(Current(),performer.Id.ToString(System.Globalization.CultureInfo.InvariantCulture));
                using var shell=new Shell(options,project,tools);
                shell.Failed+=error=>{failure=error;limit.Cancel();};
                void Picture(string name)=>EditorPicture(output,shell,name,1472,884);
                async Task Display()
                {
                    shell.RefreshScene(false);
                    while (!shell.ImageReady || shell.CurrentFrame.Stamp!=project.State.Revision)
                        await Task.Delay(20,cancel);
                }
                shell.Measure(new Size(1472,884));
                shell.Arrange(new Rect(0,0,1472,884));
                shell.UpdateLayout();
                await Display();
                static IEnumerable<T> Visit<T>(DependencyObject root) where T:DependencyObject
                {
                    for (int i=0;i<VisualTreeHelper.GetChildrenCount(root);++i)
                    {
                        var child=VisualTreeHelper.GetChild(root,i);
                        if (child is T value) yield return value;
                        foreach (var nested in Visit<T>(child)) yield return nested;
                    }
                }
                var clips=Visit<ComboBox>(shell.Properties).Single(c=>AutomationProperties.GetName(c)=="Browse");
                Require(clips.Items.Count==3 && clips.SelectedItem!.ToString()!.Contains(idle),
                        "Missing clip browser or lost names");
                var edit=Current();
                clips.SelectedIndex=2;
                Require(clips.ToolTip!.ToString()!.Contains(wave) && !shell.Unsaved && Current()==edit &&
                        !shell.InspectorPending,"Browsing a clip changed the project");
                shell.PropertiesScroll.ScrollToTop();
                Picture("Scene");
                using (var form=new ExportForm(shell,game))
                {
                    await form.Prepare();
                    Require(form.StreamPanel.Visibility==Visibility.Collapsed && form.Submit.IsEnabled &&
                        form.SceneTitle.Text.Contains("Character and motion"),"Incorrect character export form");
                    EditorPicture(output,form,"Export",650,455);
                }
                if (scenery)
                {
                    async Task Focus(SceneObject item,string capture,bool animated)
                    {
                        tools.Select(Current(),item.Id.ToString(System.Globalization.CultureInfo.InvariantCulture));
                        await Display();
                        var expected=project.Bounds(project.State.Revision,item.Id).Center;
                        shell.FocusObject.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                        while (System.Numerics.Vector3.Distance(expected,shell.CurrentFrame.Camera.Target)>.0001f)
                            await Task.Delay(20,cancel);
                        Require(Visit<ComboBox>(shell.Properties)
                            .Any(c=>AutomationProperties.GetName(c)=="Browse")==animated,
                            "Actor inspector leaked onto a rigid object or failed to return");
                        Picture(capture);
                    }
                    var port=Enumerable.Range(0,3).Select(i=>project.At((uint)i)).Single(item=>item.Name=="Port");
                    await Focus(port,"Prop",false);
                    await Focus(performer,"Performer",true);
                }
                var hash=project.WorldDigest(project.State.Revision);
                tools.Play(Current());
                tools.Step(Current(),12);
                tools.Step(Current(),12,taps:["NextClip"]);
                tools.Step(Current(),1,taps:["PauseClip"]);
                await Display();
                Picture("Blend");
                string Value(string label)=>Visit<TextBlock>(shell.Properties)
                    .Single(item=>AutomationProperties.GetName(item)==label).Text;
                Require(Value("Target").Contains(walk) && Value("Cursor").Contains("Paused") &&
                        Value("Cursor").Contains("12") && Value("Mix").Contains("50") &&
                        Value("Mix").Contains(idle),"Incomplete paused inspector");
                tools.Step(Current(),18,taps:["PauseClip"]);
                await Display();
                while (Value("Cursor").Contains("Paused")) await Task.Delay(20,cancel);
                Require(Value("Mix")=="Full weight" && Value("Cursor").Contains("29"),"Stale animation inspector");
                Picture("Moving");
                if (mica!=null)
                {
                    tools.Step(Current(),1,taps:["NextClip"]);
                    tools.Step(Current(),78);
                    await Display();
                    while (!Value("Target").Contains(wave) || !Value("Cursor").Contains("78"))
                        await Task.Delay(20,cancel);
                    Picture("Wave");
                }
                tools.Stop(Current());
                await Display();
                Require(project.AnimationCount==0 && project.WorldDigest(project.State.Revision)==hash &&
                    !shell.Unsaved && !shell.InspectorPending,"Play affected the original character");
                Console.WriteLine("Character inspector passed clip lookup, pause, blend, step, export review and stop");
            }
            catch (Exception error) {failure??=error;}
            finally {app.Shutdown(failure==null ? 0 : 1);}
        };
        app.Run();
        if (failure!=null) System.Runtime.ExceptionServices.ExceptionDispatchInfo.Capture(failure).Throw();
        if (cache!=null) Require(Host.cosmic_view_errors()==0,"Viewport validation error in character tests");
    }

    // Optional real art pass from the example generator. Exercise
    // automatic skin selection and the same controls as the small rig.
    private static async Task<GameWorkspace> MicaDialog(string output,string source,CancellationToken cancel)
    {
        Require(File.Exists(source),"Generate the example Mica GLB first");
        using var form=new ProjectForm();
        GameWorkspace? opened=null;
        Task<bool> Submit()=>form.Apply(game=>opened=game,cancel);
        form.ParentFolder.Text=output;
        form.ProjectTitle.Text="Mica";
        form.Templates.SelectedItem=form.CharacterChoice;
        form.SourceFile.Text=source;
        form.TextureSize.Text="32";
        form.PoseSlots.Text="3";
        EditorPicture(output,form,"Import",552,755);
        Require(!await Submit() && form.Created is {Imported:true,EditableLibrary:false} && opened==null &&
                form.MeshCount.Text=="19" && form.MaterialCount.Text=="3" && form.TexturePixels.Text=="3" &&
                form.NextStep.Text.Contains("Space") && form.Report.Text.Contains("Performer"),
                "Courier import or clip review failed. "+form.Issue.Text);
        EditorPicture(output,form,"Ready",552,493);
        Require(await Submit() && opened==form.Created && !File.Exists(opened!.AssemblyPath),
                "Opening the character from review failed");
        Console.WriteLine("Mica dialog created the editable character with 19 joints and three clips");
        return opened!;
    }

    private static async Task<GameWorkspace> CharacterDialog(string output,CancellationToken cancel,bool scenery)
    {
        using var view=new ProjectForm();
        GameWorkspace? opened=null;
        Task<bool> Submit()=>view.Apply(game=>opened=game,cancel);
        view.ParentFolder.Text=output;
        view.ProjectTitle.Text="Sail";
        view.Templates.SelectedItem=view.CharacterChoice;
        view.SourceFile.Text=CharacterFixture.Write(Path.Combine(output,"Model"),scenery);
        view.IncludeScenery.IsChecked=scenery;
        view.TextureSize.Text="32";
        view.SceneIndex.Text="0";
        view.SkinNode.Text="2";
        view.PoseSlots.Text="3";
        // A hidden invalid model-only setting must have no effect.
        view.Density.Text="broken";
        view.MeshNames.Text="Not in the file";
        view.Templates.SelectedItem=view.ImportChoice;
        Require(view.NodePanel.Visibility==Visibility.Collapsed && view.MeshNames.Visibility==Visibility.Visible,
            "The character UI leaked into model import");
        view.Templates.SelectedItem=view.CharacterChoice;
        Require(view.ChartPanel.Visibility==Visibility.Collapsed && view.ActorsPanel.Visibility==Visibility.Visible &&
            view.IncludeScenery.IsChecked==scenery && view.PoseSlots.Text=="3" && view.SkinNode.Text=="2","Missing or reset rig settings");
        EditorPicture(output,view,"Character",552,755);
        EditorPicture(output,view,"Compact",482,440);
        Require(view.Scroll.ScrollableHeight>0 && view.Submit.IsEnabled,"Missing compact character layout");
        foreach (var bad in new []{"0","-1","4097","1.5"})
        {
            view.PoseSlots.Text=bad;
            Require(!await Submit() && view.Issue.Text.Contains("4096"),"Invalid actor count accepted");
        }
        view.PoseSlots.Text="3";
        view.SkinNode.Text="-1";
        Require(!await Submit() && view.Issue.Text.Contains("index"),"Bad node index accepted");
        view.SkinNode.Text="0";
        Require(!await Submit() && view.Issue.Text.Length>0 && view.Created==null,"An unskinned node was accepted");
        view.SkinNode.Text="2";
        var job=Submit();
        Require(view.Busy && !await Submit(),"Setup accepted concurrent requests");
        view.CancelBuild();
        Require(!await job && !Directory.Exists(Path.Combine(output,"Sail")) && view.Created==null,"Canceled a published game");
        Require(!await Submit() && view.Created is {Imported:true,EditableLibrary:false} &&
            System.Text.Json.JsonSerializer.Deserialize<System.Text.Json.JsonElement>(File.ReadAllBytes(view.Created.Manifest))
                .GetProperty("animation").GetProperty("slots").GetInt32()==3 &&
            opened==null && view.MeshCount.Text=="2" && view.MaterialCount.Text=="3" &&
            (!scenery || view.Report.Text.Contains("3 scenery objects")) &&
            view.TexturePixels.Text=="3" && view.NextStep.Text.Contains("Space") && view.Report.Text.Contains("Performer"),
            "Missing character review. "+view.Issue.Text);
        EditorPicture(output,view,"Ready",552,493);
        Require(await Submit() && opened==view.Created && !File.Exists(opened!.AssemblyPath) &&
            !Directory.EnumerateDirectories(output,".cosmic-create-*").Any(),"Import compiled early or left staging files");
        Console.WriteLine("Character dialog passed import, invalid inputs, compact layout, cancel, busy guard and retry");
        return opened!;
    }
}
