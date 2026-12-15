using Cosmic.Studio;
using Cosmic.Tools;
using ModelContextProtocol;
using System.IO;
using System.Windows;
using System.Windows.Controls;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task ProjectLevelsEditor(Shell shell,GameWorkspace game,Project project,SceneTools tools,
        Action<FrameworkElement,string,int,int> picture,Func<string?,Task> draw,CancellationToken cancel)
    {
        Require(shell.LevelsMenu.Visibility==Visibility.Visible && shell.LevelsMenu.IsEnabled &&
            shell.LevelsMenu.InputGestureText=="Ctrl+L","Missing game levels shortcut");
        string Stamp()=>tools.Status().Revision;
        byte[] home=File.ReadAllBytes(game.Scene);
        string firstName=project.Find(1).Name;
        var levels=Path.Combine(game.Root,"Assets","Levels");
        string night=Path.Combine(levels,"1.scene.json");
        string empty=Path.Combine(levels,"2.scene.json");
        using var form=new LevelForm(shell);
        void Shot(string name,int width=840,int height=530)=>picture(form,name,width,height);
        void Click(Button button)
        {
            Require(button.IsEnabled && button.Visibility==Visibility.Visible,
                button.Name+" is disabled. "+form.Notice.Text);
            button.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
        }
        async Task Press(Button button)
        {
            Click(button);
            while (form.Busy) await Task.Delay(10,cancel);
            form.UpdateLayout();
            shell.RefreshScene(false);
        }
        void Add(string name,bool blank)
        {
            Click(form.AddLevel);
            form.LevelName.Text=name;
            form.SourceChoice.SelectedIndex=blank ? 1 : 0;
        }
        async Task Frame(string? image=null)
        {
            shell.RefreshScene(false);
            await shell.Filtered;
            await draw(image);
        }
        async Task Reject(Task activation)
        {
            try { await activation; }
            catch (Exception issue) when (issue is McpException or InvalidOperationException) { return; }
            throw new InvalidOperationException("Accepted a stale level operation");
        }

        // The local operator has checkpoint access even when MCP has
        // none. A camera-only destination still carries a level record.
        async Task Save(uint level,int participants,ulong ticks,string label)
        {
            Require(shell.Checkpoints.IsEnabled && tools.Checkpoints==null,"Missing local checkpoint controls");
            using var panel=shell.BeginCheckpointForm();
            panel.Number.Text=level.ToString();
            await panel.Inspect();
            Require(panel.Review?.Scene.LevelId==level.ToString() && panel.Review.Participants==participants &&
                panel.Review.GameTick==ticks && panel.Submit.IsEnabled && panel.Bindings.Text.StartsWith("Level "+level),
                "Cannot save the current game level. "+panel.Details.Text);
            await panel.Apply();
            Require(panel.Succeeded && panel.Storage.Text.StartsWith($"Level {level} · {participants} script") &&
                panel.Details.ExtentHeight<=panel.Details.ViewportHeight+1,"Bad saved status. "+panel.Details.Text);
            picture(panel,label,568,391);
            var slot=new GameSaveSlot(Path.Combine(game.Root,"UserData"),game.Id,level);
            var stored=slot.Read();
            Require(stored.Revision.Latest==1 && stored.Snapshot?.LevelId==level && stored.Snapshot.Tick==ticks &&
                stored.Snapshot.Count==participants+1,"The panel wrote a different level or clock");
        }

        async Task Resume(uint level,int participants,ulong ticks,string label)
        {
            var before=project.State;
            string? path=shell.CurrentPath;
            bool dirty=shell.Unsaved;
            ulong hash=project.WorldDigest(before.Revision);
            using (var panel=shell.BeginCheckpointForm())
            {
                panel.Number.Text=level.ToString();
                await panel.Inspect();
                string name=level==1 ? "Evening shift" : "Morning";
                Require(panel.SavedName.Text.EndsWith(name) && !panel.CurrentName.Text.EndsWith(name),
                    "The checkpoint panel omitted the saved or open level name");
                Require(panel.Review!=null && panel.Number.Text==level.ToString() && panel.Submit.IsEnabled &&
                    panel.Storage.Text.StartsWith($"Level {level} · {participants} script"),
                    "Cannot review saved game level. "+panel.Details.Text);
                await panel.Apply();
                Require(panel.Succeeded && panel.CurrentName.Text.EndsWith(name) && panel.Bindings.Text.StartsWith($"Level {level} · {participants} script") &&
                    panel.CurrentTick.Text=="Tick "+ticks,"A checkpoint record was counted as a script. "+panel.Details.Text);
                picture(panel,label,568,391);
                Require(panel.Details.ExtentHeight<=panel.Details.ViewportHeight+1,"Restored notice overflowed");
            }
            await Frame(label+"View");
            Require(shell.Tick.Text.Contains("Game "+ticks+"  ·  Local 0"),"Viewport lost the saved clock. "+shell.Tick.Text);
            Require(project.State is { Playing:true,InLevel:true,RunTick:0 } && project.State.LevelId==level &&
                project.State.EditLevelId==before.EditLevelId && project.RestoredTick==ticks &&
                shell.CurrentPath==path,"A direct checkpoint replaced the edited scene");
            tools.Step(Stamp(),7);
            await Frame();
            Require(shell.Tick.Text.Contains("Game "+(ticks+7)+"  ·  Local 7"),"Viewport lost level progress");
            using (var inspect=shell.BeginCheckpointForm())
            {
                await inspect.Inspect();
                Require(inspect.Review?.GameTick==ticks+7 && inspect.Review.Participants==participants &&
                    inspect.Review.Scene.GameTick==(ticks+7).ToString(),"Lost the restored clock");
            }
            tools.Stop(Stamp());
            await Frame();
            Require(project.State.EditLevelId==before.EditLevelId && project.State.Selection==before.Selection &&
                project.State.CanUndo==before.CanUndo && shell.CurrentPath==path && shell.Unsaved==dirty &&
                project.WorldDigest(project.State.Revision)==hash,"The level restore changed edit history");
        }

        Require(form.Rows.Items.Count==1 && !form.Primary.IsEnabled && !form.SaveActive.IsEnabled,
            "The initial scene was not selected");
        Shot("Start");
        Add("Start",false);
        Require(!form.Primary.IsEnabled,"The Start name is reserved");
        form.LevelName.Text="Evening";
        Require(form.Policy.Visibility==Visibility.Visible && form.Policy.Text.Contains("Start"),"Missing checkpoint guidance");
        Shot("Create");
        tools.Rename(Stamp(),"1","Night fan");
        await Frame();
        await Press(form.Primary);
        Require(!File.Exists(night) && form.LevelName.Text=="Evening" && form.Notice.Text.Contains("Stale"),
            "A stale form overwrote an edit or discarded its draft. "+form.Notice.Text);
        Click(form.RefreshList);
        Add("Evening",false);
        await Press(form.Primary);
        Require(File.Exists(night) && form.Rows.SelectedIndex==1 && project.State.CanUndo &&
            shell.Unsaved && shell.CurrentPath==game.Scene && form.SaveActive.IsEnabled,
            "Creating the first level changed the active document. "+form.Notice.Text);
        form.ConfirmSwitch=()=>MessageBoxResult.Cancel;
        await Press(form.Primary);
        Require(shell.CurrentPath==game.Scene && shell.Unsaved && form.Notice.Text.Contains("canceled"),
            "A canceled switch lost work");
        tools.Undo(Stamp());
        await Frame();
        Click(form.RefreshList);
        Require(!shell.Unsaved && project.Find(1).Name==firstName,"Undo after registration failed");
        form.ConfirmSwitch=()=>throw new InvalidOperationException("Unexpected switch dialog");
        await Press(form.Primary);
        await Frame();
        Require(project.Find(1).Name=="Night fan" && project.State.EditLevelId==1 &&
            shell.CurrentPath==night && !shell.Unsaved && !project.State.CanUndo,"The new level did not open");
        form.LevelName.Text="Evening shift";
        await Press(form.ApplyName);
        Require(project.GameLevels.Single().Name=="Evening shift" &&
            ((TextBlock)shell.FindName("TitleText")).Text=="Evening shift",
            "A rename did not update the current level caption. "+form.Notice.Text);
        Add("Morning",true);
        await Press(form.Primary);
        Require(File.Exists(empty) && form.Rows.SelectedIndex==2 && !form.SaveActive.IsEnabled,
            "Blank level creation failed. "+form.Notice.Text);
        Shot("Select");
        Shot("Compact",615,370);
        var bottom=form.LevelName.TranslatePoint(new Point(0,form.LevelName.ActualHeight),form.Summary);
        Require(bottom.Y<=form.Summary.ActualHeight && bottom.Y>form.LevelName.ActualHeight,
            "The name field is clipped in a compact window");

        var clean=shell.ProjectLevels();
        tools.Rename(Stamp(),"1","Shift 2");
        await Frame();
        await Reject(shell.ChangeLevel(new(LevelOperation.Save,clean.Revision,clean.Version,1,
            SavedDigest:clean.SavedDigest),cancel));
        string detached=Path.Combine(game.Root,"Detached.scene.json");
        Require(await shell.Document(Shell.FileAction.SaveAs,detached) && shell.Unsaved && shell.CurrentPath==night &&
            shell.SaveSceneAs.Header.ToString()!.Contains("copy"),"Save a copy lost the active level");
        using (var copy=new Project(detached,catalogFile:game.Assets))
            Require(copy.Find(1).Name=="Shift 2","The copy omitted unsaved changes");
        Click(form.RefreshList);
        form.Rows.SelectedIndex=1;
        Shot("Modified");
        await Press(form.SaveActive);
        Require(!shell.Unsaved && shell.CurrentPath==night &&
            Directory.GetFiles(levels,"1.scene.json.*.bak").Length==1,"Missing level backup. "+form.Notice.Text);
        tools.Rename(Stamp(),"1","Cobalt");
        await Frame();
        Require(await shell.Document(Shell.FileAction.Save) && !shell.Unsaved && shell.CurrentPath==night &&
            Directory.GetFiles(levels,"1.scene.json.*.bak").Length==1,"Ctrl+S did not rotate the previous backup");
        tools.Play(Stamp());
        tools.Step(Stamp(),60);
        await Frame();
        Require(!shell.LevelsMenu.IsEnabled && project.State.LevelId==1,"Play chose the wrong scene");
        await Save(1,1,60,"SaveEvening");
        tools.Stop(Stamp());
        await Frame("Evening");
        Require(project.Find(1).Name=="Cobalt" && shell.LevelsMenu.IsEnabled && !shell.Unsaved,
            "Stopping play lost the edited level");

        tools.Rename(Stamp(),"1","Saved at switch");
        await Frame();
        Click(form.RefreshList);
        form.Rows.SelectedIndex=2;
        form.ConfirmSwitch=()=>MessageBoxResult.Yes;
        await Press(form.Primary);
        await Frame("Morning");
        Require(shell.CurrentPath==empty && project.State.Count==1 && !shell.Unsaved && project.Find(1).Name=="Camera",
            "Saving on switch failed. "+form.Notice.Text);
        tools.Play(Stamp());
        tools.Step(Stamp(),37);
        await Frame();
        await Save(2,0,37,"SaveCamera");
        tools.Stop(Stamp());
        await Frame();
        await Resume(1,1,60,"ResumeEvening");
        Require(await shell.Document(Shell.FileAction.Open,night) && project.State.EditLevelId==1 &&
            project.Find(1).Name=="Saved at switch","The normal File menu lost a registered ID");
        Require(await shell.Document(Shell.FileAction.Open,detached) && shell.ProjectLevels() is
            { ActiveId:null, CanSave:false, SavedDigest:null },"A loose file inherited permission to write a level");
        var loose=shell.ProjectLevels();
        await Reject(shell.ChangeLevel(new(LevelOperation.Save,loose.Revision,loose.Version,0,
            SavedDigest:SceneStorage.Read(detached).Scene.Digest),cancel));
        Require(await shell.Document(Shell.FileAction.Open,game.Scene) && project.State.EditLevelId==0 &&
            project.Find(1).Name==firstName && home.SequenceEqual(File.ReadAllBytes(game.Scene)) &&
            !Directory.EnumerateFiles(levels,"*.part").Any(),"A level operation overwrote Start");
        await Frame("Returned");
        tools.Rename(Stamp(),"1","Keep these changes");
        await Frame();
        Require(shell.Unsaved && project.State.CanUndo,"Missing unsaved editor fixture");
        await Resume(2,0,37,"ResumeCamera");
        tools.Undo(Stamp());
        await Frame();
        Require(!shell.Unsaved && project.Find(1).Name==firstName,"Could not undo after restoring another level");
        Console.WriteLine("Game checkpoint panel saved and reopened scripted and camera-only levels with undo.");
        Console.WriteLine("Studio game levels passed stale and canceled switches, clone, rename, blank, " +
            "dirty copy, backup rotation, play, save on switch, normal File menu, loose file and return.");
    }
}
