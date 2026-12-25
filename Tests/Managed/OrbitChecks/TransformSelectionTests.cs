using System.Numerics;
using System.Text.Json;
using Avalonia;
using Avalonia.Input;
using Cosmic.Studio;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static int SelectionEdits(string repo,string output)
    {
        if (Path.Exists(output)) throw new IOException("Use a fresh selection workspace.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        var game=NewMeridian(repo,output);
        return Program.Launch(["--project",game,"--trust-project","--raster","--profile",At("Profile"),
            "--cache",At("Cache"),"--check",At("Evidence")],async host=>
        {
            var s=host.Session;
            var project=s.Project;
            var view=host.Scene;
            var mouse=new Mouse(view.Area,MouseButton.Left);
            var failures=new List<string>();
            s.Feedback+=(m,isError)=>{ if(isError) failures.Add(m); };
            async Task Frame()
            {
                await Until(()=>view.Failed || view.Loaded && view.Displayed==view.CameraVersion &&
                    view.Shown.Stamp==project.State.Revision,"No current selection frame.");
                Require(!view.Failed,"Viewport failure · "+string.Join(" / ",failures));
                await Flush();
            }
            Vector3 AtWorld(ulong id)=>project.Find(id).World.Translation;
            bool Near(Vector3 a,Vector3 b)=>Vector3.Distance(a,b)<.0002f;
            var originalA=AtWorld(14);
            var originalD=AtWorld(15);
            var offset=originalA-originalD;
            await Frame();
            var focus=(originalA+originalD)*.5f;
            view.SetCamera(new(focus+Vector3.UnitZ*4,focus,Vector3.UnitY,.65f));
            view.Projection(true);
            if (view.Snap) view.ToggleSnap();
            s.SelectMany([14,15]);
            await Frame();
            var region=view.Region();
            var plane=new CameraPlane(view.Shown.Camera,new((float)region.Center.X,(float)region.Center.Y),
                (float)region.Height,true,(float)region.Width);
            Point Screen(Vector3 target)
            {
                var p=plane.Project(target);
                return new(p.X,p.Y);
            }
            var center=Screen(originalD);
            var end=Screen(originalD+Vector3.UnitY*.35f);
            int captures=0;
            async Task Drag(Tool tool,Point from,Point to,bool cancel=false)
            {
                view.ChooseTool(tool);
                await Frame();
                var stamp=project.State.Revision;
                mouse.Down(from);
                mouse.Move(to);
                Require(s.TransformSource==view,"No active "+tool+" selection preview. "+string.Join(" / ",failures));
                await Frame();
                Require(project.State.Revision==stamp,"Gesture changed the document before release.");
                StudioWindow.Capture(view.Root,At($"{++captures}-{tool}{(cancel ? "Cancel" : "")}.png"));
                if (cancel) KeyPress(view.Area,Key.Escape);
                mouse.Up(to);
                Require((stamp==project.State.Revision)==cancel && s.TransformSource==null,"Wrong gesture commit count.");
                await Frame();
            }
            void Undo()
            {
                host.Invoke("undo");
                Require(Near(AtWorld(14),originalA) && Near(AtWorld(15),originalD),"Group edit was not one undo step.");
            }
            await Drag(Tool.Move,center,end,true);
            Require(AtWorld(14)==originalA && AtWorld(15)==originalD,"Cancelled gesture changed the selection.");
            await Drag(Tool.Move,center,end);
            Require(Near(AtWorld(14)-AtWorld(15),offset) && Near(AtWorld(15),originalD+Vector3.UnitY*.35f),"Moved offsets drifted.");
            Undo();
            await Drag(Tool.Scale,center,center+new Point(58,-58));
            Require(Near(AtWorld(15),originalD) && Math.Abs(Vector3.Distance(AtWorld(14),AtWorld(15))/offset.Length()-2)<.01,
                "Uniform scaling lost the pivot or relative distance.");
            Undo();
            await Drag(Tool.Rotate,center+new Point(66,0),center+new Point(0,-66));
            var rotated=AtWorld(14)-AtWorld(15);
            Require(Near(AtWorld(15),originalD) && Math.Abs(Vector3.Dot(rotated,offset))<.001f &&
                Math.Abs(rotated.Length()-offset.Length())<.001f,"Group rotation failed.");
            Undo();

            var childLocal=Matrix4x4.CreateTranslation(originalD-originalA);
            s.Edit((t,r)=>t.TransformBatch(r,[new("15","14",EditService.Matrix(childLocal))]));
            s.SelectMany([14,15]);
            await Drag(Tool.Move,center,end);
            Require(project.Find(15).Local==childLocal && Near(AtWorld(15),originalD+Vector3.UnitY*.35f) &&
                Near(AtWorld(14)-AtWorld(15),offset),"A selected child moved twice.");
            Undo();
            host.Invoke("undo");
            Require(project.Find(15).Parent==0,"Hierarchy setup did not undo.");
            s.SelectMany([19,20]);
            var lightA=AtWorld(19);
            var lightB=AtWorld(20);
            var uv=view.UV(Screen(originalA));
            await Frame();
            var surface=await view.Probe(uv,true);
            Require(surface.Object==14 && surface.Point.HasVertex!=0,"Missing key surface.");
            foreach (bool vertex in new[]{false,true})
            {
                await Frame();
                await view.SnapTo(uv,vertex);
                Require(Near(AtWorld(20),vertex ? surface.Point.Vertex : surface.Point.World) &&
                    Near(AtWorld(19)-AtWorld(20),lightA-lightB),"Group snap lost an offset.");
                host.Invoke("undo");
                Require(Near(AtWorld(19),lightA) && Near(AtWorld(20),lightB),"Snapping did not undo as one edit.");
            }
            s.SelectMany([14,15]);
            await Frame();
            try {await view.SnapTo(uv,false);throw new Exception("Snapped to a moving branch.");}
            catch (InvalidOperationException e) when (e.Message.Contains("another object")) {}
            s.Position(14,-300,0,0);
            s.Position(15,300,0,0);
            s.SelectMany([14,15]);
            view.FrameSelected();
            await Frame();
            var pose=view.Shown.Camera;
            float distance=Vector3.Distance(pose.Eye,pose.Target);
            Require(distance>300 && pose.FarClip>distance+300 && failures.Count==0,
                "Wide selection clipped or selection errors occurred. "+string.Join(" / ",failures));
            File.WriteAllText(At("Selection.json"),JsonSerializer.Serialize(new{distance,pose.FarClip,offset,rotated},Json));
        });
    }
}
