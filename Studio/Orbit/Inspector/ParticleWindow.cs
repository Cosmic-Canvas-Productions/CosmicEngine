using System.Diagnostics;
using System.Globalization;
using System.Numerics;
using Avalonia.Automation;
using Avalonia.Threading;
using ModelContextProtocol;

namespace Cosmic.Studio;

internal sealed partial class InspectorPane
{
    private void ParticleSection()
    {
        Section("GPU particles","move",body=>
        {
            var label=Label("");
            void Bind()
            {
                if (items[0].Particles is { } state)
                    label.Text=$"{state.Playback} · {state.Emitter.Capacity:N0} peak";
            }
            Bind();
            current.Rebind.Add(Bind);
            var edit=ActionButton("Configure…",()=>_=s.TryAsync(async ()=>
            {
                if (TopLevel.GetTopLevel(body) is not Window parent) return;
                ulong id=Target;
                var expected=stamp;
                var before=s.Project.State;
                if (s.Tools.Status().Revision!=expected || before.Playing ||
                    s.Project.ReadParticles(before.Revision,id) is not { } initial)
                    throw new InvalidOperationException("Select the emitter again in Edit mode.");
                var dialog=new ParticleWindow(initial,
                    value=>s.Project.CheckParticles(before.Revision,id,value),
                    value=>s.PreviewParticles(new(before.Revision,id,value)),
                    value=>
                    {
                        if (Target!=id || stamp!=expected) throw new InvalidOperationException("Selection changed. Reopen the emitter.");
                        s.Edit((tools,_)=>tools.Change(expected,revision=>
                            s.Project.SetParticles(revision,id,value.Emitter,value.Playback,value.Age)));
                    });
                try { await dialog.ShowDialog(parent); }
                finally { s.PreviewParticles(null); }
            }));
            edit.Hint("Edit motion and appearance. Preview on the lit Scene and Game cameras.");
            Line(body,"Emitter",Across("*,Auto",label,edit));
        },"Particles");
    }
}

// The preview clock samples a draft on the graphics worker. Only Apply
// publishes a scene command, so scrubbing never fills undo history.
internal sealed class ParticleWindow : Window
{
    internal readonly ComboBox Playback=new() {ItemsSource=Enum.GetNames<ParticlePlayback>(),HorizontalAlignment=HorizontalAlignment.Stretch};
    internal readonly CheckBox Additive=new() {Content="Add light without obscuring other particles"};
    internal readonly VectorEntry Extent,Velocity,Acceleration,StartRgb,EndRgb;
    internal readonly Dictionary<string,TextBox> Numbers=[];
    internal readonly TextBlock Message=Label("",13,ErrorBrush);
    internal readonly Button Confirm;
    private readonly TextBlock capacity=Label("",13,Muted);
    private readonly TextBox cursor;
    private readonly Button toggle;
    private readonly Stopwatch clock=new();
    private readonly DispatcherTimer timer=new() {Interval=TimeSpan.FromMilliseconds(50)};
    private readonly Func<ParticleState,uint> validate;
    private readonly Action<ParticleState> preview,commit;
    private ParticleState? draft;
    private ulong start;

    internal ParticleWindow(ParticleState initial,Func<ParticleState,uint> check,Action<ParticleState> show,
                            Action<ParticleState> apply)
    {
        validate=check;
        preview=show;
        commit=apply;
        Title="GPU particles";
        Width=560;
        Height=750;
        MinHeight=460;
        MinWidth=490;
        WindowStartupLocation=WindowStartupLocation.CenterOwner;
        Background=PanelBg;
        ShowInTaskbar=false;
        var e=initial.Emitter;
        Playback.SelectedIndex=(int)initial.Playback;
        AutomationProperties.SetName(Playback,"Initial playback");
        Additive.IsChecked=e.Additive;
        Extent=new("Half size (m)",e.Extent);
        Velocity=new("Speed (m/s)",e.Velocity);
        Acceleration=new("Accel. (m/s²)",e.Acceleration);
        StartRgb=new("Start cd/m²",new(e.Color.X,e.Color.Y,e.Color.Z),"RGB");
        EndRgb=new("End cd/m²",new(e.EndColor.X,e.EndColor.Y,e.EndColor.Z),"RGB");

        static TextBlock HintText(string text)
        {
            var label=Label(text,12,Muted);
            label.TextWrapping=TextWrapping.Wrap;
            label.TextTrimming=TextTrimming.None;
            return label;
        }
        Control Number(string title,object value,string unit)
        {
            var initialText=value is float f ? EditService.Number(f) : Convert.ToString(value,CultureInfo.InvariantCulture);
            var box=Entry(initialText ?? "",title);
            AutomationProperties.SetName(box,title);
            Numbers.Add(title,box);
            var suffix=Label(unit,12,Muted);
            suffix.Margin=new(8,0,0,0);
            return Across("172,*,112",Label(title),box,suffix);
        }
        var timing=Column(Label("Emission",15,Fore,true),
            HintText("120 ticks make one second. A stream starts with one particle at tick zero plus the burst. Use a delay or a warmup."),
            Across("172,*",Label("Initial playback"),Playback),Number("Initial age",initial.Age,"ticks"),
            Number("Seed",e.Seed,"integer"),Number("Rate",e.Rate,"per second"),
            Number("Burst",e.Burst,"at start"),Number("Lifetime",e.Lifetime,"ticks"),
            Number("Duration",e.Duration,"0 = continuous"),Number("Delay",e.Delay,"ticks"),
            Number("Warmup",e.Warmup,"ticks"));
        var motion=Column(Label("Local motion",15,Fore,true),
            HintText("The entire effect follows this object. Enter half the width, height and depth for the spawn box."),
            Extent.Row,Velocity.Row,Acceleration.Row,
            Number("Velocity spread",e.Spread,"m/s"),Number("Linear drag",e.Drag,"1/s"));
        var appearance=Column(Label("Appearance",15,Fore,true),
            HintText("Linear RGB values use the camera exposure. Radius and surface fade use world units."),
            Additive,StartRgb.Row,EndRgb.Row,
            Number("Start opacity",e.Color.W,"0 to 1"),Number("End opacity",e.EndColor.W,"0 to 1"),
            Number("Start radius",e.Radius,"m"),Number("End radius",e.EndRadius,"m"),
            Number("Soft edge",e.Edge,"0 to 1"),Number("Surface fade",e.Fade,"m"),
            Number("Velocity stretch",e.Stretch,"seconds"));

        cursor=Entry(initial.Age.ToString(CultureInfo.InvariantCulture),"Preview tick");
        AutomationProperties.SetName(cursor,"Preview tick");
        toggle=ActionButton("Play",Toggle);
        var control=Across("100,*,75,74,78",Label("Preview tick"),cursor,
            ActionButton("Seek",Seek),toggle,ActionButton("Restart",Restart));
        var header=Column(control,HintText("Preview in a lit Scene or Game view. Seeking does not change the saved initial age."),capacity);
        Message.TextWrapping=TextWrapping.Wrap;
        Message.TextTrimming=TextTrimming.None;
        Confirm=ActionButton("Apply",Accept);
        var buttons=Row(ActionButton("Cancel",Close),Confirm);
        buttons.HorizontalAlignment=HorizontalAlignment.Right;
        var fields=Column(timing,motion,appearance);
        fields.Spacing=18;
        fields.Margin=new(0,0,14,0);
        Content=Surface(Down("Auto,12,*,Auto,Auto",header,new Border(),Scroll(fields),Message,buttons),PanelBg,18);
        KeyDown+=(_,eventArgs)=>{if (eventArgs.Key==Key.Escape) {eventArgs.Handled=true; Close();}};
        timer.Tick+=(_,_)=>Advance();
        Closed+=(_,_)=>Pause();
        Opened+=(_,_)=>Seek();
        foreach (var box in Numbers.Values.Concat(Extent.Axis).Concat(Velocity.Axis).Concat(Acceleration.Axis)
                     .Concat(StartRgb.Axis).Concat(EndRgb.Axis))
            box.TextChanged+=(_,_)=>Refresh();
        Additive.IsCheckedChanged+=(_,_)=>Refresh();
        Playback.SelectionChanged+=(_,_)=>Refresh();
    }

    private static ulong Tick(TextBox field,string label)=>
        ulong.TryParse(field.Text,NumberStyles.Integer,CultureInfo.InvariantCulture,out ulong tick) ? tick :
            throw new FormatException($"Enter a nonnegative tick for {label}.");

    internal ParticleState Read()
    {
        uint Count(string title)=>uint.TryParse(Numbers[title].Text,NumberStyles.Integer,CultureInfo.InvariantCulture,out uint value)
            ? value : throw new FormatException($"Enter an unsigned integer for {title}.");
        float N(string title)=>float.TryParse(Numbers[title].Text,NumberStyles.Float,CultureInfo.InvariantCulture,out float value) &&
            float.IsFinite(value) ? value : throw new FormatException($"Enter a finite number for {title}.");
        var settings=new ParticleEmitter
        {
            Seed=Count("Seed"),Rate=Count("Rate"),Burst=Count("Burst"),Lifetime=Count("Lifetime"),
            Duration=Count("Duration"),Delay=Count("Delay"),Warmup=Count("Warmup"),Additive=Additive.IsChecked==true,
            Extent=Extent.Read(),Velocity=Velocity.Read(),Acceleration=Acceleration.Read(),
            Spread=N("Velocity spread"),Drag=N("Linear drag"),Radius=N("Start radius"),EndRadius=N("End radius"),
            Color=new(StartRgb.Read(),N("Start opacity")),EndColor=new(EndRgb.Read(),N("End opacity")),
            Edge=N("Soft edge"),Fade=N("Surface fade"),Stretch=N("Velocity stretch")
        };
        return new(settings,(ParticlePlayback)Playback.SelectedIndex,Tick(Numbers["Initial age"],"initial age"));
    }

    private void Pause()
    {
        timer.Stop();
        clock.Stop();
        cursor.IsEnabled=true;
        toggle.Content="Play";
    }

    internal void Seek()
    {
        Pause();
        Refresh();
    }

    private void Toggle()
    {
        if (clock.IsRunning) { Pause(); return; }
        Refresh();
        if (draft==null) return;
        start=Tick(cursor,"preview");
        toggle.Content="Pause";
        cursor.IsEnabled=false;
        clock.Restart();
        timer.Start();
    }

    internal void Restart()
    {
        Pause();
        cursor.Text="0";
        Toggle();
    }

    private void Advance()
    {
        if (draft is not { } current || !clock.IsRunning) return;
        var step=(ulong)(clock.Elapsed.TotalSeconds*ParticleEmitter.TicksPerSecond);
        var age=start+Math.Min(ulong.MaxValue-start,step);
        cursor.Text=age.ToString(CultureInfo.InvariantCulture);
        preview(current with {Age=age,Playback=ParticlePlayback.Paused});
    }

    private static bool Recoverable(Exception error)=>error is FormatException or ArgumentException or
        InvalidOperationException or IOException or InvalidDataException or McpException;

    internal void Refresh()
    {
        try
        {
            var state=Read();
            var total=validate(state);
            var age=Tick(cursor,"preview");
            draft=state;
            preview(state with {Age=age,Playback=ParticlePlayback.Paused});
            Message.Text="";
            capacity.Text=$"Peak particles    ·    Emitter {state.Emitter.Capacity:N0}    ·    Scene {total:N0} / {ParticleEmitter.MaxParticles:N0}";
        }
        catch (Exception error) when (Recoverable(error))
        {
            draft=null;
            capacity.Text="";
            Pause();
            Message.Text=error.Message;
        }
    }

    internal void Accept()
    {
        try
        {
            var state=Read();
            validate(state);
            commit(state);
            Close();
        }
        catch (Exception error) when (Recoverable(error)) {Message.Text=error.Message;}
    }
}
