using Cosmic.Tools;
using Cosmic.Studio;
using System.IO;
using System.Numerics;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task SolverEditor(Shell shell,Project project,SceneTools tools,string output,
        string catalog,CancellationToken cancel)
    {
        static void Click(Button button)
        {
            Require(button.IsEnabled,"Disabled settings button "+button.Content);
            button.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
        }
        void Picture(PhysicsForm form,string name,int width=670,int height=565)
        {
            form.Measure(new Size(width,height));
            form.Arrange(new Rect(0,0,width,height));
            form.UpdateLayout();
            var view=new RenderTargetBitmap(width,height,96,96,PixelFormats.Pbgra32);
            view.Render(form);
            var encoder=new PngBitmapEncoder();
            encoder.Frames.Add(BitmapFrame.Create(view));
            using var file=File.Open(Path.Combine(output,name+".png"),FileMode.CreateNew);
            encoder.Save(file);
        }
        var agent=new Shell.StudioCommands(shell);
        string Token()=>tools.Status().Revision;
        PhysicsSettings? Get()=>project.GetScenePhysics(project.State.Revision);
        void Patch(PhysicsPatch patch)=>tools.SetPhysicsOptions(Token(),patch);
        var original=Token();
        Require(((MenuItem)shell.FindName("PhysicsMenu")).IsEnabled && Get()==null && !shell.Unsaved,
            "Settings require a clean scene");
        using (var form=shell.BeginPhysicsForm())
        {
            Require(form.UseScene.IsChecked==false && !form.Inputs.IsEnabled && !form.Submit.IsEnabled &&
                !shell.PhysicsPending,"Unexpected initial settings");
            form.UseScene.IsChecked=true;
            form.Y.Text="NaN";
            Click(form.Submit);
            Require(form.Feedback.Text.Contains("gravity Y") && Token()==original && shell.PhysicsPending,
                "Invalid gravity escaped the form");
            Click(form.Zero);
            form.Steps.Text="9";
            Click(form.Submit);
            Require(form.Feedback.Text.Contains("substeps") && Token()==original,"Invalid substeps escaped the form");
            form.Steps.Text="2";
            form.Scratch.Text="1023";
            Click(form.Submit);
            Require(form.Feedback.Text.Contains("scratch") && Token()==original,"Invalid capacity escaped the form");
            bool blocked=false;
            try { await shell.Document(Shell.FileAction.New); }
            catch (InvalidOperationException failure) when (failure.Message.Contains("scene physics")) { blocked=true; }
            Require(blocked && await agent.Status(cancel) is { PhysicsPanelOpen:true, PhysicsPending:true, Modified:false },
                "Remote status missed an uncommitted settings change");
            Click(form.Dismiss);
        }
        Require(Get()==null && !shell.PhysicsPanelOpen && !shell.PhysicsPending && Token()==original,
            "Cancel created a history entry");
        var defaults=new PhysicsSettings();
        var merged=defaults with { Gravity=new(1,-1.62f,0), Substeps=2, Workers=4, MaxCommands=66 };
        shell.ConfirmReplacement=_=>throw new Exception("Unrelated solver edits required a review");
        using (var form=shell.BeginPhysicsForm())
        {
            form.UseScene.IsChecked=true;
            Click(form.Earth);
            form.Y.Text="-1.62";
            form.Steps.Text="2";
            form.Workers.Text="4";
            Picture(form,"Simulation");
            Require(form.UseScene.ActualWidth>120 && form.UseScene.Template.FindName("Caption",form.UseScene)
                is ContentPresenter { ActualWidth:>100,Visibility:Visibility.Visible,Content:"Save settings in scene" },
                "The saved physics settings checkbox lost its caption");
            Patch(new(Gravity:[1,-9.81f,0],MaxCommands:66));
            Click(form.Submit);
            Require(Get()==merged && shell.Unsaved && !shell.PhysicsPanelOpen,"Independent solver edits were lost");
        }
        tools.Undo(Token());
        Require(Get()==(defaults with { Gravity=new(1,-9.81f,0), MaxCommands=66 }),"Undo consumed both writers");
        tools.Redo(Token());
        shell.RefreshScene(false);
        var file=Path.Combine(output,"Settings.scene.json");
        Require(await shell.Document(Shell.FileAction.SaveAs,file) && !shell.Unsaved,"Settings did not save");
        using (var saved=new Project(file,catalogFile:catalog))
            Require(saved.GetScenePhysics(saved.State.Revision)==merged,"Saved settings differed from the UI");

        using (var form=shell.BeginPhysicsForm())
        {
            form.Workers.Text="3";
            Patch(new(Workers:2));
            string review="";
            shell.ConfirmReplacement=message=>{ review=message; return false; };
            Click(form.Submit);
            Require(review.Contains("Workers") && shell.PhysicsPending && Get()?.Workers==2,
                "Disputed value was applied without permission");
            Picture(form,"SimulationReview",612,370);
            shell.ConfirmReplacement=_=>{ Patch(new(Substeps:4)); return true; };
            Click(form.Submit);
            Require(form.Feedback.Text.Contains("Stale") && shell.PhysicsPending && Get()?.Workers==2,
                "Review raced an intervening edit");
            shell.ConfirmReplacement=_=>{ form.Commands.Text="80"; return true; };
            Click(form.Submit);
            Require(form.Feedback.Text.Contains("draft changed") && Get()?.MaxCommands==66,
                "A modified draft kept the old approval");
            shell.ConfirmReplacement=_=>true;
            Click(form.Submit);
            Require(Get()==(merged with { Workers=3,Substeps=4,MaxCommands=80 }),"Approved settings did not merge");
        }
        using (var form=shell.BeginPhysicsForm())
        {
            Click(form.Defaults);
            Patch(new(MaxContactEvents:81));
            shell.ConfirmReplacement=_=>false;
            Click(form.Submit);
            Require(shell.PhysicsPending && Get()?.MaxContactEvents==81,"Defaults discarded a recent edit");
            shell.ConfirmReplacement=_=>true;
            Click(form.Submit);
            Require(Get()==defaults && !shell.PhysicsPending,"Reset did not use all defaults");
        }
        using (var form=shell.BeginPhysicsForm())
        {
            form.UseScene.IsChecked=false;
            Patch(new(Substeps:3));
            shell.ConfirmReplacement=_=>false;
            Click(form.Submit);
            Require(shell.PhysicsPending && Get()?.Substeps==3,"Releasing ownership discarded a recent edit");
            shell.ConfirmReplacement=_=>true;
            Click(form.Submit);
            Require(Get()==null && !shell.PhysicsPending,"Ownership was not released");
        }
        tools.Undo(Token());
        using (var form=shell.BeginPhysicsForm())
        {
            form.Workers.Text="4";
            tools.SetPhysicsOptions(Token(),clear:true);
            shell.ConfirmReplacement=_=>false;
            Click(form.Submit);
            Require(shell.PhysicsPending && Get()==null,"An edit silently reclaimed scene ownership");
            tools.Play(Token());
            tools.Step(Token(),3);
            Click(form.Submit);
            Require(form.Feedback.Text.Contains("edit mode") && Get()==null,"Settings mutated during play");
            tools.Stop(Token());
            shell.ConfirmReplacement=_=>true;
            Click(form.Submit);
            Require(Get()==(defaults with { Workers=4, Substeps=3 }) && !shell.PhysicsPending,
                "Draft did not recover after stopping play");
        }
        shell.ConfirmReplacement=null;
        tools.Play(Token());
        tools.Step(Token(),8);
        Require(project.ActivePhysicsSettings(project.State.Revision)==Get(),"Live solver differs from the accepted draft");
        tools.Stop(Token());
        shell.RefreshScene(false);
        Require(await agent.Status(cancel) is { PhysicsPanelOpen:false, PhysicsPending:false, Modified:true },
            "Stale editor draft after commit");
        Console.Error.WriteLine("Solver editor, numeric limits, persistence, independent fields, approvals, ownership and play races passed");
    }
}
