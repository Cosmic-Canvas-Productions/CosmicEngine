using Cosmic.Studio;
using Cosmic.Tools;
using System.IO;
using System.Windows;
using System.Windows.Controls;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static void AddProgressProbe(GameWorkspace game)
    {
        var source=game.ReadScript("Scripts/Rotor.cs");
        string revised=source.Text.Replace("initial = item.Local;", """
            initial = item.Local;
                    ref var counter=ref item.GameState<Maintenance>();
                    if (!item.IsRestoring) ++counter.Shifts;
                    counter.NightShift=item.Levels.Current==1;
                    if (item.GameTick==0) counter.WorkOrder=9007199254740993UL;
            """).Replace("float speed = DegreesPerSecond", """
            ref var drive=ref item.GameState<Drive>();
                    drive.RunningTicks=item.GameTick;
                    drive.Seconds=item.GameTick==223 ? double.NaN : item.GameTick/120.0;
                    drive.Rotation=new Vector3(0,0,(float)(item.GameTick%360));
                    if (item.GameTick==120 && !item.Levels.TryEnter(1)) throw new System.InvalidOperationException();
                    if (item.GameTick>=225 && !item.Levels.TryEnter(item.Levels.Current==0 ? 1u : 0u))
                        throw new System.InvalidOperationException();
                    float speed = DegreesPerSecond
            """);
        revised+="\n"+"""
            [GameState(26)]
            public struct Maintenance : ISaveState
            {
                [Observe(3)] public ulong WorkOrder;
                [Observe(2)] public bool NightShift;
                [Observe(1)] public int Shifts;
                public uint StateVersion=>1;
                public void WriteState(StateWriter writer)
                {
                    writer.Write(Shifts); writer.Write(NightShift); writer.Write(WorkOrder);
                }
                public void ReadState(ref StateReader reader,uint version,ulong tick)
                {
                    Shifts=reader.ReadInt32(); NightShift=reader.ReadBoolean(); WorkOrder=reader.ReadUInt64();
                }
            }

            [GameState(10)]
            public struct Drive : ISaveState
            {
                [Observe(1)] public ulong RunningTicks;
                [Observe(2)] public double Seconds;
                [Observe(3)] public Vector3 Rotation;
                public uint StateVersion=>1;
                public void WriteState(StateWriter writer)
                {
                    writer.Write(RunningTicks); writer.Write(Seconds); writer.Write(Rotation);
                }
                public void ReadState(ref StateReader reader,uint version,ulong tick)
                {
                    RunningTicks=reader.ReadUInt64(); Seconds=reader.ReadDouble(); Rotation=reader.ReadVector3();
                }
            }
            """+"\n";
        Require(revised.Contains("item.Levels.TryEnter") && revised.Contains("++counter.Shifts"),
            "The rotor fixture no longer has the expected entry points");
        game.WriteScript(source.Path,source.Digest,revised);
    }

    private static async Task InspectGameProgress(Shell shell,GameWorkspace game,Project project,SceneTools tools,
        Action<FrameworkElement,string,int,int> picture,Func<string?,Task> draw,CancellationToken cancel)
    {
        Require(shell.ProgressMenu.InputGestureText=="Ctrl+Shift+G","Missing game progress shortcut");
        string Stamp()=>tools.Status().Revision;
        void Click(Button button)
        {
            Require(button.IsEnabled,button.Name+" is disabled");
            button.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
        }
        async Task Sync(string? view=null)
        {
            shell.RefreshScene(false);
            await shell.Filtered;
            await draw(view);
        }

        var added=await game.CreateLevel(tools,Stamp(),"none","Evening shift",false,cancel);
        Require(added.Id==1 && added.Warning==null,"Could not create a progress test level");
        await Sync();
        var panel=shell.CreateGameProgress();
        void Capture(string name,int width=726,int height=567)
        {
            panel.UpdateLayout();
            picture(panel,name,width,height);
        }
        void Validate(ulong tick,int changes)
        {
            var page=panel.VisiblePage;
            Require(page?.Total==6 && panel.VisibleTick==tick && panel.Changed==changes &&
                page.Fields[0].Name=="RunningTicks" && page.Fields[0].Value==tick.ToString() &&
                page.Fields[5].Name=="WorkOrder" && page.Fields[5].Value=="9007199254740993",
                "The progress display returned the wrong sample. "+panel.Context.Text+" "+panel.Status.Text);
            var agent=tools.GameProgress(Stamp());
            Require(agent.Fields.Select(f=>f.Value).SequenceEqual(page!.Fields.Select(f=>f.Value)),
                "Studio and MCP progress differ");
        }

        Require(panel.VisiblePage==null && !panel.Pin.IsEnabled && panel.Prompt.Text.Contains("Start play"),
            "The editing state showed data from a previous game");
        Capture("Edit");
        tools.Play(Stamp());
        tools.Step(Stamp(),60);
        panel.ReadNow();
        Validate(60,0);
        Click(panel.Pin);
        Require(panel.PinTick==60 && panel.PinnedTitle.Text.Contains("60"),"Cannot pin a value page");
        panel.Follow.IsChecked=false;
        tools.Step(Stamp(),120);
        await Sync("EveningView");
        lock (tools.Commands) panel.Collect();
        panel.Display();
        Require(panel.VisibleTick==60 && project.State.GameTick==180,"A held page kept updating");
        Require(panel.SelectedVisit==null && panel.Travel.Visibility==Visibility.Collapsed,
            "The held page showed a later level change");
        Click(panel.Refresh);
        Validate(180,5);
        Require(panel.Context.Text.Contains("Evening shift") && panel.Context.Text.Contains("Local tick 60") &&
            panel.VisiblePage!.Fields[2].Value=="[0,0,180]" && panel.VisiblePage.Fields[4].Value=="true",
            "Game time or fields failed to cross the boundary");
        var last=tools.LevelStatus(Stamp(),1);
        Require(panel.SelectedVisit is { RunTick:120,Id:1,Result:LevelResult.Entered } firstVisit &&
            last.Total=="1" && last.Recent.Length==1 && last.Last?.Timing==firstVisit.Timing &&
            panel.Outcome.Text=="Entered" && panel.Waiting.Text.Contains("ms") &&
            panel.Activation.Text.Contains("ms") && panel.Breakdown.Text.Contains("Worker") &&
            panel.Travel.Visibility==Visibility.Visible,"Displayed level timing differs from MCP");
        Capture("Compare");
        Capture("Compact",570,350);
        panel.Follow.IsChecked=true;

        using (var slot=shell.BeginCheckpointForm())
        {
            slot.Number.Text="9";
            await slot.Inspect();
            Require(slot.Review?.GameStates==2 && slot.Review.Participants==3 &&
                slot.Bindings.Text.Contains("1 script · 2 game values"),"Live checkpoint counts are incorrect");
            await slot.Apply();
            Require(slot.Succeeded && slot.Storage.Text.Contains("1 script · 2 game values") &&
                slot.Selection.Text.EndsWith(" bytes"),
                "Saved records are shown as script instances. "+slot.Storage.Text);
            picture(slot,"Recorded",568,391);
        }
        var file=new GameSaveSlot(Path.Combine(game.Root,"UserData"),game.Id,9);
        var saved=file.Read();
        Require(saved.Snapshot?.GameStateCount==2 && saved.Snapshot.Count==4 && saved.Snapshot.Tick==180,
            "The level, its two values and one script did not persist together");
        tools.Step(Stamp(),43);
        string revision=Stamp();
        panel.ReadNow();
        Require(panel.VisiblePage==null && panel.Hint.Text.Contains("non-finite") && panel.PinTick==60,
            "An invalid observation was displayed as a valid sample");
        bool denied=false;
        try { tools.GameProgress(revision); }
        catch (Exception problem) when (problem is InvalidOperationException or ModelContextProtocol.McpException)
        { denied=true; }
        Require(denied && revision==Stamp(),"An invalid read changed play");
        Capture("Invalid");
        tools.Step(Stamp(),1);
        panel.ReadNow();
        Validate(224,5);
        tools.Step(Stamp(),3);
        panel.ReadNow();
        Require(panel.VisitList.Items.Count==4 && panel.SelectedVisit?.RunTick==227,"Latest change did not follow play");
        panel.VisitList.SelectedIndex=1;
        tools.Step(Stamp(),2);
        panel.ReadNow();
        Require(panel.SelectedVisit?.RunTick==225 && panel.VisitList.Items.Count==6,"Inspection moved off a selected change");
        Capture("Earlier");
        tools.Step(Stamp(),Project.LevelHistory);
        panel.ReadNow();
        var trace=tools.LevelStatus(Stamp(),Project.LevelHistory);
        Require(panel.VisitList.Items.Count==Project.LevelHistory &&
            trace.Total=="38" && trace.Recent.Length==Project.LevelHistory && trace.Recent[0].RunTick=="230" &&
            panel.SelectedVisit?.RunTick==261 && panel.SelectedVisit?.Timing==trace.Last?.Timing,
            "The display kept an evicted level change or disagreed with MCP");
        Capture("Wrapped");
        tools.Stop(Stamp());
        panel.ReadNow();
        Require(panel.VisiblePage==null && panel.PinTick==60 && panel.SelectedVisit==null &&
            panel.Travel.Visibility==Visibility.Collapsed,"Stop lost the pin or kept live values");
        await Sync();
        using (var slot=shell.BeginCheckpointForm())
        {
            slot.Number.Text="9";
            await slot.Inspect();
            await slot.Apply();
            Require(slot.Succeeded && slot.Storage.Text.Contains("2 game values"),"The checkpoint could not be restored");
            picture(slot,"Resumed",568,391);
        }
        await Sync();
        panel.ReadNow();
        Validate(180,5);
        Require(panel.SelectedVisit==null && tools.LevelStatus(Stamp(),1).Total=="0",
            "A restored game inherited timing data");
        Capture("Restored");
        Require(panel.Context.Text.Contains("Local tick 0") && panel.Context.Text.Contains("Restored") &&
            file.Read().Revision==saved.Revision,"Restored progress and local time disagree");
        Click(panel.Pin);
        Validate(180,0);
        Click(panel.Pin);
        tools.Step(Stamp(),45);
        panel.ReadNow();
        Require(panel.SelectedVisit is { RunTick:45,GameTick:225 } &&
            panel.VisitList.SelectedItem?.ToString()?.Contains("225")==true &&
            tools.LevelStatus(Stamp(),1).Last?.GameTick=="225","The displayed visit lost the saved time");
        Capture("RestoredTravel");
        tools.Stop(Stamp());
        await Sync();

        // Recompile with enough public fields to need two pages. Even with
        // identical IDs in the original groups, an old pin must be discarded.
        var script=game.ReadScript("Scripts/Rotor.cs");
        string extra="\n[GameState(34)] public struct Tall : ISaveState {\n"+
            string.Join("\n",Enumerable.Range(1,32).Select(i=>$"[Observe({i})] public int Count{i};"))+
            "\npublic uint StateVersion=>1; public void WriteState(StateWriter writer){} "+
            "public void ReadState(ref StateReader reader,uint version,ulong tick){} }\n";
        game.WriteScript(script.Path,script.Digest,script.Text+extra);
        var rebuilt=await game.Build(tools,Stamp(),game.Capture(cancel).Digest,cancel,true);
        Require(rebuilt.Succeeded,rebuilt.Issue??"Could not rebuild a wider inspection page");
        tools.Play(Stamp());
        panel.ReadNow();
        Require(panel.PinTick==null && panel.VisiblePage?.Total==38 && panel.Next.IsEnabled && !panel.Previous.IsEnabled,
            "An old pin survived a rebuild or page controls are missing");
        Click(panel.Pin);
        Click(panel.Next);
        Require(panel.VisiblePage?.Fields.Length==6 && panel.VisiblePage.Fields[0].Name=="Count27" &&
            panel.Previous.IsEnabled && !panel.Next.IsEnabled && !panel.PinTick.HasValue,
            "Changing pages mixed samples");
        Capture("LastPage");
        Click(panel.Previous);
        Require(panel.VisiblePage?.Fields.Length==32 && panel.VisiblePage.Fields[0].StateName=="Drive",
            "Previous page did not return to the first value");
        tools.Stop(Stamp());
        await Sync();
        Console.WriteLine("Studio game progress passed pin, hold, compare, exact 64-bit values, non-finite refusal, " +
            "checkpoint counts, cross-level restore, MCP agreement, rebuild, pagination and 38 level changes.");
    }
}
