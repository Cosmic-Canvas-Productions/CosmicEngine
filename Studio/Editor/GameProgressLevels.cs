using System.Windows;
using System.Windows.Media;

namespace Cosmic.Studio;

internal partial class GameProgressForm
{
    // Collect holds the command gate. Retain a separate copy for selection
    // and binding, including when a user pauses updates to study one visit.
    private LevelVisit[] incoming=new LevelVisit[Project.LevelHistory];
    private LevelVisit[] showing=new LevelVisit[Project.LevelHistory];
    private LevelWindow collected,shown;
    internal LevelVisit? SelectedVisit=>VisitList.SelectedIndex is int i && i>=0 && i<shown.Count
        ? showing[i] : null;

    private void DisplayVisits()
    {
        if (shown==collected && incoming.AsSpan(0,collected.Count).SequenceEqual(showing.AsSpan(0,shown.Count))) return;
        // Follow the latest visit unless the user selected an earlier one.
        // Retain that exact entry until it falls out of the ring.
        int selected=collected.Count-1;
        if (VisitList.SelectedIndex<shown.Count-1 && SelectedVisit is { } held &&
            collected.Total>=shown.Total)
        {
            int kept=incoming.AsSpan(0,collected.Count).IndexOf(held);
            if (kept>=0) selected=kept;
        }
        VisitList.ItemsSource=null;
        (incoming,showing)=(showing,incoming);
        shown=collected;
        Travel.Visibility=shown.Count==0 ? Visibility.Collapsed : Visibility.Visible;
        if (shown.Count==0) return;
        var choices=new string[shown.Count];
        for (int i=0;i<choices.Length;++i)
        {
            ref readonly var visit=ref showing[i];
            choices[i]=$"Level {visit.Id}  ·  Tick {visit.GameTick:N0}";
        }
        VisitList.ItemsSource=choices;
        VisitList.SelectedIndex=selected;
    }

    private void DescribeVisit()
    {
        if (SelectedVisit is not { } v) return;
        var t=v.Timing;
        static string Ms(double value)=>value is >0 and <.005 ? "<0.01 ms" : $"{value:N2} ms";
        Outcome.Text=v.Result switch
        {
            LevelResult.LoadFailed=>"Load failed",
            LevelResult.StartupFailed=>"Start failed",
            LevelResult.CleanupFailed=>"Cleanup failed",
            _=>v.Result.ToString()
        };
        Outcome.Foreground=v.Result==LevelResult.Entered ? (Brush)FindResource("Mint") : Brushes.LightSalmon;
        Outcome.ToolTip=$"{Outcome.Text}  ·  Solver {v.Solver}\n{v.Usage.Objects:N0} objects  ·  {v.Usage.Bodies:N0} bodies";
        Waiting.Text=$"Wait {Ms(v.WaitMilliseconds)}";
        Activation.Text=$"Activate {Ms(v.ActivationMilliseconds)}";
        Waiting.ToolTip=$"{Waiting.Text}\nFrom the request to enter until the host sees the result.\n"+
            $"Unfinished preparation {t.UncoveredMilliseconds:N4} ms  ·  Host {t.OwnerMilliseconds:N4} ms";
        Activation.ToolTip=$"{Activation.Text}\nTime on the host to start the destination and schedule cleanup.";
        string worker=t.WorkerRan ? Ms(t.WorkerMilliseconds) : "skipped";
        Breakdown.Text=$"Lead {Ms(t.LeadMilliseconds)}    ·    Setup {Ms(t.BeforeWorkerMilliseconds)}    ·    "+
            $"Worker {worker}    ·    Host {Ms(t.OwnerMilliseconds)}";
        ulong ordinal=shown.Total-(ulong)(shown.Count-VisitList.SelectedIndex-1);
        Breakdown.ToolTip=$"Attempt {ordinal:N0} of {shown.Total:N0}  ·  Run tick {v.RunTick:N0}  ·  Preparation {t.PreparationMilliseconds:N4} ms\n"+
            $"Lead    {t.LeadMilliseconds:N4} ms from the first request to entry\n"+
            $"Setup    {t.BeforeWorkerMilliseconds:N4} ms before work starts, including scheduling\n"+
            (t.WorkerRan ? $"Worker    {t.WorkerMilliseconds:N4} ms loading and preparing the destination\n" :
                "Worker    The request ended before the worker started\n")+
            $"Host    {t.OwnerMilliseconds:N4} ms after entry and preparation until the host sees the result\n"+
            "Times include waiting. Preparation may overlap gameplay.";
    }
}
