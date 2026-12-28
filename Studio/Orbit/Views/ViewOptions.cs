using System.Numerics;
using Avalonia.Platform;

namespace Cosmic.Studio;

// Values map to the native renderer's DebugView. Only modes with a tested
// raster path are available to Studio. No setting changes game lighting.
internal enum Shading { Lit=0, Albedo=1, Normals=2, Surface=3, Depth=5, Triangles=6, DirectLight=12, Wireframe=50 }
internal enum ViewSize { HD, Half, FullHD, Classic, Wide, Portrait, Square, QHD, UltraHD }
// Bits 2 and 3 of the native view flags match gallery::RenderQuality.
internal enum RenderQuality { High, Balanced, Ultra, Performance }
internal enum RayBackend { Automatic, Hardware, Software }
// The high 15 bits of the viewport style store fractions of 30000.
internal enum InputScale { Preset=0, Native=30000, FiveSixths=25000, ThreeQuarters=22500, TwoThirds=20000, Half=15000 }
internal sealed record ViewOptions(Shading Shading=Shading.Lit,ViewSize Size=ViewSize.HD,
    bool Parallel=false,bool Grid=false,bool Guides=true,bool Axes=true,bool Handles=true,bool LocalMove=false,
    bool Statistics=false,float Metres=.25f,float Degrees=15,float Scale=.1f,float Speed=4,int Limit=0,
    RenderQuality Quality=RenderQuality.High,bool Raster=false,bool PreferVolume=false,InputScale Resolution=InputScale.Preset,
    RayBackend Rays=RayBackend.Automatic,bool TraceInPlay=false)
{
    internal (int Width,int Height) Pixels=>Size switch
    {
        ViewSize.HD=>(1280,720),ViewSize.Half=>(640,360),ViewSize.FullHD=>(1920,1080),
        ViewSize.Classic=>(960,720),ViewSize.Wide=>(1680,720),ViewSize.Portrait=>(720,1280),
        ViewSize.QHD=>(2560,1440),ViewSize.UltraHD=>(3840,2160),
        ViewSize.Square=>(840,840),_=>throw new ArgumentOutOfRangeException(nameof(Size))
    };
    internal uint Style=>((uint)Shading<<8) | (Statistics ? 65536u : 0u) |
                          (Shading==Shading.Lit ? ((uint)Quality<<2) | ((uint)Resolution<<17) |
                            (Raster ? 2u : ((uint)Rays<<5) | (TraceInPlay ? 128u : PreferVolume ? 16u : 0u)) : 0u);
    internal string ScaleLabel(InputScale value)
    {
        var input=value==InputScale.Preset ?
            (Quality==RenderQuality.Performance ? InputScale.TwoThirds : InputScale.Native) : value;
        float ratio=(int)input/30000f;
        int Dimension(int x)=>(int)Math.Round(x*(double)ratio,MidpointRounding.AwayFromZero);
        var (w,h)=Pixels;
        string label=value==InputScale.Preset ? "Follow preset" : $"{Math.Round(ratio*100)}%";
        return $"{label} · {Dimension(w)} × {Dimension(h)}";
    }
    internal void Check(bool? game=null)
    {
        if (!Enum.IsDefined(Rays) || !Enum.IsDefined(Resolution) || !Enum.IsDefined(Quality) || !Enum.IsDefined(Size) || !Enum.IsDefined(Shading) || Limit<0 ||
            !(Metres is >=.001f and <=100 && Degrees is >=.1f and <=180 && Scale is >=.001f and <=10 &&
              Speed is >=.01f and <=500) ||
              game==true && (Shading!=Shading.Lit || Parallel))
            throw new InvalidDataException("Invalid display, projection or snap setting.");
    }
}

internal sealed partial class WorldView
{
    internal ViewOptions Settings {get;private set;}=new();
    internal Pose? ActiveCamera=>Camera();
    internal ulong PreviewId {get;private set;}
    private Pose? bookmark;
    private bool bookmarkFlat;
    private int renderWidth=>Settings.Pixels.Width;
    private int renderHeight=>Settings.Pixels.Height;
    private readonly TextBlock stats=Label("",12,Fore);
    private readonly TextBlock action=Label("",12,Fore);
    private readonly TextBlock modeText=Label("",12,Fore);
    private Border statBox=null!,actionBox=null!,modeBox=null!;

    private void Overlays()
    {
        Border Add(TextBlock text,HorizontalAlignment x,VerticalAlignment y)
        {
            var box=Surface(text,Brush("#df161619"),8,4);
            box.Margin=new(12);
            box.IsVisible=false;
            box.HorizontalAlignment=x;
            box.VerticalAlignment=y;
            box.IsHitTestVisible=false;
            Area.Children.Add(box);
            return box;
        }
        PathControls();
        LightGroupControls();
        statBox=Add(stats,HorizontalAlignment.Left,VerticalAlignment.Top);
        actionBox=Add(action,HorizontalAlignment.Center,VerticalAlignment.Bottom);
        modeBox=Add(modeText,HorizontalAlignment.Right,VerticalAlignment.Bottom);
        actionBox.Margin=new(12,12,12,46);
    }

    private void ToolMenu(string title,string hint,Action<ContextMenu> populate)
    {
        var strip=Row(Label(title),Icon("down",12));
        if (!Game) strip.Children.Insert(0,Icon(viewMenus.Children.Count==0 ? "cube" : "light",16));
        var control=ActionButton(strip,()=>{},hint,Game);
        if (!Game) {control.Height=29;control.Background=PanelBg;}
        control.Click+=(_,_)=>
        {
            var menu=new ContextMenu();
            populate(menu);
            menu.Open(control);
        };
        (Game ? tools : viewMenus).Children.Add(control);
    }
    private MenuItem Option(ItemsControl parent,string name,Action? command=null,bool active=false,bool enabled=true)
    {
        var entry=new MenuItem{Header=name,IsEnabled=enabled};
        if (active) entry.Icon=Label("✓");
        if (command!=null) entry.Click+=(_,_)=>session.Try(command);
        parent.Items.Add(entry);
        return entry;
    }
    private void Quality(ItemsControl menu)
    {
        var tiers=Option(menu,"Lighting quality",enabled:Settings.Shading==Shading.Lit);
        foreach (var level in new[]{RenderQuality.Performance,RenderQuality.Balanced,RenderQuality.High,RenderQuality.Ultra})
        {
            string title=level switch
            {
                RenderQuality.Performance=>"Performance · 67% resolution + temporal upscale",
                RenderQuality.Balanced=>"Balanced · native resolution",
                RenderQuality.High=>"High · native resolution",
                _=>"Ultra · full light sampling"
            };
            Option(tiers,title,()=>Configure(Settings with {Quality=level,Resolution=InputScale.Preset}),Settings.Quality==level);
        }
        ToolTip.SetTip(tiers,"Choosing a quality preset also restores its recommended render scale.");
        var input=Option(menu,"Render scale",enabled:Settings.Shading==Shading.Lit);
        ToolTip.SetTip(input,"Change the real-time input resolution. Output size, UI and path-traced stills stay at full resolution.");
        foreach (var scale in new[]{InputScale.Preset,InputScale.Native,InputScale.FiveSixths,
                                    InputScale.ThreeQuarters,InputScale.TwoThirds,InputScale.Half})
            Option(input,Settings.ScaleLabel(scale),()=>Configure(Settings with {Resolution=scale}),Settings.Resolution==scale);
        var volume=Option(menu,"Prefer voxel lighting",()=>Configure(Settings with {PreferVolume=!Settings.PreferVolume}),
            Settings.PreferVolume,!session.Options.Raster && !Settings.Raster && !Settings.TraceInPlay && Settings.Shading==Shading.Lit);
        ToolTip.SetTip(volume,"Use a faster, coarser grid for indirect light and keep ray-traced direct shadows where available.");
        bool lit=Settings.Shading==Shading.Lit && !session.Options.Raster;
        var backend=Option(menu,"Ray tracing",enabled:lit);
        Option(backend,"Off · raster lighting",()=>Configure(Settings with {Raster=true,TraceInPlay=false}),
            Settings.Raster || session.Options.Raster);
        foreach (var value in Enum.GetValues<RayBackend>())
            Option(backend,value.ToString(),()=>Configure(Settings with {Raster=false,Rays=value}),
                !Settings.Raster && !session.Options.Raster && Settings.Rays==value);
        var live=Option(menu,"Path trace during Play",()=>Configure(Settings with {
            TraceInPlay=!Settings.TraceInPlay,PreferVolume=false
        }),Settings.TraceInPlay && !session.Options.Raster,lit && !Settings.Raster);
        ToolTip.SetTip(live,"One full-resolution sample per frame. Moving geometry, lighting or a camera restarts accumulation.");
        LightGroupMenu(menu);
        PathMenu(menu);
        var sizes=Option(menu,"Render size");
        // Keep persisted enum ordinals stable. Present the 16:9 sizes in order.
        foreach (var size in new[]{ViewSize.Half,ViewSize.HD,ViewSize.FullHD,ViewSize.QHD,ViewSize.UltraHD,
                                   ViewSize.Classic,ViewSize.Wide,ViewSize.Portrait,ViewSize.Square})
        {
            var spec=Settings with {Size=size};
            var (width,height)=spec.Pixels;
            Option(sizes,$"{width} × {height}     {size}",()=>Configure(spec),Settings.Size==size);
        }
        var limit=Option(menu,"Preview frame limit");
        string available=Display.Automatic>DisplayCadence.TickRate ? $" · {DisplayCadence.TickRate} states/s" : "";
        Option(limit,$"Follow display · {Display.Description}{available}",
            ()=>Configure(Settings with {Limit=0}),Settings.Limit==0);
        int[] common=[15,24,30,50,60,90,120];
        foreach (int fps in common)
            Option(limit,fps+" fps",
                ()=>Configure(Settings with {Limit=fps}),Settings.Limit==fps);
        bool custom=Settings.Limit!=0 && !common.Contains(Settings.Limit);
        Option(limit,custom ? $"Custom · {Settings.Limit} fps…" : "Custom…",()=>_=session.TryAsync(async ()=>
        {
            if (TopLevel.GetTopLevel(Area) is not Window parent ||
                await Prompt(parent,"Preview frame limit",$"Target fps · Play produces {DisplayCadence.TickRate} states/s",
                    FrameLimit.ToString(),"Apply") is not {} value) return;
            if (!int.TryParse(value,out int fps) || fps<1)
                throw new InvalidDataException("Enter a positive whole number of frames per second.");
            Configure(Settings with {Limit=fps});
        }),custom);
        Option(menu,"Rendering statistics",()=>Configure(Settings with {Statistics=!Settings.Statistics}),Settings.Statistics);
        Option(menu,"Scene lighting and exposure…",()=>session.ShowLighting?.Invoke());
        Option(menu,"Pick focus distance…",AimFocus,PickingFocus,CanAim);
    }
    private void GameBar()
    {
        ToolMenu("Preview","Lighting quality, game size, frame limit, controller input and renderer timings",menu=>
        {
            Quality(menu);
            Option(menu,"Controller input",session.ToggleController,session.Controllers!=null);
        });
        ToolMenu("Full screen","Preview on another display   ·   Shift+Esc returns",menu=>
        {
            foreach (var screen in (TopLevel.GetTopLevel(Root) as Window)!.Screens.All)
                Option(menu,$"{screen.DisplayName}    {screen.Bounds.Width} × {screen.Bounds.Height}    {screen.Scaling:P0}",
                    ()=>FullScreen(screen));
        });
        captureButton=ActionButton("Capture input",()=>{Area.Focus();CaptureGame();},"Release with Shift+Esc",true);
        tools.Children.Add(captureButton);
    }
    private void SnapOptions(ItemsControl snap)
    {
        Option(snap,"Toggle grid snapping     G",ToggleSnap,Snap);
        Option(snap,"Snap pivot to surface…",()=>SnapNext(false));
        Option(snap,"Snap pivot to nearest vertex…",()=>SnapNext(true));
        Option(snap,"Local translation",()=>Configure(Settings with {LocalMove=!Settings.LocalMove}),Settings.LocalMove);
        void Steps(string title,float current,float[] values,Func<float,ViewOptions> update)
        {
            var group=Option(snap,title);
            foreach (float n in values) Option(group,n.ToString("g"),()=>Configure(update(n)),current==n);
        }
        Steps("Move · m",Settings.Metres,[.01f,.05f,.1f,.25f,.5f,1,2,5,10],n=>Settings with {Metres=n});
        Steps("Rotate · degrees",Settings.Degrees,[1,5,10,15,30,45,90],n=>Settings with {Degrees=n});
        Steps("Scale",Settings.Scale,[.01f,.05f,.1f,.25f,.5f,1],n=>Settings with {Scale=n});
        Steps($"Fly speed · {Settings.Speed:0.##} m/s",Settings.Speed,[.25f,1,2,4,8,16,32,64],n=>Settings with {Speed=n});
    }

    private void SceneBar()
    {
        string value=Mode switch
        {
            Tool.Rotate=>$"{Settings.Degrees:g}°",
            Tool.Scale=>$"{Settings.Scale:g}×",
            _=>$"{Settings.Metres:g} m"
        };
        var magnet=IconButton("magnet","Toggle snapping     G",ToggleSnap,18);
        magnet.Background=Snap ? Active : Brushes.Transparent;
        var step=ActionButton(Row(Label($"Snap  {value}",13),Icon("down",12)),()=>{},
            "Navigation, snapping and increments",true);
        step.Click+=(_,_)=>
        {
            var menu=new ContextMenu();
            SnapOptions(menu);
            menu.Open(step);
        };
        var snapping=Row(magnet,step);
        snapping.Spacing=1;
        snapping.Margin=new(8,0,6,0);
        tools.Children.Add(snapping);
        var navigationHint=Settings.Parallel ? "Right-drag to orbit" : "Right-drag to look · WASD to fly";
        ToolMenu(Settings.Parallel ? "Orthographic" : "Perspective",
            navigationHint+"\nF to frame · Alt+left-drag to orbit · Middle-drag to pan",menu=>
        {
            Option(menu,"Frame selection     F",FrameSelected,false,session.Selection.Count>0);
            Option(menu,"Set Scene view…",()=>_=session.TryAsync(EditCamera),false,!Settings.Parallel && Camera()!=null);
            Option(menu,"Reset camera     Home",()=>SetCamera(null));
            Option(menu,Isolated ? "Leave isolation     I" : "Isolate selection     I",Isolate,Isolated);
            Option(menu,"Preview selected camera     Shift+C",PreviewCamera,false,session.Selection.Count==1);
            Option(menu,"Store bookmark     Ctrl+Alt+B",Bookmark);
            Option(menu,"Recall bookmark     Alt+B",Recall,false,bookmark!=null);
            menu.Items.Add(new Separator());
            Option(menu,"Perspective",()=>Projection(false),!Settings.Parallel);
            Option(menu,"Orthographic",()=>Projection(true),Settings.Parallel);
            var align=Option(menu,"Align orthographic view");
            foreach (var (name,axis) in new[]{("Front",3),("Back",-3),("Left",-1),("Right",1),("Top",2),("Bottom",-2)})
                Option(align,name,()=>Projection(true,axis));
            var guides=Option(menu,"Overlays");
            Option(guides,"Grid     Shift+G",()=>Configure(Settings with {Grid=!Settings.Grid}),Settings.Grid);
            Option(guides,"Camera and light guides",()=>Configure(Settings with {Guides=!Settings.Guides}),Settings.Guides);
            Option(guides,"Orientation axes",()=>Configure(Settings with {Axes=!Settings.Axes}),Settings.Axes);
            Option(guides,"Transform handles",()=>Configure(Settings with {Handles=!Settings.Handles}),Settings.Handles);
            SnapOptions(Option(menu,"Navigation and snapping"));
            menu.Items.Add(new Separator());
            Quality(menu);
        });
        ToolMenu(Settings.Shading.ToString(),"Scene shading and lighting settings",menu=>
        {
            foreach (var mode in Enum.GetValues<Shading>())
                Option(menu,mode==Shading.Albedo ? "Unlit · Base color" : mode.ToString(),()=>
                    Configure(Settings with {Shading=mode}),
                    Settings.Shading==mode);
            menu.Items.Add(new Separator());
            LightGroupMenu(menu);
            Option(menu,"Scene lighting and exposure…",()=>session.ShowLighting?.Invoke());
        });
        tools.Children.Add(ActionButton("Frame",()=>session.Try(FrameSelected),"Frame selection and set orbit pivot   F",true));
        tools.Children.Add(ActionButton("Reset",()=>SetCamera(null),"Home",true));
    }

    internal void Configure(ViewOptions options)
    {
        options.Check(Game);
        if (options.Parallel && Orbit==null) throw new InvalidOperationException("Choose a Scene camera first.");
        // A tab switch in the same dispatcher turn can still borrow our
        // previous renderer. Avoid tearing it down for an unseen mode.
        bool replace=!RenderQueue.Compatible(Settings.Style,options.Style);
        bool draw=Settings.Style!=options.Style || Settings.Size!=options.Size || Settings.Parallel!=options.Parallel;
        // Match a fresh Player capture when only the output size changes.
        // A camera cut alone preserves indirect light from the previous view.
        if (Settings.Size!=options.Size) finishLighting=true;
        if (Settings.Parallel && !options.Parallel && Orbit is {} lens)
        {
            var next=Perspective(lens);
            if (!ViewState.CanStore(next)) throw new InvalidOperationException("Cannot display this lens in perspective.");
            if (!ViewState.CanStore(next,originalClips)) originalClips=null;
            Orbit=next;
        }
        if (Settings.Parallel!=options.Parallel) ++ViewpointVersion;
        Settings=options;
        UpdateCadence();
        statBox.IsVisible=Settings.Statistics;
        Toolbar();
        overlay.InvalidateVisual();
        if (PreviewId!=0 && Orbit is {} current && options.Parallel!=(current.OrthographicHeight>0)) SetCamera(Orbit);
        else if (draw) InvalidateView(deferEdit:replace);
        else SettingsChanged?.Invoke();
    }
    private static Pose Perspective(Pose pose)=>pose with {OrthographicHeight=0,
        NearClip=pose.NearClip>0 ? pose.NearClip : Math.Min(.05f,pose.FarClip*.001f)};

    internal void Projection(bool orthographic,int axis=0)
    {
        if (Camera() is not Pose pose) throw new InvalidOperationException("Wait for a Scene frame.");
        if (axis!=0)
        {
            if (axis is < -3 or > 3) throw new ArgumentOutOfRangeException(nameof(axis));
            float radius=Vector3.Distance(pose.Eye,pose.Target);
            pose=pose with {Eye=pose.Target+Manipulator.Axis(Math.Abs(axis)-1)*Math.Sign(axis)*radius,
                Up=Math.Abs(axis)==2 ? -Vector3.UnitZ*Math.Sign(axis) : Vector3.UnitY};
        }
        var next=orthographic ? pose : Perspective(pose);
        if (!ViewState.CanStore(next)) throw new InvalidOperationException("This orientation exceeds the Scene camera range.");
        Settings=Settings with {Parallel=orthographic};
        SetCamera(next,original:ViewState.CanStore(next,originalClips) ? originalClips : null);
        Toolbar();
    }
    internal void Bookmark()
    {
        bookmark=Camera() ?? throw new InvalidOperationException("Wait for a Scene frame.");
        bookmarkClips=originalClips;
        bookmarkFlat=Settings.Parallel;
        SettingsChanged?.Invoke();
        session.Report("Camera stored for "+Id);
    }
    internal void Recall()
    {
        if (bookmark==null) throw new InvalidOperationException("Save a bookmark in this view first.");
        Settings=Settings with {Parallel=bookmarkFlat};
        SetCamera(bookmark,original:bookmarkClips);
        Toolbar();
    }
    internal static Pose FromObject(SceneObject item)
    {
        if (item.Camera==null) throw new InvalidOperationException("Select an object with a camera.");
        var pose=item.World;
        var lens=item.Camera.Settings;
        return new(pose.Translation,pose.Translation-Vector3.Normalize(new(pose.M31,pose.M32,pose.M33)),
            Vector3.Normalize(new(pose.M21,pose.M22,pose.M23)),item.Camera.VerticalFovRadians,
            lens.NearClip,lens.FarClip,lens.OrthographicHeight,lens.AspectRatio);
    }
    internal void PreviewCamera()
    {
        if (Game || session.Selection.Count!=1 || session.State.Playing)
            throw new InvalidOperationException("Select one camera in Edit mode.");
        var item=session.Project.Find(session.Selection[0]);
        var pose=FromObject(item);
        if (!ViewState.CanStore(pose)) throw new InvalidOperationException("The selected camera is outside the Scene view range.");
        Settings=Settings with {Parallel=pose.OrthographicHeight>0,Shading=Shading.Lit};
        SetCamera(pose);
        PreviewId=item.Id;
        modeText.Text="Preview · "+item.Name+"     Home to return";
        modeBox.IsVisible=true;
        Toolbar();
    }
    private void FollowCamera()
    {
        if (PreviewId==0) return;
        try
        {
            if (!session.State.Playing && session.Tree.Objects.ContainsKey(PreviewId))
            {
                var item=session.Project.Find(PreviewId);
                if (item.Camera!=null)
                {
                    var next=FromObject(item);
                    if (next!=Orbit) PreviewCameraPose(item,next);
                    return;
                }
            }
        }
        catch (Exception e) when (e is ArgumentException or InvalidOperationException) {session.Error(e);}
        SetCamera(null);
    }
    private void PreviewCameraPose(SceneObject item,Pose pose)
    {
        if (!ViewState.CanStore(pose)) throw new InvalidOperationException("The preview camera is outside the Scene view range.");
        if (Settings.Parallel!=(pose.OrthographicHeight>0))
        {
            Settings=Settings with {Parallel=pose.OrthographicHeight>0};
            Toolbar();
        }
        SetCamera(pose,false);
        PreviewId=item.Id;
        modeText.Text="Preview · "+item.Name+"     Home to return";
        modeBox.IsVisible=true;
    }
}
