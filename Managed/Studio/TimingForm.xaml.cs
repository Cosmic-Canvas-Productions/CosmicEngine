using Cosmic.Tools;
using System.Globalization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;

namespace Cosmic.Studio;

internal partial class TimingForm : UserControl
{
    private static readonly CultureInfo Inv=CultureInfo.InvariantCulture;
    private static readonly Brush Warning=Brushes.SandyBrown, Fault=Brushes.LightCoral;
    private readonly Brush quiet, bright, accent;
    private readonly Project project;
    private readonly SceneTools tools;
    private readonly TickSample[] history=new TickSample[Project.ProfileHistory];
    private readonly (Border Bar,TextBlock Value)[] phases;
    private readonly TextBlock[] details;
    private TickStatistics stats;
    private ProfilePage page;
    private bool ready,dirty,hold;
    private int count,choice=-1;
    private int limit=512,readLimit;
    private string? issue;

    internal int Count=>count;
    internal bool Held=>hold;
    internal TickSample Inspected=>choice<0 ? default : history[choice];
    internal TickStatistics Stats=>stats;

    internal TimingForm(Project project,SceneTools tools)
    {
        this.project=project;
        this.tools=tools;
        InitializeComponent();
        quiet=(Brush)FindResource("Soft");
        bright=Foreground;
        accent=(Brush)FindResource("Mint");
        phases=[(PrepareBar,PrepareTime),(FixedBar,FixedTime),(PhysicsBar,PhysicsTime),
                (AfterBar,AfterTime),(BridgeBar,BridgeTime),(CommitBar,CommitTime),
                (SaveBar,SaveTime)];
        details=[WorkDetail,SolverDetail,CommandsDetail,HeapDetail,SlowDetail,LargeDetail];
        Range.ItemsSource=new[] { "Last 128","Last 512","Last 2,048" };
        Range.SelectedIndex=1;
        Range.SelectionChanged+=(_,_)=>
        {
            limit=Range.SelectedIndex switch { 0=>128,1=>512,_=>Project.ProfileHistory };
            if (saved==null) Refresh();
            else DisplayFile();
        };
        Off.Click+=(_,_)=>Configure(ProfileMode.Off);
        Phases.Click+=(_,_)=>Configure(ProfileMode.Phases);
        Scripts.Click+=(_,_)=>Configure(ProfileMode.Scripts);
        Clear.Click+=(_,_)=>Configure(page.Mode,true);
        Hold.Click+=(_,_)=>
        {
            hold=Hold.IsChecked==true;
            if (hold) ShowControls();
            else Refresh();
        };
        WireFiles();
        Fit.Click+=(_,_)=>DrawChart();
        Chart.Picked+=Inspect;
        Previous.Click+=(_,_)=>Inspect(choice-1);
        Next.Click+=(_,_)=>Inspect(choice+1);
        Latest.Click+=(_,_)=>Inspect(count-1);
        Worst.Click+=(_,_)=>Inspect(WorstIndex());
        Refresh();
    }

    private int WorstIndex()=>count==0 ? -1 : checked((int)(stats.Worst.Sequence-history[0].Sequence));

    internal void Configure(ProfileMode mode,bool clear=false)
    {
        Dispatcher.VerifyAccess();
        if (saved!=null) return;
        if (!ready || !Monitor.TryEnter(tools.Commands))
        {
            Unavailable();
            return;
        }
        try
        {
            issue=notice=null;
            tools.ConfigureProfile(page,mode,clear);
        }
        catch (Exception error) { issue=error.Message; }
        finally { Monitor.Exit(tools.Commands); }
        Refresh();
    }

    private void Unavailable()
    {
        issue="The scene is busy. Try again after the current command.";
        ShowControls();
    }

    internal void Refresh()
    {
        Dispatcher.VerifyAccess();
        if (saved!=null) return;
        if (!Monitor.TryEnter(tools.Commands))
        {
            Unavailable();
            return;
        }
        try { Collect(project.ReadProfile(0,[]),true); }
        finally { Monitor.Exit(tools.Commands); }
        Display();
    }

    // Only the status check runs when idle. A paused chart holds its own
    // snapshot until settings change or a new scene replaces this one.
    internal void Collect(ProfilePage latest,bool force=false)
    {
        if (saved!=null) return;
        if (!force && ready && page.Version==latest.Version && readLimit==limit &&
            (hold || page.Latest==latest.Latest)) return;
        var view=project.ReadRecentProfile(history.AsSpan(0,limit));
        page=view.Status;
        count=view.Count;
        ready=dirty=true;
        hold=false;
        readLimit=limit;
    }

    internal void Display()
    {
        if (!dirty) return;
        dirty=false;
        stats=TickStatistics.Calculate(history.AsSpan(0,count));
        choice=WorstIndex();
        DrawChart();
        string Metric(ulong time)=>count==0 ? "—" : Elapsed(time);
        Median.Text=Metric(stats.MedianNs);
        P99.Text=Metric(stats.P99Ns);
        Peak.Text=Metric(stats.Worst.TotalNs);
        Peak.Foreground=stats.OverBudget>0 ? Warning : accent;
        Failed.Text=count==0 ? "—" : Number(stats.Failed);
        Failed.Foreground=stats.Failed>0 ? Fault : bright;
        Late.Text=count==0 ? "—" : Number(stats.OverBudget);
        Late.Foreground=stats.OverBudget>0 ? Warning : bright;
        Allocated.Text=count==0 ? "—" : Bytes(stats.ManagedBytes);
        Allocated.ToolTip=Number(stats.ManagedBytes)+" bytes on the dispatch thread in this range. "+
            "The thread counter can include unused space retired by a background GC. Confirm unexpected increases with an allocation trace.";
        Empty.Visibility=count==0 ? Visibility.Visible : Visibility.Collapsed;
        EmptyTitle.Text=page.Mode==ProfileMode.Off ? "Capture is off" : "Waiting for a fixed tick";
        EmptyHint.Text=page.Mode==ProfileMode.Off ? "Choose Phases or Scripts to start measuring." :
            "Return to Studio to play with F5 or step a paused game with F6.";
        ShowControls();
        ShowDetails();
    }

    private void DrawChart()
    {
        bool fit=Fit.IsChecked==true;
        Fit.IsEnabled=count!=0;
        Chart.Update(history,count,choice,fit ? stats.P99Ns : stats.Worst.TotalNs);
        string label=Chart.AboveScale switch
        {
            0=>"by capture sequence",
            1=>"1 peak above scale",
            _=>Number(Chart.AboveScale)+" peaks above scale"
        };
        Scale.Text=count==0 ? "" : Chart.Unit+"   ·   "+label;
        Scale.ToolTip=Chart.AboveScale==0 ? null :
            "Click a capped peak for the exact value. Turn off Fit p99 to see its full height.";
    }

    private void ShowControls()
    {
        LoadTrace.IsEnabled=ReturnLive.IsEnabled=!filePending;
        SaveTrace.IsEnabled=!filePending && count>0;
        ReturnLive.Visibility=TraceName.Visibility=saved!=null ? Visibility.Visible : Visibility.Collapsed;
        CaptureTools.Visibility=Hold.Visibility=saved==null ? Visibility.Visible : Visibility.Collapsed;
        Off.IsChecked=page.Mode==ProfileMode.Off;
        Phases.IsChecked=page.Mode==ProfileMode.Phases;
        Scripts.IsChecked=page.Mode==ProfileMode.Scripts;
        Off.IsEnabled=Phases.IsEnabled=Scripts.IsEnabled=ready;
        Hold.IsChecked=hold;
        Hold.Content=hold ? "Go live" : "Hold view";
        Clear.IsEnabled=ready && (count>0 || page.Mode==ProfileMode.Off);
        Latest.IsEnabled=Worst.IsEnabled=Hold.IsEnabled=count>0;
        Scope.Text=count==0 ? "No samples" :
            (saved!=null ? "File" : hold ? "Held" : page.Mode==ProfileMode.Off ? "Recorded" : "Live")+"   ·   "+
                Number(count)+(count==1 ? " sample" : " samples");
        Reading.Text=Number(page.Latest-page.Next)+" / 2,048 retained";
        Reading.ToolTip=Number(page.Next)+" earlier samples were overwritten or cleared";
        if (saved!=null)
        {
            Reading.Text=Number(saved.Samples.Length)+" samples in file";
            Reading.ToolTip=Reading.Text;
        }
        Help.Foreground=issue==null ? quiet : Fault;
        Help.Text=issue ?? notice ?? (filePending ? "Reading or writing the local trace…" :
            saved!=null ? "Local file. Click a tick to inspect it. Live capture settings are unchanged." :
            hold ? "Only this view is frozen. Use ← and → on the chart to move between ticks." :
            count==0 ? "Capture is shared with MCP and continues when this window closes." :
            page.Mode==ProfileMode.Scripts ? "Showing the peak. Click a tick to inspect it. Per-script timing adds overhead." :
            "Showing the peak. Click to hold a tick. Vertical dashes separate plays.");
        Help.ToolTip=Help.Text;
    }

    internal void Inspect(int index)
    {
        if ((uint)index>=count) return;
        issue=notice=null;
        hold=true;
        choice=index;
        Chart.Inspect(index);
        ShowControls();
        ShowDetails();
    }

    private static string Number(ulong n)=>n.ToString("N0",Inv);
    private static string Number(int n)=>n.ToString("N0",Inv);
    private static string Bytes(ulong n)=>n<1024 ? Number(n)+" B" :
        n<1024*1024 ? (n/1024d).ToString("0.#",Inv)+" KiB" :
        (n/1048576d).ToString("0.##",Inv)+" MiB";
    private static string Elapsed(ulong ns)=>ns<1000 ? ns.ToString(Inv)+" ns" :
        ns<1_000_000 ? (ns/1000d).ToString("0.##",Inv)+" µs" :
        ns<1_000_000_000 ? (ns/1e6).ToString("0.###",Inv)+" ms" :
        (ns/1e9).ToString("0.###",Inv)+" s";

    private void ShowDetails()
    {
        Previous.IsEnabled=choice>0;
        Next.IsEnabled=choice>=0 && choice<count-1;
        if (choice<0)
        {
            Record.Text="Tick details";
            Cost.Text=Result.Text=TickMode.Text="";
            DetailTitle.Text="Activity";
            foreach (var item in details) { item.Text="—"; item.ToolTip=null; }
            for (int i=0;i<phases.Length;i++) Phase(i,0,0,false);
            return;
        }

        ref readonly var tick=ref history[choice];
        ref readonly var cb=ref tick.Callbacks;
        Record.Text="Tick "+Number(tick.Tick);
        Cost.Text=Elapsed(tick.TotalNs);
        Cost.Foreground=tick.OverBudget ? Warning : accent;
        Result.Text=tick.FailedStage==TickStage.Complete ?
            (tick.OverBudget ? "Over budget" : "Within budget") : "Failed in "+tick.FailedStage;
        Result.Foreground=tick.FailedStage!=TickStage.Complete ? Fault : tick.OverBudget ? Warning : quiet;
        DetailTitle.Text="Capture #"+tick.Sequence.ToString(Inv)+"    ·    Play "+tick.Generation.ToString(Inv);
        TickMode.Text=tick.Mode.ToString();

        bool measured=cb.Measured;
        ulong nested=cb.FixedNs+cb.PhysicsNs+cb.AfterNs;
        Phase(0,tick.PrepareNs,tick.TotalNs);
        Phase(1,cb.FixedNs,tick.TotalNs,measured);
        Phase(2,cb.PhysicsNs,tick.TotalNs,cb.Simulated || cb.PhysicsNs!=0);
        Phase(3,cb.AfterNs,tick.TotalNs,cb.Simulated);
        Phase(4,tick.DispatchNs>nested ? tick.DispatchNs-nested : 0,tick.TotalNs);
        Phase(5,tick.CommitNs,tick.TotalNs,tick.FailedStage is not (TickStage.Prepare or TickStage.Dispatch));
        Phase(6,tick.CheckpointNs,tick.TotalNs,tick.CheckpointNs!=0 || tick.FailedStage==TickStage.Checkpoint);

        void Show(TextBlock field,string value,string? tip=null)
        {
            field.Text=value;
            field.ToolTip=tip ?? value;
        }
        Show(WorkDetail,Number(tick.Bindings)+" bindings  ·  "+Number(tick.Rows)+" rows  ·  "+Number(tick.Changes)+" edits",
            tick.Sparse ? "Only changed body rows were refreshed" : "Full script row refresh");
        Show(SolverDetail,cb.Simulated ?
            Number(cb.Bodies)+" bodies  ·  "+Number(cb.Active)+" active  ·  "+Number(cb.Suspended)+" parked" :
            cb.PhysicsNs!=0 ? "Step did not complete" : "—",
            cb.Simulated ? "Peak solver scratch usage   "+Bytes(cb.ScratchPeak) : null);
        Show(CommandsDetail,cb.Simulated ?
            Number(cb.Commands)+" commands  ·  "+Number(cb.ContactEvents)+" events  ·  "+Number(cb.MembershipChanges)+" transfers" :
            "—",cb.Simulated ? "Transfers count bodies removed from or added to the simulation" : null);
        Show(HeapDetail,measured ? Number(cb.ManagedBytes)+" bytes" : "—",
            "Managed counter change during dispatch. A background GC can retire unused space. Check an allocation trace to confirm.");

        string Script(ulong id,ulong script,LogPhase stage,string amount)=>
            amount+"   ·   "+stage+"   ·   #"+id.ToString(Inv)+" / "+script.ToString(Inv);
        string Info(ulong id,ulong script,LogPhase stage,string amount)=>
            "Object "+id.ToString(Inv)+"   ·   Script "+script.ToString(Inv)+"   ·   "+stage+"   ·   "+amount;
        string none=tick.Mode!=ProfileMode.Scripts ? "Requires Scripts mode" : "—";
        if (cb.SlowPhase==LogPhase.None) Show(SlowDetail,none);
        else Show(SlowDetail,Script(cb.SlowObject,cb.SlowScript,cb.SlowPhase,Elapsed(cb.SlowNs)),
            Info(cb.SlowObject,cb.SlowScript,cb.SlowPhase,Number(cb.SlowNs)+" ns"));
        if (cb.HeapPhase==LogPhase.None) Show(LargeDetail,none);
        else Show(LargeDetail,Script(cb.HeapObject,cb.HeapScript,cb.HeapPhase,Bytes(cb.HeapBytes)),
            Info(cb.HeapObject,cb.HeapScript,cb.HeapPhase,Number(cb.HeapBytes)+" bytes"));
    }

    private void Phase(int i,ulong duration,ulong total,bool present=true)
    {
        var (bar,field)=phases[i];
        double share=present && total!=0 ? Math.Min(1,duration/(double)total) : 0;
        if (bar.RenderTransform.IsFrozen) bar.RenderTransform=new ScaleTransform();
        ((ScaleTransform)bar.RenderTransform).ScaleX=share;
        field.Text=present ? Elapsed(duration) : "—";
        field.ToolTip=present ? Number(duration)+" ns   ·   "+share.ToString("P2",Inv) : null;
    }
}
