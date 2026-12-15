using Cosmic.Tools;
using Cosmic.Studio;
using System.IO;
using System.Windows;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task PrefabEditor(Shell shell,GameWorkspace game,Project project,SceneTools tools,
        Action<FrameworkElement,string,int,int> picture,Func<string?,Task> display,CancellationToken cancel)
    {
        const string label="Desktop fan Ω";
        var agent=new Shell.StudioCommands(shell);
        string Token()=>tools.Status().Revision;
        ulong World()=>project.WorldDigest(project.State.Revision);
        var other=GameWorkspace.Open(game.Manifest);
        var source=game.Capture(cancel);
        var original=File.ReadAllBytes(game.Scene);
        Require(shell.PrefabButton.Visibility==Visibility.Visible &&
            shell.PrefabMenu.Visibility==Visibility.Visible && !shell.PrefabPanelOpen,"No library command");

        Require(shell.ModelButton.Visibility==Visibility.Collapsed && shell.ModelMenu.Visibility==Visibility.Collapsed &&
                !shell.ModelPanelOpen,"Templates should not have a model import command");
        Decline(()=>shell.BeginPrefabForm(models:true));

        void Capture(PrefabForm form,string name,int width=908,int height=616)
        {
            picture(form,name,width,height);
            Require(form.Details.ActualWidth>185 && form.Refresh.ActualWidth>0 &&
                (form.PlacePage.Visibility!=Visibility.Visible || form.PosX.ActualWidth>=60) &&
                form.Shelf.ActualWidth>=154,"The prefab panel is clipped");
        }

        static async Task Bind(PrefabForm form,int input,ulong id)
        {
            form.Pick(input);
            form.Lookup.Text="#"+id;
            Require(form.Picker.Visibility==Visibility.Visible && form.Results.Items.Count==1 &&
                form.Results.SelectedItem is TreeRow row && row.Id==id && form.Submit.IsEnabled,
                "Exact scene target lookup failed");
            await form.Apply();
        }

        tools.Scripts(Token(),"1",["1","4001"]);
        tools.SetScriptFields(Token(),"1","4001",[new(1,Target:"2"),new(2,Target:"4"),new(3,Target:"30")]);
        var group=tools.Group(Token(),"Fan assembly",["1","3"],[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]);
        var root=ulong.Parse(group.Selection);
        await display("Grouped");
        using (var form=shell.BeginPrefabForm())
        {
            Require((await agent.Status(cancel)) is { PrefabPanelOpen:true, PrefabBusy:false } &&
                !await shell.ConfirmClose(()=>throw new InvalidOperationException("Unexpected close prompt")),
                "Modal library state mismatch");
            Decline(()=>shell.BeginPrefabForm());
            await form.Review();
            Require(form.NewPrefab.IsEnabled && form.Asset==null && form.SelectedRoot.Text.Contains("Fan assembly") &&
                !Directory.Exists(game.Prefabs),"A new library should be empty");
            Capture(form,"Empty");
            form.Capture(false);
            form.NewName.Text="../test";
            await form.Apply();
            Require(form.Asset==null && !Directory.Exists(game.Prefabs),"Captured an unsafe name");
            form.NewName.Text=label;
            Capture(form,"New");
            string before=Token();
            await form.Apply();
            Require(form.Asset is { Inputs.Count:2,Scripts:2 } && form.Library.Items.Count==1 && Token()==before &&
                !form.Submit.IsEnabled,"Prefab capture lost scene references. "+form.Details.Text);
            var first=form.Asset!;
            form.Filter.Text="Ω";
            Require(form.Library.Items.Count==1,"Library did not find a Unicode file");
            form.Filter.Text="Missing";
            Require(form.Library.Items.Count==0 && form.Asset==first,"Filtering changed the inspected file");
            form.Filter.Clear();
            form.Capture(false);
            form.NewName.Text=label;
            await form.Apply();
            Require(form.Details.Text.Contains("already exists"),"Duplicate capture did not fail");
            form.Back();
            form.Capture(true);
            Capture(form,"Review");
            Require(form.NewName.IsReadOnly && form.NewName.Text==label,"Replacement title should be fixed");
            var external=await other.SavePrefab(tools,Token(),1,label,first.Digest,cancel);
            await form.Apply();
            Require(form.Details.Text.Contains("changed") && (await game.InspectPrefab(label)).Digest==external.Asset.Digest,
                "Operator overwrote a concurrent prefab update");
            await form.Review();
            Require(form.Asset?.Digest==external.Asset.Digest,"Review retained stale prefab bytes");
            form.Capture(true);
            await form.Apply();
            Require(form.Asset?.Digest==first.Digest && form.Details.Text.Contains("Backup") &&
                Directory.EnumerateFiles(game.Prefabs,"*.bak").Any(),"Replacing the asset lost its identity or backup");
            await Bind(form,-1,3);
            Require(form.ParentLabel.Text.Contains("#3"),"Choosing a parent failed");
            form.ClearParent.RaiseEvent(new(System.Windows.Controls.Button.ClickEvent));
            Require(form.ParentLabel.Text=="Scene root","Could not restore a scene root");
            form.PosX.Text="-1.85";
            form.Copies.Text="2";
            form.StepX.Text="3.7";
            form.Factor.Text="0.55";
            form.RootLabel.Text="Companion";
            await Bind(form,0,2);
            Require(!form.Submit.IsEnabled,"Allowed an incomplete external binding");
            form.Pick(1);
            form.Lookup.Text="Paddle";
            await form.FindTargets();
            Require(form.Results.Items.Count>1 && !form.Submit.IsEnabled,"Ambiguous target silently chosen");
            Capture(form,"Targets");
            tools.Rename(Token(),"1","Motor");
            shell.RefreshScene(false);
            Require(!form.Submit.IsEnabled && form.Picker.Visibility==Visibility.Collapsed &&
                form.Details.Text.Contains("changed"),"Stale scene target list remained active");
            var fresh=Token();
            await form.Apply();
            Require(Token()==fresh && form.Placed==null,"Stale commit changed the scene");
            tools.Undo(Token());
            await form.Review();
            Require(form.PosX.Text=="-1.85" && form.Linked.Text.Contains("1 to choose"),
                "Review discarded unchanged asset settings");
            await Bind(form,1,4);
            Require(form.Submit.IsEnabled,"Missing final target");
            form.Copies.Text="1025";
            Require(!form.Submit.IsEnabled,"Too many copies enabled");
            form.Copies.Text="2";
            form.Factor.Text="NaN";
            await form.Apply();
            Require(form.Placed==null && form.Details.Text.Contains("finite"),"Non-finite scale accepted");
            form.Factor.Text="0.55";
            Require(!form.Details.Text.Contains("finite"),"Validation retained a corrected field error");
            Capture(form,"Placement");
            Capture(form,"Small",619,371);
            Require(form.PlacePage.ScrollableHeight>0 && form.PlacePage.ScrollableWidth==0,"Narrow placement is inaccessible");
        }

        var ready=World();
        var count=project.State.Count;
        PrefabInstances result;
        using (var form=shell.BeginPrefabForm())
        {
            await form.Review();
            Require(form.Asset?.Name==label && !form.Submit.IsEnabled,"Targets must be chosen for each placement");
            form.PosX.Text="-1.85";
            form.Copies.Text="2";
            form.StepX.Text="3.7";
            form.Factor.Text="0.55";
            form.RootLabel.Text="Companion";
            await Bind(form,0,2);
            await Bind(form,1,4);
            await form.Apply();
            Require(form.Placed.HasValue,"Could not place both copies. "+form.Details.Text);
            result=form.Placed!.Value;
        }
        await display("Placed");
        Require(result.Count==2 && project.State.Count==count+result.Stride*2 && project.State.Selection==result.FirstId &&
            shell.Unsaved && !shell.PrefabPanelOpen && !shell.PrefabBusy,"Placement or selection failed");
        for (uint i=0;i<2;++i)
        {
            var item=project.Find(result.RootAt(i));
            Require(item.Name=="Companion "+(i+1) && item.Parent==0 && item.Local.M11==.55f &&
                item.Local.M41==(i==0 ? -1.85f : 1.85f),"Incorrect local placement");
        }
        var expanded=World();
        tools.Undo(Token());
        Require(project.State.Count==count && World()==ready && project.State.Selection==root,"Placement split across undo steps");
        tools.Redo(Token());
        Require(World()==expanded,"Redo altered the copies");
        tools.Play(Token());
        Decline(()=>shell.BeginPrefabForm());
        tools.Step(Token(),87);
        await display("Running");
        tools.Stop(Token());
        Require(World()==expanded,"Play changed the authored scene");
        var fixture=project.CreateBatch(project.State.Revision,[new NewObject("Rigid stand")
            { Body=BodyDefinition.Static(Collider.Box(new(.5f))) }]);
        project.Select(project.State.Revision,fixture);
        shell.RefreshScene(false);
        using (var form=shell.BeginPrefabForm())
        {
            await form.Review();
            form.Capture(false);
            form.NewName.Text="Stand";
            await form.Apply();
            Require(form.Asset is {HasBody:true} && !form.PickParent.IsEnabled && !form.Factor.IsEnabled &&
                form.Submit.IsEnabled && form.Library.Items.Count==2,"Allowed a non-root body or hidden body controls");
            form.PosX.Text="3";
            await form.Apply();
            Require(form.Placed is {Count:1} && project.Find(form.Placed.Value.FirstId).Body.HasValue,"Body was lost");
        }

        var block=Enumerable.Range(0,1024).Select(n=>new NewObject("Batch member "+n)).ToArray();
        for (int i=0;i<32;++i) project.CreateBatch(project.State.Revision,block);
        shell.RefreshScene(false);
        using (var form=shell.BeginPrefabForm())
        {
            await form.Review();
            await form.Inspect(label);
            form.Pick(0);
            form.Lookup.Text="Absent";
            form.Lookup.Text="Batch member";
            await form.FindTargets();
            Capture(form,"Search");
            var items=(IndexedItems<TreeRow>)form.Results.ItemsSource;
            Console.WriteLine($"Search matched {items.Count} of {project.State.Count}, realized {items.Realized}");
            Require(items is {Count:32768,Realized:<256},
                "Target picker materialized unrelated scene objects");
            form.Back();
            var token=Token();
            File.WriteAllBytes(Path.Combine(game.Prefabs,"A bad file.cosmicprefab"),[0,1,2]);
            await form.Review();
            await form.Inspect("A bad file");
            Require(form.Asset==null && !form.Submit.IsEnabled,"Unreadable prefab retained a previous review");
            await form.Inspect(label);
            Require(form.Asset?.Name==label && Token()==token,"Cannot get back to a good asset");
        }
        Require(game.Capture(cancel).Digest==source.Digest && File.ReadAllBytes(game.Scene).SequenceEqual(original) &&
            !Directory.EnumerateFiles(game.Prefabs,"*.part").Any() && Host.cosmic_view_errors()==0,
            "The library changed the saved scene, source tree or left temporary files");
        Console.WriteLine($"Prefab panel passed. Branch {result.Stride}, two copies, undo, tick 87, body and 32,768 matches.");
    }
}
