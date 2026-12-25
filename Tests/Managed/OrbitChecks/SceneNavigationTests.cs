using System.Numerics;
using System.Text.Json;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.VisualTree;
using Cosmic.Studio;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static async Task SceneNavigation(StudioWindow host)
    {
        var scene=host.Scene;
        var s=host.Session;
        var revision=s.Project.State.Revision;
        var results=new List<object>();
        var output=Path.Combine(s.Options.Check!,"Navigation.json");
        var home=new Pose(new(0,0,9),Vector3.Zero,Vector3.UnitY,.8f);
        var right=new Mouse(scene.Area,MouseButton.Right);
        var left=new Mouse(scene.Area,MouseButton.Left);
        var middle=new Mouse(scene.Area,MouseButton.Middle);
        Pose Camera()=>scene.ActiveCamera!.Value;
        static Vector3 Direction(Pose p)=>Vector3.Normalize(p.Target-p.Eye);
        static float Distance(Pose p)=>Vector3.Distance(p.Target,p.Eye);
        async Task Rendered()
        {
            await Until(()=>scene.Failed || scene.Loaded && scene.Displayed==scene.CameraVersion &&
                scene.Shown.Stamp==s.Project.State.Revision,"Scene camera frame did not arrive.");
            Require(!scene.Failed,"Scene failed while navigating.");
            await Flush();
        }
        void Record(string step,Pose start)
        {
            var end=Camera();
            var direction=Direction(end);
            results.Add(new{step,eyeTravel=Vector3.Distance(start.Eye,end.Eye),pivotTravel=Vector3.Distance(start.Target,end.Target),
                radius=Distance(end),direction=new[]{direction.X,direction.Y,direction.Z},speed=scene.Settings.Speed});
            File.WriteAllText(output,JsonSerializer.Serialize(results,Json));
        }
        scene.SetCamera(home);
        await Rendered();
        var center=scene.Region().Center;
        var toward=center+new Point(90,-40);
        right.Down(center);
        right.Move(toward);
        Record("Look without movement keys",home);
        var look=Camera();
        Require(look.Eye==home.Eye && Direction(look).X>0 && Direction(look).Y>0 && Math.Abs(Distance(look)-9)<.001f,
            "Right drag must turn right and up in place, preserving focus distance.");
        void KeyEvent(Key key,bool down,KeyModifiers modifiers=0)
        {
            var e=new KeyEventArgs{RoutedEvent=down ? InputElement.KeyDownEvent : InputElement.KeyUpEvent,
                Source=scene.Area,Key=key,KeyModifiers=modifiers};
            scene.Area.RaiseEvent(e);
            Require(e.Handled,$"Unhandled navigation key {key}, down={down}, focus={host.FocusManager?.GetFocusedElement()}.");
        }
        async Task Move(Key key,Vector3 direction)
        {
            var before=Camera();
            KeyEvent(key,true);
            await Until(()=>Vector3.Distance(Camera().Eye,before.Eye)>.05f,"Stationary "+key,3);
            KeyEvent(key,false);
            var after=Camera();
            Require(Vector3.Dot(Vector3.Normalize(after.Eye-before.Eye),direction)>.999f &&
                Vector3.Distance(Direction(before),Direction(after))<.0001f,"Wrong travel direction for "+key);
        }
        static void FixedTarget(Pose a,Pose b)=>Require(a.Target==b.Target && a.Eye!=b.Eye &&
            Math.Abs(Distance(a)-Distance(b))<.001f,"Orbit changed the pivot or radius.");
        async Task Shot(string name)
        {
            await Rendered();
            StudioWindow.Capture(host.Shell,Path.Combine(s.Options.Check!,name+".png"));
        }

        await Shot("Look");
        await Move(Key.W,Direction(look));
        var stopped=Camera();
        right.Move(center);
        Require(stopped.Eye==Camera().Eye && Vector3.Distance(Direction(Camera()),Direction(home))<.0001f,
            "Releasing W switched the pivot during right drag.");
        Record("Look after releasing W",stopped);
        var speed=scene.Settings.Speed;
        var still=Camera();
        right.Wheel(center,4,true);
        Require(scene.Settings.Speed==2*speed && Camera()==still,"Fly wheel moved the camera.");
        var saved=scene.Snapshot();
        right.Wheel(center,-4,true);
        Require(scene.Settings.Speed==speed && Camera()==still,"Fly speed failed to return.");
        right.Up(center);
        await Flush();
        Require(!scene.Flying && !scene.HasActiveInput && scene.Area.IsFocused,"Release kept input or took focus.");
        scene.SetCamera(home);
        await Rendered();
        right.Down(center);
        var turning=await MeasureDrag(scene,right,center,5,s);
        Require(Camera().Eye==home.Eye,"Looking over repeated frames changed the eye.");
        right.Up(center+new Point(5,0));
        scene.SetCamera(home);
        await Rendered();
        left.Down(center,KeyModifiers.Alt);
        var orbiting=await MeasureDrag(scene,left,center,5,s);
        FixedTarget(home,Camera());
        left.Up(center+new Point(5,0));
        File.WriteAllText(Path.Combine(s.Options.Check!,"RotationTiming.json"),
            JsonSerializer.Serialize(new{turning,orbiting},Json));
        scene.Restore(saved);
        Require(scene.Settings.Speed==2*speed,"Workspace lost fly speed.");
        scene.Configure(scene.Settings with {Speed=speed});
        scene.SetCamera(home);
        right.Down(center);
        for (int i=1;i<=180;i++) right.Move(center+new Point(.5*i,-40.0*i/180));
        Require(Vector3.Distance(Direction(Camera()),Direction(look))<.00001f && Camera().Eye==home.Eye,
            "The same turn changed with the mouse event rate.");
        for (int i=1;i<=144;i++) right.Move(toward+new Point(i*10,0));
        Require(Vector3.Distance(Direction(Camera()),Direction(look))<.00001f && Camera().Eye==home.Eye,
            "A full turn drifted away from the original view.");
        Record("Full turn in 144 steps",look);
        right.Up(toward+new Point(1440,0));
        var sensitivity=Ui.NavigationSensitivity;
        try
        {
            Ui.NavigationSensitivity=sensitivity*.5;
            scene.SetCamera(home);
            right.Down(center);
            right.Move(center+new Point(180,-80));
            right.Up(center+new Point(180,-80));
            Require(Vector3.Distance(Direction(Camera()),Direction(look))<.00001f,
                "Scene sensitivity did not scale rotation.");
        }
        finally {Ui.NavigationSensitivity=sensitivity;}
        if (Environment.GetEnvironmentVariable("COSMIC_CHECK_DESKTOP")=="separate")
        {
            scene.SetCamera(home);
            right.Down(center);
            var input=scene.RotationInput ?? throw new Exception("Mouse registration failed.");
            Require(RelativeMouse.TryStart(scene.Area,_=>{})==null,"Another view stole mouse registration.");
            int x=(int)Math.Round(90*host.RenderScaling),y=(int)Math.Round(-40*host.RenderScaling);
            for (int i=0;i<x;i++) input.Accumulate(1,0,false);
            input.Accumulate(0,y,false);
            right.Move(toward); // Legacy mouse move accompanying the same packet batch.
            await Rendered();
            Require(Vector3.Distance(Direction(Camera()),Direction(look))<.007f && Camera().Eye==home.Eye,
                "Relative input was dropped or counted twice.");
            Record("Relative mouse batch",home);
            input.Accumulate(-x,-y,false); // No further pointer move at the edge.
            right.Up(toward);
            Require(scene.RotationInput==null && Camera().Eye==home.Eye &&
                Vector3.Distance(Direction(Camera()),Direction(home))<.0001f,"Release lost relative input.");
            right.Down(center);
            input=scene.RotationInput ?? throw new Exception("Mouse registration leaked.");
            input.Accumulate(x,y,true); // Absolute tablet coordinates stay on the pointer route.
            right.Move(toward);
            input.Accumulate(x,y,false);
            right.LoseCapture();
            right.Up(toward);
            await Rendered();
            Require(scene.RotationInput==null && Vector3.Distance(Direction(Camera()),Direction(look))<.0001f,
                "Absolute input was misread or pending rotation survived capture loss.");
        }
        scene.SetCamera(home);
        await Rendered();
        scene.ChooseTool(Tool.Rotate);
        right.Down(center,KeyModifiers.Shift);
        right.Move(toward,KeyModifiers.Shift);
        Require(Camera().Eye==home.Eye && Camera().Target!=home.Target,"Shift turned look into pan.");
        KeyEvent(Key.LeftShift,false);
        right.Move(center);
        foreach (var (key,direction) in new[]{(Key.A,-Vector3.UnitX),(Key.D,Vector3.UnitX),
            (Key.S,Vector3.UnitZ),(Key.Q,-Vector3.UnitY),(Key.E,Vector3.UnitY)}) await Move(key,direction);
        Require(scene.Mode==Tool.Rotate,"Flight keys changed the transform tool.");
        var at=Camera();
        right.Move(center+new Point(0,-1000));
        Require(Direction(Camera()).Y>.999f && Vector3.Cross(Direction(Camera()),Camera().Up).LengthSquared()>.99f,
            "Crossing the top produced a degenerate camera.");
        await Rendered();
        right.Move(center+new Point(60,-985));
        Require(Camera().Eye==at.Eye && Direction(Camera()).Y<.999f && Camera().Up.Y>0,"Stuck at the top.");
        right.Move(center+new Point(60,1000));
        Require(Direction(Camera()).Y<-.999f && Camera().Up.Y>=0,"Crossed the bottom upside down.");
        Record("Vertical limits",at);
        right.Up(center);
        await Rendered();

        scene.SetCamera(home);
        scene.ChooseTool(Tool.Move);
        Require(s.Project.State.Revision==revision,"Fly changed the project.");
        s.Select(14);
        var selected=s.Project.State.Revision;
        await Rendered();
        KeyPress(scene.Area,Key.F);
        await Rendered();
        var framed=Camera();
        Require(framed.Target!=home.Target,"F did not frame the selection.");
        var startLocal=s.Project.Find(14).Local;
        left.Down(center,KeyModifiers.Alt);
        left.Move(toward); // Alt release must not change the active drag.
        await Shot("Orbit");
        FixedTarget(framed,Camera());
        Record("Orbit over a selected handle",framed);
        left.Up(toward);
        Require(s.Project.Find(14).Local==startLocal && s.Selection.SequenceEqual([14ul]),
            "Orbit selected or edited an object.");
        scene.SetCamera(home);
        middle.Down(center);
        middle.Move(toward);
        middle.Up(toward);
        var pan=Camera();
        Require(pan.Eye.X<0 && pan.Eye.Y<0 && Vector3.Distance(pan.Eye-home.Eye,pan.Target-home.Target)<.0001f,
            "Pan changed the viewing direction or depth.");
        Record("Middle pan",home);
        scene.SetCamera(home);
        left.Down(center,KeyModifiers.Alt|KeyModifiers.Control);
        left.Move(toward);
        left.Up(toward);
        Require(Camera()==pan,"Two-button pan diverged from middle drag.");
        scene.SetCamera(home);
        right.Down(center,KeyModifiers.Alt);
        right.Move(toward);
        right.Up(toward);
        Require(Camera().Target==home.Target && Distance(Camera())<9 && Direction(Camera())==Direction(home),
            "Alt+right did not zoom toward the pivot.");
        Record("Alt zoom",home);
        var zoom=Camera();
        right.Wheel(center,-1);
        Require(Camera().Target==zoom.Target && Distance(Camera())>Distance(zoom) && scene.Settings.Speed==speed,
            "Idle wheel did not dolly.");
        scene.SetCamera(home);
        await Rendered();
        await Move(Key.Right,Vector3.UnitX);
        Require(!scene.HasActiveInput,"Arrow release kept moving.");
        foreach (int axis in new[]{3,2,-2})
        {
            scene.Projection(true,axis);
            await Rendered();
            var aligned=Camera();
            right.Down(center);
            var destination=axis==-2 ? center+new Point(90,40) : toward;
            right.Move(destination);
            right.Up(destination);
            await Rendered();
            FixedTarget(aligned,Camera());
            Require(scene.Settings.Parallel && Camera().Up.Y>=0,"Orthographic view changed projection or inverted.");
            Record("Orthographic "+axis,aligned);
        }
        scene.Projection(false);
        scene.SetCamera(home);
        await Rendered();
        foreach (var cancel in new[]{"Escape","Capture loss","Deactivation","Mouse up"})
        {
            right.Down(center);
            var start=Camera();
            KeyEvent(Key.W,true);
            await Until(()=>Camera().Eye!=start.Eye,"Flight didn't start for "+cancel,3);
            switch (cancel)
            {
                case "Escape":KeyPress(scene.Area,Key.Escape);break;
                case "Capture loss":right.LoseCapture();break;
                case "Deactivation":host.ReleaseViews(host);break;
                default:right.Up(center);break;
            }
            var released=Camera();
            right.Move(toward);
            if (cancel!="Deactivation")
            {
                KeyEvent(Key.W,true); // Windows auto-repeat before the physical key is released.
                KeyEvent(Key.W,false);
                Require(scene.Mode==Tool.Move,"Flight key repeated into a tool after "+cancel);
            }
            await Task.Delay(70);
            Require(!scene.Flying && !scene.HasActiveInput && Camera()==released,cancel+" left motion active.");
            if (cancel!="Mouse up") right.Up(toward);
            Record(cancel,start);
        }
        scene.ChooseTool(Tool.Rotate);
        right.Down(center);
        KeyEvent(Key.W,true);
        right.Up(center);
        KeyEvent(Key.W,true);
        Require(scene.Mode==Tool.Rotate,"Releasing the mouse before W switched tools.");
        KeyEvent(Key.W,false);
        KeyPress(scene.Area,Key.W);
        Require(scene.Mode==Tool.Move,"Tool shortcut did not resume after key-up.");
        if (Environment.GetEnvironmentVariable("COSMIC_CHECK_DESKTOP")=="separate")
        {
            // Post only to this test window. Include Win32 capture and Avalonia
            // routing from the hit-tested child without touching the desktop cursor.
            var handle=host.TryGetPlatformHandle()?.Handle ?? throw new Exception("Missing window.");
            void Send(uint msg,nuint buttons,Point local)
            {
                var p=PixelPoint.FromPoint(scene.Area.TranslatePoint(local,host)!.Value,host.RenderScaling);
                Require(PostLocalPointer(handle,msg,buttons,(nint)((p.X&65535)|(p.Y<<16)))!=0,"PostMessage failed.");
            }
            scene.SetCamera(home);
            await Rendered();
            Send(0x0200,0,center);
            Send(0x0204,2,center);
            await Until(()=>scene.Flying,"Win32 right press did not start looking.",3);
            Send(0x0200,2,toward);
            await Until(()=>Camera()!=home,"Win32 right drag did not turn.",3);
            await Rendered();
            Send(0x0205,0,toward);
            await Until(()=>!scene.HasActiveInput,"Win32 release kept input.",3);
            await Flush();
            Require(Camera().Eye==home.Eye && Vector3.Distance(Direction(Camera()),Direction(look))<.007f &&
                scene.Area.IsFocused,"Win32 look lost the camera origin, heading or focus.");
            Record("Win32 right drag",home);
            var pose=Camera();
            Send(0x0204,2,toward);
            Send(0x0200,2,toward+new Point(1,0));
            Send(0x0205,0,toward+new Point(1,0));
            await Until(()=>host.FocusManager?.GetFocusedElement() is ContextMenu,"Plain right click lost the Scene menu.",3);
            ((ContextMenu)host.FocusManager!.GetFocusedElement()!).Close();
            await Flush();
            Require(!scene.HasActiveInput && Camera()==pose,"Plain right click moved the camera.");
            Record("Win32 right click",pose);
        }
        KeyPress(scene.Area,Key.Home);
        await Rendered();
        Require(scene.Orbit==null,"Home left a custom Scene camera.");
        Require(s.Project.State.Revision==selected && s.Project.Find(14).Local==startLocal &&
            s.Selection.SequenceEqual([14ul]),$"Scene navigation edited the project. {revision} → {selected} → {s.Project.State.Revision}.");
        await SceneCameraRange(host,14);
    }
}
