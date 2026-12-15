using Cosmic.Tools;
using Cosmic.Studio;
using System.IO;
using System.Windows;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task CheckpointEditor(Shell shell,GameWorkspace game,Project project,SceneTools tools,
        Action<FrameworkElement,string,int,int> picture,Func<string?,Task> display,CancellationToken cancel)
    {
        static void Capture(CheckpointForm form,Action<FrameworkElement,string,int,int> picture,string name)
        {
            picture(form,name,568,391);
            Require(form.Number.ActualWidth>=120 && form.Selection.ActualWidth>120 && form.Storage.ActualWidth>180 &&
                form.Details.ViewportHeight>0 && form.Details.ExtentHeight<=form.Details.ViewportHeight+1,"Checkpoint layout is clipped");
        }
        var agent=new Shell.StudioCommands(shell);
        string Token()=>tools.Status().Revision;
        ulong World()=>project.WorldDigest(project.State.Revision);
        var original=World();
        var slot=new GameSaveSlot(Path.Combine(game.Root,"UserData"),game.Id,0);
        Require(tools.Checkpoints==null && shell.Checkpoints.IsVisible==shell.IsVisible &&
            shell.Checkpoints.Visibility==Visibility.Visible && !shell.CheckpointPanelOpen,"Unexpected checkpoint permissions");
        using (var form=shell.BeginCheckpointForm())
        {
            Require(await agent.Status(cancel) is { CheckpointPanelOpen:true } &&
                !await shell.ConfirmClose(()=>throw new InvalidOperationException("Unexpected close prompt")),
                "Lost the local checkpoint editor");
            form.Number.Text="00";
            await form.Inspect();
            Require(form.Review==null && !form.Submit.IsEnabled && form.Details.Text.Contains("decimal"),
                "Accepted an ambiguous checkpoint number");
            form.Number.Text="0";
            await form.Inspect();
            Require(form.Review is { Scene.Playing:false } && form.SavedTick.Text=="Empty" && !form.Submit.IsEnabled &&
                !form.Succeeded && !slot.Read().Revision.Recovered,"Cannot review a first checkpoint");
            Capture(form,picture,"Slot");
            form.Number.Text="4294967295";
            Require(form.Review==null && !form.Submit.IsEnabled,"Kept a prior slot revision");
            await form.Inspect();
            Require(form.Review!=null && form.Number.Text=="4294967295" && form.Selection.Text=="Available","Lost the maximum unsigned slot");
            form.Number.Text="0";
            await form.Inspect();
        }
        Require(!shell.CheckpointPanelOpen && !shell.Unsaved,"Inspecting a slot modified the document");
        tools.Play(Token());
        tools.Step(Token(),120);
        await display(null);
        ulong first,second;
        using (var form=shell.BeginCheckpointForm())
        {
            await form.Inspect();
            Require(form.Review is { Participants:1,GameTick:120 } && form.Submit.IsEnabled,
                "The paused motor cannot save");
            tools.Step(Token());
            await form.Apply();
            Require(!form.Succeeded && form.Details.Text.Contains("Stale") && slot.Read().Snapshot==null,
                "A later tick was published under an old revision");
            await form.Inspect();
            first=World();
            Capture(form,picture,"Paused");
            var saving=form.Apply();
            await form.Apply();
            await saving;
            var saved=slot.Read();
            Require(form.Succeeded && !form.Submit.IsEnabled &&
                saved.Snapshot is { Tick:121,Count:1 } && saved.Revision.Selected==1,"First checkpoint failed");
            Capture(form,picture,"Saved");
            await form.Inspect();
            await slot.CommitAsync(saved.Revision,project.CaptureState(project.State.Revision),cancel);
            await form.Apply();
            Require(!form.Succeeded && form.Details.Text.Contains("changed") && slot.Read().Revision.Selected==2,
                "A concurrent write was lost");
            tools.Step(Token(),120);
            second=World();
            Require(second!=first,"Rotor never moved");
            tools.Stop(Token());
        }
        await display(null);
        Require(World()==original && project.RestoredTick==null && !shell.Unsaved,"Play changed the authored scene");

        // Corrupt only our newly created second generation. Recovery must
        // offer the original file and allocate the next unused generation.
        string damaged=Directory.GetFiles(Path.Combine(game.Root,"UserData"),"save-0000000000000002.csave",
            SearchOption.AllDirectories).Single();
        using (var change=File.OpenWrite(damaged)) change.SetLength(23);
        using (var form=shell.BeginCheckpointForm())
        {
            await form.Inspect();
            Require(form.Review!=null && form.Selection.Text=="Recovered version 1" && form.Details.Text.Contains("Version 2") &&
                form.Details.Text.Contains("damaged") && form.Submit.IsEnabled,"Missing recovery warning");
            Capture(form,picture,"Recovery");
            var start=tools.Play(Token());
            tools.Stop(start.Revision);
            await form.Apply();
            Require(!form.Succeeded && form.Details.Text.Contains("Stale") && !project.State.Playing,
                "Restored into a newer scene generation");
            await form.Inspect();
            await form.Apply();
            Require(form.Succeeded && !form.Submit.IsEnabled && project.State is { Playing:true,Revision.Tick:0 } &&
                project.RestoredTick==121 && World()==first && !(await agent.Status(cancel)).Running,
                "Restoring did not reconstruct the paused motor");
        }
        await display("Restored");
        Require(shell.Tick.Text.Contains("Game 121") && shell.Tick.Text.Contains("Session 0"),
            "The Studio clock hid restored progress");
        Require(shell.Hints.Text.Contains("F5") && shell.Hints.Text.Contains("F6") && !shell.Hints.Text.Contains("F7")
            && shell.Feedback.Text.Contains("Play is paused") && !shell.Feedback.Text.Contains("panel"),
            "The restored window showed instructions for a running game or a closed form");
        tools.Step(Token(),120);
        await display(null);
        Require(second==World() && shell.Tick.Text.Contains("Game 241") && shell.Tick.Text.Contains("Session 120"),
            "Restored motor or clock diverged");
        using (var form=shell.BeginCheckpointForm())
        {
            await form.Inspect();
            Require(form.Review?.GameTick==241,"Checkpoint clock ignored the previous session");
            await form.Apply();
            Require(form.Succeeded && slot.Read() is { Snapshot.Tick:241,Revision.Selected:3 } &&
                new FileInfo(damaged).Length==23,"Lost the damaged generation or used the session tick");
        }
        var run=await agent.Resume(Token(),cancel);
        Require(run.Running,"Could not resume the restored motor");
        using (var form=shell.BeginCheckpointForm())
        {
            await form.Inspect();
            Require(form.Review?.Scene.Playing==true && !(await agent.Status(cancel)).Running,
                "Opening the panel did not pause continuous play");
        }
        tools.Stop(Token());
        await display(null);
        Require(World()==original && !shell.Unsaved && tools.Checkpoints==null && !shell.CheckpointPanelOpen,
            "The local operator granted remote access or modified the scene");
        Console.WriteLine("Local checkpoints passed. Recovered 121, continued to 241, stale play and disk changes rejected.");
    }
}
