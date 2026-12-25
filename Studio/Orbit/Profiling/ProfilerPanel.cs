using Avalonia.VisualTree;

namespace Cosmic.Studio;

internal sealed class ProfilerPanel : IDisposable
{
    private readonly StudioWindow host;
    internal readonly StudioCapture Capture;
    internal readonly Control Root;
    internal readonly Button Record;
    internal readonly ComboBox Mode,View;
    private readonly Button save;
    private readonly FrameGraph chart=new();
    private readonly PassChart passes=new();
    private readonly TextBlock duration=Label("Ready",12,Muted),frame=Label("",12,Muted),ticks=Label("",12,Muted),
        memory=Label("",12,Muted),script=Label("",12,Muted),range=Label("",12,Muted);
    private readonly TextBlock guide=Label("",11,Dim);
    private readonly DispatcherTimer timer=new(){Interval=TimeSpan.FromMilliseconds(250)};
    private readonly List<TextBlock[]> rows=[];
    private bool closed;
    internal ProfilerPanel(StudioWindow host)
    {
        this.host=host;
        Capture=new(host);
        Record=ActionButton("Record",()=>host.Session.Try(Toggle),"Measure primary views and fixed ticks. A new capture replaces the last one.");
        Mode=Chooser(["Phases","Scripts"],"Scripts also times individual callbacks and records allocation leaders.");
        View=Chooser(["Game","Scene"],"Choose a primary view to inspect.");
        save=ActionButton("Save JSON…",()=>_=host.Session.TryAsync(Save),"Save frames and fixed ticks to a new file.");
        save.IsEnabled=false;
        var toolbar=new WrapPanel();
        foreach (Control c in new Control[]{Record,Mode,View,save,duration}) { c.Margin=new(0,0,6,4);toolbar.Children.Add(c); }

        var table=Column(Across("*,64,64,64",Label("ms",12,Dim),Cell("Median"),Cell("p99"),Cell("Worst")));
        foreach (string name in new[]{"Delivery","Worker","Transfer","GPU","UI prepare","UI GPU","Fixed tick",
            "Input → draw","Input → render"})
        {
            var cells=new[]{Cell("—"),Cell("—"),Cell("—")};
            rows.Add(cells);
            var brush=rows.Count switch {1=>FrameGraph.Pace,2=>FrameGraph.Work,4=>FrameGraph.Gpu,_=>Fore};
            var title=Label(name,12,brush);
            if (rows.Count==8) title.Hint("Studio input received through the first recorded UI draw containing that tick.");
            if (rows.Count==9) title.Hint("Studio input through compositor batch completion. Physical scan-out can occur later.");
            table.Children.Add(Across("*,64,64,64",title,cells[0],cells[1],cells[2]));
        }
        chart.MinHeight=118;
        chart.Describe=Describe;
        var timeline=Down("Auto,*,Auto",Across("*,Auto",range,guide),chart,frame);
        var metrics=Surface(table,Strip,8,4);
        var body=new Grid();
        body.Children.Add(timeline);
        body.Children.Add(metrics);
        bool? wide=null;
        void Resize(double width)
        {
            bool split=width>610;
            if (wide==split) return;
            wide=split;
            body.ColumnDefinitions=new(split ? "*,316" : "*");
            body.RowDefinitions=new(split ? "*" : "*,Auto");
            Grid.SetRow(metrics,split ? 0 : 1);
            Grid.SetColumn(metrics,split ? 1 : 0);
            timeline.Margin=split ? new(0,0,10,0) : new(0,0,0,6);
        }
        Resize(900);
        body.SizeChanged+=(_,e)=>Resize(e.NewSize.Width);
        foreach (var c in new[]{frame,ticks,script,memory}) c.TextWrapping=TextWrapping.Wrap;
        var stats=Column(passes.Root,ticks,script,memory);
        stats.Margin=new(0,5,0,0);
        Root=Surface(Scroll(Down("Auto,*,Auto",toolbar,body,stats)),PanelBg,8);
        View.SelectionChanged+=(_,_)=>host.Session.Try(Update);
        timer.Tick+=(_,_)=>{if (!closed && Root.IsEffectivelyVisible && Root.IsAttachedToVisualTree()) host.Session.Try(Update);};
        range.Text="Play to measure delivery intervals";
        frame.Text="Record the primary views and up to 2,048 fixed ticks.";
        ticks.Text="Each view keeps its latest 2,048 frames. GPU timings require a queue with timestamp support.";
        memory.IsVisible=script.IsVisible=false;
    }
    private static ComboBox Chooser(string[] names,string hint)=>new ComboBox
    {
        ItemsSource=names,SelectedIndex=0,MinHeight=26,FontSize=13,Padding=new(6,3),MinWidth=106,
        VerticalAlignment=VerticalAlignment.Center
    }.Hint(hint);
    private static TextBlock Cell(string title)
    {
        var label=Label(title,12,Muted);
        label.TextAlignment=TextAlignment.Right;
        return label;
    }
    private async Task Save()
    {
        var parent=TopLevel.GetTopLevel(Root) as Window ?? host;
        if (await Pick(parent,"Save performance capture","*.json",true,"Profile-"+DateTime.Now.ToString("yyyyMMdd-HHmmss")+".json") is {} file)
            await Capture.Save(file,default);
    }
    internal void Toggle()
    {
        try
        {
            if (Capture.Recording) Capture.Stop();
            else Capture.Begin(Mode.SelectedIndex==1 ? "scripts" : "phases");
        }
        finally
        {
            Mode.IsEnabled=!Capture.Recording;
            save.IsEnabled=Capture.Saved!=null;
            Record.Content=Capture.Recording ? "Stop" : "Record";
            Record.Foreground=Capture.Recording ? ErrorBrush : Fore;
            if (Capture.Recording) timer.Start(); else timer.Stop();
        }
        Update();
    }
    private void Describe(RenderSample? sample)
    {
        passes.Set(sample?.Renderer ?? default);
        if (sample is not {} f) { frame.Text="No frames yet. Make this view visible to capture its output.";return; }
        var p=f.Renderer;
        var d=f.Delivery;
        var c=d.Cadence;
        string output=c.DisplayHz is {} rate ? $"{rate} Hz" : c.Automatic ? "60 Hz fallback" : "mode unavailable";
        string bitmap=c.ReusedBitmap ? "Reused bitmap" : $"Bitmap copy {f.TransferMs:F2} ms";
        string drawn=d.Ui.Drawn switch {true=>$"UI draw {d.Ui.BitmapToDrawMs:F2} ms",false=>"Replaced before draw",_=>"Draw unconfirmed"};
        string ui=f.UI.Instances==0 ? "" : $"   UI {f.UI.Instances} quads   UI cache {f.UI.CachedBytes/1024.0:N0} KiB";
        frame.Text=$"#{f.Sequence}   {p.Resolution(f.Width,f.Height)}   {p.Lighting}   Tick {f.Tick}   Worker {f.DrawMs:F2} ms   GPU {p.GpuTime}   " +
            $"Fence {p.FenceMs:F2} ms{ui}\n" +
            $"Queue {d.QueueMs:F2} ms   Publish {d.PublishMs:F2} ms   UI dispatch {d.DispatchMs:F2} ms   " +
            $"{bitmap}   {drawn}\nOutput {output}   Target {d.Limit} fps   Play {c.SamplesPerSecond} states/s   " +
            $"Latest tick {d.ArrivalTick}   Clock drops {c.DroppedTicks}";
        if (d.Ui.InputTick is {} tick)
            frame.Text+=$"\nInput tick {tick}   Wait {d.Ui.InputWaitMs:F2} ms   Draw {d.Ui.InputToDrawMs:F2} ms   " +
                (d.Ui.InputToCompositionMs is {} elapsed ? $"Compositor {elapsed:F2} ms" : "Compositor unconfirmed");
    }
    private void Fill(int row,Distribution d)
    {
        var values=rows[row];
        for (int i=0;i<3;i++)
        {
            double ms=i switch {0=>d.MedianMs,1=>d.P99Ms,_=>d.WorstMs};
            values[i].Text=d.Count==0 ? "—" : ms.ToString(ms<1 ? "F3" : "F2");
            values[i].Foreground=row<7 && ms>(row==6 ? 1000d/DisplayCadence.TickRate : chart.Budget) ? Warn : Muted;
        }
    }
    private void Update()
    {
        if (closed || Capture.Id=="") return;
        var summary=Capture.Read();
        bool game=View.SelectedIndex!=1;
        var data=game ? summary.Game : summary.Scene;
        var fixedTicks=summary.FixedTicks;
        var points=Capture.Recent(game,360);
        chart.Set(points);
        guide.Text=$"{chart.Budget:F2} ms guide";
        Fill(0,data.Interval);Fill(1,data.Worker);Fill(2,data.Transfer);Fill(3,data.Gpu);
        Fill(4,data.UiCpu);Fill(5,data.UiGpu);
        Fill(6,new(fixedTicks.Count,fixedTicks.MedianNs/1e6,fixedTicks.P99Ns/1e6,(fixedTicks.Worst?.TotalNs ?? 0)/1e6));
        Fill(7,data.InputToDraw);
        Fill(8,data.InputToComposition);
        duration.Text=$"{summary.DurationMs/1000:F1} s    {data.Samples:N0} frames    {fixedTicks.Count:N0} ticks";
        range.Text=$"Last {points.Length} frames    0–{chart.Scale:F0} ms";
        ticks.Text=$"120 Hz    {fixedTicks.OverBudget} over budget    {fixedTicks.Failed} failed    {fixedTicks.ManagedBytes/1024d:N1} KiB dispatch    " +
            $"{summary.TicksMissed} ticks and {data.Dropped} frames evicted\n" +
            $"View    {data.LimitedTicks} ticks omitted by target    {data.MissedSamples} missed samples    " +
            $"{data.Replaced} replaced before draw    {data.InputToComposition.Count} input batches rendered";
        if (summary.Recording && fixedTicks.Capture.Mode!=summary.Mode) ticks.Text+="    Profiling changed by another client";
        script.IsVisible=fixedTicks.Worst?.Managed?.Slowest!=null;
        if (fixedTicks.Worst is {Managed.Slowest:{} hot} worst)
            script.Text=$"Worst tick {worst.Tick}    Object {hot.Id}    Script {hot.Script}    {hot.Phase} {hot.Nanoseconds/1e6:F3} ms";
        memory.IsVisible=true;
        memory.Text=$"Working set {summary.WorkingSet/1048576d:N1} MiB    Heap {summary.ManagedHeap/1048576d:N1} MiB    Process allocations {summary.GrossAllocation/1048576d:N1} MiB";
    }
    public void Dispose()
    {
        closed=true;
        timer.Stop();
        Capture.Dispose();
    }

    private sealed class PassChart
    {
        private readonly Grid bar=new(){Height=7,Margin=new(0,0,0,3)};
        private readonly WrapPanel legend=new();
        private readonly List<TextBlock> labels=[];
        internal readonly Control Root;
        private static readonly (string Name,string Color,string Hint)[] stages=
        [
            ("Geometry","#93c5fc","Visibility, acceleration structures, geometry buffers and sun depth"),
            ("GI capture","#f9bb82","Surface lighting capture or voxelization"),
            ("Bounce","#ff899f","Diffuse transport in the surface cache or voxel field"),
            ("Gather","#c6abff","Ray gathering from the surface cache"),
            ("Shading","#73e2be","Direct lighting, material and environment evaluation"),
            ("Filter","#d8da79","Ambient occlusion, denoising, resolve and temporal upscaling"),
            ("Air","#86dfef","Sky, scattering and fog"),
            ("Lens","#dfa6d3","Exposure, bloom, lens effects, motion blur and focus"),
            ("Other","#b3b7c1","Transfers, output, picking and remaining GPU work")
        ];
        internal PassChart()
        {
            foreach (var (_,color,hint) in stages)
            {
                var brush=Brush(color);
                var block=new Border{Background=brush};
                bar.ColumnDefinitions.Add(new ColumnDefinition());
                Grid.SetColumn(block,labels.Count);
                bar.Children.Add(block);
                var label=Label("",12,brush).Hint(hint);
                label.Margin=new(0,0,16,2);
                labels.Add(label);
                legend.Children.Add(label);
            }
            Root=Column(bar,legend);
            Root.IsVisible=false;
        }
        internal void Set(ViewStatistics sample)
        {
            Root.IsVisible=sample.GpuMs>0;
            if (!Root.IsVisible) return;
            var p=sample.Passes;
            ReadOnlySpan<double> times=[p.GeometryMs,p.CaptureMs,p.BounceMs,p.GatherMs,p.ShadingMs,p.FilterMs,
                p.AtmosphereMs,p.LensMs,p.OtherMs];
            for (int i=0;i<times.Length;i++)
            {
                double ms=times[i];
                bar.ColumnDefinitions[i].Width=new GridLength(ms,GridUnitType.Star);
                labels[i].IsVisible=ms>0;
                labels[i].Text=$"{stages[i].Name}  {ms.ToString(ms<.1 ? "F3" : "F2")} ms";
            }
        }
    }

    private sealed class FrameGraph : Control
    {
        internal static readonly IBrush Pace=Brush("#93c5fc"),Work=Brush("#ffcd84"),Gpu=Brush("#73e2be");
        private static readonly Pen worker=new(Work,1.3),delivery=new(Pace,1.2),gpu=new(Gpu,1.3),
            guide=new(Rule),cross=new(Muted);
        internal double Budget {get;private set;}=1000d/60;
        private RenderSample[] values=[];
        private int current=-1;
        internal double Scale {get;private set;}=2000d/60;
        internal Action<RenderSample?>? Describe;
        internal FrameGraph()
        {
            Focusable=true;
            ClipToBounds=true;
            this.Hint("Move the pointer or press the arrow keys to inspect a frame.");
            PointerMoved+=(_,e)=>Select((int)Math.Round(e.GetPosition(this).X/Math.Max(1,Bounds.Width)*(values.Length-1)));
            PointerExited+=(_,_)=>{if (!IsFocused) Select(-1);};
            PointerPressed+=(_,_)=>Focus();
            KeyDown+=(_,e)=>
            {
                if (values.Length==0 || e.Key is not (Key.Left or Key.Right or Key.Home or Key.End)) return;
                int at=current<0 ? values.Length-1 : current;
                Select(e.Key switch {Key.Left=>Math.Max(0,at-1),Key.Right=>at+1,Key.Home=>0,_=>values.Length-1});
                e.Handled=true;
            };
        }
        private void Select(int index)
        {
            current=Math.Clamp(index,-1,values.Length-1);
            Describe?.Invoke(values.Length==0 ? null : values[current<0 ? values.Length-1 : current]);
            InvalidateVisual();
        }
        internal void Set(RenderSample[] samples)
        {
            values=samples;
            Budget=1000d/(samples.Length!=0 && samples[^1].Delivery.Cadence.SamplesPerSecond>0 ?
                samples[^1].Delivery.Cadence.SamplesPerSecond : 60);
            double max=2*Budget;
            foreach (var f in samples) max=Math.Max(max,Math.Max(f.IntervalMs,Math.Max(f.DrawMs,f.Renderer.GpuMs)));
            Scale=Budget*Math.Ceiling(max/Budget);
            Select(current);
        }
        public override void Render(DrawingContext c)
        {
            double w=Bounds.Width,h=Bounds.Height;
            if (w<1 || h<1) return;
            double X(int i)=>i*w/Math.Max(1,values.Length-1);
            double Y(double ms)=>h-2-ms/Scale*(h-4);
            c.FillRectangle(Inset,new Rect(Bounds.Size));
            c.DrawLine(guide,new(0,Y(Budget)),new(w,Y(Budget)));
            void Trace(Pen pen,Func<RenderSample,double> value,bool skipMissing=false)
            {
                if (values.Length<2) return;
                var path=new StreamGeometry();
                using (var ctx=path.Open())
                {
                    bool started=false;
                    for (int i=0;i<values.Length;i++)
                    {
                        double ms=value(values[i]);
                        if (skipMissing && ms<=0)
                        {
                            if (started) ctx.EndFigure(false);
                            started=false;
                            continue;
                        }
                        Point at=new(X(i),Y(ms));
                        if (started) ctx.LineTo(at);
                        else {ctx.BeginFigure(at,false);started=true;}
                    }
                    if (started) ctx.EndFigure(false);
                }
                c.DrawGeometry(null,pen,path);
            }
            Trace(delivery,f=>f.IntervalMs,true);Trace(worker,f=>f.DrawMs);Trace(gpu,f=>f.Renderer.GpuMs,true);
            if (current>=0) c.DrawLine(cross,new(X(current),0),new(X(current),h));
        }
    }
}
