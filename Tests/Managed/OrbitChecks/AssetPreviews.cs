using System.Numerics;
using System.Text.Json;
using Avalonia.Controls;
using Avalonia.Media.Imaging;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Cosmic.Tools;
using SkiaSharp;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static int AssetPreviews(string output)
    {
        if (Path.Exists(output)) throw new IOException("Use a fresh preview check directory.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        string game=At("Workshop");
        GameWorkspace.NewStudioProject(game,"Workshop",chartDensity:0);
        const int layers=14000;
        using (var stream=new BinaryWriter(File.Create(At("Layers.bin"))))
        {
            for (int i=0;i<layers;i++)
            {
                float z=-i*.00001f;
                stream.Write(-1f);stream.Write(-1f);stream.Write(z);
                stream.Write(1f);stream.Write(-1f);stream.Write(z);
                stream.Write(0f);stream.Write(1f);stream.Write(z);
            }
        }
        var source=At("Layers.gltf");
        File.WriteAllText(source,$$"""
        {
          "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":{{JsonSerializer.Serialize(Enumerable.Range(0,24))}}}],
          "nodes":{{JsonSerializer.Serialize(Enumerable.Range(0,24).Select(i=>new {mesh=0,name="Layer "+i}))}},
          "buffers":[{"uri":"Layers.bin","byteLength":{{layers*36}}}],
          "bufferViews":[{"buffer":0,"byteLength":{{layers*36}}}],
          "accessors":[{"bufferView":0,"componentType":5126,"count":{{layers*3}},
            "type":"VEC3","min":[-1,-1,-0.14],"max":[1,1,0]}],
          "materials":[{"name":"Coat"}],
          "meshes":[{"name":"Stack","primitives":[{"attributes":{"POSITION":0},"material":0}]}]
        }
        """);
        return Program.Launch(["--project",game,"--trust-project","--raster","--profile",At("Profile"),
            "--cache",At("Cache"),"--check",At("Evidence")],async host=>
        {
            var s=host.Session;
            var browser=host.ProjectPane;
            var art=browser.Pictures;
            var p=s.Project;
            string Stamp()=>s.Tools.Status().Revision;
            var result=await browser.Operations.Import(new(source),"Overdraw",_=>Task.FromResult(true),s.Token);
            Require(result!=null,"Missing dense model.");
            var material=SurfaceGraph.New("Smoked pane").AddInstance("Calibrated lamp")
                .WithProfile(0,SurfaceProfile.New(SurfaceModel.Glass) with {Ior=1.42f,OpticalDepth=.6f})
                .WithProfile(1,SurfaceProfile.New(SurfaceModel.Emitter) with {Weight=12500});
            material=material.Set(1,material.Current(1,1) with {Tint="#df8524"});
            material=material.Set(1,material.Current(2,1) with {Tint="#df8524"});
            var publish=await new GraphLibrary(s).Publish(new(material,[],null),Stamp(),s.Token);
            var ids=publish.Document.Graph.Instances.Select(x=>x.Material).ToArray();
            host.Scene.SetCamera(new(new(2.4f,1.8f,5.6f),new(0,.62f,0),Vector3.UnitY,.87f));
            host.Invoke("scene.camera");
            host.Invoke("scene.light");
            s.Refresh();
            var mesh=s.Assets.Single(a=>a.Kind==AssetKind.Mesh && a.Name=="Stack");
            ulong slot=p.Origin(AssetKind.Mesh,mesh.Id).Materials.Single();
            float[] Local(float x,float y,float z,float w,float h,float d)=>
                EditService.Matrix(Matrix4x4.CreateScale(w,h,d)*Matrix4x4.CreateTranslation(x,y,z));
            var objects=s.Tools.CreateBatch(Stamp(),[
                new("Plinth",Local:Local(0,-.125f,0,5,.25f,3),Components:new(new("1",["2"]),null,null)),
                new("Stack",Local:Local(-1,.7f,0,.62f,.62f,.62f),Components:new(new(mesh.Id.ToString(),[slot.ToString()]),null,null)),
                new("Glass",Local:Local(.95f,.6f,0,1.2f,1.2f,.02f),Components:new(new("1",[ids[0]]),null,null)),
                new("Lamp",Local:Local(0,.95f,-.5f,.18f,1.9f,.18f),Components:new(new("1",[ids[1]]),null,null))]);
            s.Refresh();
            var revision=Stamp();
            var digest=p.Library.Digest;
            var key=art.Key(mesh);
            const int side=PreviewStore.Side;
            using var tile=await art.Render(mesh.Id,0,side,.57f,.34f,s.Token,key);
            Require(tile.RasterSide is >=32 and <side && tile.Reduced,"Overdraw did not reduce the sample grid.");
            tile.Image.Save(At("Tile.png"),PngBitmapEncoderOptions.Default);
            using var cached=await art.Render(mesh.Id,0,side,.57f,.34f,s.Token,key);
            Require(cached.Cached && cached.RasterSide==tile.RasterSide,"Cache did not retain the sample grid.");
            using var pixels=art.Cache!.TryRead(key)!;
            int samples=0;
            for (int i=3;i<pixels.Bgra.Length;i+=4) if (pixels.Bgra[i]!=0) ++samples;
            Require(samples>side*side/5 && samples<side*side/2,"Expanded thumbnail lost its silhouette.");

            async Task<AssetWindow> Inspect(Shelf shelf,Func<BrowserItem,bool> pick)
            {
                browser.Browse(shelf);
                var dialog=browser.Details(browser.Matches.Single(pick));
                await Until(()=>dialog.PreviewReady || dialog.PreviewStatus?.Contains("unavailable")==true,
                    "The preview did not settle.",90);
                await Flush();
                StudioWindow.Capture((Control)dialog.Content!,At(shelf+"-"+(shelf==Shelf.Materials ? dialog.Entries.First(x=>x.Object!=0).Object : 0)+".png"));
                return dialog;
            }
            var detail=await Inspect(Shelf.Meshes,x=>x.Asset?.Id==mesh.Id);
            Require(detail.PreviewReady && detail.PreviewStatus!.Contains("Reduced to") &&
                detail.Description!.Contains("CPU approximation"),"Missing dense preview explanation.");
            detail.Close();
            var model=await Inspect(Shelf.Models,_=>true);
            Require(!model.PreviewReady && model.PreviewStatus!.Contains("32 px"),
                "Over-budget assembly did not explain its CPU preview failure.");
            model.Close();
            Require(revision==Stamp() && digest==p.Library.Digest,"A CPU preview changed the accepted library or scene.");
            for (int i=0;i<2;++i)
            {
                var page=await Inspect(Shelf.Materials,x=>x.Asset?.Id.ToString()==ids[i]);
                Require(page.PreviewReady && page.PreviewStatus!.Contains("Fixed lighting") &&
                    page.Description!.Contains(i==0 ? "test card" : "fixed brightness"),
                    "CPU lighting was presented as scene lighting.");
                if (i==1) page.Close();
                else
                {
                    PressButton(page.GetVisualDescendants().OfType<Button>().Single(b=>b.Content as string=="Frame in Scene"));
                    await Until(()=>!page.IsVisible && s.Selection.Contains(ulong.Parse(objects.Ids[2])) &&
                        host.Scene.Settled && host.Scene.Shown.Stamp==p.State.Revision,"Framing the glass user failed.",90);
                    StudioWindow.Capture(host.Shell,At("Placed.png"));
                }
            }
            // Framing intentionally selects an object, advancing the editor revision.
            Require(digest==p.Library.Digest,"Framing a scene use changed the library.");
            host.Dock.Show("game");
            var studio=s.Tools.Lighting(Stamp()).Settings with {SunLux=150,SkyLux=210,Ev100=8.5f,Bloom=.04f};
            async Task<(SKBitmap Game,string Lamp,string Glass)> Compare(float power,string name)
            {
                s.Edit((t,r)=>t.SetLighting(r,studio with {EmissionScale=power}));
                await Until(()=>host.Game.Failed || host.Game.Settled && host.Game.Shown.Stamp==p.State.Revision,
                    "No game frame for material comparison.",90);
                Require(!host.Game.Failed,"Game view failed while CPU preview was available.");
                using (var stream=File.Create(At(name+".png"))) host.Game.SaveImage(stream);
                async Task<string> Preview(string materialId,string label)
                {
                    using var frame=await art.Render(0,ulong.Parse(materialId),256,.57f,.34f,s.Token);
                    Require(!frame.Reduced && !frame.Cached,"Unexpected CPU material sampling.");
                    var path=At(name+label+".png");
                    frame.Image.Save(path,PngBitmapEncoderOptions.Default);
                    return Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(File.ReadAllBytes(path)));
                }
                return (SKBitmap.Decode(At(name+".png")),await Preview(ids[1],"Lamp"),await Preview(ids[0],"Glass"));
            }
            var off=await Compare(0,"Off");
            using var a=off.Game;
            var on=await Compare(1,"On");
            using var b=on.Game;
            int lit=0;
            for (int y=0;y<a.Height;y++)
                for (int x=0;x<a.Width;x++) if (b.GetPixel(x,y).Red>a.GetPixel(x,y).Red+10) ++lit;
            Require(lit>500 && off.Lamp==on.Lamp && off.Glass==on.Glass && off.Lamp!=off.Glass,
                "CPU and scene lighting should respond independently.");
            File.WriteAllText(At("Preview.json"),JsonSerializer.Serialize(new{layers,tile.RasterSide,
                cached.Cached,samples,lit,on.Lamp,on.Glass,model.PreviewStatus},Json));
        });
    }
}
