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
    private readonly Grid sections=new();
    private readonly Dictionary<string,(StackPanel Body,ScrollViewer Frame)> pages=[];
    internal readonly Dictionary<string,Button> Pages=[];
    private readonly SunPath sun;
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
        this.host=host;
        s=host.Session;
        s.ShowLighting=()=>host.Dock.Show("lighting","inspector");
        s.AimSpotlight=(id,revision)=>
        {
            var view=CameraView(preferGame:false) ?? throw new InvalidOperationException("Open a lit Scene or Game view first.");
            view.AimLight(id,revision);
        };
        Reset=ActionButton("Reset",()=>Set(null),"Remove scene lighting and restore the engine defaults");
        var top=Across("*,Auto",Column(Label("Scene lighting",15,Fore,true),status),Reset);
        top.Margin=new(2,2,2,8);
        var nav=Surface(Navigation(),Inset,3,5);
        nav.Margin=new(0,0,3,9);
        Root=Surface(Down("Auto,Auto,*",top,nav,sections),PanelBg,10);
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
        var sky=pages["Sun & sky"].Body;
        var weather=pages["Weather"].Body;
        var camera=pages["Camera"].Body;
        var looks=Across("*,*,*",Preset("Daylight","#FFEECF",x=>Manual(x) with
        {
            SunDirection=new(-.41f,.84f,.36f),SunColor=new(1,.95f,.84f),SkyTint=new(.58f,.78f,1),
            SunLux=78000,SkyLux=13500,SunRadius=.00465f,Ev100=14.1f,ToneMap=DisplayCurve.AgX,
            WhiteBalance=6504,Tint=0,Bloom=.038f,Vignette=.25f
        }),Preset("Golden","#FFAB62",x=>Manual(x) with
        {
            SunDirection=new(.52f,.27f,.81f),SunColor=new(1,.55f,.23f),SkyTint=new(.44f,.62f,1),
            SunLux=14000,SkyLux=2100,SunRadius=.012f,Ev100=11.5f,ToneMap=DisplayCurve.AgX,
            WhiteBalance=6504,Tint=0,Bloom=.06f,Vignette=.45f
        }),Preset("Dusk","#95B2FF",x=>Manual(x) with
        {
            SunDirection=new(-.8f,.1f,.3f),SunColor=new(1,.36f,.13f),SkyTint=new(.15f,.36f,1),
            SunLux=400,SkyLux=720,SunRadius=.00465f,Ev100=9.2f,ToneMap=DisplayCurve.Filmic,
            WhiteBalance=6200,Tint=0,Bloom=.032f,Vignette=.32f
        }));
        looks.ColumnSpacing=5;
        sky.Children.Add(looks);
        Section(sky,"Sun",sun,
            Number("Azimuth °",-180,180,.1f,x=>SunPath.Azimuth(x),(x,v)=>SunPath.Angles(x,v,SunPath.Elevation(x))),
            Number("Elevation °",-90,90,.1f,x=>SunPath.Elevation(x),(x,v)=>SunPath.Angles(x,SunPath.Azimuth(x),v)),
            When(x=>!Physical(x),Number("Sun lux",0,1e6f,1,x=>x.SunLux,(x,v)=>x with {SunLux=v},log:true)),
            When(Physical,Number("Source lux",0,1e6f,1,x=>x.SourceLux,(x,v)=>x with {SourceLux=v},log:true)
                .Hint("Illuminance above the atmosphere. The sun angle and air determine the light reaching the ground.")),
            Number("Radius °",.006f,11.459f,.001f,x=>float.RadiansToDegrees(x.SunRadius),
                (x,v)=>x with {SunRadius=float.DegreesToRadians(v)},log:true)
                .Hint("Angular radius of the sun. Larger values broaden glossy reflections and soften traced shadows."),
            ColorField("Sun color",x=>x.SunColor,(x,v)=>x with {SunColor=v}));
        Section(sky,"Sky & indirect light",
            SkyField(),
            When(x=>!Physical(x),PanoramaField()),
            When(x=>x.SkyModel==SkyModel.ImageBased,Number("Strength",0,1e6f,.01f,x=>x.SkyLux,(x,v)=>x with {SkyLux=v},log:true)
                .Hint("Multiply the source environment intensity. One uses its authored radiance.")),
            When(x=>x.SkyModel==SkyModel.Panorama,Number("Sky lux",0,1e6f,1,x=>x.SkyLux,(x,v)=>x with {SkyLux=v},log:true)),
            When(x=>!Physical(x),Number("Rotation °",-180,180,.1f,x=>float.RadiansToDegrees(MathF.IEEERemainder(x.SkyRotation,MathF.Tau)),
                (x,v)=>x with {SkyRotation=float.DegreesToRadians(v)})),
            When(Physical,Number("Haze",0,12,.01f,x=>x.Aerosol,(x,v)=>x with {Aerosol=v})
                .Hint("Aerosol density relative to clear air")),
            When(Physical,Number("Ozone DU",0,1000,1,x=>x.Ozone,(x,v)=>x with {Ozone=v})
                .Hint("Atmospheric ozone in Dobson units")),
            ColorField("Sky tint",x=>x.SkyTint,(x,v)=>x with {SkyTint=v}),
            Number("Emission",0,1000,.01f,x=>x.EmissionScale,(x,v)=>x with {EmissionScale=v},log:true));
        Section(sky,"Lighting distances",
            Number("Sun shadows m",0,1e7f,.1f,x=>x.ShadowDistance,(x,v)=>x with {ShadowDistance=v},log:true)
                .Hint("Camera-local radius for the raster sun map. Zero fits all casters."),
            Number("Voxel light m",0,1e7f,.1f,x=>x.IndirectDistance,(x,v)=>x with {IndirectDistance=v},log:true)
                .Hint("Camera-local radius of the voxel lighting field. Zero fits all casters."),
            Number("Cloud shadows m",0,1e7f,.1f,x=>x.CloudShadowDistance,(x,v)=>x with {CloudShadowDistance=v},log:true)
                .Hint("Camera-local cloud shadow radius. Zero keeps the fixed 512 m map at the world origin."),
            Number("Secondary rays m",0,1e7f,.1f,x=>x.RayDistance,(x,v)=>x with {RayDistance=v},log:true)
                .Hint("Maximum traced reflection and solar ray length. Zero follows camera far clip with a 150 m minimum."));
        Section(sky,"Texture streaming",
            Number("Detail MiB",0,65536,1,x=>x.TextureMiB,(x,v)=>x with {TextureMiB=(uint)MathF.Round(v)},log:true)
                .Hint("GPU memory for streamed color and surface maps. Zero adapts to the exact cutout and emission data."),
            Number("Upload KiB",0,1048576,1,x=>x.TextureUploadKiB,(x,v)=>x with {TextureUploadKiB=(uint)MathF.Round(v)},log:true)
                .Hint("Maximum texture bytes promoted per interactive frame. Zero uses 2048 KiB."),
            Number("Resident side",0,GraphMap.MaximumSide,1,x=>x.ResidentTextureSide,(x,v)=>x with {ResidentTextureSide=(uint)MathF.Round(v)},log:true)
                .Hint("Maximum always-resident mip width in pixels. Zero uses 128. Budget settings apply when the edit is committed."));
        Weather(weather);
        Camera(camera);
        Section(camera,"Frame pass",FramePassField());
    }

    private static SceneLighting Manual(SceneLighting x)=>x with
    {
        SkyModel=SkyModel.Panorama,Panorama=ExternalSky(x),Metering=MeterMode.Manual,Compensation=0,LocalExposure=0,
        FogDensity=0,Wetness=0,CloudCoverage=0,SkyRotation=0
    };

    private static bool Physical(SceneLighting x)=>x.SkyModel==SkyModel.Atmosphere;
    private Control When(Func<SceneLighting,bool> predicate,Control field)
    {
        bind.Add(value=>field.IsVisible=predicate(value));
        return field;
    }

    private Control Choice<T>(string name,Func<SceneLighting,T> read,Func<SceneLighting,T,SceneLighting> write)
        where T:struct,Enum
    {
        var combo=new ComboBox{ItemsSource=Enum.GetValues<T>(),HorizontalAlignment=HorizontalAlignment.Stretch,MinHeight=28};
        combo.SelectionChanged+=(_,_)=>{
            if (!syncing && combo.SelectedItem is T next) Set(write(saved,next));
        };
        AutomationProperties.SetName(combo,name);
        bind.Add(x=>combo.SelectedItem=read(x));
        return Across("92,*",Label(name,12,Muted),combo);
    }

    private Grid Navigation()
    {
        void Select(string next)
        {
            Cancel();
            foreach (var (name,button) in Pages)
            {
                bool active=name==next;
                button.Background=active ? Active : Brushes.Transparent;
                button.Foreground=active ? Fore : Muted;
                button.FontWeight=active ? FontWeight.SemiBold : FontWeight.Normal;
                pages[name].Frame.IsVisible=active;
            }
        }
        foreach (var title in new[]{"Sun & sky","Weather","Camera"})
        {
            var page=Column();
            page.Spacing=9;
            page.Margin=new(0,0,3,8);
            var frame=Scroll(page);
            pages.Add(title,(page,frame));
            sections.Children.Add(frame);
            var button=ActionButton(title,()=>Select(title),flat:true);
            button.HorizontalAlignment=HorizontalAlignment.Stretch;
            button.Padding=new(4,4);
            AutomationProperties.SetName(button,title);
            Pages.Add(title,button);
        }
        Select("Sun & sky");
        var nav=Across("*,*,*",[.. Pages.Values]);
        nav.ColumnSpacing=3;
        return nav;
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

    private static void Section(StackPanel page,string title,params Control[] fields)
    {
        var content=Column(Label(title,13,Fore,true));
        content.Children.AddRange(fields);
        content.Spacing=4;
        page.Children.Add(Surface(content,Strip,10,5));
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
                RefreshSkies();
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
        meterClock.Stop();
        s.Changed-=Refresh;
        s.ShowLighting=null;
        s.AimSpotlight=null;
        Cancel();
    }
}
