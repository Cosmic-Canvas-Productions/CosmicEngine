using System.Numerics;
using Avalonia.Automation;
using Avalonia.VisualTree;
using Cosmic.Tools;

namespace Cosmic.Studio;

// Each interaction edits one complete environment. A drag updates both
// viewports in place and releases as a single ordinary scene command.
internal sealed partial class LightingPane : IDisposable
{
    private readonly Session s;
    private readonly List<Action<SceneLighting>> bind=[];
    private readonly TextBlock status=Label("",12,Muted);
    private readonly StackPanel sections=Column();
    private readonly SunPath sun;
    private readonly ComboBox curve=new(){ItemsSource=Enum.GetValues<DisplayCurve>(),
        HorizontalAlignment=HorizontalAlignment.Stretch,MinHeight=28};
    private SceneLighting saved;
    private Revision stamp;
    private string? revision;
    private Control? gesture;
    private bool syncing,closed;
    internal readonly Control Root;
    internal readonly Button Reset;
    internal readonly Dictionary<string,Button> Presets=[];
    internal SceneLighting Value {get;private set;}
    internal bool Authored {get;private set;}

    internal LightingPane(StudioWindow host)
    {
        s=host.Session;
        s.ShowLighting=()=>host.Dock.Show("lighting","inspector");
        Reset=ActionButton("Reset",()=>Set(null),"Remove scene lighting and restore the engine defaults");
        var top=Across("*,Auto",Column(Label("Scene lighting",15,Fore,true),status),Reset);
        top.Margin=new(2,2,2,8);
        sections.Spacing=9;
        sections.Margin=new(0,0,3,8);
        Root=Surface(Down("Auto,*",top,Scroll(sections)),PanelBg,10);
        sun=new(this);
        bind.Add(sun.Update);
        Setup();
        s.Changed+=Refresh;
        Root.AttachedToVisualTree+=(_,_)=>Refresh();
        Root.DetachedFromVisualTree+=(_,_)=>Cancel();
        Root.PropertyChanged+=(_,e)=>{if (e.Property==Visual.IsVisibleProperty) Refresh();};
    }

    private void Setup()
    {
        var looks=Across("*,*,*",Preset("Daylight","#FFEECF",x=>x with
        {
            SunDirection=new(-.41f,.84f,.36f),SunColor=new(1,.95f,.84f),SkyTint=new(.58f,.78f,1),
            SunLux=78000,SkyLux=13500,SunRadius=.00465f,Ev100=14.1f,ToneMap=DisplayCurve.AgX,
            WhiteBalance=6504,Tint=0,Bloom=.038f,Vignette=.25f
        }),Preset("Golden","#FFAB62",x=>x with
        {
            SunDirection=new(.52f,.27f,.81f),SunColor=new(1,.55f,.23f),SkyTint=new(.44f,.62f,1),
            SunLux=14000,SkyLux=2100,SunRadius=.012f,Ev100=11.5f,ToneMap=DisplayCurve.AgX,
            WhiteBalance=6504,Tint=0,Bloom=.06f,Vignette=.45f
        }),Preset("Dusk","#95B2FF",x=>x with
        {
            SunDirection=new(-.8f,.1f,.3f),SunColor=new(1,.36f,.13f),SkyTint=new(.15f,.36f,1),
            SunLux=400,SkyLux=720,SunRadius=.00465f,Ev100=9.2f,ToneMap=DisplayCurve.Filmic,
            WhiteBalance=6200,Tint=0,Bloom=.032f,Vignette=.32f
        }));
        looks.ColumnSpacing=5;
        sections.Children.Add(looks);
        Section("Sun",sun,
            Number("Azimuth °",-180,180,.1f,x=>SunPath.Azimuth(x), (x,v)=>SunPath.Angles(x,v,SunPath.Elevation(x))),
            Number("Elevation °",-90,90,.1f,x=>SunPath.Elevation(x),(x,v)=>SunPath.Angles(x,SunPath.Azimuth(x),v)),
            Number("Sun lux",0,1e6f,1,x=>x.SunLux,(x,v)=>x with {SunLux=v},log:true),
            Number("Radius °",.006f,11.459f,.001f,x=>float.RadiansToDegrees(x.SunRadius),
                (x,v)=>x with {SunRadius=float.DegreesToRadians(v)},log:true),
            ColorField("Sun color",x=>x.SunColor,(x,v)=>x with {SunColor=v}));
        Section("Sky & indirect light",
            Number("Sky lux",0,1e6f,1,x=>x.SkyLux,(x,v)=>x with {SkyLux=v},log:true),
            Number("Rotation °",-180,180,.1f,x=>float.RadiansToDegrees(MathF.IEEERemainder(x.SkyRotation,MathF.Tau)),
                (x,v)=>x with {SkyRotation=float.DegreesToRadians(v)}),
            ColorField("Sky tint",x=>x.SkyTint,(x,v)=>x with {SkyTint=v}),
            Number("Emission",0,1000,.01f,x=>x.EmissionScale,(x,v)=>x with {EmissionScale=v},log:true));
        curve.SelectionChanged+=(_,_)=>{
            if (!syncing && curve.SelectedItem is DisplayCurve tone) Set(saved with {ToneMap=tone});
        };
        AutomationProperties.SetName(curve,"Tone map");
        bind.Add(x=>curve.SelectedItem=x.ToneMap);
        Section("Camera",
            Number("EV100",-10,30,.05f,x=>x.Ev100,(x,v)=>x with {Ev100=v}),
            Across("92,*",Label("Tone map"),curve),
            Number("White K",2000,25000,10,x=>x.WhiteBalance,(x,v)=>x with {WhiteBalance=v}),
            Number("Tint",-1,1,.01f,x=>x.Tint,(x,v)=>x with {Tint=v}));
        Section("Lens",
            Number("Bloom",0,1,.001f,x=>x.Bloom,(x,v)=>x with {Bloom=v},log:true),
            Number("Spread °",.01f,10,.01f,x=>x.BloomAngle,(x,v)=>x with {BloomAngle=v},log:true),
            Number("Vignette",0,1,.01f,x=>x.Vignette,(x,v)=>x with {Vignette=v}),
            Number("Sharpness",0,1,.01f,x=>x.Sharpness,(x,v)=>x with {Sharpness=v}));
    }

    private Button Preset(string name,string swatch,Func<SceneLighting,SceneLighting> apply)
    {
        var dot=Surface(new Panel(),Brush(swatch),0,5);
        dot.Width=dot.Height=9;
        var button=ActionButton(Row(dot,Label(name,12)),()=>Set(apply(saved)),name+" lighting and exposure");
        button.HorizontalAlignment=HorizontalAlignment.Stretch;
        button.Padding=new(4,4);
        Presets.Add(name,button);
        return button;
    }

    private void Section(string title,params Control[] fields)
    {
        var content=Column(Label(title,13,Fore,true));
        content.Children.AddRange(fields);
        content.Spacing=4;
        sections.Children.Add(Surface(content,Strip,10,5));
    }

    private void Show(SceneLighting value)
    {
        Value=value;
        syncing=true;
        try {foreach (var update in bind) update(value);}
        finally {syncing=false;}
        status.Text=s.State.Playing ? "Read only during Play" : gesture!=null ? "Preview   ·   Esc cancels" :
            Authored ? "Scene settings" : "Engine defaults";
    }

    private void Refresh()
    {
        if (closed || !Root.IsAttachedToVisualTree()) return;
        bool editable=s.Ready && !s.State.Playing;
        sections.IsEnabled=editable;
        if (revision!=null && stamp==s.State.Revision)
        {
            Reset.IsEnabled=editable && Authored;
            return;
        }
        Cancel();
        if (!s.Ready || s.State.Playing)
        {
            revision=null;
            Reset.IsEnabled=false;
            status.Text=s.State.Playing ? "Read only during Play" : "Loading…";
            return;
        }
        s.Try(()=>
        {
            lock (s.Tools.Commands)
            {
                var next=s.Tools.Status().Revision;
                (saved,Authored)=s.Tools.Lighting(next);
                stamp=s.Project.State.Revision;
                revision=next;
            }
            Reset.IsEnabled=Authored;
            Show(saved);
        });
    }

    private void Set(SceneLighting? value)
    {
        if (syncing || revision==null || s.State.Playing) return;
        var expected=revision;
        try
        {
            if (value is {} light && light==saved) return;
            s.Edit((tools,_)=>tools.SetLighting(expected,value));
        }
        catch (Exception ex) {s.Error(ex);}
        finally {Show(saved);}
    }

    internal void Begin(Control field)
    {
        if (gesture!=null || revision==null || stamp!=s.State.Revision || !sections.IsEnabled) return;
        gesture=field;
    }
    internal void Preview(Control field,SceneLighting value)
    {
        if (syncing || gesture!=field) return;
        if (stamp!=s.State.Revision) {Cancel();return;}
        Show(value);
        s.PreviewLighting(new(stamp,value));
    }
    internal void Finish(Control field,bool cancel)
    {
        if (gesture!=field) return;
        gesture=null;
        var next=Value;
        if (!cancel) Set(next);
        s.PreviewLighting(null);
        Show(saved);
    }
    private void Cancel()
    {
        if (gesture!=null) Finish(gesture,true);
    }
    public void Dispose()
    {
        closed=true;
        s.Changed-=Refresh;
        s.ShowLighting=null;
        Cancel();
    }
}
