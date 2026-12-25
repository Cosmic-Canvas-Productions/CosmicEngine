using System.Numerics;
using Avalonia;
using Avalonia.Automation;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Cosmic.Tools;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // A scene with no nodes must survive a real drop, history navigation,
    // a lighting preset, an explicit switch back, export and game playback.
    private static int ImageLightDrop(string output)
    {
        if (Path.Exists(output)) throw new IOException("Choose a fresh lighting directory.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        var project=GameStarter.Find("empty").Create(At("Project"),"Source sky",default).GetAwaiter().GetResult();
        var input=At("Soft light.gltf");
        File.WriteAllBytes(At("East.png"),Convert.FromBase64String(
            "iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAYAAACp8Z5+AAAAEklEQVR4nGP4z8DQgIwZSBcAADo5F/HBJPkJAAAAAElFTkSuQmCC"));
        File.WriteAllBytes(At("West.png"),Convert.FromBase64String(
            "iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAYAAACp8Z5+AAAAEUlEQVR4nGNgYPjfgIpJFgAAGlkX8VXxttwAAAAASUVORK5CYII="));
        File.WriteAllText(input,"""
            {"asset":{"version":"2.0"},"scene":0,
             "images":[{"uri":"East.png"},{"uri":"West.png"}],
             "scenes":[{"extensions":{"EXT_lights_image_based":{"light":0.0}}}],
             "extensionsRequired":["EXT_lights_image_based"],
             "extensionsUsed":["EXT_lights_image_based"],
             "extensions":{"EXT_lights_image_based":{"lights":[{
               "intensity":0.5,"rotation":[0,0.70710678,0,0.70710678],
               "irradianceCoefficients":[[1,0,0],[0,0,0],[0,0,0],[0,0,0],[0,0,0],
                                         [0,0,0],[0,0,0],[0,0,0],[0,0,0]],
               "specularImageSize":4,"specularImages":[[0,1,0,0,0,0]]
             }]}}}
            """);
        var result=Program.Launch(["--project",project.Root,"--trust-project","--raster","--validation","--cache",
            At("Cache"),"--profile",At("Profile"),"--check",At("Evidence")],async host=>
        {
            var s=host.Session;
            var p=s.Project;
            var scene=host.Scene;
            var pane=host.Lighting;
            string Issues()=>string.Join('\n',s.Activity.Entries().Where(row=>row.State==ActivityState.Failed)
                .Select(row=>row.Title+" · "+row.Detail));
            async Task Frame()
            {
                await Until(()=>scene.Failed || scene.Loaded && scene.Displayed==scene.CameraVersion &&
                    scene.Shown.Stamp==p.State.Revision,"No frame for the imported sky.",120);
                await Flush();
                Require(!scene.Failed && scene.Shown.Errors==0 && Issues()=="","Environment lighting failed. "+Issues());
            }
            async Task<ulong> Drop(string path)
            {
                await Frame();
                await Until(()=>host.ProjectPane.CanImport && scene.Displayed==scene.CameraVersion &&
                    scene.Shown.Stamp==p.State.Revision,"Scene is not ready to place a model.");
                var area=scene.Region();
                uint index=p.Library.Models;
                await DropFiles(host,scene.Area,new Point(area.Left+.45*area.Width,area.Top+.5*area.Height),
                    DragDropEffects.Copy,path);
                await Until(()=>!host.ProjectPane.Importing && (p.Library.Models>index || Issues()!=""),
                    "Missing model after drop.",90);
                Require(p.Library.Models==index+1 && !host.ProjectPane.Reviewing,"Model drop failed. "+Issues());
                await Frame();
                return s.Selection.Single();
            }
            await Frame();
            var index=p.Library.Models;
            var count=p.State.Count;
            var original=s.Tools.Lighting(s.Tools.Status().Revision);
            Require(!original.Saved,"The empty starter unexpectedly contains authored lighting.");
            ulong root=await Drop(input);
            var asset=p.ModelAt(index);
            var saved=s.Tools.Lighting(s.Tools.Status().Revision).Settings;
            Require(p.State.Count==count+1 && asset.ImageLight!=0 && asset.Meshes==0 && asset.Objects==1 &&
                p.Find(root).Mesh==null && p.ImageLights().SequenceEqual(new[]{asset.ImageLight}) &&
                saved.SkyModel==SkyModel.ImageBased && saved.Panorama==asset.ImageLight &&
                saved.SkyTint==Vector3.One && saved.SunLux==0 && saved.SkyLux==1,
                "The empty level lost the imported light or gained proxy geometry.");
            using (var model=await p.ReadModelAsync(p.State.Revision,index))
            {
                var view=Host.AssetSnapshot(p);
                try
                {
                    byte[] east=Host.DrawThumbnail(view,0,0,96,0,0,model).Bytes;
                    byte[] west=Host.DrawThumbnail(view,0,0,96,MathF.PI,0,model).Bytes;
                    const int center=4*(48*96+48);
                    Require(east[center+2]>east[center]+128 && west[center]>west[center+2]+128 &&
                        east[center+3]==255 && west[center+3]==255,
                        "Directional image-only thumbnail is empty or reversed.");
                }
                finally {Host.cosmic_view_release(view);}
            }
            host.Invoke("undo");
            await Frame();
            Require(p.State.Count==count && !s.Tools.Lighting(s.Tools.Status().Revision).Saved,
                "Undo left the imported sky active.");
            host.Invoke("redo");
            await Frame();
            Require(s.Tools.Lighting(s.Tools.Status().Revision).Settings==saved,"Redo lost the source sky.");
            host.Invoke("lighting");
            await Flush();
            var models=pane.Root.GetVisualDescendants().OfType<ComboBox>()
                .Single(x=>AutomationProperties.GetName(x)=="Sky model");
            var authored=models.SelectedItem;
            Require(authored?.ToString()?.Contains(asset.Name)==true,"The source sky is missing from the lighting panel.");
            var preset=pane.Presets["After rain"];
            preset.RaiseEvent(new Avalonia.Interactivity.RoutedEventArgs(Button.ClickEvent,preset));
            await Frame();
            Require(pane.Value.SkyModel==SkyModel.Atmosphere && pane.Value.Panorama==0,
                "A weather preset mistook the embedded light ID for an HDR file.");
            models.SelectedItem=authored;
            await Frame();
            Require(pane.Value.SkyModel==SkyModel.ImageBased && pane.Value.Panorama==asset.ImageLight,
                "The lighting panel did not restore the authored source sky.");
            // Restore the original camera and weather for a pixel comparison.
            s.Edit((t,r)=>t.SetLighting(r,saved));
            await Frame();
            StudioWindow.Capture(host.Shell,At("Lighting.png"));
            await s.Save();
            await ExportModel(s,output,ModelSnapshot(p));
            Require(!Directory.Exists(At("Published/Assets/Skies")) &&
                    (await host.ProjectPane.Operations.Check(s.Token,true)).Length==0,
                "Exported an external panorama or lost a cube face dependency.");
        });
        if (result!=0) return result;
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(4));
        VerifyModelPlayer(output,true,limit.Token).GetAwaiter().GetResult();
        using var image=SkiaSharp.SKBitmap.Decode(At("Player.png"));
        var color=image.GetPixel(image.Width/2,image.Height/2);
        Require(color.Red>Math.Max(color.Blue,color.Green)+32,
            "The exported Player did not sample the +X source face. "+color);
        Console.WriteLine("Passed sky-only drop, directional preview, undo, redo, sky controls and Player. "+color);
        return 0;
    }
}
