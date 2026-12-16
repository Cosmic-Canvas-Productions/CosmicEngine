using Cosmic.Tools;
using System.Globalization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;

namespace Cosmic.Studio;

// The visual owns its buffer and publishes at the inspector refresh rate.
// No drawing, text formatting or clipboard work runs on the tick thread.
internal sealed class StereoScope : FrameworkElement
{
    private static Pen Line(byte r,byte g,byte b,double width)
    {
        var pen=new Pen(new SolidColorBrush(Color.FromRgb(r,g,b)),width);
        pen.Freeze();
        return pen;
    }

    private static readonly Pen GridLine=Line(45,53,64,1);
    private static readonly Pen Left=Line(119,228,200,1.3);
    private static readonly Pen Right=Line(144,184,255,1.3);
    private readonly float[] samples=new float[SoundCatalog.SamplesPerTick];
    internal void Update(ReadOnlySpan<float> block)
    {
        block.CopyTo(samples);
        InvalidateVisual();
    }

    protected override void OnRender(DrawingContext dc)
    {
        double width=ActualWidth, height=ActualHeight;
        if (width<2 || height<2) return;
        for (int i=0;i<=8;++i)
        {
            double x=Math.Round(width*i/8)+.5;
            dc.DrawLine(GridLine,new Point(x,0),new Point(x,height));
        }
        for (int channel=0;channel<2;++channel)
        {
            double y=height*(.25+.5*channel);
            dc.DrawLine(GridLine,new Point(0,y),new Point(width,y));
            var geometry=new StreamGeometry();
            using (var trace=geometry.Open())
            {
                double scale=width/(SoundCatalog.FramesPerTick-1);
                trace.BeginFigure(new Point(0,y-height*.23*samples[channel]),false,false);
                for (int i=1;i<SoundCatalog.FramesPerTick;++i)
                    trace.LineTo(new Point(scale*i,y-height*.23*samples[2*i+channel]),true,false);
            }
            geometry.Freeze();
            dc.DrawGeometry(null,channel==0 ? Left : Right,geometry);
        }
    }
}

internal partial class SoundMonitor : UserControl
{
    private readonly Project project;
    private readonly PlayStream play;
    private readonly SceneTools tools;
    private readonly SoundCatalog catalog;
    private readonly float[] samples=new float[SoundCatalog.SamplesPerTick];
    private SoundReport? meter;
    private SoundDelivery? delivery;
    private SceneState? last;
    private string? issue;
    private SoundDevice? format;
    private bool enabled;
    private bool pending;
    internal SoundReport? Report=>meter;

    internal SoundMonitor(Project project,SceneTools tools,PlayStream play)
    {
        InitializeComponent();
        this.project=project;
        this.tools=tools;
        this.play=play;
        catalog=project.Sounds ?? throw new InvalidOperationException("The selected game has no audio");
        Summary.Text=$"48 kHz stereo    ·    {catalog.DecodedBytes/1048576d:N2} MiB decoded    ·    {catalog.Voices:N0} voice limit";
        Bank.Text=catalog.Clips.Count==1 ? "1 sound" : $"{catalog.Clips.Count:N0} sounds";
        Bank.ToolTip="SHA-256   "+catalog.FileHash;
        Clips.ItemsSource=catalog.Clips;
        Clips.SelectionChanged+=(_,_)=>SelectSound();
        Clips.SelectedIndex=0;
        Example.GotKeyboardFocus+=(_,_)=>Example.SelectAll();
        Listen.IsEnabled=play.AllowOutput;
        Listen.Click+=(_,_)=>
        {
            lock (tools.Commands)
            {
                play.EnableOutput(Listen.IsChecked==true);
                Collect(true);
            }
            Display();
        };
        lock (tools.Commands) Collect(true);
        Display();
    }

    private void SelectSound()
    {
        if (Clips.SelectedItem is SoundClip sound)
        {
            Example.Text=$"context.Sound.OneShot({sound.Id.ToString(CultureInfo.InvariantCulture)}UL);";
            Example.SelectAll();
        }
    }

    internal void Collect(bool force=false)
    {
        var state=project.State;
        var output=project.SoundOutput;
        var device=project.SoundOutputFormat;
        if (!force && last==state && issue==play.OutputError && enabled==play.OutputEnabled &&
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

    internal void Display()
    {
        if (!pending) return;
        pending=false;
        Trace.Update(samples);
        var mix=meter.GetValueOrDefault();
        var block=mix.Last;
        Position.Text=meter==null ? "Play to inspect the stereo output" : $"Game tick {mix.Ticks:N0}    ·    8.33 ms";
        Volume.Text=block.Peak<=0 ? "Peak    −∞ dBFS" : $"Peak    {20*Math.Log10(block.Peak):+0.0;-0.0;0.0} dBFS";
        Voices.Text=$"Voices    {block.Active:N0}   /   {catalog.Voices:N0}";
        Drops.Text=$"Stolen    {block.Stolen:N0}     Refused    {block.Refused:N0}";
        Clipping.Text=$"Clipped    {mix.Clipped:N0}";
        Clipping.Foreground=mix.Clipped==0 ? (Brush)FindResource("Soft") : Brushes.Orange;
        Device.Text=issue ?? (delivery is { } output ? $"Underruns    {output.Underruns:N0}" :
            enabled ? "Ready for play" : "Offline mix");
        Device.ToolTip=format is { } device && delivery is { } stats ?
            $"{device.Driver}   ·   {device.Rate:N0} Hz   ·   {device.Channels} channels   ·   {device.BufferFrames:N0} frames\n"+
            $"Queued {stats.Queued:N0}   ·   Skipped {stats.Skipped:N0}   ·   Rejected {stats.Rejected:N0}\n"+
            $"Missing {stats.Missing:N0}   ·   Callback failures {stats.Failures:N0}" : Device.Text;
        Listen.IsChecked=enabled;
        Listen.Content=!play.AllowOutput ? "Offline" : enabled ? "Output on" : "Output off";
        Stamp.Text=meter==null ? "" : $"Mix   {mix.Hash:x16}";
    }
}
