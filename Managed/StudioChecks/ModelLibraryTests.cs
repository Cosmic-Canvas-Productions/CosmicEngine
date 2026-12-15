using Cosmic.Tools;
using Cosmic.Studio;
using System.IO;
using System.Windows;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task ModelLibrary(Shell shell,GameWorkspace game,Project project,SceneTools tools,
        string source,string output,Action<string> picture,Func<Task> display,CancellationToken cancel)
    {
        const string label="Meridian gear train";
        const string gears="Solar dial\r\nLunar dial\r\n30 tooth wheel\r\n18 tooth wheel\r\nWestern leaf\r\nEastern leaf\r\nPole star";
        string Token()=>tools.Status().Revision;
        ulong World()=>project.WorldDigest(project.State.Revision);
        bool Clear()=>!Directory.EnumerateDirectories(game.Cache,".model-*").Any();
        string folder=Path.GetDirectoryName(game.Assets)!;
        string Mount(Guid id)=>Path.Combine(folder,"Model-"+id.ToString("N"));
        var agent=new Shell.StudioCommands(shell);
        var original=File.ReadAllBytes(game.Assets);
        var scene=File.ReadAllBytes(game.Scene);
        ulong before=World();
        var baseline=Outline.Read(project);
        string art=Path.Combine(output,"Incoming Ω");
        Directory.CreateDirectory(art);
        foreach (var file in Directory.EnumerateFiles(source))
            File.Copy(file,Path.Combine(art,Path.GetFileName(file)));
        string external=Path.Combine(art,"Meridian.gltf");

        void Image(PrefabForm form,string name,int width=908,int height=616)
        {
            EditorPicture(output,form,name,width,height);
            Require(form.Shelf.ActualWidth>=154 && form.Details.ActualWidth>175 &&
                (form.PlacePage.Visibility!=Visibility.Visible || form.PosX.ActualWidth>=60) &&
                (form.ModelPage.Visibility!=Visibility.Visible || form.ImportFile.ActualWidth>180),
                "Model controls are clipped");
        }
        void Unchanged()
        {
            Require(original.SequenceEqual(File.ReadAllBytes(game.Assets)) && Clear() &&
                    project.Library.Models==1 && !shell.Unsaved && World()==before,
                    "Refused import changed project data");
        }

        Require(shell.ModelButton.Visibility==Visibility.Visible && shell.ModelMenu.Visibility==Visibility.Visible &&
                shell.ModelMenu.IsEnabled && !shell.ModelPanelOpen,"No model command");
        PrefabInstances placed;
        ModelReview review;
        using (var form=shell.BeginPrefabForm(models:true))
        {
            Decline(()=>shell.BeginPrefabForm());
            await form.Review();
            Require(form.Model is {Name:"Clock",Meshes:2} && form.NewPrefab.IsEnabled && form.Submit.IsEnabled &&
                (await agent.Status(cancel)) is { ModelPanelOpen:true,ModelBusy:false,ModelReviewOpen:false,
                    PrefabPanelOpen:false },"Incorrect model dialog status");
            Image(form,"Initial");
            form.AddModel();
            form.ImportFile.Text=external;
            Require(form.ImportName.Text=="Meridian","Missing default model name");
            form.ImportName.Text=label;
            form.ImportMeshes.Text=gears;
            form.ImportScene.Text="-1";
            await form.Apply();
            Require(form.Proposal==null && form.Details.Text.Contains("index"),"Bad scene index accepted");
            form.ImportScene.Text="0";
            form.ImportMeshes.Text="Solar dial\r\nSolar dial";
            await form.Apply();
            Require(form.Proposal==null && form.Details.Text.Contains("unique"),"Duplicate mesh accepted");
            form.ImportMeshes.Text="Missing mesh";
            await form.Apply();
            Require(form.Proposal==null && form.ImportMeshes.Text=="Missing mesh" && form.Submit.IsEnabled,
                "Missing mesh was imported or input was lost");
            form.ImportMeshes.Text=gears;
            Require(!form.Details.Text.Contains("Missing mesh"),"Stale error shown after correction");
            Image(form,"Import");
            Image(form,"Small",652,390);
            Require(form.ModelPage.ScrollableHeight>0,"Small model panel cannot scroll");
            var staging=form.Apply();
            Require(form.Busy && !form.Submit.IsEnabled && !form.NewPrefab.IsEnabled,"No progress interlock");
            await form.Apply();
            form.Cancel();
            await staging;
            Require(!form.Busy && form.Proposal==null && form.Submit.IsEnabled,"Canceled review remained active");
            Unchanged();

            await form.Apply();
            Require(form.Proposal is { Objects:12, Instances:11,Meshes:7,Name:label,TextureSize:128,Density:12 } &&
                    form.Submit.IsEnabled && !Clear() && original.SequenceEqual(File.ReadAllBytes(game.Assets)) &&
                    (await agent.Status(cancel)) is { ModelPanelOpen:true,ModelBusy:false,ModelReviewOpen:true },
                    "Invalid preflight. "+form.Details.Text);
            Image(form,"Review");
            await form.DiscardModel();
            Require(!form.ReviewingModel && form.ImportMeshes.Text==gears && form.ImportName.Text==label,
                "Discard lost review inputs");
            Unchanged();

            await form.Apply();
            Require(form.ReviewingModel,"Could not restart review");
            tools.Select(Token(),project.State.Selection==1 ? "2" : "1");
            shell.RefreshScene(false);
            await display();
            Require(!form.ReviewingModel && !form.Submit.IsEnabled && form.Refresh.IsEnabled,"Stale model was actionable");
            await form.Apply();
            await form.Review();
            Require(form.ImportName.Text==label && form.ModelPage.Visibility==Visibility.Visible &&
                    form.Submit.IsEnabled,"Stale recovery lost the draft");
            Unchanged();

            await form.Apply();
            string denied=Mount(form.Proposal!.Id);
            Directory.CreateDirectory(denied);
            string competing=Path.Combine(denied,"Other.txt");
            File.WriteAllText(competing,"Keep");
            await form.Apply();
            Require(form.Proposal==null && File.ReadAllText(competing)=="Keep" &&
                    form.ModelPage.Visibility==Visibility.Visible && form.ImportName.Text==label &&
                    form.Submit.IsEnabled,"Import replaced a conflicting directory");
            Image(form,"Conflict");
            Unchanged();

            await form.Apply();
            review=form.Proposal!;
            Directory.Move(art,Path.Combine(output,"Offline"));
            await form.Apply();
            await display();
            Require(project.Library.Models==2 && project.Library.Digest==review.Digest && !shell.Unsaved &&
                    Directory.Exists(Mount(review.Id)) && Clear() && form.Model?.Id==review.Id &&
                    form.Library.Items.Count==2 && form.Submit.IsEnabled && World()==before &&
                    Directory.EnumerateFiles(folder,"*.bak").Any(file=>File.ReadAllBytes(file).SequenceEqual(original)),
                    "Publication or review isolation failed. "+form.Details.Text);
            form.Filter.Text="unknown";
            Require(form.Library.Items.Count==0 && form.NoMatch.Text=="No matches","Model search ignored");
            form.Filter.Text="MERIDIAN";
            Require(form.Library.Items.Count==1 && form.Library.SelectedIndex==0,"Filtered model lost selection");
            form.Filter.Clear();
            form.Pick(-1);
            form.Lookup.Text="#1";
            Require(form.Picker.Visibility==Visibility.Visible && form.Results.Items.Count==1 &&
                    form.Submit.IsEnabled,"No model parent picker");
            await form.Apply();
            Require(form.ClearParent.IsEnabled,"Parent not selected");
            form.ClearParent.RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Button.ClickEvent));
            Require(!form.ClearParent.IsEnabled,"Failed to detach model parent");

            form.RootLabel.Text="Mechanism";
            form.Copies.Text="2";
            form.Factor.Text="0";
            await form.Apply();
            Require(!form.Placed.HasValue && World()==before,"Zero scale published");
            form.PosX.Text="-1.05";
            form.PosY.Text="0.3";
            form.PosZ.Text="0.42";
            form.StepX.Text="2.1";
            form.Factor.Text="0.56";
            await form.Review();
            Require(form.Copies.Text=="2" && form.Factor.Text=="0.56" && form.Plan.Text.Contains("24"),
                "Unchanged model lost its placement plan");
            Image(form,"Placement");
            await form.Apply();
            placed=form.Placed ?? throw new InvalidOperationException("Placement failed. "+form.Details.Text);
        }

        await display();
        ulong edited=World();
        string root=placed.RootAt(0).ToString();
        Require(!shell.ModelPanelOpen && !shell.PrefabBusy && shell.Unsaved && placed is {Count:2,Stride:12} &&
                project.State.Count==27 && project.Find(placed.RootAt(0)).Name=="Mechanism 1" &&
                project.Find(placed.RootAt(1)).Name=="Mechanism 2","Independent placements failed");
        shell.AssetTab.RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Button.ClickEvent));
        Require(shell.ModelButton.Visibility==Visibility.Visible && shell.RefreshAssets.Visibility==Visibility.Visible &&
                shell.Browser.Items.Count==project.State.AssetCount,"Model assets missing from browser");
        picture("Placed");
        tools.Undo(Token());
        shell.RefreshScene(false);
        await display();
        // Undo removes both assemblies, but keeping the high-water ID
        // changes the serialized scene. An editor must offer to save it.
        var restored=Outline.Read(project);
        Require(project.State.Count==3 && World()==before && project.Library.Models==2 &&
                project.Library.Digest==review.Digest && restored.Content==baseline.Content,
                "Placement undo changed the scene or library");
        Require(restored.LastId==placed.FirstId+23 && restored.LastId>baseline.LastId && shell.Unsaved,
                "Undo lost the persistent ID high-water mark");
        tools.Redo(Token());
        shell.RefreshScene(false);
        Require(World()==edited,"Model redo changed the world");
        using (var remembered=shell.BeginPrefabForm(models:true))
        {
            await remembered.Review();
            Require(remembered.Model?.Id==review.Id && remembered.Copies.Text=="1","Model selection was not remembered");
        }
        tools.Scripts(Token(),root,["1"]);
        shell.RefreshScene(false);
        await display();
        ulong authored=World();
        float start=project.Find(placed.RootAt(0)).Local.M41;
        tools.Play(Token());
        tools.Step(Token(),90,1);
        shell.RefreshScene(false);
        await display();
        picture("Running");
        Decline(()=>shell.BeginPrefabForm(models:true));
        Require(Math.Abs(project.Find(placed.RootAt(0)).Local.M41-start-.75f)<.0001f &&
                Math.Abs(project.Find(placed.RootAt(1)).Local.M41-1.05f)<.0001f,"Script moved the wrong copy");
        tools.Stop(Token());
        shell.RefreshScene(false);
        await display();
        Require(World()==authored && scene.SequenceEqual(File.ReadAllBytes(game.Scene)) && Clear(),
                "Play modified the original scene");

        // A pending human review cannot keep a native request alive or
        // block shutdown waiting for the UI thread to process a choice.
        using var last=shell.BeginPrefabForm(models:true);
        await last.Review();
        last.AddModel();
        last.ImportFile.Text=Path.Combine(output,"Offline","Meridian.gltf");
        last.ImportMeshes.Text="Solar dial";
        await last.Apply();
        Require(last.ReviewingModel && !Clear(),"Missing review on close");
        shell.Dispose();
        Require(Clear() && !shell.PrefabBusy && project.Library.Models==2,
                "Shutdown leaked staged data or changed the catalog");
        Console.WriteLine($"Model panel passed. Reviewed 12 objects, 11 instances, 7 meshes. Kept two copies, undo, tick 90, stale edit, conflicting files and shutdown. World {authored:x16}.");
    }
}
