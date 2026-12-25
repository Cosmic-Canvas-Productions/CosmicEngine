using System.Diagnostics;
using System.Numerics;
using System.Security.Cryptography;
using System.Text.Json;
using Avalonia.Input;
using Cosmic.Studio;
using Cosmic.Tools;
using SkiaSharp;

namespace Cosmic.OrbitChecks;
internal static partial class Checks
{
    private static int MaterialTests(string repo,string output,string pass)
    {
        string path=Path.Combine(output,"Atelier");
        if (pass=="create")
        {
            if (Path.Exists(output)) throw new IOException("Please use a new materials directory.");
            Directory.CreateDirectory(output);
            GameWorkspace.NewStudioProject(path,"Atelier",chartDensity:0);
        }
        string folder=Path.Combine(output,pass);
        return Program.Launch(["--project",path,"--trust-project","--raster","--cache",
            Path.Combine(repo,"out","Phase3","Cache"),"--check",folder,"--validation"],async host=>
        {
            var s=host.Session;
            var p=s.Project;
            var book=new GraphLibrary(s);
            var steps=new List<object>();
            string Stamp()=>s.Tools.Status().Revision;
            var timer=Stopwatch.StartNew();
            void Pass(string name,object value)
            {
                steps.Add(new{name,value,ms=timer.Elapsed.TotalMilliseconds});
                File.WriteAllText(Path.Combine(folder,"Steps.json"),JsonSerializer.Serialize(steps,Json));
                Console.WriteLine("Passed "+name);
            }
            static string Hash(string file)=>Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(file)));
            async Task Frame(string name)
            {
                host.Dock.Show("scene");
                await Until(()=>host.Scene.Displayed==host.Scene.CameraVersion && host.Scene.Shown.Stamp==p.State.Revision,"Stale Scene.");
                await Flush();
                StudioWindow.Capture(host.Shell,Path.Combine(folder,name+".png"));
            }
            float[] Local(float x,float y,float z,float w=1,float h=1,float d=1)=>
                EditService.Matrix(Matrix4x4.CreateScale(w,h,d)*Matrix4x4.CreateTranslation(x,y,z));
            if (pass=="create")
            {
                host.Scene.SetCamera(new(new(3.2f,2.4f,5.5f),new(0,.66f,0),Vector3.UnitY,.87f));
                host.Invoke("scene.camera");
                host.Invoke("scene.light");
                var graph=SurfaceGraph.New("Harlequin").AddInstance("Coral");
                graph=graph.Set(1,graph.Current(1,1) with {Tint="#b52245"});
                var result=await book.Publish(new(graph,[],null),Stamp(),s.Token);
                Require(result.Document.Graph.Instances.Select(x=>x.Material).SequenceEqual(["7","8"]),"Unstable graph IDs.");
                var operations=new AssetOperations(s);
                var publishedIndex=Enumerable.Range(1,(int)p.Library.Files-1).Select(i=>(uint)i)
                    .Single(index=>p.SourceAt(index).Path==result.Document.Origin!.Source);
                foreach (var replacement in new string?[]{null,"never-read.gltf"})
                {
                    var revision=Stamp();
                    try
                    {
                        await operations.Transfer(publishedIndex,"Misplaced",replacement,s.Token);
                        throw new Exception("A generic transfer severed a published material graph.");
                    }
                    catch (InvalidOperationException ex) when (ex.Message.Contains("material graph",StringComparison.Ordinal)) {}
                    Require(Stamp()==revision && !Directory.Exists(Path.Combine(path,"Assets","Misplaced")) &&
                        book.Open(7,s.Token).Origin==result.Document.Origin,"Blocked graph transfer changed the source.");
                }
                var baseSurface=BakedSurface.Read(s,7);
                var otherSurface=BakedSurface.Read(s,8);
                var reference=new SurfaceProgram(graph,0,new Dictionary<string,GraphMap>()).Bake(512,s.Token);
                Require(baseSurface.Base.SequenceEqual(reference.Base) && baseSurface.Packed.SequenceEqual(reference.Packed) &&
                    !baseSurface.Base.SequenceEqual(otherSurface.Base),"Compiled textures differ from preview.");
                Pass("Published graph and instance, exact native texture readback",new{result.Bytes,result.Side,result.Library});
                var made=s.Tools.CreateBatch(Stamp(),[
                    new("Plinth",Local:Local(0,-.125f,0,5,.25f,3),Components:new(new("1",["2"]),null,null)),
                    new("Pattern",Local:Local(-1,.68f,0,1.35f,1.35f,1.35f),Components:new(new("3",["7"]),null,null)),
                    new("Variation",Local:Local(1,.68f,0,1.25f,1.25f,1.25f),Components:new(new("1",["8"]),null,null))]);
                s.Refresh();
                s.Select(ulong.Parse(made.Ids[2]));
                await s.Save();
                await Frame("Assignments");
                // Warm both frame slots. Base color has no temporal
                // lighting, so a round trip must restore identical pixels.
                var originalOptions=host.Scene.Settings;
                host.Scene.Configure(originalOptions with {Shading=Shading.Albedo,Statistics=true});
                async Task<string> Pixels()
                {
                    await Until(()=>host.Scene.Settled,"No settled frame after publishing material.");
                    using var pixels=new MemoryStream();
                    host.Scene.SaveImage(pixels);
                    return Convert.ToHexString(SHA256.HashData(pixels.ToArray()));
                }
                for (int i=0;i<2;++i) {
                    await Pixels();
                    host.Scene.SetCamera(host.Scene.Orbit);
                }
                var before=await Pixels();
                var initial=book.Open(7,s.Token);
                var second=initial.Graph.Change(initial.Graph.Current(3,0) with {Value=12});
                var revised=await book.Publish(initial with {Graph=second},Stamp(),s.Token);
                Require(p.Find(5).Mesh!.Materials[0]==8 && p.Find(4).Mesh!.Materials[0]==7 &&
                    !baseSurface.Base.SequenceEqual(BakedSurface.Read(s,7).Base) &&
                    !otherSurface.Base.SequenceEqual(BakedSurface.Read(s,8).Base),"Instance propagation lost bindings.");
                var changed=await Pixels();
                uint uploads=host.Scene.Statistics.UploadCount;
                Require(changed!=before,"Texture publication left the previous image on screen.");
                var back=await book.Publish(revised.Document with {Graph=initial.Graph},Stamp(),s.Token);
                Require(await Pixels()==before,"Restoring the material did not restore the viewport.");
                uploads+=host.Scene.Statistics.UploadCount;
                revised=await book.Publish(back.Document with {Graph=second},Stamp(),s.Token);
                Require(await Pixels()==changed,"Republishing the material changed its appearance.");
                uploads+=host.Scene.Statistics.UploadCount;
                Pass("Republished layers in a live Scene view",new{before,changed,uploads});
                Require(uploads==0,"Texture-only edits rebuilt the Scene instance buffers.");
                host.Scene.Configure(originalOptions);
                string digest=p.Library.Digest,recipe=Hash(s.Game!.Assets);
                try {await book.Publish(initial,Stamp(),s.Token);throw new Exception("Stale graph accepted.");}
                catch (InvalidOperationException ex) when (ex.Message.Contains("changed")) {}
                using var stop=new CancellationTokenSource();
                try {await book.Publish(revised.Document,Stamp(),stop.Token,stop.Cancel);throw new Exception("Cancelled material published.");}
                catch (OperationCanceledException) {}
                Require(Hash(s.Game.Assets)==recipe && p.Library.Digest==digest,"Cancellation changed the library.");
                Pass("Instance propagation and stale or cancelled publication",new{digest,recipe});
                var copy=book.Fork(7,"Night",s.Token);
                var published=await book.Publish(copy,Stamp(),s.Token);
                Require(BakedSurface.Read(s,9).Base.SequenceEqual(BakedSurface.Read(s,7).Base),"Fork changed the base color.");
                var borrowed=book.Open(9,s.Token);
                Require(borrowed.Maps.Count==3,"Missing portable texture sources.");
                Pass("Editable fork with independent maps",new{published.Bytes,published.Document.Origin});
            }
            var restored=book.Open(8,s.Token);
            Require(restored.Graph.Current(1,1).Tint=="#b52245" && restored.Graph.Current(3,1).Value==12 &&
                p.Find(4).Mesh!.Materials[0]==7 && p.Find(5).Mesh!.Materials[0]==8,"Lost published material.");
            host.Scene.SetCamera(WorldView.FromObject(p.Find(1)));
            await Frame("Atelier");
            Pass("Verified material IDs, graph and overrides",new{restored.Origin,p.Library.Digest});
            var fabric=SurfaceProfile.New(SurfaceModel.Textile) with {Weight=.32f};
            var window=SurfaceProfile.New(SurfaceModel.Glass) with {Ior=1.42f,OpticalDepth=.16f};
            var leaf=SurfaceProfile.New(SurfaceModel.Foliage) with {Weight=.57f};
            var light=SurfaceProfile.New(SurfaceModel.Emitter) with {Weight=12500};
            var unlit=SurfaceProfile.New(SurfaceModel.UnlitFront);
            void VerifySurfaces()
            {
                var document=book.Open(7,s.Token);
                var current=document.Graph;
                Require(current.Profile(0)==fabric && current.Profile(1)==window &&
                    Host.MaterialPixels(s,7).Profile==fabric && Host.MaterialPixels(s,8).Profile==window,
                    "Graph optical properties diverged from native materials.");
                var copy=book.Fork(8,"Copy",s.Token);
                Require(copy.Graph.Profile(0)==window,"Fork lost glass optics.");
                Require(book.Open(9,s.Token).Graph.Profile(0)==leaf && BakedSurface.Read(s,9).Profile==leaf,
                    "Foliage thickness was lost.");
                Require(current.Profile(2)==light && current.Instances[2].Material=="10" &&
                    Host.MaterialPixels(s,10).Profile==light && p.Find(6).Mesh!.Materials[0]==10,
                    "Material area light did not survive publication.");
                Require(current.Profile(3)==unlit && current.Instances[3].Material=="11" &&
                    Host.MaterialPixels(s,11).Profile==unlit && p.Find(7).Mesh!.Materials[0]==11 &&
                    book.Fork(11,"Sign copy",s.Token).Graph.Profile(0)==unlit,
                    "Unlit color was lost in the published graph, scene or fork.");
                var file=Path.Combine(Path.GetDirectoryName(s.Game!.Assets)!,document.Origin!.Source);
                using var source=JsonDocument.Parse(File.ReadAllBytes(file));
                var gltf=source.RootElement;
                Require(gltf.GetProperty("extensionsUsed").EnumerateArray().Any(e=>e.GetString()=="KHR_materials_unlit") &&
                    !gltf.GetProperty("materials")[3].GetProperty("doubleSided").GetBoolean() &&
                    gltf.GetProperty("materials")[3].GetProperty("extensions").GetProperty("KHR_materials_unlit").ValueKind
                        ==JsonValueKind.Object,"Published glTF lost the unlit extension.");
                Pass("Verified material models after publication and fork",new{fabric,window,leaf,light,unlit,p.Library.Digest});
            }
            if (pass.StartsWith("ui",StringComparison.Ordinal))
            {
                host.Invoke("materials");
                var pane=host.Materials;
                await pane.Open(7,false);
                await Flush();
                await Until(()=>pane.PreviewReady,"No graph preview.");
                var board=pane.Canvas;
                var wire=new Mouse(board,MouseButton.Left);
                wire.Down(board.Position(1));
                wire.Move(board.Position(6,0));
                wire.Up(board.Position(6,0));
                Require(pane.Document.Graph.Current(6,0).Inputs[0]==1 && pane.Dirty,"Dragging a material wire failed.");
                pane.Undo(false);
                Require(pane.Document.Graph.Current(6,0).Inputs[0]==3 && !pane.Dirty,"Graph undo failed.");
                pane.Select(3);
                pane.Pins[0].SelectedIndex=2;
                Require(pane.Document.Graph.Current(3,0).Inputs[0]==2,"Connection chooser failed.");
                pane.Undo(false);
                pane.Names.SelectedIndex=1;
                pane.Select(1);
                pane.Value!.Text="#075abd";
                KeyPress(pane.Value,Key.Return);
                Require(pane.Document.Graph.Current(1,1).Tint=="#075abd" && pane.Document.Graph.Current(1,0).Tint=="#1c9389",
                    "Instance override changed the base.");
                pane.Undo(false);
                pane.Choose(0);
                pane.Select(1);
                await Until(()=>pane.PreviewReady,"No graph preview after Undo.");
                await pane.Check();
                await Flush();
                StudioWindow.Capture(host.Shell,Path.Combine(folder,"Graph.png"));
                Require(pane.Proof!=null,"No GPU proof.");
                Pass("Wire drag, alternative picker, overrides and Slang in Studio",pane.Proof!);
                void Model(SurfaceModel value)
                {
                    pane.Select(6);
                    pane.SurfaceChoice!.SelectedItem=value;
                    Require(pane.Document.Graph.Profile(pane.Instance).Model==value,"Model picker failed.");
                }
                void SetNumber(string text)
                {
                    pane.Value!.Text=text;
                    KeyPress(pane.Value,Key.Return);
                }
                Model(SurfaceModel.Textile);
                SetNumber("0.32");
                Require(pane.Document.Graph.Profile(1)==fabric,"Instance did not inherit the base fabric.");
                pane.Choose(1);
                Model(SurfaceModel.Glass);
                SetNumber("1.42");
                pane.Absorption!.Text="0.16";
                KeyPress(pane.Absorption,Key.Return);
                Require(pane.Document.Graph.Profile(1)==window && pane.Document.Graph.Profile(0)==fabric,
                    "Editing glass optics changed the base fabric.");
                pane.Undo(false);
                Require(pane.Document.Graph.Profile(1).OpticalDepth==0,"Glass undo failed.");
                pane.Undo(true);
                await Until(()=>pane.PreviewReady,"Glass preview missing.");
                await Flush();
                StudioWindow.Capture(host.Shell,Path.Combine(folder,"Glass.png"));
                await pane.Publish();
                Require(!pane.Dirty,"Glass did not publish.");
                await Frame("Surfaces");
                host.Invoke("materials");
                await pane.Open(9,false);
                await Until(()=>pane.PreviewReady,"Fork missing.");
                await Flush();
                StudioWindow.Capture(host.Shell,Path.Combine(folder,"Maps.png"));
                pane.Select(1);
                pane.Value!.Text="2";
                KeyPress(pane.Value,Key.Return);
                Model(SurfaceModel.Foliage);
                SetNumber("0.57");
                await Until(()=>pane.PreviewReady,"Leaf preview missing.");
                await Flush();
                StudioWindow.Capture(host.Shell,Path.Combine(folder,"Foliage.png"));
                await pane.Publish();
                Require(!pane.Dirty && book.Open(9,s.Token).Graph.Current(1,0).Value==2,"Visual graph did not publish.");
                await pane.Open(7,false);
                pane.AddInstance("Amber strip");
                foreach (int id in new[]{1,2})
                {
                    pane.Select(id);
                    pane.Value!.Text="#ff631a";
                    KeyPress(pane.Value,Key.Return);
                }
                Model(SurfaceModel.Emitter);
                SetNumber("12500");
                await Until(()=>pane.PreviewReady,"Emitter preview missing.");
                await Flush();
                StudioWindow.Capture(host.Shell,Path.Combine(folder,"Emitter.png"));
                pane.AddInstance("Sign");
                Model(SurfaceModel.UnlitFront);
                await Until(()=>pane.PreviewReady,"Unlit preview missing.");
                await Flush();
                StudioWindow.Capture(host.Shell,Path.Combine(folder,"Unlit.png"));
                await pane.Publish();
                s.Tools.CreateBatch(Stamp(),[new("Amber strip",Local:Local(0,1.35f,-.58f,.18f,2.7f,.18f),
                    Components:new(new("1",["10"]),null,null)),
                    new("Sign",Local:Local(1.7f,1.3f,-.5f,.28f,.22f,.12f),
                        Components:new(new("1",["11"]),null,null))]);
                s.Refresh();
                VerifySurfaces();
                var studio=s.Tools.Lighting(Stamp()).Settings with {SunLux=150,SkyLux=210,Ev100=8.5f,Bloom=.04f};
                host.Dock.Show("game");
                async Task<SKBitmap> Lamp(float power,string name)
                {
                    s.Edit((t,r)=>t.SetLighting(r,studio with {EmissionScale=power}));
                    await Until(()=>host.Game.Failed || host.Game.Settled && host.Game.Shown.Stamp==p.State.Revision,
                        "Missing area light comparison",90);
                    Require(!host.Game.Failed,"Area light preview failed.");
                    await Flush();
                    string file=Path.Combine(folder,name+".png");
                    using (var stream=File.Create(file)) host.Game.SaveImage(stream);
                    return SKBitmap.Decode(file);
                }
                using var off=await Lamp(0,"Unpowered");
                using var on=await Lamp(1,"Lit");
                int bright=0;
                // Receiver region on the left of the strip. A glowing
                // source with no direct light cannot pass this comparison.
                for (int y=on.Height*3/8;y<on.Height*3/4;y++)
                for (int x=on.Width/4;x<on.Width*47/100;x++)
                    if (on.GetPixel(x,y).Red>off.GetPixel(x,y).Red+10) ++bright;
                Require(bright>500,"Area emitter did not illuminate the receiver.");
                await s.Save();
                Pass("Emission reached another surface",new{bright});
                Pass("Live published texture graph",new{p.Library.Digest,pane.Document.Origin});
            }
            if (pass=="reopen") VerifySurfaces();
            if (pass!="create") Pass("Standalone materials",await ExportComparison(host,output,pass));
        });
    }
}
