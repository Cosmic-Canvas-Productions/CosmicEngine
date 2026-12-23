using System.Numerics;
using System.Text.Json;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Layout;
using Avalonia.Media;
using Avalonia.Platform;
using Avalonia.Rendering.SceneGraph;
using Avalonia.Skia;
using Avalonia.VisualTree;
using Cosmic.Studio;
using SkiaSharp;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // Saving a bitmap bypasses presentation. Rendering the entire window to
    // a screenshot can repair the exact stale pixels we want to detect.
    // This test-only visual requests just a 1 DIP corner and draws nothing.
    // It reads the retained surface on the render thread, outside that corner.
    private sealed class PaintProbe : Control
    {
        private sealed class Readback(PixelRect region) : ICustomDrawOperation
        {
            internal readonly TaskCompletionSource<uint[]> Done=new(TaskCreationOptions.RunContinuationsAsynchronously);
            public Rect Bounds=>new(0,0,1,1);
            public bool HitTest(Point point)=>false;
            public bool Equals(ICustomDrawOperation? other)=>ReferenceEquals(this,other);
            public void Dispose() {}
            public unsafe void Render(ImmediateDrawingContext context)
            {
                if (Done.Task.IsCompleted) return;
                try
                {
                    var api=context.TryGetFeature<ISkiaSharpApiLeaseFeature>() ??
                        throw new InvalidOperationException("The viewport paint test requires Skia.");
                    using var lease=api.Lease();
                    var surface=lease.SkSurface ?? throw new InvalidOperationException("Missing window surface.");
                    var info=new SKImageInfo(region.Width,region.Height,SKColorType.Bgra8888,SKAlphaType.Opaque);
                    var pixels=new uint[region.Width*region.Height];
                    fixed (uint* p=pixels)
                        if (!surface.ReadPixels(info,(nint)p,info.RowBytes,region.X,region.Y))
                            throw new InvalidOperationException("Failed to read the live viewport.");
                    Done.TrySetResult(pixels);
                }
                catch (Exception ex) {Done.TrySetException(ex);}
            }
        }
        private Readback? pending;
        internal PaintProbe(Grid parent)
        {
            IsHitTestVisible=false;
            HorizontalAlignment=HorizontalAlignment.Left;
            VerticalAlignment=VerticalAlignment.Top;
            Width=Height=1;
            parent.Children.Add(this);
        }
        public override void Render(DrawingContext context)
        {
            if (pending!=null) context.Custom(pending);
        }
        internal Task<uint[]> Read(Control target,Rect bounds)
        {
            var window=TopLevel.GetTopLevel(target)!;
            var from=PixelPoint.FromPoint(target.TranslatePoint(bounds.TopLeft,window)!.Value,window.RenderScaling);
            var to=PixelPoint.FromPoint(target.TranslatePoint(bounds.BottomRight,window)!.Value,window.RenderScaling);
            pending=new(new(from.X+4,from.Y+4,to.X-from.X-8,to.Y-from.Y-8));
            InvalidateVisual();
            return pending.Done.Task.WaitAsync(TimeSpan.FromSeconds(5));
        }
    }

    private static int PixelChanges(uint[] a,uint[] b)
    {
        Require(a.Length==b.Length && a.Length>0,"Viewport dimensions changed during comparison.");
        int different=0;
        for (int i=0;i<a.Length;i++)
            for (int shift=0;shift<24;shift+=8)
                if (Math.Abs((byte)(a[i]>>shift)-(byte)(b[i]>>shift))>20) {++different;break;}
        return different;
    }

    private static async Task ViewportPaint(StudioWindow host)
    {
        var s=host.Session;
        var scene=host.Scene;
        var game=host.Game;
        var results=new List<object>();
        var path=Path.Combine(s.Options.Check!,"Paint.json");
        async Task Ready(WorldView v)
        {
            await Until(()=>v.Failed || v.Loaded && v.Displayed==v.CameraVersion &&
                v.Shown.Stamp==s.Project.State.Revision,"Pending frame in "+v.Id);
            Require(!v.Failed,"Failed to render "+v.Id);
            await Flush();
        }
        async Task<uint[]> Check(WorldView v,PaintProbe probe,string step,uint[]? before=null)
        {
            await Ready(v);
            var frame=v.Presentations;
            var live=await probe.Read(v.Area,v.Region());
            // Only request a full repaint after the live sample has arrived.
            v.Area.InvalidateVisual();
            var reference=await probe.Read(v.Area,v.Region());
            var changed=before==null ? 0 : PixelChanges(before,reference);
            var stale=PixelChanges(live,reference);
            results.Add(new{step,v.Id,frame,pixels=live.Length,changed,stale});
            File.WriteAllText(path,JsonSerializer.Serialize(results,Json));
            Require(frame==v.Presentations,"Changed frame during "+step);
            Require(before==null || changed>100,"No visible change during "+step);
            Require(stale==0,$"{step} left {stale} incorrect pixels in {v.Id} before repaint.");
            return live;
        }
        var first=new PaintProbe(scene.Area);
        s.Select(0);
        scene.Configure(scene.Settings with {Axes=false,Grid=false});
        var initial=await Check(scene,first,"initial");
        var center=scene.Region().Center;
        var look=new Mouse(scene.Area,MouseButton.Right);
        look.Down(center);
        for (int i=1;i<=16;i++) {look.Move(center+new Point(i*3,i));await Task.Delay(8);}
        await Check(scene,first,"look held",initial);
        look.Up(center+new Point(48,16));
        scene.SetCamera(null);
        await Ready(scene);
        var orbit=new Mouse(scene.Area,MouseButton.Left);
        orbit.Down(center,KeyModifiers.Alt);
        for (int i=1;i<=16;i++) {orbit.Move(center+new Point(i*3,i),KeyModifiers.Alt);await Task.Delay(8);}
        await Check(scene,first,"orbit held",initial);
        orbit.Up(center+new Point(48,16));
        scene.SetCamera(null);
        await Check(scene,first,"reset");
        host.Dock.Dock("game","scene","right");
        host.Dock.Show("scene");
        var second=new PaintProbe(game.Area);
        s.Select(14);
        scene.ChooseTool(Tool.Move);
        await Flush();
        var original=await Check(scene,first,"split");
        var originalGame=await Check(game,second,"split");
        var state=s.Project.State.Revision;
        Vector3 Position()=>s.Project.Find(14).World.Translation;
        var target=Position();
        Point Handle(Vector3 world)
        {
            var r=scene.Region();
            var plane=new CameraPlane(scene.Shown.Camera,new((float)r.Center.X,(float)r.Center.Y),(float)r.Height,false);
            var p=plane.Project(world);
            var axis=Vector2.Normalize(plane.Project(world+Vector3.UnitX)-p);
            return new(p.X+30*axis.X,p.Y+30*axis.Y);
        }
        var move=new Mouse(scene.Area,MouseButton.Left);
        var origin=Handle(target);
        var end=origin+new Point(55,0);
        move.Down(origin);
        move.Move(end);
        Require(scene.HasActiveInput && game.HasActiveInput,"Missing temporary transform.");
        var moved=await Check(scene,first,"move held",original);
        var movedGame=await Check(game,second,"move held",originalGame);
        Require(s.Project.State.Revision==state && Position()==target,"Preview mutated the scene.");
        // Cancel with another frame in flight, at the same project revision.
        move.Move(end+new Point(20,0));
        KeyPress(scene.Area,Key.Escape);
        move.Up(end);
        await Check(scene,first,"cancel",moved);
        await Check(game,second,"cancel",movedGame);
        Require(!scene.HasActiveInput && !game.HasActiveInput && s.Project.State.Revision==state &&
            Position()==target,"Escape left a draft or changed the project.");

        move.Down(origin);
        for (int i=1;i<=55;i++) move.Move(origin+new Point(i,0));
        move.Up(end);
        await Until(()=>Position()!=target,"No transform committed.");
        var released=await Check(scene,first,"release",original);
        var releasedGame=await Check(game,second,"release",originalGame);
        host.Invoke("undo");
        await Check(scene,first,"undo",released);
        await Check(game,second,"undo",releasedGame);
        Require(Position()==target,"One undo did not restore the original transform.");

        // The Meridian key has identity local axes. Grab the Z ring at
        // the right edge, then the X scale bar inside its end cap.
        foreach (var tool in new[]{Tool.Rotate,Tool.Scale})
        {
            scene.ChooseTool(tool);
            var baseline=await Check(scene,first,tool+" ready");
            var baselineGame=await Check(game,second,tool+" ready");
            var saved=s.Project.Find(14).Local;
            var from=tool==Tool.Rotate ? origin+new Point(36,0) : origin;
            var to=from+(tool==Tool.Rotate ? new Point(-20,-46) : new Point(32,0));
            move.Down(from);
            move.Move(to);
            Require(scene.HasActiveInput && game.HasActiveInput,"Missed "+tool+" handle.");
            await Check(scene,first,tool+" held",baseline);
            await Check(game,second,tool+" held",baselineGame);
            Require(s.Project.Find(14).Local==saved,"Draft persisted during "+tool);
            move.Up(to);
            await Until(()=>s.Project.Find(14).Local!=saved,"No "+tool+" commit.");
            await Check(scene,first,tool+" released",baseline);
            await Check(game,second,tool+" released",baselineGame);
            host.Invoke("undo");
            await Until(()=>s.Project.Find(14).Local==saved,tool+" undo failed.");
        }
        scene.ChooseTool(Tool.Move);

        var input=(TextBox)host.Inspector.Fields[new Property(PropertyKind.Position,0)];
        input.Focus();
        input.Text="-1.5";
        KeyPress(input,Key.Return);
        await Until(()=>Math.Abs(Position().X+1.5f)<.001f,"Inspector transform did not commit.");
        await Check(scene,first,"inspector",original);
        await Check(game,second,"inspector",originalGame);
        host.Invoke("undo");
        await Until(()=>Position()==target,"Inspector undo failed.");

        scene.SetCamera(new(new(0,0,13),new(0,0,6.52f),Vector3.UnitY,.6f));
        s.Select(18);
        await Ready(scene);
        var lens=await Check(game,second,"camera");
        var eye=game.Shown.Camera.Eye;
        var camera=s.Project.Find(18).World.Translation;
        origin=Handle(camera);
        end=origin+new Point(35,0);
        move.Down(origin);
        move.Move(end);
        var shifted=await Check(game,second,"camera held",lens);
        Require(game.Shown.Camera.Eye!=eye && s.Project.Find(18).World.Translation==camera,
            "The Game camera didn't follow the temporary camera pose.");
        KeyPress(scene.Area,Key.Escape);
        move.Up(end);
        await Check(game,second,"camera cancelled",shifted);
        Require(game.Shown.Camera.Eye==eye,"Escape did not restore the Game camera.");

        // Move the camera indirectly. Losing focus must end both previews
        // without committing even if the pointer is released afterwards.
        s.Parent(s.Tools.Status().Revision,[18],14);
        s.Select(14);
        scene.SetCamera(new(new(0,0,9),Vector3.Zero,Vector3.UnitY,.8f));
        await Ready(scene);
        lens=await Check(game,second,"parented camera");
        eye=game.Shown.Camera.Eye;
        state=s.Project.State.Revision;
        origin=Handle(target);
        end=origin+new Point(30,0);
        move.Down(origin);
        move.Move(end);
        shifted=await Check(game,second,"parent held",lens);
        Require(game.Shown.Camera.Eye.X>eye.X && Position()==target,"Camera did not follow its parent.");
        Require(game.Area.Focus(),"Could not move focus to Game.");
        move.Up(end);
        await Check(game,second,"focus lost",shifted);
        Require(game.Shown.Camera.Eye==eye && s.Project.State.Revision==state && Position()==target &&
            !scene.HasActiveInput && !game.HasActiveInput,"Focus loss committed the gesture.");
        host.Invoke("undo");
        await Until(()=>s.Project.Find(18).Parent==0,"Could not restore the camera hierarchy.");

        s.PlayStop();
        await Until(()=>s.Project.State.Playing && game.Shown.Stamp.Tick>5,"Play did not start.");
        Require(game.Area.Focus(),"Cannot focus Game during Play.");
        void Drive(bool down)=>game.Area.RaiseEvent(new KeyEventArgs
        {
            RoutedEvent=down ? InputElement.KeyDownEvent : InputElement.KeyUpEvent,
            Source=game.Area,Key=Key.A,PhysicalKey=PhysicalKey.A
        });
        var start=game.Shown.Stamp.Tick;
        var active=await second.Read(game.Area,game.Region());
        Drive(true);
        Require(game.Capturing,"Game did not capture input on key down.");
        await Until(()=>game.Shown.Stamp.Tick>start+48 && Position().Z<target.Z-.001f,
            "The Meridian key did not move in Play.");
        var later=await second.Read(game.Area,game.Region());
        Drive(false);
        var changed=PixelChanges(active,later);
        Require(changed>100,"Game stayed frozen while Play advanced.");
        results.Add(new{step="playing",game.Id,from=start,to=game.Shown.Stamp.Tick,pixels=active.Length,changed});
        s.PauseResume();
        await Check(game,second,"paused");
        s.PlayStop();
        await Check(game,second,"stopped");
        // Presentation may queue another request before the bitmap copy
        // or a listener fails. Submit a Scene frame behind the Game redraw
        // as a FIFO barrier. This is deterministic even on a fast adapter.
        var injected=new InvalidOperationException("Expected test failure during viewport delivery.");
        int failures=0,accepted=0;
        void Observe(Exception error) {if (ReferenceEquals(error,injected)) ++failures;}
        void Interrupt(WorldView v)
        {
            v.Presented-=Interrupt;
            accepted=v.Presentations;
            v.SetCamera(null);
            scene.SetCamera(scene.Orbit);
            throw injected;
        }
        game.RenderFailed+=Observe;
        game.Presented+=Interrupt;
        game.SetCamera(null);
        await Until(()=>game.Failed,"Missing Game delivery failure.");
        await Ready(scene);
        game.RenderFailed-=Observe;
        Require(failures==1 && game.Failed && game.Presentations==accepted,
            "An in-flight frame hid the Game failure before retry.");
        game.SetCamera(null);
        await Check(game,second,"Game retry");

        // A pick submitted during a callback belongs to the next request.
        // Its task must become stale, never inherit the old exception.
        Task<SurfaceHit>? pending=null;
        void InterruptPick(WorldView v)
        {
            v.Presented-=InterruptPick;
            pending=v.Probe(new(.5f,.5f));
            throw injected;
        }
        scene.RenderFailed+=Observe;
        scene.Presented+=InterruptPick;
        scene.SetCamera(scene.Orbit);
        await Until(()=>scene.Failed && pending is {IsCompleted:true},"Queued pick did not complete.");
        scene.RenderFailed-=Observe;
        Require(failures==2 && scene.LastPick==null &&
            pending?.Exception?.GetBaseException() is InvalidOperationException stale && !ReferenceEquals(stale,injected),
            "A failed presentation resolved the next frame's pick.");
        scene.SetCamera(scene.Orbit);
        await Check(scene,first,"Scene retry");
        game.Area.Children.Remove(second);
        scene.Area.Children.Remove(first);
    }
}
