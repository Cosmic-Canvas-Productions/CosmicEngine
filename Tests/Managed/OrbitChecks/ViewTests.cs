using System.Diagnostics;
using System.Numerics;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text.Json;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Input.Raw;
using Avalonia.Platform;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Pointer=Avalonia.Input.Pointer;

namespace Cosmic.OrbitChecks;
internal static partial class Checks
{
    // MONITORINFOEXW and DEVMODEW, read from the Windows desktop only.
    [LibraryImport("user32.dll")] private static partial nint MonitorFromPoint(long point,uint flags);
    [LibraryImport("user32.dll")] private static unsafe partial int GetMonitorInfoW(nint monitor,byte* info);
    [LibraryImport("user32.dll")] private static unsafe partial int EnumDisplaySettingsW(char* name,uint mode,byte* target);
    private static unsafe int Frequency(Screen screen)
    {
        nint monitor=MonitorFromPoint((long)screen.Bounds.Center.Y<<32 | (uint)screen.Bounds.Center.X,0);
        Span<byte> info=stackalloc byte[104],mode=stackalloc byte[220];
        info.Clear();mode.Clear();
        fixed (byte* i=info,m=mode)
        {
            *(uint*)i=(uint)info.Length;
            *(ushort*)(m+68)=(ushort)mode.Length;
            return GetMonitorInfoW(monitor,i)!=0 && EnumDisplaySettingsW((char*)(i+40),uint.MaxValue,m)!=0 ?
                *(int*)(m+184) : 0;
        }
    }
    private sealed class Mouse(Control surface,MouseButton button)
    {
        private readonly Pointer pointer=new(731,PointerType.Mouse,true);
        private readonly PointerPointProperties held=button switch
        {
            MouseButton.Left=>new(RawInputModifiers.LeftMouseButton,PointerUpdateKind.LeftButtonPressed),
            MouseButton.Middle=>new(RawInputModifiers.MiddleMouseButton,PointerUpdateKind.MiddleButtonPressed),
            _=>new(RawInputModifiers.RightMouseButton,PointerUpdateKind.RightButtonPressed)
        };
        private TopLevel Root=>TopLevel.GetTopLevel(surface)!;
        private Point At(Point local)=>surface.TranslatePoint(local,Root)!.Value;
        internal void Down(Point p,KeyModifiers mods=0)=>surface.RaiseEvent(
            new PointerPressedEventArgs(surface,pointer,Root,At(p),0,held,mods,1));
        internal void Move(Point p,KeyModifiers mods=0)=>surface.RaiseEvent(
            new PointerEventArgs(InputElement.PointerMovedEvent,surface,pointer,Root,At(p),17,held,mods));
        internal void Up(Point p)=>surface.RaiseEvent(
            new PointerReleasedEventArgs(surface,pointer,Root,At(p),32,new PointerPointProperties(RawInputModifiers.None,
                button switch
                {
                    MouseButton.Left=>PointerUpdateKind.LeftButtonReleased,
                    MouseButton.Middle=>PointerUpdateKind.MiddleButtonReleased,
                    _=>PointerUpdateKind.RightButtonReleased
                }),0,button));
        internal void Wheel(Point p,double steps,bool pressed=false)=>surface.RaiseEvent(
            new PointerWheelEventArgs(surface,pointer,Root,At(p),25,pressed ? held : new(),0,new(0,steps)));
        internal void LoseCapture()=>pointer.Capture(null);
    }
    private sealed class Pace
    {
        private long previous;
        private readonly List<double> frames=[],workers=[],copies=[],total=[];
        private readonly List<FrameDelivery> deliveries=[];
        private readonly List<ViewStatistics> statistics=[];
        internal int Count=>frames.Count;
        internal void Record(WorldView v)
        {
            if (previous!=0) frames.Add(Stopwatch.GetElapsedTime(previous,v.LastPresented).TotalMilliseconds);
            previous=v.LastPresented;
            workers.Add(v.LastDrawMs);
            copies.Add(v.LastTransferMs);
            total.Add(v.LastTotalMs);
            deliveries.Add(v.Delivery);
            if (v.Settings.Statistics) statistics.Add(v.Statistics);
        }
        internal static object? Times(List<double> data)
        {
            if (data.Count==0) return null;
            var ordered=data.Order().ToArray();
            return new {n=data.Count,median=ordered[data.Count/2],p99=data.Count>=100 ? ordered[(int)Math.Ceiling(data.Count*.99)-1] : (double?)null,worst=ordered[^1]};
        }
        // Keep the presentation callback cheap. Project the samples after
        // the run, excluding pending and unavailable GPU timestamps.
        private object? Delivery(Func<FrameDelivery,double> read)=>Times(deliveries.Select(read).ToList());
        private object? HostTime(Func<ViewStatistics,double> read)=>Times(statistics.Select(read).ToList());
        private object? GpuTime(Func<ViewStatistics,double> read)=>
            Times(statistics.Where(s=>s.Timestamps!=0 && s.GpuMs>=0).Select(read).ToList());
        internal object Data=>new{frameMs=Times(frames),workerMs=Times(workers),copyMs=Times(copies),totalMs=Times(total),
            gpuMs=GpuTime(s=>s.GpuMs),hz=frames.Count>0 ? 1000/frames.Average() : 0,
            queueMs=Delivery(d=>d.QueueMs),publishMs=Delivery(d=>d.PublishMs),dispatchMs=Delivery(d=>d.DispatchMs),
            bitmapLockMs=Delivery(d=>d.Bitmap.LockMs),bitmapCopyMs=Delivery(d=>d.Bitmap.CopyMs),
            bitmapUnlockMs=Delivery(d=>d.Bitmap.UnlockMs),
            preparationMs=HostTime(s=>s.PreparationMs),fenceMs=HostTime(s=>s.FenceMs),
            completionMs=HostTime(s=>s.CompletionMs),displayCopyMs=HostTime(s=>s.DisplayCopyMs),
            gpuGeometryMs=GpuTime(s=>s.Passes.GeometryMs),gpuCaptureMs=GpuTime(s=>s.Passes.CaptureMs),
            gpuBounceMs=GpuTime(s=>s.Passes.BounceMs),gpuGatherMs=GpuTime(s=>s.Passes.GatherMs),
            gpuShadingMs=GpuTime(s=>s.Passes.ShadingMs),gpuFilterMs=GpuTime(s=>s.Passes.FilterMs),
            gpuAtmosphereMs=GpuTime(s=>s.Passes.AtmosphereMs),gpuLensMs=GpuTime(s=>s.Passes.LensMs),
            gpuOtherMs=GpuTime(s=>s.Passes.OtherMs)};
    }
    private static unsafe void RotatingImage()
    {
        var image=new FrameImage();
        int superseded=0;
        image.Recorded+=timestamp=>{if (timestamp==0) ++superseded;};
        var still=new FrameImage();
        var peer=new FrameImage();
        var storage=new DisplayPixels.Storage();
        static byte[] Read(FrameImage target)
        {
            using var output=new MemoryStream();
            target.Save(output);
            return output.ToArray();
        }
        byte[] Present(int width,uint value,bool rotate)
        {
            var pixels=new uint[width*31];
            pixels.AsSpan().Fill(value);
            fixed (uint* p=pixels)
            {
                try {image.Present(new(width,31),storage.Publish((nint)p,pixels.Length),rotate);}
                finally {storage.Invalidate();}
            }
            return Read(image);
        }
        try
        {
            var first=Present(47,0xff900000,true);
            var second=Present(47,0xff008000,true);
            Require(superseded==1 && image.Replaced==1 && image.Paints==0,
                "A replaced bitmap was reported as a UI draw.");
            Require(!first.AsSpan().SequenceEqual(second) &&
                first.AsSpan().SequenceEqual(Present(47,0xff900000,true)),"Rotating image saved a stale frame.");
            image.MoveFrameTo(still);
            var third=Present(53,0xff002030,true);
            Present(53,0xff000055,true);
            Present(47,0xff900000,true);
            Require(first.AsSpan().SequenceEqual(Read(still)) && third.AsSpan().SequenceEqual(Present(53,0xff002030,false)),
                "Resize or transfer invalidated a retained frame.");
            still.Release();
            void Share(FrameImage a,FrameImage b,uint value,bool closeFirst=false)
            {
                long before=a.Copies+b.Copies;
                using var batch=new FrameImage.Delivery();
                var pixels=new uint[47*31];
                pixels.AsSpan().Fill(value);
                fixed (uint* p=pixels)
                {
                    var current=storage.Publish((nint)p,pixels.Length);
                    try {a.Present(new(47,31),current,true,batch);}
                    finally {storage.Invalidate();}
                    // Once the first reader accepts, even closing it must
                    // leave the publication alive for the next reader.
                    if (closeFirst) a.Release();
                    b.Present(new(47,31),current,true,batch);
                }
                Require(a.Copies+b.Copies==before+1 && b.Transfer==default && !a.Reused && b.Reused,
                    "Repeated a shared display read or misreported the copy owner.");
                if (!closeFirst) Require(Read(a).AsSpan().SequenceEqual(Read(b)),"Shared pixels disagree.");
            }
            Share(image,peer,0xff900000);
            Share(peer,image,0xff008000);
            Share(image,peer,0xff900000);
            Require(image.HasSpare && peer.HasSpare,"Lost a rotating bitmap on a reader order change.");
            Present(47,0xff008000,false);
            Require(first.AsSpan().SequenceEqual(Read(peer)),"An independent view overwrote a shared frame.");
            Share(peer,image,0xff008000);
            peer.MoveFrameTo(still);
            Present(47,0xff900000,true);
            Share(image,peer,0xff900000,true);
            Require(second.AsSpan().SequenceEqual(Read(still)) && first.AsSpan().SequenceEqual(Read(peer)),
                "Closing or resizing a sibling invalidated a retained frame.");
        }
        finally {image.Release();still.Release();peer.Release();}
    }

    private static async Task Views(StudioWindow host)
    {
        RotatingImage();
        var s=host.Session;
        var scene=host.Scene;
        var game=host.Game;
        var folder=s.Options.Check!;
        var dock=host.Dock;
        var screens=host.Screens.All;
        List<string> failures=[];
        s.Feedback+=(m,isError)=>{ if(isError) failures.Add(m); };
        void Write(string file,object result)=>File.WriteAllText(Path.Combine(folder,file+".json"),JsonSerializer.Serialize(result,Json));
        void Capture(string name,Control c,double scale=1)=>StudioWindow.Capture(c,Path.Combine(folder,name+".png"),scale);
        async Task Frame(WorldView v)
        {
            await Until(()=>v.Failed || v.Loaded && v.Displayed==v.CameraVersion &&
                v.Shown.Stamp==s.Project.State.Revision,"No authoritative frame for "+v.Id);
            Require(!v.Failed,"Failure in "+v.Id+" "+string.Join(" / ",failures));
            await Flush();
        }
        static string Hash(WorldView v)
        {
            using var m=new MemoryStream();
            v.SaveImage(m);
            return Convert.ToHexString(SHA256.HashData(m.ToArray()));
        }
        try
        {
            var revision=s.Project.State.Revision;
            var views=screens.Select(t=>new{t.DisplayName,bounds=t.Bounds.ToString(),t.Scaling,hz=Frequency(t)}).ToArray();
            Write("Displays",views);
            var custom=(WorldView)host.Workspaces.Add("scene","scene").Owner!;
            await Frame(custom);
            var original=custom.ActiveCamera!.Value;
            var inputTask=custom.EditCamera();
            var view=host.OwnedWindows.OfType<SetViewWindow>().Single();
            FillAxes(view.Aim,original.Eye);
            PressButton(view.Confirm);
            Require(!inputTask.IsCompleted && custom.Orbit==null,"Accepted coincident camera points.");
            FillAxes(view.Aim,original.Target);
            view.Fov.Text="180";
            PressButton(view.Confirm);
            Require(!inputTask.IsCompleted && custom.Orbit==null,"Accepted a 180 degree lens.");
            view.Fov.Text="55";
            Require(view.Message.Text!.StartsWith("Changes this Scene"),"Corrected lens retained a stale error.");
            await Flush();
            Capture("PrecisionView",(Control)view.Content!);
            PressButton(view.Confirm);
            await inputTask;
            Require(custom.Orbit==original with {Fov=55*(MathF.PI/180)} && s.Project.State.Revision==revision,"Scene viewpoint changed the project.");
            var stale=custom.EditCamera();
            view=host.OwnedWindows.OfType<SetViewWindow>().Single();
            custom.SetCamera(null);
            PressButton(view.Confirm);
            try {await stale;throw new Exception("A stale viewpoint was applied.");}
            catch (InvalidOperationException failure) when (failure.Message.Contains("changed")) {}
            await Frame(custom);
            var first=scene.Shown.Camera;
            s.Select(13);
            custom.FrameSelected();
            await Frame(custom);
            Require(scene.Orbit==null && scene.Shown.Camera==first && custom.Orbit!=first,"Scene camera cross-talk");
            custom.Bookmark();
            var bookmark=custom.Orbit;
            var mouse=new Mouse(custom.Area,MouseButton.Right);
            var center=custom.Region().Center;
            mouse.Down(center);
            mouse.Move(center+new Point(31,9));
            mouse.Up(center+new Point(31,9));
            await Frame(custom);
            Require(custom.Orbit is {} look && look.Eye==bookmark!.Value.Eye && look.Target!=bookmark.Value.Target,
                "Right mouse look moved the Scene camera position.");
            var turned=custom.Orbit;
            mouse.Down(center);
            KeyPress(custom.Area,Key.W);
            await Task.Delay(170);
            mouse.Up(center);
            Require(!custom.Flying && custom.Orbit!=turned && custom.Mode==Tool.Move,"Fly or keyboard routing");
            custom.Recall();
            Require(custom.Orbit==bookmark,"Bookmark lost");
            custom.SetCamera(new(new(0,0,9),Vector3.Zero,Vector3.UnitY,.6f));
            custom.Projection(true,3);
            custom.Configure(custom.Settings with {Statistics=true,Grid=true});
            await Frame(custom);
            var parallel=custom.Shown.Camera;
            var region=custom.Region();
            var plane=new CameraPlane(parallel,new((float)region.Center.X,(float)region.Center.Y),(float)region.Height,true);
            var a=plane.Project(new(1,0,0));
            var b=plane.Project(new(1,0,-10));
            Require(Vector2.Distance(a,b)<.01f && plane.Ray(a)==plane.Ray(b),"Orthographic scale");
            var select=new Mouse(custom.Area,MouseButton.Left);
            custom.ChooseTool(Tool.Select);
            s.Select(0);
            await Frame(custom);
            var target=s.Project.Find(14).World.Translation;
            var xy=plane.Project(target);
            int old=custom.Presentations;
            select.Down(new(xy.X,xy.Y));
            select.Up(new(xy.X,xy.Y));
            await Until(()=>custom.Presentations>old || custom.Failed,"Orthographic pick stalled");
            Require(s.Selection.SequenceEqual([14ul]),"Expected Key A via parallel pick, got "+string.Join(",",s.Selection));
            Require(custom.Statistics.Allocated>0 && custom.Statistics.PickDraws>0,"Inspection statistics missing");
            var parallelStats=custom.Statistics;
            custom.ChooseTool(Tool.Move);
            custom.ToggleSnap();
            await Frame(custom);
            Capture("Orthographic",host.Shell);
            var origin=new Point(xy.X+30,xy.Y);
            double distance=.37/plane.WorldUnits(target,1);
            var end=origin+new Point(distance,0);
            select.Down(origin);
            Write("Gizmo",await MeasureDrag(custom,select,origin,distance,s));
            await Flush();
            KeyPress(custom.Area,Key.Escape);
            select.Up(end);
            Require(s.Project.Find(14).World.Translation==target,"Escape committed a gesture");
            await Frame(custom);
            select.Down(origin);
            select.Move(end);
            select.Up(end);
            await Until(()=>s.Project.Find(14).World.Translation!=target,"Translation handle missed",5);
            var offset=s.Project.Find(14).World.Translation-target;
            Require(Vector3.Distance(offset,new(.25f,0,0))<.0001f,"Snap grid "+offset);
            host.Invoke("undo");
            await Frame(custom);
            Require(s.Project.Find(14).World.Translation==target,"Gesture undo changed siblings");
            custom.ChooseTool(Tool.Select);
            await Flush();
            var otherKey=s.Project.Find(15).World.Translation;
            var keyD=plane.Project(otherKey);
            var keyAuv=custom.UV(new(xy.X,xy.Y));
            var keyDuv=custom.UV(new(keyD.X,keyD.Y));
            var surface=await custom.Probe(keyAuv,true);
            Require(surface.Object==14 && surface.Point.Depth>0 && surface.Point.HasVertex==1 &&
                Vector3.Distance(surface.Point.World,target)<.3f && Vector3.Distance(surface.Point.Vertex,target)<.45f,
                "Surface position or closest vertex off mesh");
            custom.Isolate();
            await Frame(custom);
            Require((await custom.Probe(keyDuv)).Object==0 && (await custom.Probe(keyAuv)).Object==14 &&
                s.Project.Find(15).Visible,"Isolation leaked or stale pick");
            // Orbit with a stable exclusion list. Let both camera slots
            // observe the filter, then check that it stays published.
            uint uploads=0;
            for (int step=0;step<5;++step)
            {
                custom.SetCamera(parallel with {Eye=parallel.Eye+new Vector3(.02f*step,0,0)});
                await Frame(custom);
                if (step>=2) uploads+=custom.Statistics.UploadCount;
            }
            custom.SetCamera(parallel);
            await Frame(custom);
            Require(uploads==0 && custom.Statistics.Allocated>0,
                $"Camera-only isolation uploaded {uploads} unchanged instances.");
            Require((await custom.Probe(keyDuv)).Object==0 && (await custom.Probe(keyAuv)).Object==14,
                "Moving the isolated camera lost its filter.");
            Capture("Isolation",custom.Root);
            custom.Isolate();
            await Frame(custom);
            Require((await custom.Probe(keyDuv)).Object==15,"Clearing isolation left a stale hidden mesh.");
            var delayed=custom.Probe(keyAuv);
            custom.SetCamera(parallel);
            bool rejected=false;
            try {await delayed;} catch (InvalidOperationException) {rejected=true;}
            Require(rejected,"A delayed hit survived a camera change.");
            await Frame(custom);
            Point boxOrigin=new(xy.X-10,xy.Y-11);
            Point boxEnd=new(keyD.X+10,keyD.Y+12);
            select.Down(boxOrigin);
            select.Move(boxEnd);
            await Flush();
            Capture("Box",custom.Root);
            select.Up(boxEnd);
            await Until(()=>s.Selection.Contains(14ul) && s.Selection.Contains(15ul),"Box did not include both keys",5);
            s.Select(19);
            var oldLight=s.Project.Find(19).Local;
            foreach (bool vertex in new[]{false,true})
            {
                await Frame(custom);
                await custom.SnapTo(keyAuv,vertex);
                var location=s.Project.Find(19).World.Translation;
                Require(Vector3.Distance(location,vertex ? surface.Point.Vertex : surface.Point.World)<.0001f,"Bad snap destination");
                host.Invoke("undo");
                Require(s.Project.Find(19).Local==oldLight,"Snapping left an edit");
            }
            Dictionary<Shading,string> hashes=[];
            foreach (var shade in new[]{Shading.Albedo,Shading.Normals,Shading.Surface,Shading.Triangles,
                Shading.Wireframe,Shading.Depth,Shading.DirectLight})
            {
                custom.Configure(custom.Settings with {Shading=shade,Parallel=true});
                await Frame(custom);
                hashes[shade]=Hash(custom);
                Capture(shade.ToString(),custom.Root);
            }
            Require(hashes.Values.Distinct().Count()==7,"Identical diagnostic images");
            custom.Projection(true,2);
            await Frame(custom);
            s.Select(18);
            await Flush();
            Capture("Frustum",custom.Root);
            custom.PreviewCamera();
            await Frame(custom);
            Require(custom.PreviewId==18 && Vector3.Distance(custom.Shown.Camera.Eye,first.Eye)<.0001f &&
                MathF.Abs(custom.Shown.Camera.Fov-first.Fov)<.0001f,"Mismatched camera preview");
            Capture("Camera",host.Shell);
            custom.Configure(custom.Settings with {Statistics=!custom.Settings.Statistics,Size=ViewSize.Half});
            await Frame(custom);
            Require(custom.PreviewId==18,"Changing the render settings detached the camera preview.");
            custom.Isolate();
            await Frame(custom);
            custom.Isolate();
            await Frame(custom);
            Require(custom.PreviewId==18,"Isolation detached the camera preview.");
            var camera=s.Project.Find(18);
            var moved=camera.Local;
            moved.Translation+=new Vector3(.35f,0,0);
            s.Edit((tools,r)=>tools.TransformBatch(r,[new("18",camera.Parent.ToString(),EditService.Matrix(moved))]));
            await Frame(custom);
            var movedEye=s.Project.Find(18).World.Translation;
            Require(custom.PreviewId==18 && Vector3.Distance(custom.Shown.Camera.Eye,movedEye)<.0001f &&
                Vector3.Distance(movedEye,first.Eye)>.01f,"Camera edits left a frozen preview.");
            host.Invoke("undo");
            await Frame(custom);
            Require(custom.PreviewId==18 && Vector3.Distance(custom.Shown.Camera.Eye,first.Eye)<.0001f,
                "Undo left a frozen preview.");
            Write("Navigation",new{parallelStats,hashes,offset=offset.ToString(),custom.PreviewId,custom.Presentations});
            custom.SetCamera(null);
            await Frame(custom);
            Require(custom.PreviewId==0 && custom.Orbit==null,"Home left a camera preview attached.");
            dock.Close(custom.Id);
            s.Select(13);
            await Frame(scene);
            Require(scene.Orbit==null,"Secondary camera mutated the original");
            await PlayViews(host,views.Length);
            Require(!host.Session.State.Playing && s.Project.Find(14).World.Translation==target && failures.Count==0,
                "Unexpected changes or errors · "+string.Join(" / ",failures));
            Write("Views",new{views,revision,after=s.Project.State.Revision,game.Presentations,failures});
        }
        catch (Exception e)
        {
            File.WriteAllText(Path.Combine(folder,"Failed.txt"),e+"\n"+string.Join("\n",failures));
            throw;
        }
    }

    private static async Task<object> MeasureDrag(WorldView view,Mouse mouse,Point origin,double distance,Session s)
    {
        const int warmup=20,trials=120;
        var revision=s.Project.State.Revision;
        var inputMs=new List<double>(trials);
        var acceptedMs=new List<double>(trials);
        var routedBytes=new List<double>(trials);
        var pace=new Pace();
        TaskCompletionSource? signal=null;
        void Accepted(WorldView source)
        {
            if (source.CameraVersion==source.Displayed) signal?.TrySetResult();
        }
        view.Presented+=Accepted;
        try
        {
            for (int i=0;i<warmup+trials;i++)
            {
                var previous=view.CameraVersion;
                var next=origin+new Point(i%2==0 ? -distance : distance,0);
                signal=new(TaskCreationOptions.RunContinuationsAsynchronously);
                long before=GC.GetAllocatedBytesForCurrentThread(),start=Stopwatch.GetTimestamp();
                mouse.Move(next);
                double ms=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
                long bytes=GC.GetAllocatedBytesForCurrentThread()-before;
                Require(view.CameraVersion>previous,"Drag failed to update the view.");
                await signal.Task.WaitAsync(TimeSpan.FromSeconds(5));
                Require(s.Project.State.Revision==revision && view.Shown.Stamp==revision,
                    "Drag changed the project before release.");
                if (i<warmup) continue;
                inputMs.Add(ms);
                acceptedMs.Add(Stopwatch.GetElapsedTime(start,view.LastPresented).TotalMilliseconds);
                routedBytes.Add(bytes);
                pace.Record(view);
            }
        }
        finally {view.Presented-=Accepted;}
        return new{warmup,trials,s.State.Count,size=view.Settings.Size.ToString(),view.Settings.Metres,
            inputMs=Pace.Times(inputMs),arrivalMs=Pace.Times(acceptedMs),routedBytes=Pace.Times(routedBytes),
            renderer=pace.Data};
    }

    private static void ControllerClock(Session session,string folder)
    {
        using var keyboard=new PlayClock(session.Tools.Controls);
        using var pad=new PlayClock(session.Tools.Controls);
        // Meridian binds Reset to R, the middle mouse button and Pad.North.
        // Pad.Left and Key.A share MoveLeft. Cross the real native ABI here.
        var state=new ControllerState(31,1u<<3|1u<<13,0,0,0,0);
        keyboard.Key(21,true);
        keyboard.Key(4,true);
        pad.Controller(state);
        var expected=keyboard.Plan(8333334);
        var actual=pad.Plan(8333334);
        Require(expected==actual && expected.Sample.Buttons.Held==1 &&
            actual.Sample.Move==new Vector2(-1,0),"Meridian pad/key mismatch");
        pad.Cancel();
        Require(pad.Plan(8333334).Sample==default,"Focus lost a controller release");
        pad.Controller(state);
        pad.Controller(default);
        var tap=pad.Plan(8333334).Sample;
        Require(tap.Buttons==new ButtonInput(0,1) && tap.Move==default,"Missed a short controller press");
        const int steps=24000;
        long start=0,allocated=0;
        for (int i=-1000;i<steps;i++)
        {
            if (i==0)
            {
                start=Stopwatch.GetTimestamp();
                allocated=GC.GetAllocatedBytesForCurrentThread();
            }
            pad.Controller(state with {X=(short)i});
            actual=pad.Plan(8333334);
            if (actual.Sample!=expected.Sample || actual.Count!=1 || actual.Dropped!=0)
                throw new InvalidDataException("A repeated controller report changed a held action");
        }
        long bytes=GC.GetAllocatedBytesForCurrentThread()-allocated;
        double ms=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
        // Project borrowed spans only after the allocation measurement.
        static object Sample(TickInput input)=>new
        {
            input.Move,input.Buttons,input.Gamepad,input.Pointer,input.Text,input.Menu,input.Binding,input.PlayerCount,
            players=Enumerable.Range(0,input.PlayerCount).Select(input.Player).ToArray(),
            interactions=input.Interactions.ToArray()
        };
        var report=new{steps,bytes,ms,tap=Sample(tap),expected=new
            {expected.Dropped,expected.Count,expected.WaitNanoseconds,sample=Sample(expected.Sample)}};
        File.WriteAllText(Path.Combine(folder,"Controller.json"),JsonSerializer.Serialize(report,
            new JsonSerializerOptions(Json){IncludeFields=true}));
        Require(bytes==0,"Managed allocations in controller and clock path");
    }

    private static async Task PlayViews(StudioWindow host,int displays)
    {
        var s=host.Session;
        var scene=host.Scene;
        var game=host.Game;
        var folder=s.Options.Check!;
        var dock=host.Dock;
        var screens=host.Screens.All;
        var process=Process.GetCurrentProcess();
        void Capture(string name,Control c,double scale=1)=>StudioWindow.Capture(c,Path.Combine(folder,name+".png"),scale);
        var playCenter=host.Play.TranslatePoint(default,host.Shell);
        dock.Float("game");
        var detachable=dock.Windows.Single();
        game.Configure(game.Settings with {Statistics=true});
        scene.Configure(scene.Settings with {Limit=15});
        ControllerClock(s,folder);
        s.ToggleController();
        Require(s.Controllers is {Polling:false},"Controller polling before capture");
        s.PlayStop();
        await Until(()=>game.Failed || game.Presentations>10 && s.Project.State.Revision.Tick>20,"Game start");
        Require(!game.Failed,"Game initialization failed.");
        float key=s.Project.Find(14).World.M43;
        game.Area.Focus();
        // French AZERTY Q occupies the physical A key. Studio gameplay
        // must agree with the standalone SDL scancode on the same board.
        game.Area.RaiseEvent(new KeyEventArgs{RoutedEvent=InputElement.KeyDownEvent,
            Source=game.Area,Key=Key.Q,KeySymbol="q",PhysicalKey=PhysicalKey.A});
        await Until(()=>s.Project.Find(14).World.M43<key-.03f,"Game never received physical A",4);
        Require(game.Capturing && s.Controllers is {Polling:true},"No input owner");
        scene.Area.Focus();
        host.ReleaseViews(detachable);
        await Until(()=>s.Project.Find(14).World.M43>=key-.0001f,"Lost input release",4);
        Require(!game.Capturing && s.Controllers is {Polling:false},"Focus loss left game input captured");
        s.ToggleController();
        Require(s.Controllers==null,"Controller still enabled after opt-out");
        s.PauseResume();
        await Until(()=>game.Shown.Stamp==s.Project.State.Revision,"Paused game");
        var second=(WorldView)host.Workspaces.Add("game","game").Owner!;
        second.Configure(game.Settings);
        await Until(()=>second.Failed || second.Loaded && second.Displayed==second.CameraVersion,"Second Game never rendered");
        Require(!second.Failed,"Second Game failed.");
        var primaryImage=game.Area.Children.OfType<FrameImage>().Single();
        var secondaryImage=second.Area.Children.OfType<FrameImage>().Single();
        long copiesBefore=primaryImage.Copies+secondaryImage.Copies;
        int shownBefore=game.Presentations+second.Presentations;
        int sharedBefore=game.SharedFrames+second.SharedFrames;
        s.PauseResume();
        await Until(()=>second.SharedFrames+game.SharedFrames>=sharedBefore+10,"Identical previews were not coalesced");
        int shared=second.SharedFrames+game.SharedFrames-sharedBefore;
        int shown=game.Presentations+second.Presentations-shownBefore;
        long copies=primaryImage.Copies+secondaryImage.Copies-copiesBefore;
        Require(shown-copies>=10,$"Identical views made {copies} copies for {shown} presentations and {shared} joins.");
        second.Configure(second.Settings with {Size=ViewSize.Portrait,Statistics=false});
        await Until(()=>second.Displayed==second.CameraVersion,"Portrait preview");
        await Flush();
        Require(Math.Abs(second.Region().Width/second.Region().Height-9d/16)<.001 &&
            game.Settings.Size==ViewSize.HD,"Game shape leaked across panels.");
        Capture("DualGame",(Control)detachable.Content!,detachable.RenderScaling);
        dock.Close(second.Id);
        double startMemory=process.PrivateMemorySize64/1048576d;
        var screenCases=new List<object>();
        foreach (var display in screens)
        {
            dock.ToDisplay(game.Id,display);
            await Task.Delay(250);
            var viewCount=game.Presentations;
            game.FullScreen(display);
            var preview=game.FullWindow!;
            await Until(()=>preview.WindowState==WindowState.FullScreen && preview.RenderScaling==display.Scaling &&
                preview.Screens.ScreenFromWindow(preview)==display && game.Presentations>viewCount+10,"Full-screen scale/position",10);
            Require(Math.Abs(preview.ClientSize.Width*preview.RenderScaling-display.Bounds.Width)<3,"Full-screen width");
            Capture($"Full{screenCases.Count+1}",game.Area,preview.RenderScaling);
            var pacing=new Pace();
            var timer=Stopwatch.StartNew();
            var first=s.Project.State.Revision;
            var cpu=process.TotalProcessorTime;
            ulong dropped=s.Player.Stream.Dropped;
            game.Presented+=pacing.Record;
            await Until(()=>pacing.Count>=150,"Frame sample");
            game.Presented-=pacing.Record;
            var last=s.Project.State.Revision;
            double seconds=timer.Elapsed.TotalSeconds;
            double cpuSeconds=(process.TotalProcessorTime-cpu).TotalSeconds;
            var ticks=last.Tick-first.Tick;
            var missed=s.Player.Stream.Dropped-dropped;
            Require(first.Generation==last.Generation && Math.Abs((ticks+missed)/seconds-120)<8,"Unexpected simulation rate");
            screenCases.Add(new{display.DisplayName,preview.RenderScaling,hz=Frequency(display),seconds,ticks,missed,cpuSeconds,
                pacing=pacing.Data,game.Statistics});
            game.Area.RaiseEvent(new KeyEventArgs{RoutedEvent=InputElement.KeyDownEvent,Source=game.Area,Key=Key.Escape,KeyModifiers=KeyModifiers.Shift});
            Require(game.FullWindow==null && !game.Capturing,$"Shift+Esc left window={game.FullWindow!=null} captured={game.Capturing}");
            await Flush();
            Require(!game.Capturing,"Game reacquired input without interaction");
        }
        dock.Dock("console","game","bottom");
        await Flush();
        var resizing=new Pace();
        var resizeMs=new List<double>();
        var resizeWatch=Stopwatch.StartNew();
        game.Presented+=resizing.Record;
        var before=game.Presentations;
        for (int i=0;i<32;i++)
        {
            long now=Stopwatch.GetTimestamp();
            if (i%4==0) dock.ToDisplay("game",screens[(i/4)%displays]);
            detachable.Width=712+8*(i%9);
            detachable.Height=462+8*(i%13);
            detachable.UpdateLayout();
            resizeMs.Add(Stopwatch.GetElapsedTime(now).TotalMilliseconds);
            await Task.Delay(45);
        }
        game.Presented-=resizing.Record;
        Capture("Resize",(Control)detachable.Content!,detachable.RenderScaling);
        Require(game.Presentations>before+5 && host.Play.TranslatePoint(default,host.Shell)==playCenter,"Resize or Play position");
        // High-resolution live previews rotate two images. Keep the
        // displayed frame but retire the extra surface with the worker.
        var normal=game.Settings;
        var image=game.Area.Children.OfType<FrameImage>().Single();
        game.Configure(normal with {Size=ViewSize.QHD});
        await Until(()=>game.Failed || game.Displayed==game.CameraVersion && image.HasSpare,
            "No rotating QHD preview",30);
        Require(!game.Failed,"QHD preview failed");
        dock.Dock("console","project");
        dock.Show("project");
        dock.Dock("game","scene");
        dock.Show("scene");
        await Task.Delay(350);
        int hidden=game.Presentations;
        await Task.Delay(400);
        Require(hidden==game.Presentations && sessionRunning(),"Hidden Game still submitting or simulation stopped");
        bool sessionRunning()=>s.Player.Stream.Running;
        byte[] SavedFrame()
        {
            using var png=new MemoryStream();
            game.SaveImage(png);
            png.Position=0;
            return SHA256.HashData(png);
        }
        var snapshot=SavedFrame();
        await Until(()=>!image.HasSpare,"Hidden Game retained its QHD spare bitmap",9);
        Require(hidden==game.Presentations && sessionRunning() && snapshot.SequenceEqual(SavedFrame()),
            "Releasing the hidden Game changed its last saved image or simulation");
        dock.Show("game");
        await Until(()=>game.Failed || game.Presentations>hidden && image.HasSpare,"No resumed QHD preview",30);
        Require(!game.Failed && sessionRunning(),"Reopening the QHD Game stopped Play");
        Console.WriteLine("Released the hidden QHD spare, preserved the saved frame and resumed Play");
        game.Configure(normal);
        dock.Show("scene");
        process.Refresh();
        var endMemory=process.PrivateMemorySize64/1048576d;
        s.PlayStop();
        await Flush();
        File.WriteAllText(Path.Combine(folder,"PlayViews.json"),JsonSerializer.Serialize(new{screenCases,shared,shown,copies,resizeRender=resizing.Data,
            resizeLayout=Pace.Times(resizeMs),memoryMiB=new{startMemory,endMemory},hidden},Json));
    }
}
