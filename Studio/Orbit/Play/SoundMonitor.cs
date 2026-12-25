using Cosmic.Tools;
using Avalonia.Controls.Templates;

namespace Cosmic.Studio;

// The UI takes one block under the same lock as the play clock. Drawing and
// string formatting run after releasing the clock, even during live output.
internal sealed class StereoScope : Control
{
    private static readonly Pen GridLine=new(Rule);
    private static readonly Pen[] Channels=[new(Brush("#77e4c8"),1.3),new(Brush("#90b8ff"),1.3)];
    private readonly float[] samples=new float[SoundCatalog.SamplesPerTick];
    internal void Update(ReadOnlySpan<float> block)
    {
        block.CopyTo(samples);
        InvalidateVisual();
    }

    public override void Render(DrawingContext dc)
    {
        double width=Bounds.Width,height=Bounds.Height;
        if (width<2 || height<2) return;
        for (int i=0;i<9;i++)
        {
            double x=Math.Round(width*i/8)+.5;
            dc.DrawLine(GridLine,new(x,0),new(x,height));
        }
        for (int channel=0;channel<2;channel++)
        {
            double y=height*(.25+.5*channel);
            dc.DrawLine(GridLine,new(0,y),new(width,y));
            var geometry=new StreamGeometry();
            using (var trace=geometry.Open())
            {
                double scale=width/(SoundCatalog.FramesPerTick-1);
                trace.BeginFigure(new(0,y-height*.23*samples[channel]),false);
                for (int i=1;i<SoundCatalog.FramesPerTick;i++)
                    trace.LineTo(new(scale*i,y-height*.23*samples[2*i+channel]));
                trace.EndFigure(false);
            }
            dc.DrawGeometry(null,Channels[channel],geometry);
        }
    }
}

internal sealed class SoundMonitor : Window
{
    private readonly Project project;
    private readonly PlayStream play;
    private readonly SceneTools tools;
    private SoundCatalog catalog;
    private readonly TextBlock title=Label("",15,Fore,true);
    private readonly TextBlock summary=Label("",12,Muted);
    private readonly float[] samples=new float[SoundCatalog.SamplesPerTick];
    private SoundReport? meter;
    private SoundDelivery? delivery;
    private SceneState? last;
    private string? issue;
    private SoundDevice? format;
    private bool enabled;
    private bool pending;
    internal SoundReport? Report=>meter;
    private readonly TextBlock position=Label("",13,Fore,true),volume=Label(""),voices=Label(""),
        drops=Label("",12,Muted),clipping=Label("",12),stamp=Label("",12,Muted);
    internal readonly TextBlock Device=Label("",12,Muted);
    internal readonly CheckBox Listen=new(){MinWidth=116};
    internal readonly ListBox Clips=new(){Background=Inset,BorderThickness=new(0)};
    internal readonly TextBox Example=Entry();
    internal readonly Border Body;
    private readonly StereoScope scope=new(){Height=102,ClipToBounds=true};
    private readonly DispatcherTimer timer=new(){Interval=TimeSpan.FromMilliseconds(100)};

    internal SoundMonitor(Project project,SceneTools tools,PlayStream play)
    {
        this.project=project;
        this.tools=tools;
        this.play=play;
        catalog=project.Sounds ?? throw new InvalidOperationException("The selected game has no audio");
        Title="Audio monitor";
        Width=760;
        Height=480;
        MinWidth=560;
        MinHeight=390;
        Background=PanelBg;
        Foreground=Fore;
        ShowInTaskbar=false;
        WindowStartupLocation=WindowStartupLocation.CenterOwner;
        ShowBank();
        Clips.ItemTemplate=new FuncDataTemplate<SoundClip>((clip,_)=>Across("*,110,165",
            Label(clip.Name,13,Fore,true),Label($"{clip.Seconds:F2} s   /   {clip.Channels} ch",12,Muted),
            Label("#"+clip.Id,12,Muted)));
        Clips.ItemsSource=catalog.Clips;
        Clips.SelectionChanged+=(_,_) =>
        {
            if (Clips.SelectedItem is SoundClip sound) Example.Text=$"context.Sound.OneShot({sound.Id}UL);";
        };
        Clips.SelectedIndex=0;
        Example.IsReadOnly=true;
        Example.GotFocus+=(_,_)=>Example.SelectAll();
        Listen.IsEnabled=play.AllowOutput;
        Listen.Click+=(_,_)=>{play.EnableOutput(Listen.IsChecked==true);RefreshMeter();};
        var levels=Column(Across("*,Auto",position,stamp),Surface(scope,Inset,5,3),
            Across("*,*",volume,voices),Across("*,*",drops,clipping),Across("Auto,*",Listen,Device));
        levels.Margin=new(0,0,0,10);
        var header=Across("Auto,*",title,summary);
        summary.HorizontalAlignment=HorizontalAlignment.Right;
        header.Margin=new(0,0,0,8);
        Example.Margin=new(0,6,0,0);
        Content=Body=Surface(Down("Auto,Auto,*,Auto",levels,header,Clips,Example),PanelBg,14);
        timer.Tick+=(_,_)=>RefreshMeter();
        Opened+=(_,_)=>timer.Start();
        Closed+=(_,_)=>timer.Stop();
        RefreshMeter();
    }

    private void ShowBank()
    {
        title.Text=$"Sound bank   ·   {catalog.Clips.Count:N0} clips";
        title.Hint("SHA-256   "+catalog.FileHash);
        summary.Text=$"{catalog.ResidentBytes/1048576d:N2} MiB resident  ·  {catalog.MappedBytes/1048576d:N2} MiB mapped  ·  {catalog.Voices:N0} voices";
    }

    internal void RefreshMeter()
    {
        lock (tools.Commands) Collect();
        if (project.Sounds is { } updated && !ReferenceEquals(catalog,updated))
        {
            ulong prior=Clips.SelectedItem is SoundClip clip ? clip.Id : 0;
            catalog=updated;
            ShowBank();
            Clips.ItemsSource=updated.Clips;
            Clips.SelectedItem=updated.TryFind(prior,out var selected) ? selected : updated.Clips[0];
        }
        Display();
    }

    private void Collect()
    {
        var state=project.State;
        var output=project.SoundOutput;
        var device=project.SoundOutputFormat;
        if (last==state && issue==play.OutputError && enabled==play.OutputEnabled &&
            delivery==output && format==device) return;
        last=state;
        issue=play.OutputError;
        enabled=play.OutputEnabled;
        format=device;
        delivery=output;
        meter=state.Playing ? project.ReadSound(state.Revision) : null;
        if (meter is { HasSamples:true }) project.ReadSoundSamples(state.Revision,samples);
        else Array.Clear(samples);
        pending=true;
    }

    private void Display()
    {
        if (!pending) return;
        pending=false;
        scope.Update(samples);
        var mix=meter.GetValueOrDefault();
        var block=mix.Last;
        position.Text=meter==null ? "Play to inspect the stereo output" : $"Game tick {mix.Ticks:N0}    ·    8.33 ms";
        volume.Text=block.Peak<=0 ? "Peak    −∞ dBFS" : $"Peak    {20*Math.Log10(block.Peak):+0.0;-0.0;0.0} dBFS";
        voices.Text=$"Voices    {block.Active:N0}   /   {catalog.Voices:N0}";
        drops.Text=$"Stolen    {block.Stolen:N0}     Refused    {block.Refused:N0}";
        clipping.Text=$"Clipped    {mix.Clipped:N0}";
        clipping.Foreground=mix.Clipped==0 ? Muted : Warn;
        Device.Text=issue ?? (delivery is { } output ? $"Underruns    {output.Underruns:N0}" :
            enabled ? "Ready for play" : "Offline mix");
        ToolTip.SetTip(Device,format is { } device && delivery is { } stats ?
            $"{device.Driver}   ·   {device.Rate:N0} Hz   ·   {device.Channels} channels   ·   {device.BufferFrames:N0} frames\n"+
            $"Queued {stats.Queued:N0}   ·   Skipped {stats.Skipped:N0}   ·   Rejected {stats.Rejected:N0}\n"+
            $"Missing {stats.Missing:N0}   ·   Callback failures {stats.Failures:N0}" : Device.Text);
        Listen.IsChecked=enabled;
        Listen.Content=!play.AllowOutput ? "Offline" : enabled ? "Output on" : "Output off";
        stamp.Text=meter==null ? "" : $"Mix   {mix.Hash:x16}";
    }
}
