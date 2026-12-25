using Cosmic.Studio;
using Cosmic.Tools;
using SkiaSharp;
using System.Diagnostics;
using System.Numerics;
using System.Text.RegularExpressions;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // Only the harness sees Studio and its test helpers. The exported game
    // compiles Orchard.cs against the same public references as any project.
    private static int PublicGame(string output,bool terraces)
    {
        if (Path.Exists(output)) throw new IOException("Choose a fresh game output directory.");
        string At(string name)=>Path.Combine(output,name);
        Directory.CreateDirectory(output);
        var game=GameWorkspace.NewStudioProject(At("Orchard"),"Orchard",false,256,0);
        using (var source=typeof(Checks).Assembly.GetManifestResourceStream("Orchard.cs")!)
        using (var script=File.Create(Path.Combine(game.Scripts,"Orchard.cs"))) source.CopyTo(script);
        return Program.Launch(["--project",game.Root,"--trust-project","--raster","--cache",
            At("Cache"),"--profile",At("Profile"),"--check",At("Studio")],async host=>
        {
            var s=host.Session;
            var p=s.Project;
            string Stamp()=>s.Tools.Status().Revision;
            Require(s.Ready && s.ActiveCode!=null,"Missing game assembly. "+s.CompilerOutput);
            var objects=new List<NewObject>();
            int Add(NewObject value)
            {
                objects.Add(value);
                return objects.Count-1;
            }

            // Compare a flat plot against branches with unrelated ordering,
            // component mixtures, parent transforms and different counts.
            var beds=new List<int>();
            int left=-1,right=-1;
            int count=terraces ? 117 : 73;
            void Plots()
            {
                int? parent=null;
                for (int i=0;i<count;i++)
                {
                    if (terraces && i%10==0)
                        parent=Add(new("Terrace",Local:Matrix4x4.CreateTranslation(1,0,0)));
                    int index=terraces ? count-i-1 : i;
                    float x=index<2 ? 4*index-2 : index%15*.6f-4.2f;
                    float y=index<2 ? 0 : 1.45f+index/15*.35f;
                    ulong[] roles=index switch {
                        0=>terraces ? [882503,882501,882502] : [882501,882502,882503],
                        1=>[882503,882501],
                        2=>[882504,882501],
                        _=>index%3==0 ? [882502,882501] : [882501]
                    };
                    // The right bed starts drier, then gains water while
                    // the left loses it. The dormant bed stays completely dry.
                    int moisture=index switch { 0=>300,1=>299,2=>0,_=>100000+index };
                    var bed=Add(new("Bed",ParentIndex:parent,
                        Local:Matrix4x4.CreateTranslation(x-(terraces ? 1 : 0),y,0),Scripts:roles,
                        Fields:[new ScriptField(882501,1,moisture)]));
                    beds.Add(bed);
                    if (index==0) left=bed;
                    if (index==1) right=bed;
                }
            }

            if (terraces) Plots();
            int nozzle=Add(new("Nozzle",Local:Matrix4x4.CreateTranslation(-4,-4,0),
                Mesh:new MeshComponent(1,[6])));
            int valve=Add(new("Sprinkler",Local:Matrix4x4.CreateScale(.5f)*Matrix4x4.CreateTranslation(0,-3,0),
                Mesh:new MeshComponent(3,[5]),Scripts:[882505],Fields:[
                ScriptField.Draft(882505,1,nozzle),new ScriptField(882505,2,4)]));
            if (!terraces) Plots();
            for (int i=0;i<81;i++)
                Add(new("Border",Local:Matrix4x4.CreateScale(.25f)*
                    Matrix4x4.CreateTranslation(i%27*.36f-4.68f,-1.4f-i/27*.4f,0),
                    Mesh:new MeshComponent(1,[3])));
            int cloth=Add(new("Shade",Local:Matrix4x4.CreateRotationX(MathF.PI/2)*
                Matrix4x4.CreateTranslation(-2,-4,0),Mesh:new MeshComponent(2,[5])));
            int wind=Add(new("Flag",Local:Matrix4x4.CreateTranslation(2,-4,0),Mesh:new MeshComponent(1,[2])));

            var eye=Matrix4x4.CreateTranslation(0,0,10);
            for (int i=0;i<19;++i)
                Add(new("Study",Local:eye,Camera:new(1){Settings=new() {Output=CameraOutput.Disabled}}));
            var map=new CameraSettings {Output=CameraOutput.Overlay,OrthographicHeight=12,X=.5f,Width=.5f};
            var lens=new CameraSettings {Output=CameraOutput.Primary,Priority=5,Width=.5f};
            Add(new("Map",Local:eye,Camera:new(1){Settings=map}));
            Add(new("Sprinkler view",Local:eye,Camera:new(2*MathF.Atan(.6f)){Settings=lens}));

            ulong first=p.CreateBatch(p.State.Revision,objects.ToArray());
            ulong Id(int index)=>first+(ulong)index;
            p.SetMeshMotion(p.State.Revision,Id(cloth),new() {
                Kind=MeshMotionKind.Cloth,Axis=Vector3.UnitZ,Wind=new(1,0,0)});
            p.SetMeshMotion(p.State.Revision,Id(wind),new() {
                Kind=MeshMotionKind.Wind,Wind=new(1,0,0),Gust=.5f});
            s.Refresh();
            var lighting=s.Tools.Lighting(Stamp()).Settings with {
                Metering=MeterMode.Manual,Bloom=0,Vignette=0,TextureMiB=2,TextureUploadKiB=8,
                ResidentTextureSide=32 };
            s.Edit((t,r)=>t.SetLighting(r,lighting));
            await s.Save();
            s.Debugger.Begin(continuous:false);

            const int w=320,h=180;
            static int SampleX(bool west,int view)=>(west ? 50 : 110)+view*(w/2);
            static void CheckImage(Func<int,int,SKColor> pixel,bool west,string phase)
            {
                for (int view=0;view<2;view++)
                {
                    var color=pixel(SampleX(west,view),h/2);
                    var sky=pixel(SampleX(!west,view),h/2);
                    int distance=Math.Abs(color.Red-sky.Red)+Math.Abs(color.Green-sky.Green)+Math.Abs(color.Blue-sky.Blue);
                    Console.WriteLine($"{phase} view={view} active={color} inactive={sky}");
                    Require(distance>55 && color.Red-color.Blue>sky.Red-sky.Blue+15,
                        $"{phase} did not place the saffron nozzle in view {view}.");
                }
            }

            var settings=new ViewOptions(Raster:true);
            using (var display=new Display(s.Options with {Validation=true},settings.Style))
            {
                uint[] pixels=new uint[w*h];
                foreach (bool west in new[] {true,false})
                {
                    s.Tools.Step(Stamp(),4);
                    s.Refresh();
                    ulong expected=Id(west ? left : right);
                    Require(p.Find(Id(valve)).World.M41==p.Find(expected).World.M41,
                        "The supply valve did not follow the active bed.");
                    foreach (var index in beds)
                    {
                        var mesh=p.Find(Id(index)).Mesh;
                        Require(Id(index)==expected ? mesh is {Asset:1,Materials:[6]} : mesh==null,
                            "Incorrect live visual on bed "+Id(index));
                    }
                    for (int view=0;view<2;view++)
                    {
                        uint flags=DisplayRequest.Game|DisplayRequest.Pick|DisplayRequest.Snapshot;
                        DisplayRequest request=new(w,h,flags,1,Pointer:new((float)SampleX(west,view)/w,.5f));
                        display.Sync(p,request);
                        var frame=display.Draw(request,pixels);
                        Require(frame is {HasCamera:1,Errors:0} && frame.Picked==expected,
                            $"Wrong selected bed in view {view}. Expected {expected}, got {frame}.");
                    }
                    CheckImage((a,b)=>new SKColor(pixels[b*w+a]),west,"Studio tick "+p.State.RunTick);
                }
            }
            s.PlayStop();
            Require(beds.All(i=>p.Find(Id(i)).Mesh==null) && p.Find(Id(valve)).World.M41==0,
                "Stop retained the temporary nozzle or valve position.");
            string folder=At("Published");
            await s.Game!.Export(s.Tools,Stamp(),null,folder,s.Token);

            // Replay both phases, matching the same final state across workers
            // and checking actual rendered pixels in each exported camera.
            string? initial=null,world=null;
            foreach (var (frames,workers) in new[] {(1,1),(2,1),(2,2),(2,8)})
            {
                string runName=$"Player-{frames}-{workers}";
                string capture=At(runName+".png");
                var run=new ProcessStartInfo(Path.Combine(folder,"Play.exe")) {
                    UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,RedirectStandardError=true,
                    WorkingDirectory=output,ArgumentList={"--frames",frames.ToString(),"--verify","--size","320x180",
                        "--workers",workers.ToString(),"--raster","--mute","--validation","--diagnostics",
                        "--no-checkpoints","--capture",capture,"--pipeline-cache",At("PlayerCache")} };
                using var process=Process.Start(run)!;
                var stdout=process.StandardOutput.ReadToEndAsync();
                var stderr=process.StandardError.ReadToEndAsync();
                await process.WaitForExitAsync(s.Token);
                string log=await stdout+await stderr;
                File.WriteAllText(At(runName+".log"),log);
                var digest=Regex.Match(log,@"world=([a-f0-9]{16})");
                Require(process.ExitCode==0 && digest.Success && log.Contains("Validation errors: 0") &&
                    log.Contains($"Player workerLimit={workers} ") &&
                    log.Contains("Headless replay matched") && log.Contains("Watering bed "+Id(left)) &&
                    log.Contains("Watering bed "+Id(right))==(frames==2),runName+" failed. "+log);
                if (frames==1) initial=digest.Value;
                else
                {
                    Require(initial!=digest.Value,"The valve never moved in the exported game.");
                    world??=digest.Value;
                    Require(world==digest.Value,"Worker limit changed the exported state.");
                }
                using var result=SKBitmap.Decode(capture);
                CheckImage(result.GetPixel,frames==1,runName);
            }
            Console.WriteLine($"Passed {count} beds, {objects.Count} objects, two outputs, {world}.");
        });
    }
}
