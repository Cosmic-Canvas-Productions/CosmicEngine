using System.Globalization;
using System.Numerics;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace Cosmic.Studio;

public partial class Shell
{
    private bool game, previousGame, cut=true, dirty=true, failed, deferredView;
    private ulong cameraVersion;
    private Revision last;
    private Pose? orbit;
    private DisplayFrame shown;
    private UiTarget[] displayedTargets=[];
    private int displayedButtons;
    private WriteableBitmap? bitmap;
    private Vector2? pick;
    private Revision pickStamp;
    private MouseButton? drag;
    private Point anchor;
    internal bool ImageReady => bitmap!=null;
    internal DisplayFrame CurrentFrame => shown;
    internal double DisplayMilliseconds { get; private set; }
    internal PlayStream SessionClock => player.Stream;
    private long lastStats;
    private bool statsPlaying;

    private void WireView()
    {
        BindHandles();
        SceneMode.Click += (_,_) => SetMode(false);
        GameMode.Click += (_,_) => { SetMode(true); Viewport.Focus(); };
        ResetView.Click += (_,_) => { SetMode(false); orbit=null; InvalidateCamera(true); };
        FocusObject.Click += (_,_) => FrameSelected();
        Viewport.SizeChanged += (_,_) => { CancelGesture(); SelectionRing(); };
        Viewport.MouseDown += PointerDown;
        Viewport.MouseMove += PointerMove;
        Viewport.MouseUp += PointerUp;
        Viewport.LostMouseCapture += (_,_) => { drag=null; CancelGesture(); };
        Viewport.LostKeyboardFocus += (_,_) => player.Stream.Cancel();
        Viewport.MouseWheel += (_,e) =>
        {
            if (gesture!=null || game && state.Playing) return;
            if (CursorPose() is not Pose pose) return;
            var diff = pose.Eye-pose.Target;
            float radius = Math.Clamp(diff.Length()*MathF.Exp(-e.Delta*.0013f),.15f,115);
            orbit = pose with { Eye=pose.Target+Vector3.Normalize(diff)*radius };
            InvalidateCamera(false);
            e.Handled=true;
        };
        SetMode(false);
    }

    private void Tint(Button button, bool active)
    {
        button.Background = active ? (Brush)FindResource("Rule") : Brushes.Transparent;
        button.Foreground = (Brush)FindResource(active ? "Mint" : "Soft");
    }

    private void SetMode(bool useGame)
    {
        CancelGesture();
        game=useGame;
        Tint(GameMode,game);
        Tint(SceneMode,!game);
        if (!game) player.Stream.Cancel();
        InvalidateCamera(true);
    }

    private void InvalidateCamera(bool reset)
    {
        cameraVersion++;
        SyncProbe();
        pick=null;
        cut |= reset;
        dirty = true;
        failed = false;
        SignalView();
        RequestView();
    }

    private void ScheduleView()
    {
        if (pick!=null && pickStamp!=state.Revision) pick=null;
        var probe=gesture==null && pick==null && query is { Submitted:false } read ? read : null;
        if (failed || (!dirty && last==state.Revision && !pick.HasValue && probe==null)) return;
        // A paused play_step can arrive before tick zero is presented.
        // Match a direct jump to a step reached via other paused ticks.
        // Keep real-time frames and orbit drags on the incremental path.
        bool snapshot=state.Playing && !player.Stream.Running && last!=state.Revision && probe==null;
        uint flags = (snapshot ? DisplayRequest.Snapshot : 0u) | (!game && orbit!=null ? DisplayRequest.Free : 0u) |
            (pick!=null || probe!=null ? DisplayRequest.Pick : 0u) | (cut ? DisplayRequest.Cut : 0u);
        var request = new DisplayRequest(ViewWidth,ViewHeight,flags,cut || snapshot ? 8u : state.Playing || drag!=null || gesture!=null || probe!=null ? 1u : 3u,
            orbit.GetValueOrDefault(),probe?.Point ?? pick.GetValueOrDefault());
        if (!renderer.Submit(new(request,state.Revision,cameraVersion,state.Playing,probe?.Id ?? 0,preview,game)))
        {
            deferredView=true;
            return;
        }
        deferredView=false;
        if (probe!=null) { probe.Submitted=true; return; }
        last=state.Revision;
        cut=false;
        dirty=false;
        pick=null;
    }

    private void Present(RenderWorker.Job job,DisplayFrame frame,uint[] pixels,double milliseconds)
    {
        if (closed) return;
        try { AcceptFrame(job,frame,pixels,milliseconds); }
        finally
        {
            SignalView();
            // The producer still owns this buffer until the callback
            // returns. Post one fresh submission using the latest state.
            if (deferredView || dirty) RequestView();
        }
    }

    private void AcceptFrame(RenderWorker.Job job,DisplayFrame frame,uint[] pixels,double milliseconds)
    {
        if (frame.Errors!=0) throw new InvalidOperationException("Vulkan validation reported a viewport error");
        if ((job.View!=cameraVersion && drag==null) || frame.Stamp.Generation!=state.Revision.Generation ||
            (!state.Playing && frame.Stamp!=state.Revision) ||
            (state.Playing && !player.Stream.Running &&
                (frame.Stamp!=state.Revision || job.Stamp!=frame.Stamp)))
        {
            dirty=true;
            return;
        }
        if (job.Probe!=0)
        {
            if (query is { } requestor && requestor.Id==job.Probe && job.Stamp==frame.Stamp)
                requestor.Result=frame.Picked;
            return;
        }
        var request = job.Request;
        int w=(int)request.Width,h=(int)request.Height;
        if (bitmap==null || bitmap.PixelWidth!=w || bitmap.PixelHeight!=h)
        {
            bitmap=new(w,h,96,96,PixelFormats.Bgr32,null);
            Screen.Source=bitmap;
        }
        frameCache=null;
        bitmap.WritePixels(new Int32Rect(0,0,w,h),pixels,w*4,0);
        Loading.Visibility=Visibility.Collapsed;
        shown=frame;
        displayedButtons=(request.Flags&DisplayRequest.Free)!=0 ? 0 : job.Targets.Length;
        if (displayedButtons!=0)
        {
            if (displayedTargets.Length<displayedButtons) displayedTargets=new UiTarget[GameUI.CommandLimit];
            job.Targets.Span.CopyTo(displayedTargets);
        }
        DisplayMilliseconds=milliseconds;
        displayedVersion=job.View;
        if (!state.Playing || !statsPlaying || !player.Stream.Running ||
            System.Diagnostics.Stopwatch.GetElapsedTime(lastStats).TotalMilliseconds>=125)
        {
            statsPlaying=state.Playing;
            lastStats=System.Diagnostics.Stopwatch.GetTimestamp();
            RenderStats.Text = state.Playing ? $"{w} × {h}    ·    {milliseconds:0.0} ms" :
                frame.HasCamera!=0 ? $"{w} × {h}    ·    Vulkan" : $"{w} × {h}    ·    No camera";
        }
        if ((request.Flags & DisplayRequest.Pick)!=0 && !job.Playing && job.View==cameraVersion &&
            job.Stamp==frame.Stamp && project.State.Revision==frame.Stamp)
            SelectObject(frame.Picked);
        SelectionRing();
        Presented?.Invoke();
    }

    private void ViewError(Exception error)
    {
        failed=true;
        deferredView=false;
        SignalView();
        Loading.Text="Viewport unavailable. Use Home to retry.";
        Loading.Visibility=Visibility.Visible;
        Error(error);
    }

    private Rect Region()
    {
        double w = Viewport.ActualWidth, h=Viewport.ActualHeight;
        double scale = Math.Min(w/16,h/9);
        return new Rect((w-scale*16)/2,(h-scale*9)/2,scale*16,scale*9);
    }

    private Pose? CursorPose()
    {
        if (bitmap==null) return null;
        if (game) SetMode(false);
        if (orbit!=null) return orbit;
        var pose=shown.Camera;
        var forward=Vector3.Normalize(pose.Target-pose.Eye);
        float distance=Vector3.Dot(-pose.Eye,forward);
        return pose with { Target=pose.Eye+forward*(distance<.2f ? 5 : distance) };
    }

    private void FrameSelected()=>Act(()=>
    {
        if (selected==0 || CursorPose() is not Pose pose) return;
        Vector3 center;
        float size;
        lock (tools.Commands)
        {
            var current=project.State;
            if (current.Selection!=selected) return;
            var world=project.Find(selected).World;
            VisualBounds bounds=default;
            try { bounds=project.Bounds(current.Revision,selected); }
            catch (InvalidOperationException failure)
            {
                // Older catalogs have no provider geometry in the editor.
                Note("Focus",failure.Message+"   ·   Using the object pivot");
            }
            if (bounds.HasGeometry)
            {
                center=bounds.Center;
                size=Vector3.Max(bounds.Maximum-center,center-bounds.Minimum).Length();
            }
            else
            {
                center=world.Translation;
                size=Math.Max(Vector3.TransformNormal(Vector3.UnitX,world).Length(),
                    Math.Max(Vector3.TransformNormal(Vector3.UnitY,world).Length(),
                             Vector3.TransformNormal(Vector3.UnitZ,world).Length()));
            }
        }
        // Keep the sphere enclosing all eight corners in view under
        // arbitrary camera rotation. Stay within the orbit control range.
        float distance=1.12f*size/MathF.Sin(pose.Fov*.5f);
        if (distance>115) Note("Focus","The selection exceeds the current zoom range.");
        float radius=Math.Clamp(distance,.25f,115);
        var eye=center+Vector3.Normalize(pose.Eye-pose.Target)*radius;
        if (!(Vector3.DistanceSquared(eye,center)>.0001f))
            throw new InvalidOperationException("The selected object is outside the camera's precision range.");
        orbit=pose with { Eye=eye,Target=center };
        InvalidateCamera(true);
    });

    private static uint MouseCode(MouseButton button) => button switch
    {
        MouseButton.Left=>512, MouseButton.Middle=>513, MouseButton.Right=>514,
        MouseButton.XButton1=>515, MouseButton.XButton2=>516, _=>0
    };

    internal int ButtonAt(Point position)
    {
        var region=Region();
        if (bitmap==null || displayedButtons==0 || region.Width<=0 || region.Height<=0 ||
            displayedVersion!=cameraVersion || shown.Stamp.Generation!=state.Revision.Generation) return 0;
        return UiTarget.Hit(displayedTargets.AsSpan(0,displayedButtons),bitmap.PixelWidth,bitmap.PixelHeight,
            (float)((position.X-region.X)*bitmap.PixelWidth/region.Width),
            (float)((position.Y-region.Y)*bitmap.PixelHeight/region.Height));
    }

    private void PointerDown(object sender,MouseButtonEventArgs e)
    {
        Viewport.Focus();
        if (gesture!=null) return;
        anchor=e.GetPosition(Viewport);
        if (state.Playing && game)
        {
            int action=e.ChangedButton==MouseButton.Left ? ButtonAt(anchor) : 0;
            if (action!=0)
            {
                player.Stream.Tap(shown.Stamp.Generation,action);
                e.Handled=true;
            }
            else player.Stream.Key(MouseCode(e.ChangedButton),true);
            Viewport.CaptureMouse();
        }
        else if (e.ChangedButton==MouseButton.Left && !state.Playing)
        {
            if (BeginGesture(Handles.CursorPoint(anchor)))
            {
                if (gesture!=null && !Viewport.CaptureMouse()) CancelGesture();
                e.Handled=true;
                return;
            }
            var r=Region();
            pickStamp=shown.Stamp;
            if (displayedVersion==cameraVersion && shown.Stamp==state.Revision && r.Contains(anchor) && anchor.X<r.Right && anchor.Y<r.Bottom)
            {
                pick=new((float)((anchor.X-r.X)/r.Width),(float)((anchor.Y-r.Y)/r.Height));
                RequestView();
            }
        }
        else if (e.ChangedButton is MouseButton.Right or MouseButton.Middle)
        {
            drag=e.ChangedButton;
            Viewport.CaptureMouse();
        }
        e.Handled=true;
    }

    private void PointerMove(object sender,MouseEventArgs e)
    {
        if (drag==null)
        {
            UpdateGesture(Handles.CursorPoint(e.GetPosition(Viewport)),Keyboard.Modifiers.HasFlag(ModifierKeys.Control));
            return;
        }
        if (CursorPose() is not Pose pose) return;
        var current=e.GetPosition(Viewport);
        var delta=current-anchor;
        anchor=current;
        var diff=pose.Eye-pose.Target;
        var forward=-Vector3.Normalize(diff);
        var right=Vector3.Normalize(Vector3.Cross(forward,pose.Up));
        var up=Vector3.Cross(right,forward);
        if (drag==MouseButton.Middle || Keyboard.Modifiers.HasFlag(ModifierKeys.Shift))
        {
            var pan=(-right*(float)delta.X+up*(float)delta.Y)*diff.Length()*
                (2*MathF.Tan(pose.Fov*.5f)/(float)Math.Max(Region().Height,1));
            orbit=pose with { Eye=pose.Eye+pan,Target=pose.Target+pan };
        }
        else
        {
            var yaw=Quaternion.CreateFromAxisAngle(Vector3.UnitY,(float)-delta.X*.008f);
            var pitch=Quaternion.CreateFromAxisAngle(right,(float)-delta.Y*.008f);
            var offset=Vector3.Transform(diff,yaw*pitch);
            if (MathF.Abs(Vector3.Normalize(offset).Y)>.998f) return;
            orbit=pose with { Eye=pose.Target+offset,Up=Vector3.UnitY };
        }
        InvalidateCamera(false);
    }

    private void PointerUp(object sender,MouseButtonEventArgs e)
    {
        if (gesture!=null && e.ChangedButton==MouseButton.Left) CommitGesture();
        player.Stream.Key(MouseCode(e.ChangedButton),false);
        if (drag==e.ChangedButton) { drag=null; dirty=true; RequestView(); }
        if (e.LeftButton!=MouseButtonState.Pressed && e.RightButton!=MouseButtonState.Pressed &&
            e.MiddleButton!=MouseButtonState.Pressed && e.XButton1!=MouseButtonState.Pressed &&
            e.XButton2!=MouseButtonState.Pressed) Viewport.ReleaseMouseCapture();
    }

    private static uint Source(Key key) => key switch
    {
        >=Key.A and <=Key.Z => 4u+(uint)(key-Key.A),
        >=Key.D1 and <=Key.D9 => 30u+(uint)(key-Key.D1),
        Key.D0=>39,Key.Return=>40,Key.Back=>42,Key.Tab=>43,Key.Space=>44,
        Key.OemMinus=>45,Key.OemPlus=>46,Key.OemOpenBrackets=>47,Key.OemCloseBrackets=>48,Key.OemBackslash=>49,
        Key.OemSemicolon=>51,Key.OemQuotes=>52,Key.OemTilde=>53,Key.OemComma=>54,Key.OemPeriod=>55,Key.OemQuestion=>56,
        Key.CapsLock=>57, >=Key.F1 and <=Key.F12 => 58u+(uint)(key-Key.F1),
        Key.Insert=>73,Key.Home=>74,Key.PageUp=>75,Key.Delete=>76,Key.End=>77,Key.PageDown=>78,
        Key.Right=>79,Key.Left=>80,Key.Down=>81,Key.Up=>82,
        Key.LeftCtrl=>224,Key.LeftShift=>225,Key.LeftAlt=>226,Key.RightCtrl=>228,Key.RightShift=>229,Key.RightAlt=>230,
        _=>0
    };

    private void OnKeyDown(object sender,KeyEventArgs e)
    {
        var key=e.Key==Key.System ? e.SystemKey : e.Key;
        if (key==Key.F4 && Keyboard.Modifiers.HasFlag(ModifierKeys.Alt)) return;
        if (key==Key.Q && Keyboard.Modifiers==(ModifierKeys.Control|ModifierKeys.Shift) && gesture==null)
        {
            if (!e.IsRepeat) OpenProbe();
            e.Handled=true;
            return;
        }
        if (key==Key.P && Keyboard.Modifiers==(ModifierKeys.Control|ModifierKeys.Shift) && gesture==null)
        {
            if (!e.IsRepeat) OpenTiming();
            e.Handled=true;
            return;
        }
        if (FileKey(key,e.IsRepeat)) { e.Handled=true; return; }
        if (SceneTree.IsKeyboardFocusWithin && Keyboard.Modifiers==ModifierKeys.None && NavigateBranch(key))
        {
            e.Handled=true;
            return;
        }
        if (Keyboard.FocusedElement is TextBox && key!=Key.F5) return;
        if (e.IsRepeat && key is Key.F5 or Key.F6 or Key.F7 or Key.Escape) return;
        if (gesture!=null)
        {
            if (key==Key.Escape) CancelGesture();
            e.Handled=true;
            return;
        }
        if (key==Key.F5 && Play.IsEnabled) Begin();
        else if (key==Key.F7 && state.Playing) { if (player.Stream.Running) PausePlay(); else Begin(); }
        else if (key==Key.F6 && Step.IsEnabled) Single();
        else if (key==Key.Escape && state.Playing) End();
        else if (state.Playing && game && Viewport.IsKeyboardFocusWithin)
        {
            if (!e.IsRepeat) player.Stream.Key(Source(key),true);
        }
        else if (!state.Playing && Keyboard.Modifiers==ModifierKeys.None && key is Key.Q or Key.W or Key.E or Key.R)
            Choose(key switch { Key.W=>Tool.Move, Key.E=>Tool.Rotate, Key.R=>Tool.Scale, _=>Tool.Select });
        else if (key==Key.F && Keyboard.Modifiers==ModifierKeys.None) FrameSelected();
        else if (key==Key.Home && !SceneTree.IsKeyboardFocusWithin) { orbit=null; InvalidateCamera(true); }
        else if (!state.Playing && key==Key.Insert && Keyboard.Modifiers==ModifierKeys.None)
        {
            if (!e.IsRepeat) Create(false);
        }
        else if (!state.Playing && key==Key.Delete && selected!=0) Remove();
        else if (!state.Playing && Keyboard.Modifiers==ModifierKeys.Control)
        {
            if (key==Key.Z && Undo.IsEnabled) Change(() => tools.Undo(stamp.Revision),"Undid edit");
            else if (key==Key.Y && Redo.IsEnabled) Change(() => tools.Redo(stamp.Revision),"Redid edit");
            else if (key==Key.D && selected!=0) Change(() => tools.Duplicate(stamp.Revision,Number(selected)),"Duplicated subtree");
            else if (key==Key.F) { Search.Focus(); Search.SelectAll(); }
            else return;
        }
        else return;
        e.Handled=true;
    }

    private void OnKeyUp(object sender,KeyEventArgs e)
    {
        player.Stream.Key(Source(e.Key==Key.System ? e.SystemKey : e.Key),false);
        if (state.Playing && game && Viewport.IsKeyboardFocusWithin) e.Handled=true;
    }
}
