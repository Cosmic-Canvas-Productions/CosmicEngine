using Cosmic.Tools;

namespace Cosmic.Studio;
internal sealed class DebuggerPane : IDisposable
{
    private readonly StudioWindow host;
    private readonly Session s;
    private readonly StudioPlay debug;
    private readonly TextBlock clock=Label("",14,Fore,true),counts=Info(),recording=Info(),slot=Info(),
        build=Info(),changes=Info(),diagnostics=Info(),codes=Info(),timings=Info();
    private readonly Button record,replay,save,load,inspect,write,restore,collect,apply,discard,restart,compile;
    private readonly CheckBox automatic=new(){Content="Build on script save during Play",MinHeight=22,FontSize=12};
    internal readonly TextBox Slot=Entry("0","Checkpoint slot number");
    internal readonly ComboBox Kind=new(){ItemsSource=new[]{"Local position","Full local transform","Tuned numbers"},
        SelectedIndex=0,FontSize=13,MinWidth=150,MinHeight=26};
    private readonly DispatcherTimer timer=new(){Interval=TimeSpan.FromMilliseconds(300)};
    private readonly Queue<string> messages=[];
    private string? cursor;
    private string? ticket,review;
    private CheckpointStore? store;
    private CheckpointInfo? SlotInfo {get;set;}
    internal sealed record SlotSummary(string Slot,string Version,string? Tick,int Records,int Bytes,bool Recovered);
    internal SlotSummary? Checkpoint=>SlotInfo is {} item ?
        new(item.Slot,item.Version,item.Tick,item.Records,item.Bytes,item.Recovered) : null;
    internal readonly Control Root;
    internal bool Busy {get;private set;}
    private static TextBlock Info()
    {
        var label=Label("",12.5,Muted);
        label.TextTrimming=TextTrimming.None;
        label.TextWrapping=TextWrapping.Wrap;
        return label;
    }
    private static WrapPanel Bar(params Control[] items)
    {
        var bar=new WrapPanel();
        foreach (var item in items) {item.Margin=new(0,0,6,5);bar.Children.Add(item);}
        return bar;
    }
    private static Border Card(string title,params Control[] controls)
    {
        var section=Column(Label(title,13.5,Fore,true));
        section.Spacing=8;
        section.Children.AddRange(controls);
        return Surface(section,Strip,11,6);
    }
    internal DebuggerPane(StudioWindow host)
    {
        this.host=host;
        s=host.Session;
        debug=s.Debugger;
        Button Make(string title,Action command)=>ActionButton(title,()=>s.Try(command));
        Button Async(string title,Func<Task> command)=>ActionButton(title,()=>_=s.TryAsync(command));
        Slot.Width=70;
        Slot.TextChanged+=(_,_)=>
        {
            if (SlotInfo?.Slot!=Slot.Text) {SlotInfo=null;store=null;Refresh();}
        };
        record=Make("Record Play",()=>
        {
            if (debug.Recording) debug.Finish();
            else {debug.Begin();Game();}
        });
        replay=Make("Replay",()=>{debug.Begin(true);Game();});
        save=Async("Save…",async ()=>
        {
            if (await Pick(host,"New input recording","*.replay",true,"Session.replay") is {} path)
            {
                await debug.Save(path);
                s.Report("Saved "+path);
            }
        });
        load=Async("Open…",async ()=>
        {
            if (await Pick(host,"Input recording","*.replay") is {} path) await debug.Load(path);
        });
        inspect=Async("Inspect",Inspect);
        write=Async("Save slot",async ()=>
        {
            var snapshot=SlotInfo;
            if (snapshot==null) return;
            var expected=s.Tools.Status().Revision;
            if (snapshot.Tick!=null && await Ask(host,"Replace checkpoint",
                $"Write to slot {snapshot.Slot}? The previous intact save at tick {snapshot.Tick} will be retained.",
                "Cancel","Save")!=2) return;
            if (snapshot!=SlotInfo) throw new InvalidOperationException("Checkpoint selection changed.");
            await Write(expected);
        });
        restore=Async("Restore",()=>Restore(s.Tools.Status().Revision));
        collect=Make("Capture",()=>
        {
            var batch=debug.Collect(s.Tools.Status().Revision,s.Selection.ToArray(),(CopyKind)Kind.SelectedIndex);
            s.Report($"Review {batch.Items.Length} captured objects after Stop.");
            Refresh();
        });
        apply=Make("Apply to scene",()=>debug.Apply(ticket!));
        discard=Make("Discard",()=>{debug.Discard(ticket!);Refresh();});
        restart=Async("Restart Play",async ()=>{await debug.Restart();Game();});
        compile=Async("Build C#",s.Compile);
        automatic.Click+=(_,_)=>{if (s.Watch!=null) s.Watch.Enabled=automatic.IsChecked==true;};
        var a=Column(Card("Input recording",recording,Bar(record,replay,load,save)),
            Card("Local checkpoint",slot,Bar(Label("Slot",12,Muted),Slot,inspect,write,restore)),
            Card("Selected changes",Bar(Kind,collect),changes,Bar(discard,apply)));
        var b=Column(Card("Gameplay code",build,codes,automatic,Bar(compile,restart)),
            Card("Fixed updates",timings),Card("Script diagnostics",diagnostics));
        a.Spacing=b.Spacing=9;
        var grid=Across("*,*",a,b);
        var heading=Column(clock,counts);
        heading.Margin=new(0,0,0,12);
        var body=Down("Auto,*",heading,Scroll(grid));
        bool? compact=null;
        grid.SizeChanged+=(_,e)=>
        {
            bool single=e.NewSize.Width<595;
            if (compact==single) return;
            compact=single;
            grid.ColumnDefinitions=new(single ? "*" : "*,*");
            grid.RowDefinitions=new(single ? "Auto,Auto" : "Auto");
            Grid.SetColumn(b,single ? 0 : 1);
            Grid.SetRow(b,single ? 1 : 0);
            b.Margin=single ? new(0,10,0,0) : new(10,0,0,0);
        };
        Root=Surface(body,PanelBg,12);
        Root.AttachedToVisualTree+=(_,_)=>{Shown();timer.Start();};
        Root.DetachedFromVisualTree+=(_,_)=>timer.Stop();
        timer.Tick+=(_,_)=>Shown();
        s.Changed+=Shown;
        s.SceneReplaced+=Reset;
    }
    private void Game()
    {
        host.Dock.Show("game");
        host.Game.Area.Focus();
    }
    private void Reset() {cursor=null;messages.Clear();}
    private void Shown()
    {
        if (Root.IsEffectivelyVisible && TopLevel.GetTopLevel(Root)!=null && !s.Closed) s.Try(Refresh);
    }
    private async Task Use(Func<Task> action)
    {
        if (Busy || s.Game==null || s.Extensions?.Safe==true)
            throw new InvalidOperationException("Checkpoints require an idle trusted project.");
        Busy=true;
        try {Refresh(); await action();}
        finally {Busy=false;if (!s.Closed) Refresh();}
    }
    internal Task Inspect()=>Use(async ()=>
    {
        var number=CheckpointStore.Parse(Slot.Text ?? "");
        var target=s.Game!.Checkpoints(number,true);
        var status=await s.Tools.InspectSlot(target,s.Token);
        if (Slot.Text!=status.Slot) throw new InvalidOperationException("Checkpoint selection changed.");
        store=target;
        SlotInfo=status;
    });
    private CheckpointInfo Reviewed()=>SlotInfo is {} info && info.Slot==Slot.Text && store!=null ?
        info : throw new InvalidOperationException("Inspect this checkpoint first.");
    internal Task Write(string revision)=>Use(async ()=>
    {
        var current=Reviewed();
        var result=await s.Tools.SaveToSlot(store,revision,current.Version,s.Token);
        SlotInfo=result.Checkpoint;
        s.Report($"Saved slot {current.Slot} at tick {SlotInfo.Tick}."+
            (result.SyncPending ? " Sync pending." : "")+(result.CleanupPending ? " Cleanup pending." : ""));
    });
    internal Task Restore(string revision)=>Use(async ()=>
    {
        var current=Reviewed();
        var result=await s.Tools.RestoreFromSlot(store,revision,current.Version,s.Token);
        SlotInfo=result.Checkpoint;
        s.Refresh();
        s.Report($"Restored slot {current.Slot} at tick {SlotInfo.Tick}. Press F7 to resume.");
    });
    private void Refresh()
    {
        var state=s.Project.State;
        bool playing=state.Playing,paused=playing && !s.Player.Stream.Running;
        bool editable=s.Game!=null && s.Ready && s.Extensions?.Safe!=true;
        bool ready=s.Ready && !s.Compiling && !s.Writing && s.Activation.IsCompleted && !host.Packages.Busy;
        var current=debug.Capture;
        clock.Text=(playing ? paused ? "Paused" : "Running" : "Edit scene")+"    /    "+s.SceneTitle;
        counts.Text=playing ? $"Game {state.GameTick:N0}    ·    Run {state.RunTick:N0}    ·    Level {state.LevelId ?? 0}    ·    {s.Player.Stream.Dropped:N0} missed ticks" :
            "120 Hz     ·     Play  F5     ·     Step  F6     ·     Pause or resume  F7";
        recording.Text=debug.Recording ? $"{debug.RecordedTicks:N0} / 65,536 ticks   ·   Finish pauses Play" :
            debug.RecordingError ?? debug.ReplayResult ?? (debug.Trace is {} trace ?
                $"{trace.Ticks:N0} ticks   ·   {trace.Ticks/120.0:F2} s   ·   {trace.ExpectedWorld:x16}" :
                "Record from a fresh start. Input includes stepped ticks. Replay checks the final world.");
        record.Content=debug.Recording ? "Finish" : "Record Play";
        record.IsEnabled=debug.Recording || !playing && ready;
        replay.IsEnabled=!playing && ready && debug.Trace!=null;
        save.IsEnabled=!debug.Recording && debug.Trace!=null;
        load.IsEnabled=!playing && ready;
        var item=SlotInfo;
        slot.Text=!editable ? "Open a trusted project to use checkpoints." : item==null ?
            "Inspect a slot before saving or restoring. Only participating scripts save state." :
            item.Tick==null ? $"Slot {item.Slot} is empty." :
            $"Level {item.LevelId ?? "0"}   ·   Tick {item.Tick}   ·   {item.Records} records   ·   {item.Bytes:N0} B"+
            (item.Recovered ? "   ·   Recovered earlier save" : "");
        Slot.IsEnabled=inspect.IsEnabled=!Busy && editable;
        write.IsEnabled=inspect.IsEnabled && paused && !debug.Frozen && item!=null;
        restore.IsEnabled=inspect.IsEnabled && !playing && ready && item?.Tick!=null;
        Kind.IsEnabled=collect.IsEnabled=paused && s.Selection.Count is >0 and <=1024;
        if (ticket!=current?.Ticket)
        {
            ticket=current?.Ticket;
            review=current==null ? null : Describe(current);
        }
        changes.Text=current==null ? "Pause and select objects. Capture values to review after Stop." :
            review+(playing ? "\nStop to review and apply." : "");
        apply.IsVisible=discard.IsVisible=current!=null;
        apply.IsEnabled=current?.Edit!=null && !playing && ready;
        string Version(string? code)=>code==null ? "—" : code[..12];
        build.Text=$"Active    {Version(s.ActiveCode)}\nPending    {(s.Compiling ? "Building…" : Version(s.QueuedCode))}";
        codes.Text=s.CompileIssue ?? (s.QueuedCode!=null ? "Queued for validation on Stop." :
            s.Game==null ? "Loose scene" : "Gameplay stays on the active version until Stop.");
        codes.Foreground=s.CompileIssue!=null ? ErrorBrush : Muted;
        codes.Hint(s.CompilerOutput ?? "");
        automatic.IsVisible=s.Watch!=null;
        automatic.IsChecked=s.Watch?.Enabled==true;
        compile.IsEnabled=editable && ready;
        restart.IsEnabled=playing && ready && s.CompileIssue==null;
        var t=s.Tools.TimingSummary(240);
        timings.Text=t.Count==0 ? "No recorded timing samples." :
            $"{t.Count} ticks   ·   {t.Capture.Mode}   ·   {t.OverBudget} over budget\nMedian {t.MedianNs/1000f:F1} µs   ·   p99 {t.P99Ns/1000f:F1} µs\nManaged allocations   {t.ManagedBytes:N0} B";
        var log=s.Tools.Logs(cursor,32);
        cursor=log.Next;
        foreach (var entry in log.Records)
        {
            messages.Enqueue($"[{entry.Tick}]   #{entry.ObjectId}   {entry.Phase}   {entry.Message}");
            if (messages.Count>8) messages.Dequeue();
        }
        diagnostics.Text=messages.Count==0 ? "No script messages." : string.Join("\n",messages.Reverse());
    }
    private static string Describe(PlayCapture item)
    {
        var rows=item.Kind==CopyKind.Tuning ? item.Values.Select(v=>$"#{v.Key.Object}   {v.Schema.Name}   {v.Override:G6}") :
            item.Items.Select(x=>$"{x.Name}   #{x.Id}   {x.Local.Translation:G4}");
        return $"{item.Kind}   ·   Tick {item.Tick}   ·   {item.Items.Length} "+(item.Items.Length==1 ? "object" : "objects")+
            "\n"+string.Join("\n",rows);
    }
    public void Dispose()
    {
        timer.Stop();
        s.Changed-=Shown;
        s.SceneReplaced-=Reset;
    }
}
