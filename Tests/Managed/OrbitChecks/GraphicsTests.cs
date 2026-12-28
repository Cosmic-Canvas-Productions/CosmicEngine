using Cosmic.Studio;
using Cosmic.Tools;
using SkiaSharp;
using System.Diagnostics;
using System.Numerics;
using System.Text.Json;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // Independent project. No bundled sample, existing assets, game scripts
    // or interactive file picker participate in the round trip.
    private static int GraphicsTests(string output,string backend)
    {
        if (Path.Exists(output)) throw new IOException("Choose a fresh graphics output folder.");
        var rays=backend switch
        {
            "off"=>RayBackend.Automatic,"software"=>RayBackend.Software,"hardware"=>RayBackend.Hardware,
            _=>throw new ArgumentException("Expected off, software or hardware")
        };
        bool trace=backend!="off";
        Directory.CreateDirectory(output);
        var game=GameWorkspace.NewStudioProject(Path.Combine(output,"Cameras"),"Long view",false,256,0,camera:true);
        File.WriteAllText(Path.Combine(game.Scripts,"Shots.cs"),"""
            using Cosmic;
            [Script(3201)]
            public sealed class Shots : Behaviour
            {
                [Expose(1)] public ObjectReference Main;
                [Expose(2)] public ObjectReference Side;
                public override void FixedUpdate(ScriptContext item)
                {
                    if (item.Time.Tick>2) return;
                    var main=item.Scene.Get(Main.Id);
                    var other=item.Scene.Get(Side.Id);
                    if (main.Camera is not { Output:CameraOutput.Primary, Width:.5f, FarClip:2500 } lens ||
                        other.Camera is not { Output:CameraOutput.Overlay, X:.5f, OrthographicHeight:640 })
                        throw new System.Exception("Lost installed camera output");
                    if (item.Time.Tick==1) main.SetCamera(1f,lens with { Priority=99 });
                    if (item.Time.Tick==2 && lens.Priority==99) item.Log("Verified camera outputs");
                }
            }
            """);
        string hdr=Path.Combine(output,"Blue and red.hdr");
        using (var file=File.Create(hdr))
        {
            file.Write("#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 4\n"u8);
            for (int i=0;i<8;i++) file.Write(i%4<2 ? new byte[]{192,0,0,129} : new byte[]{0,0,192,129});
        }
        return Program.Launch(["--project",game.Root,"--trust-project","--raster","--cache",
            Path.Combine(output,"Cache"),"--check",Path.Combine(output,"Studio")],async host=>
        {
            var s=host.Session;
            var p=s.Project;
            string Stamp()=>s.Tools.Status().Revision;
            Require(s.Ready && s.ActiveCode!=null,"Missing startup code. "+s.CompilerOutput);
            var main=new CameraSettings { NearClip=.35f,FarClip=2500,Output=CameraOutput.Primary,Priority=5,Width=.5f };
            var side=new CameraSettings {
                NearClip=0,FarClip=1200,OrthographicHeight=640,Output=CameraOutput.Overlay,X=.5f,Width=.5f };
            ulong first=p.CreateBatch(p.State.Revision,[
                new("Map",Local:Matrix4x4.CreateRotationY(MathF.PI)*Matrix4x4.CreateTranslation(0,0,-500),
                    Camera:new(1){Settings=side}),
                new("Player",Local:Matrix4x4.CreateTranslation(0,0,500),Camera:new(1){Settings=main}),
                new("Distant",Local:Matrix4x4.CreateScale(140),Mesh:new MeshComponent(1,[2])),
                new("Director",Scripts:[3201],Fields:[ScriptField.Draft(3201,1,1),ScriptField.Draft(3201,2,0)])]);
            s.Refresh();
            static string SkyFile(ulong id)=>FormattableString.Invariant($"Skies/{id}.cibl");
            ulong sky=await Task.Run(()=>LightingPane.PublishResource(s.Options.AssetsDirectory,SkyFile,
                file=>Require(Host.cosmic_bake_panorama(hdr,file)==0,"Studio could not bake the panorama.")));
            // The authored pass uses axial depth, the selected camera's
            // projection and its own last output. The sky remains unchanged.
            var builder=new FramePassBuilder();
            _=builder.Sin(builder.Seconds); // Dead nodes must not be serialized.
            var tint=builder.Constant(new Vector4(0,1.25f,0,0));
            var previous=builder.SampleHistory(builder.UV);
            var live=builder.Lerp(tint,previous,builder.HistoryValid*.25f);
            var result=builder.Lerp(builder.Scene,live,builder.Step(builder.Depth,builder.FarClip*.9f));
            var program=builder.Compile(result);
            Require(!program.AsSpan().SequenceEqual(builder.Compile(builder.Seconds)),"Invalid frame pass output selection.");
            bool invalid=false;
            try { _=builder.Lerp(builder.Depth,new FramePassBuilder().Scene,tint); }
            catch (ArgumentException) {invalid=true;}
            Require(invalid,"Frame pass accepted an input from another program.");
            static string PassFile(ulong id)=>FormattableString.Invariant($"Passes/{id}.cfx");
            ulong pass=LightingPane.PublishResource(s.Options.AssetsDirectory,PassFile,file=>
            {
                File.WriteAllBytes(file,program);
                Require(Host.cosmic_validate_frame_program(file)==0,"Studio rejected a C# frame pass.");
            });
            var lighting=s.Tools.Lighting(Stamp()).Settings with {
                Panorama=sky,FramePass=pass,SkyModel=SkyModel.Panorama,SkyTint=Vector3.One,SkyLux=.3f,SunLux=0,Ev100=0,
                Metering=MeterMode.Manual,Bloom=0,Vignette=0,TextureMiB=2,TextureUploadKiB=8,
                ResidentTextureSide=32,ShadowDistance=640,IndirectDistance=640,RayDistance=2600 };
            s.Edit((t,r)=>t.SetLighting(r,lighting));
            await s.Save();
            s.Debugger.Begin(continuous:false);
            s.Tools.Step(Stamp(),8);
            s.Refresh();
            Require(p.Find(first+1).Camera?.Settings.Priority==99 && p.Find(first).Camera?.Settings==side,
                "The script failed to change camera settings during Play.");
            const int w=320,h=180;
            static void CheckFrame(Func<int,int,SKColor> pixel,string label)
            {
                int difference(int x,int y)=>pixel(x,y).Red-pixel(x,y).Blue;
                static bool Green(SKColor color)=>color.Green>Math.Max(color.Red,color.Blue)+45;
                int left=difference(w/4,15),right=difference(3*w/4,15);
                int a=difference(w/4,h/2),b=difference(3*w/4,h/2);
                Console.WriteLine($"{label} sky={left},{right} opaque={a},{b}");
                Require(left>35 && right< -35 && a<left-15 && b>right+15,
                    label+" lost its distant object, directional sky or split screen.");
                Require(Green(pixel(w/4,h/2)) && Green(pixel(3*w/4,h/2)),
                    label+" did not run the authored depth pass on both distant objects.");
            }
            var settings=new ViewOptions(Raster:!trace,Rays:rays,TraceInPlay:trace);
            using (var display=new Display(s.Options with {Raster=false,Validation=true},settings.Style))
            {
                uint[] pixels=new uint[w*h];
                var obsolete=new RenderQueue.Channel(_=>{},_=>{});
                obsolete.Begin(new(new(w,h,0,1),p.State.Revision,0,true,default,settings.Style,
                    Refresh:RenderQueue.RefreshPolicy.Edit));
                obsolete.SupersedeEdit();
                Require(!display.Sync(p,obsolete,default),
                    "A withdrawn request synchronized its resources despite an unchanged revision.");
                foreach (float x in new[]{.25f,.75f})
                {
                    uint flags=DisplayRequest.Game|DisplayRequest.Pick|DisplayRequest.Snapshot;
                    if (trace) flags|=DisplayRequest.Reference;
                    DisplayRequest request=new(w,h,flags,1,Pointer:new(x,.5f));
                    display.Sync(p,request);
                    var frame=display.Draw(request,pixels);
                    Require(frame is {HasCamera:1,Errors:0} && frame.Camera.FarClip==2500 &&
                            frame.Camera.Eye.Z==500 && frame.Picked==first+2,"Studio camera or pick mismatch. "+frame);
                    if (trace) Require(display.Readings().PathSamples==1,"Studio did not trace gameplay.");
                    CheckFrame((a,b)=>
                    {
                        uint value=pixels[b*w+a];
                        return new SKColor(value);
                    },"Studio");
                }
            }
            s.PlayStop();
            Require(p.Find(first+1).Camera?.Settings==main,"Stop did not restore the authored camera.");
            string folder=Path.Combine(output,"Published");
            await s.Game!.Export(s.Tools,Stamp(),null,folder,s.Token);
            var copy=Path.Combine(folder,"Assets",SkyFile(sky));
            Require(File.Exists(copy) && File.ReadAllBytes(copy).SequenceEqual(
                File.ReadAllBytes(Path.Combine(s.Options.AssetsDirectory,SkyFile(sky)))),
                "Missing or changed exported environment map.");
            Require(File.ReadAllBytes(Path.Combine(folder,"Assets",PassFile(pass))).SequenceEqual(program),
                "Missing or changed frame pass in exported game.");
            using var scene=JsonDocument.Parse(File.ReadAllBytes(Path.Combine(folder,"Assets","Game.scene.json")));
            var env=scene.RootElement.GetProperty("environment");
            Require(env.GetProperty("textureMiB").GetUInt32()==2 && env.GetProperty("textureUploadKiB").GetUInt32()==8 &&
                env.GetProperty("residentTextureSide").GetUInt32()==32,"Export changed texture streaming limits.");
            string capture=Path.Combine(output,"Game.png");
            var run=new ProcessStartInfo(Path.Combine(folder,"Play.exe")) {
                UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,RedirectStandardError=true,
                WorkingDirectory=output,ArgumentList={"--frames","3","--verify","--size","320x180","--rays",backend,
                    "--mute","--validation","--diagnostics","--no-checkpoints","--capture",capture,
                    "--pipeline-cache",Path.Combine(output,"PlayerCache")} };
            if (trace) run.ArgumentList.Add("--path-trace");
            using var child=Process.Start(run)!;
            var standard=child.StandardOutput.ReadToEndAsync();
            var errors=child.StandardError.ReadToEndAsync();
            await child.WaitForExitAsync(s.Token);
            string log=await standard+await errors;
            File.WriteAllText(Path.Combine(output,"Player.log"),log);
            string expected=backend=="hardware" ? "Tracing: Vulkan ray queries" : "Tracing: software BVH";
            Require(child.ExitCode==0 && log.Contains("Verified camera outputs") && log.Contains("Validation errors: 0") &&
                log.Contains("Headless replay matched") && (!trace || log.Contains(expected)),"Game launch failed. "+log);
            using var image=SKBitmap.Decode(capture);
            CheckFrame(image.GetPixel,"Player");
            Console.WriteLine("Passed camera selection, projected picks, HDR, C# frame pass, streaming settings and installed "+backend+" game.");
        });
    }
}
