using System.Numerics;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Reference=Cosmic.Studio.Reference;

namespace Cosmic.OrbitChecks;
internal static partial class Checks
{
    private static async Task BrowseContent(StudioWindow host,string output,ModelAsset model,ulong root,
        ulong target,Action<string,object> log)
    {
        var browser=host.ProjectPane;
        var s=host.Session;
        var project=s.Project;
        var scene=host.Scene;
        void Shot(string name,Control? ui=null)=>StudioWindow.Capture(ui ?? host.Shell,Path.Combine(output,name+".png"));
        async Task Frame()
        {
            await Until(()=>scene.Displayed==scene.CameraVersion && scene.Shown.Stamp==project.State.Revision,"Unsettled Scene");
            await Flush();
        }
        s.Select(root);
        scene.FrameSelected();
        await Frame();
        browser.Browse(Shelf.Meshes);
        await Until(()=>browser.List.GetVisualDescendants().OfType<Avalonia.Controls.Image>().Count(x=>x.Source!=null)==6,
            "Mesh images did not arrive.");
        await Flush();
        Shot("Meshes");
        var control=browser.List.GetVisualDescendants().OfType<Border>().First(x=>x.Tag is BrowserItem {Asset.Id:4});
        var press=new Mouse(control,MouseButton.Left);
        press.Down(new(10,10));press.Up(new(10,10));
        Require(browser.Current?.Asset?.Id==4,"Selecting a mesh did not focus it.");
        browser.Favorite(browser.Current!);
        browser.Browse(Shelf.Favorites);
        Require(browser.Matches.Count==1 && browser.Matches[0].Asset?.Id==4,"Favorite lost");
        browser.Browse(Shelf.All,"Harbour");
        Require(browser.Matches.Count==6,"Folder membership");
        browser.Search.Text="t:mesh _body";
        await Until(()=>browser.Matches.Count==1,"Typed search");
        KeyPress(browser.Search,Key.Return);
        await Flush();
        Require(browser.Current==browser.Matches[0],"Return did not focus match.");
        var preview=browser.Details(browser.Matches[0]);
        await Until(()=>preview.PreviewReady,"Mesh preview");
        await Flush();
        Require(preview.Entries.Any(x=>x.Object==target) && preview.Entries.Any(x=>x.Key=="Material/7") &&
            preview.Entries.Any(x=>x.Key?.StartsWith("File/Harbour/")==true),"Asset relationships");
        Shot("Dependencies",(Control)preview.Content!);
        log("Asset relationships",preview.Entries);
        preview.Close();
        browser.Browse(Shelf.Materials);
        var paint=browser.Details(browser.Matches[3]);
        await Until(()=>paint.PreviewReady,"PBR ball");
        await Flush();
        Shot("Swatch",(Control)paint.Content!);
        paint.Close();
        await Frame();
        var area=scene.Area;
        var region=scene.Region();
        var sample=new Vector2(.46f,.46f);
        var picked=await scene.Probe(sample);
        if (picked.Object!=target)
        {
            // Derive an interior point on a visible body triangle.
            for (float x=.25f;x<.65f && picked.Object!=target;x+=.02f)
            {
                sample=new(x,.5f);
                picked=await scene.Probe(sample);
            }
        }
        Require(picked.Object==target,"Body was not visible");
        DragDropEffects Drop(Reference asset,Vector2 uv)
        {
            using var data=References.Transfer(s,asset);
            var point=new Point(region.Left+uv.X*region.Width,region.Top+uv.Y*region.Height);
            var e=new DragEventArgs(DragDrop.DropEvent,data,area,point,0);
            area.RaiseEvent(e);
            return e.DragEffects;
        }
        DragDropEffects rejected=Drop(new(RefKind.Object,root,"Lantern"),sample);
        Require(rejected==DragDropEffects.None,"Unexpected Scene drop");
        Require(Drop(new(RefKind.Material,3,"Jade"),sample)==DragDropEffects.Link,"Refused paint");
        await Until(()=>project.Find(target).Mesh!.Materials[0]==3,"Material did not apply to the picked section");
        await Frame();
        Shot("SceneDrop");
        host.Invoke("undo");
        Require(project.Find(target).Mesh!.Materials[0]==4,"Paint history");
        await Frame();
        Require(Drop(new(RefKind.Mesh,1,"Cube"),new(.27f,.78f))==DragDropEffects.Link,"Mesh drop refused");
        await Until(()=>project.State.Count==6,"Mesh drop stale");
        host.Invoke("undo");
        await Frame();
        Require(Drop(new(RefKind.Model,0,"Lantern",model.Id),new(.72f,.72f))==DragDropEffects.Link,"Model drop refused");
        await Until(()=>project.State.Count==10,"Model placement");
        host.Invoke("undo");
        await Frame();
        Require(project.State.Count==5,"Grouped placement undo failed");
        await PrecisePlacement(host,root,output);
        log("Precision placement",new{meshes=3,models=2,project.State.Count});
        host.Invoke("storage");
        await Until(()=>host.Storage.Report!=null,"Storage preview");
        await Flush();
        Shot("Storage");
        log("Scene drops",new{picked.Object,picked.Point.MaterialSlot,model.Id,browser.Pictures.Hits,
            browser.Pictures.Completed,browser.Pictures.Failures,storage=StorageOverview.From(host.Storage.Report,host.Storage.PackageUsage!)});
        host.Dock.Show("scene");
        await Frame();
    }
}
