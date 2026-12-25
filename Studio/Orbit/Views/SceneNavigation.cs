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

    private bool SetDistance(Pose pose,float near,float far,bool reset)
    {
        var planes=originalClips ?? new ViewClips(pose.NearClip,pose.FarClip);
        var next=pose with {NearClip=Math.Min(planes.Near,near),FarClip=Math.Max(planes.Far,far)};
        ViewClips? original=next.NearClip==planes.Near && next.FarClip==planes.Far ? null : planes;
        if (!ViewState.CanStore(next,original)) return false;
        SetCamera(next,reset,original);
        return true;
    }

    private void Zoom(Pose pose,double amount)
    {
        if (!double.IsFinite(amount)) return;
        var offset=pose.Eye-pose.Target;
        float old=offset.Length();
        var axis=offset/old;
        // Limit travel along the orbit ray, keeping the selected pivot fixed.
        const float bound=ViewState.CoordinateLimit;
        double maximum=double.PositiveInfinity;
        for (int i=0;i<3;i++)
        {
            if (axis[i]==0) continue;
            double end=axis[i]>0 ? bound : -bound;
            maximum=Math.Min(maximum,(end-pose.Target[i])/axis[i]);
        }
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
