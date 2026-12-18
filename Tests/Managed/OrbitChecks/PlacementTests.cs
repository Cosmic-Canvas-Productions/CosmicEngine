using System.Numerics;
using Avalonia.Controls;
using Cosmic.Studio;

namespace Cosmic.OrbitChecks;
internal static partial class Checks
{
    private static void FillAxes(VectorEntry fields,Vector3 value)
    {
        for (int i=0;i<3;i++) fields.Axis[i].Text=EditService.Number(value[i]);
    }

    private static async Task<PlaceAssetWindow> PlacementForm(StudioWindow host,Task<ulong?> pending)
    {
        PlaceAssetWindow? form=null;
        await Until(()=>pending.IsCompleted || (form=host.OwnedWindows.OfType<PlaceAssetWindow>().SingleOrDefault())!=null,
            "No placement form.");
        if (form==null) {await pending;throw new Exception("Placement returned before requesting input.");}
        return form;
    }

    private static async Task PrecisePlacement(StudioWindow host,ulong root,string output)
    {
        var s=host.Session;
        var project=s.Project;
        var browser=host.ProjectPane;
        BrowserItem Box()
        {
            browser.Browse(Shelf.Meshes);
            return browser.Matches.Single(i=>i.Asset?.Id==1);
        }
        var original=project.State;
        var pending=browser.Place(Box());
        var form=await PlacementForm(host,pending);
        form.Copies.Text="1025";
        await Flush();
        PressButton(form.Confirm);
        Require(form.Message.Text!.Contains("1,024") && !pending.IsCompleted,"Accepted too many copies.");
        form.Copies.Text="3";
        form.Size.Axis[1].Text="NaN";
        await Flush();
        PressButton(form.Confirm);
        Require(form.Message.Text!.Contains("finite") && project.State.Revision==original.Revision,"Invalid scale changed the scene.");
        form.Close();
        Require(await pending==null && project.State.Revision==original.Revision,"Cancelled placement modified the scene.");

        pending=browser.Place(Box());
        form=await PlacementForm(host,pending);
        var position=project.Find(root).Local.Translation;
        s.Position(root,position.X+1,position.Y,position.Z);
        PressButton(form.Confirm);
        try {await pending;throw new Exception("Stale placement accepted.");}
        catch (InvalidOperationException e) when (e.Message.Contains("changed")) {}
        Require(project.State.Count==original.Count && project.Find(root).Local.M41==position.X+1,"Stale placement clobbered an edit.");
        host.Invoke("undo");
        Require(project.Find(root).Local.Translation==position,"Concurrent edit undo failed.");

        pending=browser.Place(Box());
        form=await PlacementForm(host,pending);
        form.ObjectName.Text="Breakwater";
        FillAxes(form.Origin,new(-2,.25f,-2));
        FillAxes(form.Degrees,new(0,0,45));
        FillAxes(form.Size,new(1,.5f,.5f));
        form.Copies.Text="3";
        FillAxes(form.Offset,new(2,0,0));
        await Flush();
        StudioWindow.Capture((Control)form.Content!,Path.Combine(output,"Place.png"));
        PressButton(form.Confirm);
        ulong first=(await pending)!.Value;
        Require(project.State.Count==original.Count+3 && project.State.Selection==first,"Wrong mesh placement selection.");
        for (int i=0;i<3;i++)
        {
            var obj=project.Find(first+(ulong)i);
            Require(obj.Local.Translation==new Vector3(i*2-2,.25f,-2) && Math.Abs(obj.Local.M12-.70710678f)<.00001f &&
                Math.Abs(obj.Local.M21+.35355339f)<.00001f && obj.Name=="Breakwater "+(i+1),"Incorrect mesh name, transform or step.");
        }
        host.Invoke("undo");
        Require(project.State.Count==original.Count,"Mesh copies did not undo together.");
        host.Invoke("redo");
        Require(project.State.Count==original.Count+3 && project.Find(first+2).Name=="Breakwater 3","Mesh redo changed IDs.");
        host.Invoke("undo");

        browser.Browse(Shelf.Models);
        pending=browser.Place(browser.Matches.First(i=>i.Model!=null));
        form=await PlacementForm(host,pending);
        form.ObjectName.Text="Harbour lamp";
        form.Copies.Text="2";
        FillAxes(form.Origin,new(-2,1,-1));
        FillAxes(form.Offset,new(4,0,0));
        await Flush();
        PressButton(form.Confirm);
        first=(await pending)!.Value;
        Require(project.State.Count==original.Count+10 && project.Find(first).Name=="Harbour lamp 1" &&
            project.Find(first+5).Name=="Harbour lamp 2" && project.Find(first+5).Local.Translation==new Vector3(2,1,-1),
            "Wrong placement of imported branches.");
        host.Invoke("undo");
        Require(project.State.Count==original.Count,"Imported branches did not undo together.");
        s.Select(root);
    }
}
