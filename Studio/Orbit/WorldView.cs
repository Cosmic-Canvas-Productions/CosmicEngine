using System.Diagnostics;
using System.Numerics;
using Avalonia.Media.Imaging;
using Avalonia.Platform;
using Avalonia.VisualTree;

namespace Cosmic.Studio;

internal sealed partial class WorldView : IDisposable
{
    internal const int Width=1280, Height=720;
    internal readonly string Id;
    internal readonly bool Game;
    internal readonly Control Root;
    internal readonly Grid Area;
    internal DisplayFrame Shown {get; private set;}
    internal ulong CameraVersion {get; private set;}
    internal ulong Displayed {get; private set;}
    internal Pose? Orbit {get; private set;}
    internal bool Loaded => bitmap!=null;
    internal int Presentations {get; private set;}
    internal long FirstPresented {get; private set;}
    internal long LastPresented {get; private set;}
    internal double LastDrawMs {get; private set;}
    internal double LastTransferMs {get; private set;}
    internal event Action<WorldView>? Presented;
    internal Tool Mode {get; private set;}=Tool.Move;
    internal bool Snap {get; private set;}
    internal bool Failed {get; private set;}
    private readonly Session session;
    private readonly RenderQueue queue;
    private RenderQueue.Channel channel;
    private ulong epoch;
    private bool extendPick;
    private readonly Image image=new(){Stretch=Stretch.Uniform};
    private readonly TextBlock loading=Label("Preparing Vulkan…",13,Muted);
    private readonly TextBlock info=Label("",12,Muted);
    private readonly StackPanel tools=Row();
    private readonly StackPanel viewMenus=Row();
    private readonly Gizmo overlay;
    private WriteableBitmap? bitmap;
    private bool cut=true,dirty=true,disposed,playing;
    private Vector2? pick;
    private Revision pickStamp;
    private Point anchor;
    private int drag;
    private Manipulator? gesture;
    private DragPose preview;
    private string? gestureRevision;
    private UiTarget[] targets=[];
    private int buttons;
    private long statsTime;

    internal WorldView(Session session,RenderQueue queue,string id,bool game)
    {
        (this.session,this.queue,Id,Game)=(session,queue,id,game);
        channel=new(Present,Fail);
        overlay=new(this){IsHitTestVisible=false};
        loading.HorizontalAlignment=HorizontalAlignment.Center;
        Area=new Grid { Background=Black,ClipToBounds=true,Focusable=true,Children={image,overlay,loading} };
        var toolstrip=new ScrollViewer
        {
            Content=tools,HorizontalScrollBarVisibility=Avalonia.Controls.Primitives.ScrollBarVisibility.Hidden,
            VerticalScrollBarVisibility=Avalonia.Controls.Primitives.ScrollBarVisibility.Disabled
        };
        var bar=Across("*,Auto",toolstrip,Row(info,viewMenus));
        bar.SizeChanged+=(_,e)=>AdaptToolbar(e.NewSize.Width);
        bar.Margin=new(6,0,10,0);
        Root=Down("40,*",Surface(bar,PanelBg),Area);
        InputSetup();
        if (!game) AssetTarget();
        Toolbar();
        Area.PointerPressed+=DownPointer;
        Area.PointerMoved+=MovePointer;
        Area.PointerReleased+=UpPointer;
        Area.PointerCaptureLost+=(_,_)=>CancelGesture();
        Area.LostFocus+=(_,_)=>ReleaseInput();
        Area.KeyDown+=(_,e)=>KeyEvent(e,true);
        Area.KeyUp+=(_,e)=>KeyEvent(e,false);
        Area.PointerWheelChanged+=(_,e)=>
        {
            if (Game || Camera() is not Pose pose || gesture!=null) return;
            var diff=pose.Eye-pose.Target;
            float radius=Math.Clamp(diff.Length()*MathF.Exp((float)(-e.Delta.Y*NavigationSensitivity)*.16f),.15f,115);
            SetCamera(pose with {Eye=pose.Target+Vector3.Normalize(diff)*radius},false);
            e.Handled=true;
        };
        Root.AttachedToVisualTree+=(_,_)=>Dispatch.UIThread.Post(Schedule,DispatcherPriority.Loaded);
        Root.PropertyChanged+=(_,e)=>{ if (e.Property==Visual.IsVisibleProperty) Schedule(); };
        Area.SizeChanged+=(_,_)=>{ CancelGesture(); overlay.InvalidateVisual(); Schedule(); };
        session.Tick+=Schedule;
        if (!Game) session.VisibilityChanged+=OnVisibility;
        session.Changed+=OnChanged;
    }

    private void Toolbar()
    {
        tools.Children.Clear();
        viewMenus.Children.Clear();
        if (Game) { GameBar(); return; }
        foreach (var mode in Enum.GetValues<Tool>())
        {
            var button=IconButton(mode.ToString().ToLowerInvariant(),mode.ToString(),()=>ChooseTool(mode),18);
            button.Background=mode==Mode ? Active : Brushes.Transparent;
            tools.Children.Add(button);
        }
        SceneBar();
        AdaptToolbar(Area.Bounds.Width);
    }

    private void AdaptToolbar(double width)
    {
        info.IsVisible=width>(Game ? 488 : 850);
        if (Game || tools.Children.Count<7 || viewMenus.Children.Count<2) return;
        // Frame and Reset stay available in the View menu on narrow splits.
        tools.Children[^1].IsVisible=tools.Children[^2].IsVisible=width>730;
        tools.Children[4].IsVisible=width>585;
        viewMenus.Children[1].IsVisible=width>428;
        for (int i=0;i<4;i++) tools.Children[i].IsVisible=width>310 || i==(int)Mode;
    }

    private void OnChanged()
    {
        if (!Game && (Isolated && (session.State.Playing || isolatedGeneration!=session.State.Revision.Generation ||
            isolatedStructure!=session.Tree.Structure) || Shown.Stamp.Generation!=session.State.Revision.Generation))
            RebuildFilter();
        if (gesture!=null && session.State.Revision!=preview.Expected) CancelGesture();
        if (Game && !session.Player.Stream.Running) ReleaseInput();
        if (PreviewId!=0) FollowCamera();
        if (Shown.Stamp.Generation!=session.State.Revision.Generation) cut=true;
        if (!session.Player.Stream.Running && Shown.Stamp!=session.State.Revision) dirty=true;
        overlay.InvalidateVisual();
        if (session.State.Playing!=playing)
        {
            // Let the Play command finish selecting its destination tab.
            // A Scene still visible in another split renders normally.
            playing=session.State.Playing;
            Dispatch.UIThread.Post(Schedule,DispatcherPriority.Render);
            return;
        }
        Schedule();
    }

    // Paused MCP clients expect the same game camera and HUD as the player
    // even if the user's Scene tab is active. Render one exact revision with
    // the real Game channel, without selecting a tab or taking input.
    internal bool PausedGameFrame()
    {
        if (!Game || disposed || Failed || !session.Project.State.Playing || session.Player.Stream.Running)
            throw new InvalidOperationException("A paused Game view is required.");
        if (Loaded && Displayed==CameraVersion && Shown.Stamp==session.Project.State.Revision) return true;
        if (!Area.IsAttachedToVisualTree())
        {
            queue.Detach(channel);
            release.Stop();
            release.Start();
        }
        DrawFrame();
        return false;
    }

    private void Schedule()
    {
        if (!Area.IsAttachedToVisualTree() || !Area.IsEffectivelyVisible || Area.Bounds.Width<1 ||
            TopLevel.GetTopLevel(Area) is Window {WindowState:WindowState.Minimized}) return;
        DrawFrame();
    }
    private void DrawFrame()
    {
        if (disposed || Failed || channel.Busy) return;
        var state=session.Project.State;
        if (!session.Ready)
        {
            // Overlap loading the graphics resources with the script build.
            // Drawing the pre-build state would advance temporal lighting
            // by a different number of frames on cache hits and misses.
            if (Id=="scene" && !channel.OwnsDisplay)
                queue.Submit(channel,new(new((uint)renderWidth,(uint)renderHeight,0,1),state.Revision,
                    CameraVersion,false,default,Settings.Style,PrepareOnly:true));
            return;
        }
        if (pick!=null && pickStamp!=state.Revision) ResetPicks();
        if (!dirty && Shown.Stamp==state.Revision && pick==null) return;
        if (SkipFrame(state)) return;
        bool snapshot=state.Playing && !session.Player.Stream.Running;
        uint flags=(snapshot ? DisplayRequest.Snapshot : 0u) | (!Game && Orbit!=null ? DisplayRequest.Free : 0u) |
            (pick!=null && pendingProbe?.Box==null ? DisplayRequest.Pick : 0u) | (cut ? DisplayRequest.Cut : 0u) |
            (Settings.Parallel ? DisplayRequest.Orthographic : 0u);
        var request=new DisplayRequest((uint)renderWidth,(uint)renderHeight,flags,Settings.Shading!=Shading.Lit ? 1u :
            cut || snapshot ? 8u :
            state.Playing || drag!=0 || gesture!=null ? 1u : 3u,Orbit.GetValueOrDefault(),pick.GetValueOrDefault());
        var pose=!state.Playing && gesture==null && Audition?.Root.Expected==state.Revision ? Audition : null;
        queue.Submit(channel,new(request,state.Revision,CameraVersion,Game,pose?.Root ?? preview,Settings.Style|(profiling ? 65536u : 0),extendPick,
            pickSequence,pendingProbe,state.Playing ? null : excluded,pose),reuseHidden:true);
        pendingProbe=null;
        cut=dirty=false;
        pick=null;
    }

    internal static bool Accept(RenderQueue.Submission request,DisplayFrame frame,SceneState current,ulong camera,bool running)
        => request.Camera==camera && frame.Stamp.Generation==current.Revision.Generation &&
           request.World.Generation==frame.Stamp.Generation &&
           (current.Playing && running || frame.Stamp==current.Revision && request.World==frame.Stamp);

    private void Present(RenderQueue.Presentation result)
    {
        var request=result.Request;
        if (request.PrepareOnly)
        {
            if (session.Ready) Schedule();
            return;
        }
        var frame=result.Frame;
        // During continuous movement we may show the most recent image from
        // this gesture. Never apply a pick from a lagging frame.
        var version=request.Camera>=epoch && (request.Draw.Flags&DisplayRequest.Pick)==0 ? request.Camera : CameraVersion;
        if (!Accept(request,frame,session.Project.State,version,session.Player.Stream.Running))
        {
            request.Probe?.Stale();
            dirty=true;
            Schedule();
            return;
        }
        if (request.Probe!=null)
        {
            // Read-only queries must leave the exact published image
            // undisturbed, even when temporal lighting advances on the GPU.
            ResolvePick(result);
            if (dirty || pick!=null) Schedule();
            return;
        }
        var start=Stopwatch.GetTimestamp();
        if (bitmap==null || bitmap.PixelSize.Width!=renderWidth || bitmap.PixelSize.Height!=renderHeight)
        {
            var old=bitmap;
            bitmap=new(new(renderWidth,renderHeight),new(96,96),PixelFormat.Bgra8888,AlphaFormat.Opaque);
            image.Source=bitmap;
            old?.Dispose();
        }
        RenderQueue.Copy(bitmap,result.Pixels);
        LastTransferMs=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
        LastDrawMs=result.DrawMs;
        Shown=frame;
        DisplayedPose=request.Pose;
        Displayed=request.Camera;
        buttons=result.Targets.Length;
        if (buttons>targets.Length) targets=new UiTarget[GameUI.CommandLimit];
        result.Targets.Span.CopyTo(targets);
        loading.IsVisible=false;
        LastPresented=Stopwatch.GetTimestamp();
        if (Presentations==0) FirstPresented=LastPresented;
        ++Presentations;
        Record(result);
        if ((request.Style&65536u)!=0) Sample?.Invoke(this,result);
        ResolvePick(result);
        overlay.InvalidateVisual();
        Presented?.Invoke(this);
        if (dirty || pick!=null) Schedule();
    }

    internal void SaveImage(Stream output)
    {
        if (bitmap==null) throw new InvalidOperationException("The view has not rendered.");
        bitmap.Save(output,PngBitmapEncoderOptions.Default);
    }
    private void Fail(Exception e)
    {
        Failed=true;
        loading.Text="Viewport unavailable · Home to retry";
        loading.IsVisible=true;
        session.Error(e);
    }
    internal Rect Region()
    {
        var size=Area.Bounds.Size;
        double w=renderWidth,h=renderHeight;
        double scale=Math.Min(size.Width/w,size.Height/h);
        return new((size.Width-w*scale)/2,(size.Height-h*scale)/2,w*scale,h*scale);
    }

    internal void SetCamera(Pose? pose,bool reset=true)
    {
        if (Game && pose!=null) throw new InvalidOperationException("Choose a Scene view.");
        if (pose==null && Settings.Parallel)
        {
            Settings=Settings with {Parallel=false,Shading=Shading.Lit};
            Toolbar();
        }
        if (PreviewId!=0)
        {
            PreviewId=0;
            modeBox.IsVisible=false;
        }
        Orbit=pose;
        SettingsChanged?.Invoke();
        ++CameraVersion;
        if (reset) epoch=CameraVersion;
        cut|=reset;
        ResetPicks();
        dirty=true;
        Failed=false;
        Schedule();
    }
    private Pose? Camera()
    {
        if (!Loaded || Game) return null;
        if (Orbit!=null) return Orbit;
        var pose=Shown.Camera;
        var forward=Vector3.Normalize(pose.Target-pose.Eye);
        float depth=Vector3.Dot(-pose.Eye,forward);
        return pose with {Target=pose.Eye+forward*(depth<.2f ? 5 : depth)};
    }
    internal void FrameSelected()
    {
        if (session.Selection.Count==0 || Camera() is not Pose pose) return;
        var project=session.Project;
        var min=new Vector3(float.MaxValue);
        var max=new Vector3(float.MinValue);
        lock (session.Tools.Commands)
        {
            var revision=project.State.Revision;
            foreach (var id in session.Selection)
            {
                var bounds=project.Bounds(revision,id);
                var point=bounds.HasGeometry ? bounds.Center : project.Find(id).World.Translation;
                min=Vector3.Min(min,bounds.HasGeometry ? bounds.Minimum : point);
                max=Vector3.Max(max,bounds.HasGeometry ? bounds.Maximum : point);
            }
        }
        var center=(min+max)*.5f;
        float size=Vector3.Distance(max,min)*.5f;
        if (size<.01f) size=1;
        float angle=Math.Min(pose.Fov*.5f,MathF.Atan(MathF.Tan(pose.Fov*.5f)*renderWidth/renderHeight));
        float distance=Math.Clamp(1.12f*size/MathF.Sin(angle),.25f,115);
        SetCamera(pose with {Eye=center+Vector3.Normalize(pose.Eye-pose.Target)*distance,Target=center});
    }

    private static Vector2 Cursor(Point point)=>new((float)point.X,(float)point.Y);
    private void DownPointer(object? sender,PointerPressedEventArgs e)
    {
        Area.Focus();
        anchor=e.GetPosition(Area);
        var props=e.GetCurrentPoint(Area).Properties;
        var region=Region();
        if (!Loaded || !region.Contains(anchor) || anchor.X>=region.Right || anchor.Y>=region.Bottom) return;
        var uv=new Vector2((float)((anchor.X-region.X)/region.Width),(float)((anchor.Y-region.Y)/region.Height));
        if (Game)
        {
            CaptureGame();
            if (!Capturing || !session.Player.Stream.Running || Displayed!=CameraVersion ||
                Shown.Stamp.Generation!=session.Project.State.Revision.Generation) return;
            int button=props.IsLeftButtonPressed ? UiTarget.Hit(targets.AsSpan(0,buttons),renderWidth,renderHeight,uv.X*renderWidth,uv.Y*renderHeight) : 0;
            if (button!=0) session.Player.Stream.Tap(Shown.Stamp.Generation,button);
            else session.Player.Stream.Key(props.IsLeftButtonPressed ? 512u : props.IsMiddleButtonPressed ? 513u : 514u,true);
        }
        else if (props.IsLeftButtonPressed && !session.State.Playing)
        {
            if (Displayed!=CameraVersion || Shown.Stamp!=session.Project.State.Revision) return;
            if (surfaceSnap)
            {
                actionBox.IsVisible=surfaceSnap=false;
                _=session.TryAsync(()=>SnapTo(uv,vertexSnap));
            }
            else if (Mode==Tool.Select)
            {
                extendPick=(e.KeyModifiers&(KeyModifiers.Control|KeyModifiers.Shift))!=0;
                BoxBegin(anchor);
            }
            else if (Settings.Handles && overlay.Hit(Cursor(anchor)) is int axis && session.Selection.Count==1)
            {
                session.Try(()=>
                {
                    lock (session.Tools.Commands)
                    {
                        if (Shown.Stamp!=session.Project.State.Revision) return;
                        var item=session.Project.Find(session.Selection[^1]);
                        if (Mode==Tool.Scale && item.Body!=null) throw new InvalidOperationException("A rigid root needs unit scale.");
                        var parent=item.Parent==0 ? Matrix4x4.Identity : session.Project.Find(item.Parent).World;
                        gesture=new(overlay.Camera,item,parent,Mode,axis,Cursor(anchor),Settings.LocalMove);
                        gestureRevision=session.Tools.Status().Revision;
                        preview=new(Shown.Stamp,item.Id,item.Local);
                    }
                });
            }
            else
            {
                ResetPicks();
                extendPick=(e.KeyModifiers&(KeyModifiers.Control|KeyModifiers.Shift))!=0;
                pickStamp=Shown.Stamp;
                pick=uv;
                Schedule();
            }
        }
        else if (props.IsRightButtonPressed || props.IsMiddleButtonPressed) drag=props.IsMiddleButtonPressed ? 2 : 1;
        e.Pointer.Capture(Area);
        e.Handled=true;
    }
    private void MovePointer(object? sender,PointerEventArgs e)
    {
        var current=e.GetPosition(Area);
        if (boxStart!=null)
        {
            boxCursor=current;
            overlay.InvalidateVisual();
            return;
        }
        if (gesture!=null)
        {
            var local=gesture.Evaluate(Cursor(current),Snap || e.KeyModifiers.HasFlag(KeyModifiers.Control),out var label,
                Settings.Metres,Settings.Degrees,Settings.Scale);
            actionBox.IsVisible=label.Length>0;
            action.Text=label;
            if (local!=preview.Local)
            {
                preview=preview with {Local=local};
                SetCamera(Orbit,false);
            }
            return;
        }
        if (drag==0 || Camera() is not Pose pose) return;
        var delta=(current-anchor)*NavigationSensitivity;
        anchor=current;
        var diff=pose.Eye-pose.Target;
        var forward=-Vector3.Normalize(diff);
        var right=Vector3.Normalize(Vector3.Cross(forward,pose.Up));
        var up=Vector3.Cross(right,forward);
        if (drag==2 || !Flying && e.KeyModifiers.HasFlag(KeyModifiers.Shift))
        {
            var pan=(-right*(float)delta.X+up*(float)delta.Y)*diff.Length()*
                (2*MathF.Tan(pose.Fov*.5f)/(float)Math.Max(Region().Height,1));
            SetCamera(pose with {Eye=pose.Eye+pan,Target=pose.Target+pan},false);
        }
        else
        {
            var adjust=Quaternion.CreateFromAxisAngle(Vector3.UnitY,(float)-delta.X*.008f)*
                Quaternion.CreateFromAxisAngle(right,(float)-delta.Y*.008f);
            var offset=Vector3.Transform(diff,adjust);
            if (MathF.Abs(Vector3.Normalize(offset).Y)<.998f)
                SetCamera(Flying ? pose with {Target=pose.Eye-offset,Up=Vector3.UnitY} :
                    pose with {Eye=pose.Target+offset,Up=Vector3.UnitY},false);
        }
    }

    private void UpPointer(object? sender,PointerReleasedEventArgs e)
    {
        if (boxStart!=null) _=session.TryAsync(()=>BoxEnd(e.GetPosition(Area),extendPick));
        if (gesture!=null)
        {
            var target=preview;
            var revision=gestureRevision!;
            gesture=null;
            preview=default;
            session.Try(()=>
            {
                var item=session.Project.Find(target.Object);
                if (target.Local!=item.Local)
                    session.Edit((tools,_)=>tools.TransformBatch(revision,
                        [new(item.Id.ToString(),item.Parent.ToString(),EditService.Matrix(target.Local))]));
            });
            SetCamera(Orbit,false);
        }
        if (Capturing) session.Player.Stream.Key(e.InitialPressMouseButton switch
            {MouseButton.Left=>512u,MouseButton.Middle=>513u,_=>514u},false);
        drag=0;
        StopMotion();
        actionBox.IsVisible=false;
        e.Pointer.Capture(null);
    }
    private void CancelGesture()
    {
        drag=0;
        if (boxStart!=null) {boxStart=null;overlay.InvalidateVisual();}
        surfaceSnap=false;
        StopMotion();
        actionBox.IsVisible=false;
        if (gesture==null) return;
        gesture=null;
        preview=default;
        SetCamera(Orbit,false);
    }
    internal void ReleaseInput()
    {
        if (Capturing)
        {
            session.InputOwner=null;
            session.Controllers?.Release();
            session.Player.Stream.Cancel();
            modeBox.IsVisible=false;
        }
        CancelGesture();
    }
    private void KeyEvent(KeyEventArgs e,bool down)
    {
        if (Game && down && e.Key==Key.Escape && e.KeyModifiers.HasFlag(KeyModifiers.Shift))
        {
            ReleaseInput();
            TopLevel.GetTopLevel(Area)?.FocusManager?.Focus(null);
            ExitFullScreen();
            e.Handled=true;
            return;
        }
        // Gameplay uses SDL scancodes. Text, menus and editor shortcuts keep
        // the logical key from the active keyboard layout.
        var physical=e.PhysicalKey==PhysicalKey.None ? e.Key : e.PhysicalKey.ToQwertyKey();
        if (Game && session.Player.Stream.Running && Area.IsFocused)
        {
            if (down) CaptureGame();
            uint code=Source(physical);
            if (Capturing && code!=0) session.Player.Stream.Key(code,down);
            e.Handled=true;
            return;
        }
        if (!Game && FlyKey(physical,down))
        {
            e.Handled=true;
            return;
        }
        if (!down) return;
        switch (e.Key)
        {
            case Key.Escape when gesture!=null || drag!=0 || boxStart!=null || surfaceSnap: CancelGesture();break;
            default:return;
        }
        e.Handled=true;
    }
    private static uint Source(Key key)=>key switch
    {
        >=Key.A and <=Key.Z=>4u+(uint)(key-Key.A),
        >=Key.D1 and <=Key.D9=>30u+(uint)(key-Key.D1),
        Key.D0=>39,Key.Return=>40,Key.Escape=>41,Key.Back=>42,Key.Tab=>43,Key.Space=>44,
        Key.OemMinus=>45,Key.OemPlus=>46,Key.OemOpenBrackets=>47,Key.OemCloseBrackets=>48,Key.OemPipe=>49,
        Key.OemSemicolon=>51,Key.OemQuotes=>52,Key.OemTilde=>53,Key.OemComma=>54,Key.OemPeriod=>55,Key.OemQuestion=>56,
        Key.CapsLock=>57,>=Key.F1 and <=Key.F12=>58u+(uint)(key-Key.F1),
        Key.Insert=>73,Key.Home=>74,Key.PageUp=>75,Key.Delete=>76,Key.End=>77,Key.PageDown=>78,
        Key.Right=>79,Key.Left=>80,Key.Down=>81,Key.Up=>82,
        Key.LeftCtrl=>224,Key.LeftShift=>225,Key.LeftAlt=>226,Key.RightCtrl=>228,Key.RightShift=>229,Key.RightAlt=>230,
        _=>0
    };

    private sealed partial class Gizmo(WorldView view):Control
    {
        private readonly AxisPart[] parts=new AxisPart[3*64];
        private int count;
        internal CameraPlane Camera {get; private set;}
        internal int? Hit(Vector2 pointer)
        {
            if (drawnCamera!=view.Displayed || view.session.Selection.Count!=1 || handleObject!=view.session.Selection[0])
                return null;
            if (view.Mode is Tool.Move or Tool.Scale && center is {} p && Vector2.DistanceSquared(p,pointer)<64) return -1;
            float closest=6;
            int? axis=null;
            for (int i=0;i<count;i++)
            {
                var d=parts[i].Distance(pointer);
                if (d>=closest) continue;
                closest=d;
                axis=parts[i].Axis;
            }
            return axis;
        }
        private static Point P(Vector2 p)=>new(p.X,p.Y);
        public override void Render(DrawingContext dc)
        {
            count=0;
            center=null;
            handleObject=0;
            if (view.Game || !view.Loaded || view.Displayed<view.epoch) return;
            var region=view.Region();
            if (region.Height<=0) return;
            using var clip=dc.PushClip(region);
            Camera=new(view.Shown.Camera,Cursor(region.Center),(float)region.Height,view.Settings.Parallel);
            if (view.Settings.Grid) DrawGrid(dc);
            if (view.Settings.Axes) DrawAxes(dc,region);
            if (view.boxStart is {} start)
                dc.DrawRectangle(Brush("#265bb5ff"),new Pen(Brush("#7bc8ff")),new Rect(P(start),view.boxCursor).Normalize());
            var s=view.session;
            if (view.Physics is {} physics && view.Shown.Stamp==physics.Stamp)
                DrawPhysics(dc,physics);
            if (view.DisplayedPose is {} pose && view.Shown.Stamp==pose.Root.Expected)
            {
                DrawPose(dc,pose);
                if (s.Selection.LastOrDefault()==pose.Root.Object) return;
            }
            if (s.Selection.Count==0 || s.State.Playing || view.Shown.Stamp!=s.State.Revision ||
                s.Hidden(s.Selection[^1]) || view.excluded is {} filter && Array.BinarySearch(filter,s.Selection[^1])>=0) return;
            SceneObject item;
            Matrix4x4 world;
            lock (s.Tools.Commands)
            {
                if (view.Shown.Stamp!=s.Project.State.Revision || !s.Tree.Objects.TryGetValue(s.Selection[^1],out _)) return;
                item=s.Project.Find(s.Selection[^1]);
                world=item.World;
                if (view.gesture!=null) world=view.preview.Local*(item.Parent==0 ? Matrix4x4.Identity : s.Project.Find(item.Parent).World);
            }
            if (view.Settings.Guides) DrawGuides(dc,item,world);
            if (view.Settings.Guides && view.Physics==null && item.Body is {} body)
                DrawCollider(dc,body.Shape,world,(body.Flags&BodyFlags.Sensor)!=0 ? SensorPen : DynamicPen);
            if (!view.Settings.Handles || view.PreviewId!=0) return;
            var pivot=world.Translation;
            if (Camera.Depth(pivot)<.05f) return;
            var origin=Camera.Project(pivot);
            dc.DrawEllipse(null,new Pen(Brush("#ffcb68"),2),P(origin),8,8);
            if (view.Mode==Tool.Select) return;
            center=origin;
            handleObject=item.Id;
            drawnCamera=view.Displayed;
            for (int i=0;i<3;i++)
            {
                var direction=Manipulator.Direction(world,view.Mode,i,view.Settings.LocalMove);
                if (view.Mode==Tool.Rotate)
                {
                    if (MathF.Abs(Vector3.Dot(direction,Camera.Forward))>.02f)
                        Ring(dc,pivot,direction,Camera.WorldUnits(pivot,66),axes[i],i);
                    continue;
                }
                var end=Camera.Project(pivot+direction*Camera.WorldUnits(pivot,74));
                if (!float.IsFinite(end.X+end.Y) || Vector2.DistanceSquared(origin,end)<64) continue;
                parts[count++]=new(i,origin,end);
                dc.DrawLine(new Pen(Brushes.Black,4),P(origin),P(end));
                dc.DrawLine(new Pen(AxisColors[i],2.7),P(origin),P(end));
                if (view.Mode==Tool.Scale) dc.DrawRectangle(AxisColors[i],null,new Rect(end.X-4,end.Y-4,8,8));
                else dc.DrawEllipse(AxisColors[i],null,P(end),4,4);
            }
        }
    }

    public void Dispose()
    {
        disposed=true;
        DetachCadence();
        ResetPicks();
        if (channel.Busy) channel.Request.Probe?.Stale();
        ReleaseInput();
        release.Stop();
        ExitFullScreen();
        session.Tick-=Schedule;
        session.VisibilityChanged-=OnVisibility;
        session.Changed-=OnChanged;
        queue.Release(channel);
        bitmap?.Dispose();
    }
}
