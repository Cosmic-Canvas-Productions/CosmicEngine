using System.Diagnostics;
using System.Numerics;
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
    internal bool ShownSnapshot {get; private set;}
    internal ulong CameraVersion {get; private set;}
    // CameraVersion also changes when lighting or visibility invalidates
    // the pixels. Only a new viewpoint should cancel a pending frame selection.
    internal ulong ViewpointVersion {get; private set;}
    internal ulong Displayed {get; private set;}
    internal Pose? Orbit {get; private set;}
    internal bool Loaded => image.HasFrame;
    internal bool Settled=>Loaded && !Failed && !MorePaths && !MissingReference && !channel.Busy && !dirty && pick==null && Displayed==CameraVersion &&
        MatchesFrame(session.Project.State);
    // Pausing need not advance the revision. A live frame still carries the
    // moving history, even if its channel has since been released or reused.
    private bool MatchesFrame(SceneState state)=>Shown.Stamp==state.Revision &&
        (!state.Playing || ShownSnapshot || session.Player.Stream.Running);
    internal int Presentations {get; private set;}
    internal int DrawRequests {get; private set;}
    internal int PrepareRequests {get; private set;}
    internal long FirstPresented {get; private set;}
    internal long LastPresented {get; private set;}
    internal double LastDrawMs {get; private set;}
    internal double LastTransferMs {get; private set;}
    internal FrameDelivery Delivery {get; private set;}
    internal event Action<WorldView>? Presented;
    // The gizmo can change without another GPU frame. Signal only after
    // drawing the overlay against the selected object's current revision.
    internal event Action<ulong>? SelectionRecorded;
    private void RecordedSelection(ulong id)=>SelectionRecorded?.Invoke(id);
    internal event Action<long> ImageRecorded
    {
        add=>image.Recorded+=value;
        remove=>image.Recorded-=value;
    }
    internal event Action<Exception>? RenderFailed;
    internal Tool Mode {get; private set;}=Tool.Move;
    internal bool Snap {get; private set;}
    internal Exception? RenderError {get; private set;}
    internal bool Failed=>RenderError!=null;
    private readonly Session session;
    private readonly RenderQueue queue;
    private RenderQueue.Channel channel;
    private ulong epoch;
    private bool extendPick;
    private readonly FrameImage image=new(){Stretch=Stretch.Uniform};
    private readonly TextBlock loading=Label("Preparing Vulkan…",13,Muted);
    private readonly DispatcherTimer progress=new(){Interval=TimeSpan.FromMilliseconds(500)};
    private readonly Button retry;
    private readonly TextBlock lightNote=Label("",13,Brush("#ffda94"));
    internal bool LightBudgetExceeded=>lightNote.IsVisible;
    private readonly TextBlock info=Label("",12,Muted);
    private readonly StackPanel tools=Row();
    private readonly StackPanel viewMenus=Row();
    private readonly Gizmo overlay;
    private bool cut=true,dirty=true,disposed,playing,finishLighting,editPosted;
    private Vector2? pick;
    private Revision pickStamp;
    private Manipulator? gesture;
    private DragPose preview,shownPreview;
    private TransformSelection? gestureTargets;
    private DragPose[]? previewRoots;
    private UiTarget[] targets=[];
    private int buttons;
    private long statsTime;

    internal WorldView(Session session,RenderQueue queue,string id,bool game,ProjectPane? browser=null)
    {
        (this.session,this.queue,Id,Game)=(session,queue,id,game);
        channel=new(Present,Fail);
        overlay=new(this){IsHitTestVisible=false};
        loading.HorizontalAlignment=HorizontalAlignment.Center;
        loading.IsHitTestVisible=false;
        loading.Padding=new(10,5);
        loading.Margin=new(8);
        loading.Background=Black;
        progress.Tick+=(_,_)=>UpdateProgress();
        retry=ActionButton("Retry viewport",()=>InvalidateView());
        retry.HorizontalAlignment=HorizontalAlignment.Center;
        retry.VerticalAlignment=VerticalAlignment.Center;
        retry.IsVisible=false;
        lightNote.IsVisible=false;
        lightNote.IsHitTestVisible=false;
        lightNote.TextWrapping=TextWrapping.Wrap;
        lightNote.VerticalAlignment=VerticalAlignment.Top;
        lightNote.HorizontalAlignment=HorizontalAlignment.Center;
        lightNote.Background=Brush("#35281c");
        lightNote.Padding=new(10,6);
        lightNote.Margin=new(8);
        Area=new Grid { Background=Black,ClipToBounds=true,Focusable=true,Children={image,overlay,loading,lightNote,retry} };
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
        if (!game) AssetTarget(browser);
        Toolbar();
        Area.PointerPressed+=DownPointer;
        Area.PointerMoved+=MovePointer;
        Area.PointerReleased+=UpPointer;
        Area.PointerCaptureLost+=(_,_)=>{ReleaseGamePointer(); CancelGesture();};
        Area.LostFocus+=(_,_)=>ReleaseInput();
        Area.KeyDown+=(_,e)=>KeyEvent(e,true);
        Area.KeyUp+=(_,e)=>KeyEvent(e,false);
        if (Game)
        {
            Area.PointerWheelChanged+=(_,e)=>
            {
                if (!Capturing) return;
                GameMotion(e.GetPosition(Area));
                session.Player.Stream.Wheel(new((float)e.Delta.X,(float)e.Delta.Y));
                e.Handled=true;
            };
            Area.TextInput+=(_,e)=>
            {
                if (!Capturing || string.IsNullOrEmpty(e.Text)) return;
                session.Player.Stream.Text(e.Text);
                e.Handled=true;
            };
        }
        else
        {
            Area.PointerWheelChanged+=CameraWheel;
            // End camera input before Avalonia turns a right release into
            // ContextRequested. Only a plain right click should open the menu.
            Area.AddHandler(InputElement.PointerReleasedEvent,ReleaseNavigation,
                Avalonia.Interactivity.RoutingStrategies.Tunnel,true);
        }
        Root.AttachedToVisualTree+=(_,_)=>Dispatch.UIThread.Post(Schedule,DispatcherPriority.Loaded);
        Root.PropertyChanged+=(_,e)=>{ if (e.Property==Visual.IsVisibleProperty) Schedule(); };
        Area.SizeChanged+=(_,_)=>{ MonitorRate(); CancelGesture(); overlay.InvalidateVisual(); Schedule(); };
        session.Tick+=Schedule;
        session.LightingChanged+=LightChanged;
        session.ParticlesChanged+=ParticlesChanged;
        if (game) session.TransformChanged+=GameTransformChanged;
        if (!Game)
        {
            session.VisibilityChanged+=OnVisibility;
            session.SceneReplaced+=OnSceneReplaced;
        }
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
        if (!Game && (Isolated && (session.State.Playing || isolatedTree!=session.Tree ||
            isolatedStructure!=session.Tree.Structure || !session.Tree.Modified.IsEmpty) ||
            Shown.Stamp.Generation!=session.State.Revision.Generation))
            RebuildFilter();
        if (gesture!=null && session.State.Revision!=preview.Expected) CancelGesture();
        if (PickingSurface && !CanAim) CancelAim();
        if (!session.Player.Stream.Running)
        {
            ResetRate();
            if (Game) ReleaseInput();
        }
        if (PreviewId!=0) FollowCamera();
        // A second inspector refresh while the worker is drawing the same
        // revision must not schedule another camera cut. That would advance
        // shared lighting twice and change the saved shot. Read-only probes
        // never publish an image and can't satisfy a pending refresh.
        bool incoming=channel.Busy && !channel.Request.PrepareOnly && channel.Request.Probe==null &&
            channel.Request.World==session.State.Revision && channel.Request.Camera==CameraVersion;
        if (!incoming && !session.Player.Stream.Running && Shown.Stamp!=session.State.Revision)
        {
            // A selection changes the gizmo and the command stamp. Keep
            // an idle publication, including both sides of a comparison.
            bool keep=Loaded && !Failed && !dirty && !cut && !MorePaths && Displayed==CameraVersion &&
                pick==null && gesture==null && shownPreview.Object==0 && Audition==null &&
                session.LightPreview==null && session.EmitterPreview==null && session.OnlySelectionChanged(Shown.Stamp) &&
                channel.AcceptSelection(Shown.Stamp,session.State.Revision,Displayed);
            if (keep) Shown=Shown with {Stamp=session.State.Revision};
            else dirty=true;
        }
        overlay.InvalidateVisual();
        if (session.State.Playing!=playing)
        {
            // Let the Play command finish selecting its destination tab.
            // A Scene still visible in another split renders normally.
            playing=session.State.Playing;
            if (!playing) image.ReleaseSpare();
            if (playing && (PathGoal!=0 || LightingGroup!=LightGroup.All))
            {
                ClearPaths();
                ClearLightGroup();
                epoch=++CameraVersion;
                cut=dirty=true;
            }
            Dispatch.UIThread.Post(Schedule,DispatcherPriority.Render);
            return;
        }
        if (dirty) ScheduleEdit();
        else Schedule();
    }

    // Placement, selection and framing can arrive in one UI turn. Keep the
    // invalidation synchronous, but publish only the final edit. Navigation,
    // picks, progressive frames and Play continue to submit immediately.
    private void ScheduleEdit()
    {
        if (session.State.Playing || !session.Ready || pick!=null || PathGoal!=0 || gesture!=null || Navigating)
        {
            Schedule();
            return;
        }
        if (editPosted || disposed || !Area.IsAttachedToVisualTree()) return;
        editPosted=true;
        Dispatch.UIThread.Post(()=>
        {
            editPosted=false;
            if (!disposed && dirty) Schedule();
        },DispatcherPriority.Render);
    }

    private void ParticlesChanged()
    {
        if (Settings.Shading!=Shading.Lit || disposed) return;
        ++CameraVersion;
        if (session.EmitterPreview==null) epoch=CameraVersion;
        dirty=true;
        Schedule();
    }

    private void LightChanged()
    {
        if (Settings.Shading!=Shading.Lit || disposed) return;
        ++CameraVersion;
        // A cancelled drag must not publish the last in-flight preview.
        if (session.LightPreview==null)
        {
            epoch=CameraVersion;
            finishLighting=true;
        }
        dirty=true;
        Schedule();
    }

    // Paused MCP clients expect the same game camera and HUD as the player
    // even if the user's Scene tab is active. Render one exact revision with
    // the real Game channel, without selecting a tab or taking input.
    internal bool PausedGameFrame()
    {
        if (!Game || disposed || Failed || !session.Project.State.Playing || session.Player.Stream.Running)
            throw new InvalidOperationException("A paused Game view is required.");
        if (Loaded && Displayed==CameraVersion && MatchesFrame(session.Project.State)) return true;
        if (!Area.IsAttachedToVisualTree())
        {
            queue.Detach(channel);
            release.Stop();
            release.Start();
        }
        DrawFrame();
        return false;
    }

    internal void Schedule()=>Schedule(false);

    // Keep the last complete frame interactive during a slow publication.
    // Report the stage on the graphics worker, including time queued behind
    // a different view. An idle viewport has no polling timer.
    private void UpdateProgress()
    {
        if (disposed || Failed || !channel.Busy || !Area.IsAttachedToVisualTree())
        {
            progress.Stop();
            loading.IsVisible=!disposed && !Failed && !Loaded;
            loading.Text="Preparing Vulkan…";
            return;
        }
        long start=channel.Submitted;
        var elapsed=Stopwatch.GetElapsedTime(start);
        if (elapsed.TotalMilliseconds<500) return;
        string stage=Volatile.Read(ref channel.Started)<start ? "Waiting for renderer" :
            Volatile.Read(ref channel.Published)<start ? "Preparing Vulkan resources" : "Rendering";
        loading.VerticalAlignment=Loaded ? VerticalAlignment.Bottom : VerticalAlignment.Center;
        loading.Text=$"{stage} · {elapsed.TotalSeconds:0.0} s";
        loading.IsVisible=true;
    }

    private void Schedule(bool retainDisplay)
    {
        if (queue.RestoringLayout || !Area.IsAttachedToVisualTree() || !Area.IsEffectivelyVisible || Area.Bounds.Width<1 ||
            TopLevel.GetTopLevel(Area) is Window {WindowState:WindowState.Minimized}) return;
        DrawFrame(retainDisplay);
        if (channel.Busy && !progress.IsEnabled && !Failed && !disposed) progress.Start();
    }
    // Load only immutable resources on this view's own worker channel.
    // Camera, HUD, previews and world state are published again by the
    // first real draw, after script activation and workspace restoration.
    internal void PrepareDisplay(ViewOptions settings)
    {
        if (disposed || Failed || session.Closed || channel.Busy || channel.OwnsDisplay || Loaded) return;
        var state=session.Project.State;
        if (state.Playing) return;
        var (width,height)=settings.Pixels;
        queue.Submit(channel,new(new((uint)width,(uint)height,0,1),state.Revision,
            CameraVersion,false,default,settings.Style,PrepareOnly:true));
        ++PrepareRequests;
    }
    private void DrawFrame(bool retainDisplay=false)
    {
        if (disposed || Failed || channel.Busy) return;
        var state=session.Project.State;
        // A worker can install a branch before the UI receives its outline.
        // OnChanged schedules the matching mask as soon as Refresh completes.
        if (!Game && !state.Playing && (Isolated || session.HasHidden) &&
            state.Revision!=session.State.Revision) return;
        if (LightingGroup!=LightGroup.All && (state.Playing || Settings.Shading!=Shading.Lit ||
            state.Revision.Generation!=Shown.Stamp.Generation))
        {
            ClearLightGroup();
            epoch=++CameraVersion;
            cut=dirty=true;
        }
        if (PathGoal!=0 && (state.Playing || !SupportsReference))
        {
            ClearPaths();
            cut=dirty=true;
        }
        if (!session.Ready)
        {
            // Overlap loading the graphics resources with the script build.
            // Drawing the pre-build state would advance temporal lighting
            // by a different number of frames on cache hits and misses.
            if (Id=="scene") PrepareDisplay(Settings);
            return;
        }
        if (pick!=null && pickStamp!=state.Revision) ResetPicks();
        if (pick!=null && !state.Playing && Shown.Stamp==state.Revision && InspectDisplay()) return;
        bool clean=!dirty && MatchesFrame(state) && pick==null;
        if (clean && !MorePaths && !MissingReference) return;
        if (SkipFrame(state)) return;
        // Use the state at submission. Session notifications can precede
        // or follow the first request for a newly installed document.
        var source=Game ? session.TransformSource : this;
        var transform=source?.preview ?? default;
        if (state.Playing || transform.Expected!=state.Revision) transform=default;
        var light=!state.Playing && Settings.Shading==Shading.Lit && session.LightPreview?.Stamp==state.Revision
            ? session.LightPreview : null;
        var particles=!state.Playing && Settings.Shading==Shading.Lit && session.EmitterPreview?.Stamp==state.Revision
            ? session.EmitterPreview : null;
        // A single, unrelated path sample on each mouse move is noisy and
        // cannot converge. Preview the actual gesture in real time, then
        // resume the requested target once the last edit is published.
        bool interactive=PathGoal!=0 && (movingCamera || transform.Object!=0 || light!=null || particles!=null);
        bool compare=PathGoal!=0 && PrepareComparison(interactive);
        bool trace=PathGoal!=0 && !interactive && !compare;
        // Only a probe served directly from the display leaves history intact.
        bool refine=trace && clean && !cut && Displayed==CameraVersion && channel.OwnsDisplay &&
            (channel.Request.Probe==null || channel.Request.InspectOnly) &&
            (channel.Request.Draw.Flags&DisplayRequest.Reference)!=0;
        bool reset=cut || Shown.Stamp.Generation!=state.Revision.Generation || trace && !refine;
        bool snapshot=state.Playing ? !session.Player.Stream.Running : finishLighting || compare;
        var camera=Orbit;
        uint flags=(snapshot ? DisplayRequest.Snapshot : 0u) | (camera!=null ? DisplayRequest.Free : 0u) |
            (pick!=null && pendingProbe?.Box==null ? DisplayRequest.Pick : 0u) | (reset ? DisplayRequest.Cut : 0u) |
            (Settings.Parallel ? DisplayRequest.Orthographic : 0u);
        if (!state.Playing && Settings.Shading==Shading.Lit && light==null && particles==null) flags|=DisplayRequest.SettleLighting;
        bool tracePlay=state.Playing && Settings.TraceInPlay && SupportsReference;
        if (trace || tracePlay) flags|=DisplayRequest.Reference;
        flags|=(uint)LightingGroup<<(int)DisplayRequest.LightGroupShift;
        // Live cuts get the same single submission as Player. Resolving a
        // frozen tick eight times delays every Play start and level change.
        bool live=state.Playing && !snapshot;
        var request=new DisplayRequest((uint)renderWidth,(uint)renderHeight,flags,
            trace ? (refine ? PathBatch() : 1u) :
            Settings.Shading!=Shading.Lit || light!=null || particles!=null || interactive || live || tracePlay ? 1u :
            reset || snapshot ? 8u :
            Navigating || transform.Object!=0 ? 1u : 3u,camera.GetValueOrDefault(),pick.GetValueOrDefault());
        var pose=!state.Playing && gesture==null && Audition?.Root.Expected==state.Revision ? Audition : null;
        queue.Submit(channel,new(request,state.Revision,CameraVersion,Game,pose?.Root ?? transform,Settings.Style|(profiling ? 65536u : 0),extendPick,
            pickSequence,pendingProbe,state.Playing ? null : excluded,pose,Lighting:light,Particles:particles,Accumulate:refine,
            RefreshComparison:compare,GestureRoots:pose==null && transform.Object!=0 ? source?.previewRoots : null,
            Refresh:trace || pick!=null || pendingProbe!=null ? RenderQueue.RefreshPolicy.Exact :
                live ? RenderQueue.RefreshPolicy.Live :
                state.Playing ? RenderQueue.RefreshPolicy.Exact : RenderQueue.RefreshPolicy.Edit),
            reuseHidden:true,retainDisplay:retainDisplay);
        ++DrawRequests;
        pendingProbe=null;
        cut=dirty=finishLighting=false;
        pick=null;
    }

    internal static bool Accept(RenderQueue.Submission request,DisplayFrame frame,SceneState current,ulong camera,bool running)
        => request.Camera==camera && frame.Stamp.Generation==current.Revision.Generation &&
           request.World.Generation==frame.Stamp.Generation &&
           (current.Playing && running || frame.Stamp==current.Revision && request.World==frame.Stamp &&
               (!current.Playing || (request.Draw.Flags&DisplayRequest.Snapshot)!=0));

    private void Present(RenderQueue.Presentation result)
    {
        var request=result.Request;
        if (Loaded) loading.IsVisible=false;
        // A failed copy can leave one newer draw in flight. Drain it
        // without replacing the retry message, HUD or displayed frame.
        if (Failed) {request.Probe?.Stale();return;}
        if (result.Superseded)
        {
            // A skipped frame did not consume its camera cut or lighting reset.
            cut|=(request.Draw.Flags&DisplayRequest.Cut)!=0;
            finishLighting|=(request.Draw.Flags&DisplayRequest.Snapshot)!=0;
            dirty=true;
            Schedule();
            return;
        }
        if (request.PrepareOnly)
        {
            if (session.Ready) Schedule();
            return;
        }
        var frame=result.Frame;
        // During continuous movement we may show the most recent image from
        // this gesture. Never apply a pick from a lagging frame.
        var version=request.Camera>=epoch && (request.Draw.Flags&DisplayRequest.Pick)==0 ? request.Camera : CameraVersion;
        var current=session.Project.State;
        bool running=session.Player.Stream.Running;
        if (!Accept(request,frame,current,version,running))
        {
            request.Probe?.Stale();
            dirty=true;
            Schedule();
            return;
        }
        // A tick can arrive while this view owns an in-flight frame. Waiting
        // for the next timer notification would turn a 17 ms draw into a
        // 33 ms interval. Schedule only the newest available state.
        // DrawFrame still checks visibility and the fixed tick
        // bucket, including explicit 15, 30 and 60 Hz preview limits.
        bool newerTick=running && current.Playing && current.Revision!=frame.Stamp;
        if (request.InspectOnly || request.Probe!=null)
        {
            // A replacement display had to draw for its probe. Its native
            // history no longer matches the old bitmap or sample counter.
            if (!request.InspectOnly && PathGoal!=0)
            {
                cut=dirty=true;
                PathSamples=previousBatch=0;
                ShowPaths();
            }
            ResolvePick(result);
            if (newerTick || dirty || pick!=null || MorePaths) Schedule();
            return;
        }
        // The next publication reuses the native HUD targets. Finish
        // reading these before allowing the worker to start.
        buttons=result.Targets.Length;
        if (buttons>targets.Length) targets=new UiTarget[GameUI.CommandLimit];
        result.Targets.Span.CopyTo(targets);
        MatchComparison(result);
        bool overlap=Game && newerTick && !result.Shared && channel.OwnsDisplay &&
            Loaded && Displayed==CameraVersion && request.Camera==CameraVersion &&
            request.Draw.Flags==0 && !dirty && pick==null && !cut && PathGoal==0;
        if (overlap)
        {
            // Reserve the current rows before waking the worker. If it
            // cannot rotate the readback, invalidation waits for this copy.
            using var held=result.Pixels.Hold();
            Schedule(true);
            CopyFrame(result);
        }
        else CopyFrame(result);
        LastDrawMs=result.DrawMs;
        Shown=frame;
        ShownSnapshot=(request.Draw.Flags&DisplayRequest.Snapshot)!=0;
        var readings=result.Readings;
        bool excess=readings.RequiredLights>readings.LightCapacity;
        if (excess)
            lightNote.Text=$"Local lighting off. This level needs {readings.RequiredLights} of {readings.LightCapacity} slots. "+
                "Reduce point lights, spotlights or emitting materials.";
        lightNote.IsVisible=excess;
        shownPreview=request.Gesture;
        DisplayedPose=request.Pose;
        Displayed=request.Camera;
        loading.IsVisible=false;
        Delivery=new(request.World.Tick,current.Revision.Tick,FrameLimit,result.WaitMs,result.PublishMs,
                     result.DispatchMs,image.Paints,image.Replaced,image.LastPaintMs,result.Retained,image.Transfer,
                     CadenceFor(current,frame.Stamp,running));
        if (Presentations==0) FirstPresented=LastPresented;
        ++Presentations;
        CountPaths(result);
        Record(result);
        if ((request.Style&65536u)!=0) Sample?.Invoke(this,result);
        ResolvePick(result);
        overlay.InvalidateVisual();
        Presented?.Invoke(this);
        if (newerTick || dirty || pick!=null || MorePaths) Schedule();
    }

    private void CopyFrame(RenderQueue.Presentation result)
    {
        var start=Stopwatch.GetTimestamp();
        // Only a live, high-resolution Game view needs room for a
        // previous draw to finish while publishing the next frame.
        bool rotate=Game && session.Player.Stream.Running && result.Pixels.Length>=2*1024*1024;
        image.Present(new(renderWidth,renderHeight),result.Pixels,rotate,result.Images);
        LastPresented=Stopwatch.GetTimestamp();
        LastTransferMs=Stopwatch.GetElapsedTime(start,LastPresented).TotalMilliseconds;
        MeasureImage(result);
    }

    internal void SaveImage(Stream output)=>image.Save(output);
    private void Fail(Exception e)
    {
        if (Failed) return;
        RenderError=e;
        progress.Stop();
        epoch=++CameraVersion;
        ResetPicks();
        buttons=0;
        ClearPaths();
        RenderFailed?.Invoke(e);
        loading.IsVisible=false;
        ToolTip.SetTip(retry,e.GetBaseException().Message);
        retry.IsVisible=true;
        session.Error(e);
    }
    private void ClearFailure()
    {
        if (!Failed) return;
        RenderError=null;
        retry.IsVisible=false;
        ToolTip.SetTip(retry,null);
        loading.Text="Preparing Vulkan…";
        loading.VerticalAlignment=VerticalAlignment.Center;
        loading.IsVisible=true;
    }
    internal Rect Region()
    {
        var size=Area.Bounds.Size;
        double w=renderWidth,h=renderHeight;
        double scale=Math.Min(size.Width/w,size.Height/h);
        return new((size.Width-w*scale)/2,(size.Height-h*scale)/2,w*scale,h*scale);
    }

    internal void SetCamera(Pose? pose,bool reset=true,ViewClips? original=null)
    {
        if (Game && pose!=null) throw new InvalidOperationException("Choose a Scene view.");
        if (pose is {} value && !ViewState.CanStore(value,original))
            throw new InvalidOperationException("Choose a Scene view with distinct points, a valid lens and coordinates within ±100 million.");
        if (pose==null && Settings.Parallel)
        {
            Settings=Settings with {Parallel=false,Shading=Shading.Lit};
            Toolbar();
        }
        if (PreviewId!=0)
        {
            PreviewId=0;
            if (Navigating) ShowNavigation();
            else modeBox.IsVisible=false;
        }
        originalClips=pose==null ? null : original;
        Orbit=pose;
        ++ViewpointVersion;
        InvalidateView(reset);
    }

    // Render options and visibility can invalidate the displayed pixels
    // and pending picks without changing which camera the view follows.
    private void InvalidateView(bool reset=true,bool deferEdit=false)
    {
        if (reset && Navigating) EndNavigation();
        if (reset) channel.SupersedeEdit(Settings.Style);
        SettingsChanged?.Invoke();
        ++CameraVersion;
        if (reset) epoch=CameraVersion;
        else if (Navigating) movingCamera=true;
        cut|=reset;
        ResetPicks();
        dirty=true;
        ClearFailure();
        if (deferEdit) ScheduleEdit();
        else Schedule();
    }
    private Pose? Camera()
    {
        if (!Loaded || Game) return null;
        if (Orbit!=null) return Orbit;
        var pose=Shown.Camera;
        if (!ViewState.CanStore(pose)) return null;
        var forward=Vector3.Normalize(pose.Target-pose.Eye);
        float depth=Vector3.Dot(-pose.Eye,forward);
        var pivot=pose with {Target=pose.Eye+forward*(depth<.2f ? 5 : depth)};
        return ViewState.CanStore(pivot) ? pivot : pose;
    }
    internal void FrameSelected()
    {
        if (disposed || Game || session.Selection.Count==0) return;
        // A restored orbit already has a usable lens. A new Scene needs
        // its first presentation to supply the default camera.
        if (!Loaded && Orbit==null)
        {
            FrameWhenLoaded();
            return;
        }
        if ((Orbit ?? Camera()) is not Pose pose) return;
        var project=session.Project;
        (Pose Camera,ViewClips Clips)? fit;
        lock (session.Tools.Commands)
        {
            var state=project.State;
            var revision=state.Revision;
            // A selected light or empty subtree contributes its origin. Resolve
            // those once for all planes while this revision is pinned.
            Dictionary<ulong,Vector3>? origins=null;
            void IncludeOrigin(ulong id)=>(origins??=[]).Add(id,project.Find(id).World.Translation);
            var roots=session.Selection;
            var tree=session.Tree;
            // A reparent or document change can precede the UI refresh.
            // Only collapse branches using the matching native outline.
            if (roots.Count>1 && session.State.Revision.Generation==revision.Generation &&
                Outline.Read(project).Outline==tree.Version.Outline)
            {
                var ranks=roots.Select(id=>tree.Rank(tree.Objects.Slot(id))).ToArray();
                roots=FrameBranches(ranks,tree.Objects.Count,rank=>
                {
                    var visit=tree.Order(rank);
                    var node=tree.At(visit.Slot);
                    return (node.Id,visit.Depth,node.Mesh);
                },IncludeOrigin,state.Playing ? id=>project.Bounds(revision,id,descendants:false).HasGeometry : null);
            }
            (Vector3 Min,Vector3 Max) Measure(Matrix4x4 axes)
            {
                var min=new Vector3(float.MaxValue);
                var max=new Vector3(float.MinValue);
                foreach (var id in roots)
                {
                    if (origins?.ContainsKey(id)==true) continue;
                    var bounds=project.Bounds(revision,id,frame:axes);
                    if (!bounds.HasGeometry) {IncludeOrigin(id);continue;}
                    min=Vector3.Min(min,bounds.Minimum);
                    max=Vector3.Max(max,bounds.Maximum);
                }
                if (origins!=null)
                {
                    var inverse=Matrix4x4.Transpose(axes);
                    foreach (var origin in origins.Values)
                    {
                        var point=Vector3.TransformNormal(origin-axes.Translation,inverse);
                        min=Vector3.Min(min,point);
                        max=Vector3.Max(max,point);
                    }
                }
                return (min,max);
            }
            fit=FitSelection(pose,(float)renderWidth/renderHeight,Settings.Parallel,Measure);
        }
        if (fit is not {} shot || !SetDistance(shot.Camera,shot.Clips.Near,shot.Clips.Far,reset:true))
            session.Report("Selection is outside the Scene camera range. The previous view is unchanged.");
    }

    private static Vector2 Cursor(Point point)=>new((float)point.X,(float)point.Y);
    internal int ButtonAt(Point point)=>ControlAt(point)?.Action ?? 0;
    internal UiControl? ControlAt(Point point)
    {
        if (!Game || !Loaded || !session.State.Playing || Displayed!=CameraVersion ||
            Shown.Stamp.Generation!=session.Project.State.Revision.Generation) return null;
        var uv=UV(point);
        if (!(uv.X>=0 && uv.Y>=0 && uv.X<1 && uv.Y<1)) return null;
        return UiTarget.Find(targets.AsSpan(0,buttons),renderWidth,renderHeight,uv.X*renderWidth,uv.Y*renderHeight);
    }

    private int gameButtons;
    private Vector2? priorPointer;
    private void GameMotion(Point point)
    {
        var current=UV(point);
        var scale=Math.Min(renderWidth/GameUI.Width,renderHeight/GameUI.Height);
        if (!(scale>0 && float.IsFinite(current.X) && float.IsFinite(current.Y))) return;
        var delta=(current-(priorPointer ?? current))*new Vector2(renderWidth/scale,renderHeight/scale);
        priorPointer=current;
        session.Player.Stream.Motion(current,delta);
    }
    // Avalonia can report a change to the second button of a chord as movement.
    // Reconcile all five states instead of inferring the release from the first press.
    internal static int MouseMask(PointerPointProperties p)=>
        (p.IsLeftButtonPressed ? 1 : 0)|(p.IsMiddleButtonPressed ? 2 : 0)|(p.IsRightButtonPressed ? 4 : 0)|
        (p.IsXButton1Pressed ? 8 : 0)|(p.IsXButton2Pressed ? 16 : 0);

    private void GameButtons(int next,Point point)
    {
        int changed=gameButtons^next;
        for (int i=0;i<5;i++)
        {
            int bit=1<<i;
            if ((changed&bit)==0) continue;
            bool down=(next&bit)!=0;
            session.Player.Stream.Pointer(Shown.Stamp.Generation,i+1,down,
                i==0 && down ? ControlAt(point) : null);
        }
        gameButtons=next;
    }

    private void ReleaseGamePointer()
    {
        if (!Game) return;
        if (Capturing && gameButtons!=0) GameButtons(0,default);
        gameButtons=0;
    }

    private void DownPointer(object? sender,PointerPressedEventArgs e)
    {
        if (navigationPointer!=null || gesture!=null || boxStart!=null) {e.Handled=true;return;}
        suppressSceneMenu=false;
        if (motion.Count!=0) StopMotion();
        Area.Focus();
        var anchor=e.GetPosition(Area);
        var props=e.GetCurrentPoint(Area).Properties;
        var region=Region();
        if (!Loaded || !region.Contains(anchor) || anchor.X>=region.Right || anchor.Y>=region.Bottom) return;
        var uv=new Vector2((float)((anchor.X-region.X)/region.Width),(float)((anchor.Y-region.Y)/region.Height));
        if (PickingSurface)
        {
            e.Handled=true;
            if (awaitingSurface && props.IsLeftButtonPressed) _=session.TryAsync(()=>AimAt(uv));
            else CancelAim();
            return;
        }
        if (Game)
        {
            CaptureGame();
            if (!Capturing || !session.Player.Stream.Running || Displayed!=CameraVersion ||
                Shown.Stamp.Generation!=session.Project.State.Revision.Generation) return;
            GameMotion(anchor);
            GameButtons(MouseMask(props),anchor);
        }
        // Resolve camera modifiers before picking, snapping or hit-testing a handle.
        else if (BeginNavigation(e,props,anchor)) {e.Handled=true;return;}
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
            else if (Settings.Handles && overlay.Hit(Cursor(anchor)) is int axis)
            {
                session.Try(()=>
                {
                    lock (session.Tools.Commands)
                    {
                        if (Shown.Stamp!=session.Project.State.Revision) return;
                        var targets=new TransformSelection(session,Mode);
                        var item=targets.Active;
                        gesture=new(overlay.Camera,item,targets.Parent,Mode,axis,Cursor(anchor),Settings.LocalMove,targets.Objects.Length>1);
                        gestureTargets=targets;
                        preview=new(Shown.Stamp,item.Id,item.Local);
                        previewRoots=targets.Objects.Length>1 ? targets.Transform(Matrix4x4.Identity,Mode) : null;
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
        else return;
        e.Pointer.Capture(Area);
        e.Handled=true;
    }
    private void MovePointer(object? sender,PointerEventArgs e)
    {
        var current=e.GetPosition(Area);
        if (Game && Capturing)
        {
            GameMotion(current);
            if (gameButtons!=0) GameButtons(MouseMask(e.GetCurrentPoint(Area).Properties),current);
            return;
        }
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
                if (previewRoots!=null) previewRoots=gestureTargets!.Transform(gesture.WorldDelta,Mode);
                ++CameraVersion;
                dirty=true;
                Schedule();
                session.PreviewTransform(this,true);
            }
            return;
        }
        if (e.Pointer==navigationPointer)
        {
            MoveCamera(current,e.KeyModifiers);
            e.Handled=true;
        }
    }

    private void UpPointer(object? sender,PointerReleasedEventArgs e)
    {
        if (boxStart!=null) _=session.TryAsync(()=>BoxEnd(e.GetPosition(Area),extendPick));
        if (gesture!=null)
        {
            var targets=gestureTargets!;
            var poses=previewRoots ?? [preview];
            EndTransform();
            session.Try(()=>
            {
                var changes=targets.Changes(poses);
                if (changes.Length!=0)
                    session.Edit((tools,_)=>tools.TransformBatch(targets.Revision,changes));
            });
            Schedule();
        }
        if (Capturing)
        {
            var point=e.GetPosition(Area);
            GameMotion(point);
            GameButtons(MouseMask(e.GetCurrentPoint(Area).Properties),point);
            e.Handled=true;
            if (gameButtons!=0) return;
        }
        actionBox.IsVisible=false;
        e.Pointer.Capture(null);
    }
    private void CancelGesture()
    {
        EndNavigation();
        if (boxStart!=null) {boxStart=null;overlay.InvalidateVisual();}
        surfaceSnap=false;
        CancelAim();
        actionBox.IsVisible=false;
        if (gesture==null) return;
        EndTransform();
        Schedule();
    }
    internal void ReleaseInput()
    {
        if (Capturing)
        {
            gameButtons=0;
            priorPointer=null;
            session.InputOwner=null;
            session.Controllers?.Release();
            session.Player.Stream.Cancel();
            modeBox.IsVisible=false;
        }
        CancelGesture();
        // A key-up can go to the next window after focus leaves the Scene.
        untilKeyUp.Clear();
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
        // Gameplay and flight follow physical keys. Text, menus and shortcuts keep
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
        if (!Game && FlyKey(physical,down,e.KeyModifiers))
        {
            e.Handled=true;
            return;
        }
        if (!down) return;
        switch (e.Key)
        {
            case Key.Escape when gesture!=null || Navigating || boxStart!=null || surfaceSnap || PickingSurface: CancelGesture();break;
            default:return;
        }
        e.Handled=true;
    }
    internal static uint Source(Key key)=>key switch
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
            if (drawnCamera!=view.Displayed || handleObject==0 || handleObject!=view.session.Selection.LastOrDefault() ||
                !view.ShowsSelection(handleObject))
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
            Camera=new(view.Shown.Camera,Cursor(region.Center),(float)region.Height,view.Settings.Parallel,(float)region.Width);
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
                !view.ShowsSelection(s.Selection[^1])) return;
            SceneObject item;
            Tools.LightProfile profile=default;
            Matrix4x4 world;
            lock (s.Tools.Commands)
            {
                if (view.Shown.Stamp!=s.Project.State.Revision || !s.Tree.Objects.TryGetValue(s.Selection[^1],out _)) return;
                item=s.Project.Find(s.Selection[^1]);
                world=item.World;
                if (view.Settings.Guides && item.Light!=null)
                    profile=s.Tools.LampProfile(s.Tools.Status().Revision,item.Id);
                // Draw handles for the pixels on screen, even if a newer
                // pointer sample is already queued on the graphics worker.
                if (view.gesture!=null && view.shownPreview.Object==item.Id)
                    world=view.shownPreview.Local*(item.Parent==0 ? Matrix4x4.Identity : s.Project.Find(item.Parent).World);
            }
            DrawSelection(dc,item,world,profile);
            view.RecordedSelection(item.Id);
        }

        private void DrawSelection(DrawingContext dc,SceneObject item,Matrix4x4 world,Tools.LightProfile profile)
        {
            if (view.Settings.Guides) DrawGuides(dc,item,world,profile);
            if (view.Settings.Guides && view.Physics==null && item.Body is {} body)
                DrawCollider(dc,body.Shape,world,(body.Flags&BodyFlags.Sensor)!=0 ? SensorPen : DynamicPen);
            if (!view.Settings.Handles || view.PreviewId!=0) return;
            var pivot=world.Translation;
            if (!Camera.InRange(pivot)) return;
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
        progress.Stop();
        DetachCadence();
        ResetPicks();
        if (channel.Busy) channel.Request.Probe?.Stale();
        ReleaseInput();
        release.Stop();
        ExitFullScreen();
        session.Tick-=Schedule;
        session.LightingChanged-=LightChanged;
        session.ParticlesChanged-=ParticlesChanged;
        if (Game) session.TransformChanged-=GameTransformChanged;
        session.VisibilityChanged-=OnVisibility;
        session.SceneReplaced-=OnSceneReplaced;
        session.Changed-=OnChanged;
        ForgetComparison();
        queue.Release(channel);
        image.Release();
    }
}
