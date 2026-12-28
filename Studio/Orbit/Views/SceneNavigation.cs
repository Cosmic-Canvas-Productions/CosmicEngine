using System.Diagnostics;
using System.Numerics;

namespace Cosmic.Studio;

internal sealed partial class WorldView
{
    // A drag owns its pivot until release. Movement keys only translate
    // the camera, so releasing W cannot turn a look into an orbit.
    private enum CameraGesture { None,Look,Orbit,Pan,Zoom }
    private CameraGesture cameraGesture;
    private IPointer? navigationPointer;
    internal RelativeMouse? RotationInput {get;private set;}
    private bool suppressSceneMenu;
    private Point lastPointer;
    private Avalonia.Vector initialDelta;
    private double yaw,pitch;
    private float focusDistance;
    private readonly HashSet<Key> motion=[];
    private readonly HashSet<Key> untilKeyUp=[];
    private readonly DispatcherTimer navigation=new(){Interval=TimeSpan.FromMilliseconds(8)};
    private long movement;
    private bool fast,movingCamera;
    internal bool Flying=>cameraGesture==CameraGesture.Look;
    private bool Navigating=>navigationPointer!=null || motion.Count!=0;
    private float TravelSpeed=>Settings.Speed*(fast ? 4 : 1);

    private bool BeginNavigation(PointerPressedEventArgs e,PointerPointProperties buttons,Point at)
    {
        bool alt=e.KeyModifiers.HasFlag(KeyModifiers.Alt);
        var mode=buttons.IsMiddleButtonPressed ? CameraGesture.Pan :
            buttons.IsRightButtonPressed ? (alt ? CameraGesture.Zoom :
                Settings.Parallel ? CameraGesture.Orbit : CameraGesture.Look) :
            alt && buttons.IsLeftButtonPressed ? (e.KeyModifiers.HasFlag(KeyModifiers.Control) ?
                CameraGesture.Pan : CameraGesture.Orbit) : CameraGesture.None;
        if (mode==CameraGesture.None || Camera() is not Pose pose) return false;
        suppressSceneMenu=alt || !buttons.IsRightButtonPressed;
        initialDelta=default;
        cameraGesture=mode;
        navigationPointer=e.Pointer;
        lastPointer=at;
        fast=e.KeyModifiers.HasFlag(KeyModifiers.Shift);
        if (mode is CameraGesture.Look or CameraGesture.Orbit)
        {
            var forward=Vector3.Normalize(pose.Target-pose.Eye);
            // Top and bottom views have no horizontal forward vector.
            // Their screen right still determines the heading.
            var right=Vector3.Cross(forward,pose.Up);
            var horizontal=Math.Sqrt(forward.X*forward.X+forward.Z*forward.Z);
            yaw=horizontal<1e-6 ? Math.Atan2(right.Z,right.X) : Math.Atan2(forward.X,-forward.Z);
            pitch=Math.Atan2(forward.Y,horizontal);
            focusDistance=Vector3.Distance(pose.Target,pose.Eye);
        }
        e.Pointer.Capture(Area);
        if (e.Pointer.Type==PointerType.Mouse && mode is CameraGesture.Look or CameraGesture.Orbit)
            RotationInput=RelativeMouse.TryStart(Area,delta=>ApplyMotion(delta,KeyModifiers.None));
        ShowNavigation();
        return true;
    }

    private void MoveCamera(Point current,KeyModifiers modifiers)
    {
        var delta=current-lastPointer;
        lastPointer=current;
        if (RotationInput?.Turning!=true) ApplyMotion(delta,modifiers);
    }

    private void ApplyMotion(Avalonia.Vector delta,KeyModifiers modifiers)
    {
        if (!suppressSceneMenu)
        {
            // Tolerate a small tremor on a menu click. Apply the full travel
            // once a right drag starts, including its first two logical pixels.
            initialDelta+=delta;
            if (initialDelta.Length<2) return;
            delta=initialDelta;
        }
        delta*=NavigationSensitivity;
        if (delta==default || !double.IsFinite(delta.X) || !double.IsFinite(delta.Y) || Camera() is not Pose pose) return;
        suppressSceneMenu=true;
        switch (cameraGesture)
        {
            case CameraGesture.Pan:
                var forward=Vector3.Normalize(pose.Target-pose.Eye);
                var right=Vector3.Normalize(Vector3.Cross(forward,pose.Up));
                var up=Vector3.Cross(right,forward);
                float units=pose.ImageHeight((float)renderWidth/renderHeight,Vector3.Distance(pose.Eye,pose.Target))/
                    (float)Math.Max(Region().Height,1);
                TranslateCamera(pose,(-right*(float)delta.X+up*(float)delta.Y)*units);
                break;
            case CameraGesture.Zoom:
                Zoom(pose,(delta.Y-delta.X)*.008*(modifiers.HasFlag(KeyModifiers.Shift) ? 3 : 1));
                break;
            case CameraGesture.Look:
            case CameraGesture.Orbit:
                // Quarter-degree per logical pixel at the default sensitivity.
                // Keep yaw responsive at the poles and never roll past vertical.
                const double turn=Math.PI/720,limit=Math.PI/2;
                yaw+=delta.X*turn;
                pitch=Math.Clamp(pitch-delta.Y*turn,-limit,limit);
                var (sinY,cosY)=Math.SinCos(yaw);
                var (sinP,cosP)=Math.SinCos(pitch);
                var direction=new Vector3((float)(sinY*cosP),(float)sinP,(float)(-cosY*cosP));
                var vertical=new Vector3((float)(-sinY*sinP),(float)cosP,(float)(cosY*sinP));
                var offset=direction*focusDistance;
                Navigate(Flying ? pose with {Target=pose.Eye+offset,Up=vertical} :
                    pose with {Eye=pose.Target-offset,Up=vertical});
                break;
        }
    }

    // Finite translation can round the eye and target to the same float.
    // Leave the last valid frame navigable when a drag reaches that limit.
    private void Navigate(Pose next)
    {
        if (next!=Orbit && ViewState.CanStore(next,originalClips)) SetCamera(next,false,originalClips);
    }

    private (Revision Stamp,ulong Viewpoint,ulong[] Selection)? pendingFrameSelection;
    private void FrameWhenLoaded()
    {
        // A model can be activated while the Scene tab is hidden. Keep only
        // the latest request and let normal tab attachment start rendering.
        if (pendingFrameSelection==null) Presented+=FrameAfterLoad;
        pendingFrameSelection=(session.State.Revision,ViewpointVersion,session.Selection.ToArray());
    }

    private void FrameAfterLoad(WorldView view)
    {
        Presented-=FrameAfterLoad;
        var saved=pendingFrameSelection;
        pendingFrameSelection=null;
        if (saved is {} request && request.Viewpoint==ViewpointVersion && request.Stamp==Shown.Stamp &&
            session.Selection.SequenceEqual(request.Selection))
            session.Try(FrameSelected);
    }

    // Visit each selected branch once in hierarchy order. A selected child
    // with geometry is already enclosed by its ancestor. An empty child's
    // origin still contributes, even when a sibling has a mesh.
    internal static List<ulong> FrameBranches(int[] ranks,int count,
        Func<int,(ulong Id,int Depth,bool Mesh)> at,Action<ulong> empty,Func<ulong,bool>? visible=null)
    {
        Array.Sort(ranks);
        List<ulong> roots=[];
        var pending=new Stack<(ulong Id,int Depth)>();
        int next=0;
        while (next<ranks.Length)
        {
            int rank=ranks[next++];
            var root=at(rank);
            roots.Add(root.Id);
            while (++rank<count && (next<ranks.Length || pending.Count!=0))
            {
                var row=at(rank);
                while (pending.TryPeek(out var parent) && parent.Depth>=row.Depth)
                    empty(pending.Pop().Id);
                if (row.Depth<=root.Depth) break;
                if (next<ranks.Length && ranks[next]==rank)
                {
                    ++next;
                    pending.Push((row.Id,row.Depth));
                }
                // Every unresolved selected ancestor contains this mesh.
                if (pending.Count!=0 && row.Mesh && (visible==null || visible(row.Id))) pending.Clear();
            }
        }
        while (pending.TryPop(out var remaining)) empty(remaining.Id);
        return roots;
    }

    // Measure the actual mesh hierarchy in each requested rigid frame.
    // Rotating the world's enclosing box invents corners between distant objects.
    internal static (Pose Camera,ViewClips Clips)? FitSelection(Pose pose,float aspect,bool parallel,
        Func<Matrix4x4,(Vector3 Min,Vector3 Max)> measure)
    {
        const double margin=1.08;
        var (min,max)=measure(Matrix4x4.Identity);
        var center=min*.5f+max*.5f;
        var extent=Vector3.Max(max-center,center-min);
        static float Largest(Vector3 v)=>Math.Max(v.X,Math.Max(v.Y,v.Z));
        if (!(Largest(Vector3.Abs(center))<=ViewState.CoordinateLimit)) return null;
        // The native bounds API uses rigid-body frames. Rebase nearby objects
        // before projection, then account for any remaining offset on large maps.
        var limit=new Vector3(PhysicsLimits.Position);
        var origin=Vector3.Clamp(center,-limit,limit);
        (Vector3 Min,Vector3 Max) Relative(Matrix4x4 axes)
        {
            var (first,last)=measure(axes);
            var pivot=Vector3.TransformNormal(center-origin,Matrix4x4.Transpose(axes));
            return (first-pivot,last-pivot);
        }
        var back=Vector3.Normalize(pose.Eye-pose.Target);
        var right=Vector3.Normalize(Vector3.Cross(pose.Up,back));
        var up=Vector3.Normalize(Vector3.Cross(back,right));
        right=Vector3.Normalize(Vector3.Cross(up,back));
        var camera=Matrix4x4.CreateWorld(origin,-back,up);
        var (low,high)=Relative(camera);
        double gate=pose.Fit(aspect),tangent=MathF.Tan(.5f*pose.Fov);
        if (!(gate>0 && double.IsFinite(gate) && tangent>0 && aspect>0)) return null;
        // Leave room for narrowing the eye to scene coordinates, including
        // a selection smaller than one representable step at its pivot.
        float scale=Largest(Vector3.Max(Vector3.Abs(min),Vector3.Abs(max)));
        double accuracy=Math.Max(2e-10,4*(MathF.BitIncrement(scale)-scale));
        double clearance=Math.Max(accuracy,.01*Largest(extent));
        double distance=Math.Max(0,high.Z)+clearance;
        double maximum=OrbitLimit(center,back);
        float height=0;
        if (parallel || pose.OrthographicHeight>0)
        {
            var half=Vector3.Max(-low,high);
            double span=Math.Max(half.X/aspect,half.Y);
            // A point or an end-on line has no projected area.
            if (span==0) span=half.Z>0 ? half.Z : 1;
            height=(float)(2*(margin*span+accuracy)/gate);
            if (!(height>0)) return null;
            // Orthographic zoom is independent of depth and field of view.
            distance=Math.Max(distance,Math.Min(span,maximum));
        }
        else if (min==max)
        {
            // Cameras, lights and empty objects still need a useful orbit.
            distance=Math.Max(distance,Math.Min(maximum,margin/(tangent*gate*Math.Min(1,aspect))));
        }
        else
        {
            // For every point p relative to the pivot we need
            // distance >= dot(p,back) + margin*abs(dot(p,axis))/tan(halfFov).
            // Measuring the two plane normals keeps each lateral extreme
            // paired with its own depth, even across a sparse hierarchy.
            double Required(Vector3 axis,Vector3 vertical,double slope)
            {
                double weight=margin/slope;
                double length=Math.Sqrt(1+weight*weight);
                var depth=back*(float)(1/length);
                var side=axis*(float)(weight/length);
                double Plane(Vector3 normal)=>Relative(Matrix4x4.CreateWorld(origin,-normal,vertical)).Max.Z;
                return (Math.Max(Plane(depth+side),Plane(depth-side))+accuracy)*length;
            }
            distance=Math.Max(distance,Required(right,up,tangent*gate*aspect));
            distance=Math.Max(distance,Required(up,right,tangent*gate));
        }
        if (distance>maximum) return null;
        var bound=new Vector3(ViewState.CoordinateLimit);
        var eye=Vector3.Clamp(center+back*(float)distance,-bound,bound);
        var framed=pose with {Eye=eye,Target=center,OrthographicHeight=height};
        if (!ViewState.CanStore(framed)) return null;
        return (framed,new((float)(.5*(distance-high.Z)),(float)(1.2*(distance-low.Z))));
    }

    private bool SetDistance(Pose pose,float near,float far,bool reset)
    {
        var planes=originalClips ?? new ViewClips(pose.NearClip,pose.FarClip);
        var next=pose with {NearClip=Math.Min(planes.Near,near),FarClip=Math.Max(planes.Far,far)};
        ViewClips? original=next.NearClip==planes.Near && next.FarClip==planes.Far ? null : planes;
        if (!ViewState.CanStore(next,original)) return false;
        // A Scene following an authored camera can already have an
        // orthographic lens while the free-camera toolbar is perspective.
        bool adoptProjection=next.OrthographicHeight>0 && !Settings.Parallel;
        if (adoptProjection) Settings=Settings with {Parallel=true};
        SetCamera(next,reset,original);
        if (adoptProjection) Toolbar();
        return true;
    }

    private static double OrbitLimit(Vector3 pivot,Vector3 axis)
    {
        // Limit travel along the orbit ray, keeping the selected pivot fixed.
        const float bound=ViewState.CoordinateLimit;
        double maximum=double.PositiveInfinity;
        for (int i=0;i<3;i++)
        {
            if (axis[i]==0) continue;
            double end=axis[i]>0 ? bound : -bound;
            maximum=Math.Min(maximum,(end-pivot[i])/axis[i]);
        }
        return maximum;
    }

    private void Zoom(Pose pose,double amount)
    {
        if (!double.IsFinite(amount)) return;
        var offset=pose.Eye-pose.Target;
        float old=offset.Length();
        var axis=offset/old;
        const float bound=ViewState.CoordinateLimit;
        double maximum=OrbitLimit(pose.Target,axis);
        // Keep sub-unit models usable. The smallest representable movement
        // depends on the pivot's coordinates and the native direction test.
        var pivot=Vector3.Abs(pose.Target);
        float scale=Math.Max(pivot.X,Math.Max(pivot.Y,pivot.Z));
        float minimum=Math.Max(MathF.BitIncrement(1e-10f),MathF.BitIncrement(scale)-scale);
        float radius=(float)Math.Clamp(old*Math.Exp(amount),Math.Min(old,minimum),Math.Max(old,maximum));
        if (radius==old) return;
        var eye=Vector3.Clamp(pose.Target+axis*radius,new(-bound),new(bound));
        var next=pose with {Eye=eye,OrthographicHeight=pose.OrthographicHeight*(radius/old)};
        SetDistance(next,.25f*radius,2*radius,reset:false);
    }

    private void CameraWheel(object? sender,PointerWheelEventArgs e)
    {
        if (gesture!=null || boxStart!=null || e.Delta.Y==0 || Camera() is not Pose pose) return;
        if (Flying)
        {
            suppressSceneMenu=true;
            // Four wheel notches double the speed. Keep fractional wheel input
            // and the per-view speed when the mouse is released.
            float speed=Math.Clamp(Settings.Speed*(float)Math.Pow(2,e.Delta.Y/4),.01f,500f);
            if (speed!=Settings.Speed)
            {
                Settings=Settings with {Speed=speed};
                SettingsChanged?.Invoke();
                ShowNavigation();
            }
        }
        else if (navigationPointer==null)
            Zoom(pose,-e.Delta.Y*NavigationSensitivity*.16*(e.KeyModifiers.HasFlag(KeyModifiers.Shift) ? 3 : 1));
        e.Handled=true;
    }

    private void ShowNavigation()
    {
        if (Game || PreviewId!=0) return;
        modeText.Text=cameraGesture switch
        {
            CameraGesture.Look=>$"Fly   {TravelSpeed:0.##} m/s   ·   Wheel adjusts speed",
            CameraGesture.Pan=>"Pan",
            CameraGesture.Zoom=>"Zoom",
            CameraGesture.Orbit=>"Orbit",
            _=>$"Move   {TravelSpeed:0.##} m/s"
        };
        modeBox.IsVisible=true;
    }

    private void ReleaseNavigation(object? sender,PointerReleasedEventArgs e)
    {
        if (navigationPointer!=null && navigationPointer==e.Pointer) EndNavigation(released:true);
        if (e.InitialPressMouseButton==MouseButton.Right && suppressSceneMenu) e.Handled=true;
    }

    private void EndNavigation(bool released=false)
    {
        var pointer=navigationPointer;
        if (released) RotationInput?.Flush();
        RotationInput?.Dispose();
        RotationInput=null;
        if (pointer!=null && !released) suppressSceneMenu=true;
        navigationPointer=null;
        cameraGesture=CameraGesture.None;
        StopMotion();
        if (pointer?.Captured==Area) pointer.Capture(null);
    }
    private void StopMotion()
    {
        // The mouse can be released before W. Its keyboard auto-repeat
        // must not switch tools or restart a cancelled arrow-key move.
        foreach (var key in motion) untilKeyUp.Add(key);
        motion.Clear();
        navigation.Stop();
        fast=false;
        if (PreviewId==0 && !Game) modeBox.IsVisible=false;
        if (!movingCamera) return;
        movingCamera=false;
        if (disposed || session.State.Playing || Settings.Shading!=Shading.Lit) return;
        // Settle the final viewpoint even if the last moving frame already
        // arrived. Defer scheduling until capture and key handling finish.
        epoch=++CameraVersion;
        dirty=true;
        Dispatch.UIThread.Post(Schedule,DispatcherPriority.Render);
    }

    private bool FlyKey(Key key,bool down,KeyModifiers modifiers)
    {
        if (untilKeyUp.Contains(key))
        {
            if (!down) untilKeyUp.Remove(key);
            return true;
        }
        if (!Area.IsFocused || gesture!=null || boxStart!=null) return false;
        if (key is Key.LeftShift or Key.RightShift)
        {
            if (!Flying && motion.Count==0) return false;
            if (fast!=down) {fast=down;ShowNavigation();}
            return true;
        }
        bool arrow=key is Key.Up or Key.Down or Key.Left or Key.Right;
        if (!arrow && key is not (Key.W or Key.A or Key.S or Key.D or Key.Q or Key.E)) return false;
        if (!Flying)
        {
            if (navigationPointer!=null) return true;
            if (!arrow || Settings.Parallel || (down && (modifiers&~KeyModifiers.Shift)!=0)) return false;
        }
        if (!down)
        {
            if (motion.Remove(key) && motion.Count==0)
            {
                navigation.Stop();
                if (!Flying) StopMotion();
            }
        }
        else if (motion.Add(key) && !navigation.IsEnabled)
        {
            if (Flying) suppressSceneMenu=true;
            fast|=modifiers.HasFlag(KeyModifiers.Shift);
            movement=Stopwatch.GetTimestamp();
            navigation.Start();
            ShowNavigation();
        }
        return true;
    }

    private void TranslateCamera(Pose pose,Vector3 shift)=>
        Navigate(pose with {Eye=pose.Eye+shift,Target=pose.Target+shift});

    private void Fly()
    {
        if (Camera() is not Pose pose || !Area.IsFocused) {EndNavigation();return;}
        long now=Stopwatch.GetTimestamp();
        float elapsed=Math.Min(.05f,(float)Stopwatch.GetElapsedTime(movement,now).TotalSeconds);
        movement=now;
        int Axis(Key plus,Key minus,Key alternatePlus=Key.None,Key alternateMinus=Key.None)=>
            (motion.Contains(plus) || motion.Contains(alternatePlus) ? 1 : 0)-
            (motion.Contains(minus) || motion.Contains(alternateMinus) ? 1 : 0);
        var forward=Vector3.Normalize(pose.Target-pose.Eye);
        var right=Vector3.Normalize(Vector3.Cross(forward,pose.Up));
        var up=Vector3.Cross(right,forward);
        var direction=forward*Axis(Key.W,Key.S,Key.Up,Key.Down)+right*Axis(Key.D,Key.A,Key.Right,Key.Left)+up*Axis(Key.E,Key.Q);
        if (direction.LengthSquared()<.1f) return;
        TranslateCamera(pose,Vector3.Normalize(direction)*(elapsed*TravelSpeed));
    }
}
