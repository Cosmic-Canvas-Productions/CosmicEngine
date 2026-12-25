using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Cosmic.Tools;
using System.Numerics;
using System.Text.Json;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static async Task DialogAction(StudioWindow host,Crossing file,Task work,string dialog,string button,string image)
    {
        Window? owner=null;
        await Until(()=>work.IsCompleted || (owner=host.OwnedWindows.SingleOrDefault(w=>w.Title==dialog))!=null,"Missing "+dialog,120);
        if (owner==null) {await work;throw new Exception("No dialog for "+dialog);}
        await Flush();
        StudioWindow.Capture((Control)owner.Content!,file.At(image+".png"));
        var apply=owner.GetVisualDescendants().OfType<Button>().Single(b=>b.Content as string==button);
        PressButton(apply);
    }

    private static int CreateViaStudio(Crossing file)
    {
        int result=Program.Start(["--start","--profile",file.At("Profile"),"--no-user-packages","--validation","--raster"],
            async start=>await StartGame(start,Path.GetDirectoryName(file.Root)!,"Bellwater",true,file.Run),
            async host=>
            {
                try {await AuthorViaStudio(host,file);}
                catch(Exception e)
                {
                    File.WriteAllText(file.At("Failure.txt"),e+"\n"+host.Session.CompilerOutput);
                    throw;
                }
            },file.At("Evidence"));
        Require(result==0 && File.Exists(file.At("Saved.json")),"Failed to create Bellwater.");
        return 0;
    }

    private static async Task AuthorViaStudio(StudioWindow host,Crossing file)
    {
        var s=host.Session;
        var p=s.Project;
        var game=s.Game!;
        string Stamp()=>s.Tools.Status().Revision;
        void Set(ulong id,Property prop,string text)
        {
            if (host.Inspector.Target!=id || s.Selection.Count!=1) s.Select(id);
            var box=(TextBox)host.Inspector.Fields[prop];
            Require(box.IsEffectivelyVisible && box.IsEnabled,"Inactive Inspector field for "+prop);
            box.BringIntoView();
            box.Focus();
            box.Text=text;
            KeyPress(box,Key.Return);
            Require(s.Edits.Pending==0,"Uncommitted Inspector field "+prop);
        }
        void Number(ulong id,Property prop,float value)=>Set(id,prop,EditService.Number(value));
        void Move(ulong id,Vector3 next)
        {
            for (int i=0;i<3;i++) Number(id,new(PropertyKind.Position,i),next[i]);
            Require(p.Find(id).Local.Translation==next,"Position fields failed.");
        }
        void Name(ulong id,string name)=>Set(id,new(PropertyKind.Name),name);
        async Task Screen(string name,bool render=false)
        {
            if (render)
            {
                await Until(()=>host.Scene.Failed || host.Scene.Shown.Stamp==p.State.Revision && host.Scene.CameraVersion==host.Scene.Displayed,
                    "No current viewport for "+name);
                Require(!host.Scene.Failed,"Scene failed to render.");
            }
            await Flush();
            StudioWindow.Capture(host.Shell,file.At(name+".png"));
        }
        Require(s.Ready && game.Root==file.Root && p.State.Count==0 && s.Assets.Count==9,"Expected an empty project.");
        file.CheckPin();
        file.Pass("Empty Studio project",new{game.Id,s.ActiveCode,p.State.Count});
        var browser=host.ProjectPane;
        var art=browser.Import(file.Art);
        await DialogAction(host,file,art,"Import model","Review import","Input");
        await DialogAction(host,file,art,"Review imported resources","Import","Resources");
        await art;
        Require(p.Library.Models==1 && s.Assets.Count==13,"Lantern model missing.");
        await Screen("Lantern");
        var sound=browser.ImportAudio(file.Sounds,32);
        await DialogAction(host,file,sound,"Review sound bank","Install audio","Sound");
        var audio=await sound;
        Require(audio?.Clips.Length==9,"No approved audio bank.");
        file.Pass("glTF and audio installed",new{p.Library,audio});
        async Task View(Pose pose,string evidence)
        {
            await Until(()=>host.Scene.Loaded,"Scene not ready for a camera.");
            var request=host.Scene.EditCamera();
            await Until(()=>request.IsCompleted || host.OwnedWindows.OfType<SetViewWindow>().Any(),"Scene view input missing.");
            if (request.IsCompleted) {await request;throw new Exception("View skipped the dialog.");}
            var input=host.OwnedWindows.OfType<SetViewWindow>().Single();
            FillAxes(input.Eye,pose.Eye);
            FillAxes(input.Aim,pose.Target);
            FillAxes(input.Up,pose.Up);
            input.Fov.Text=EditService.Number(pose.Fov)+" rad";
            await Flush();
            StudioWindow.Capture((Control)input.Content!,file.At(evidence+".png"));
            PressButton(input.Confirm);
            Require(!input.IsVisible,input.Message.Text ?? "Camera rejected.");
            await request;
            Require(host.Scene.Orbit==pose,"Scene camera differs from the requested pose.");
        }
        await View(new(file.Eye,file.Aim,Vector3.UnitY,Crossing.Fov),"Follow");
        host.Invoke("scene.camera");
        Require(p.Find(1).Camera!=null,"No camera.");
        Name(1,"Follow camera");
        host.Invoke("scene.light");
        Name(2,"Warm key");
        Move(2,new(0,4,1.8f));
        host.Dock.Show("designer");
        var hud=host.Designer;
        hud.Create("Voyage",file.Hud);
        await hud.Action(1,"Launch",["Key.Space","Pad.South"],Stamp());
        var publish=hud.Publish(false);
        await DialogAction(host,file,publish,"Publish gameplay UI","Publish and build","Cook");
        await publish;
        await Screen("Designer");
        s.Select(1);
        var attach=hud.Attach(false);
        await DialogAction(host,file,attach,"Attach gameplay UI","Attach","Attach");
        await attach;
        host.Invoke("scripts");
        var source=host.Scripts;
        await source.Create("Skipper");
        source.Input.Text=file.Gameplay;
        await source.Save(true);
        await Screen("Skipper");
        Require(!source.Dirty && game.Last?.Succeeded==true && p.ScriptTypes.Any(t=>t.Id==26841) && p.ScriptTypes.Any(t=>t.Id==26842),
            "Gameplay build failed. "+s.CompilerOutput);
        file.Pass("UI and C# built",new{s.ActiveCode,scripts=p.ScriptTypes.Select(t=>new{t.Id,t.Name})});
        host.Dock.Show("scene");
        host.Dock.Show("project");
        host.Dock.Show("inspector");
        browser.Browse(Shelf.All);
        async Task<ulong> Insert(BrowserItem item,string label,Vector3 origin,Vector3 size,Vector3 angles)
        {
            var pending=browser.Place(item);
            var input=await PlacementForm(host,pending);
            input.ObjectName.Text=label;
            FillAxes(input.Origin,origin);
            FillAxes(input.Size,size);
            FillAxes(input.Degrees,angles);
            if (label=="Bell 1" || label==file.Lanterns[0].Name)
            {
                await Flush();
                StudioWindow.Capture((Control)input.Content!,file.At(item.Model!=null ? "PlaceLantern.png" : "PlaceBell.png"));
            }
            PressButton(input.Confirm);
            Require(!input.IsVisible,input.Message.Text ?? "Placement refused.");
            ulong placed=await pending ?? throw new Exception("Placement canceled.");
            Require(p.State.Selection==placed && p.Find(placed).Name==label,"Placement selection mismatch.");
            return placed;
        }
        foreach (var prop in file.Parts)
        {
            var mesh=browser.Matches.Single(i=>i.Asset is {Kind:AssetKind.Mesh} a && a.Id==prop.Mesh);
            ulong id=await Insert(mesh,prop.Name,prop.Position,prop.Dimensions,new(0,0,prop.Turn*180/MathF.PI));
            var material=browser.Matches.Single(i=>i.Asset is {Kind:AssetKind.Material} a && a.Id==prop.Material);
            await browser.Activate(material);
            Require(p.Find(id).Mesh!.Materials.Single()==prop.Material,"Material activation failed.");
            if (id is >=4 and <=10)
            {
                var picker=host.Inspector.ComponentPicker();
                var revision=Stamp();
                picker.Show(host);
                picker.Search.Text=id==4 ? "Skipper" : "Bell";
                await Until(()=>picker.Results.ItemCount==1,"Missing component for "+prop.Name);
                Require(Stamp()==revision,"Component query changed the scene.");
                if (id==4)
                {
                    await Flush();
                    StudioWindow.Capture((Control)picker.Content!,file.At("AddSkipper.png"));
                }
                KeyPress(picker.Search,Key.Enter);
                Require(p.Find(id).Scripts.Contains(id==4 ? 26841UL : 26842UL),"Component was not attached.");
            }
            if (id%6==0) await Task.Delay(1);
        }
        Require(p.Find(4).Name=="Skipper" && p.Find(10).Name=="Bell 6" && p.State.Count==file.Parts.Count+2,"Missing level elements.");
        s.Select(4);
        await Screen("Track",true);
        file.Pass("Placed and shaded the causeway",new{p.State.Count,scripts=p.Find(4).Scripts});
        host.Invoke("physics");
        var pane=host.Physics;
        s.Select(3);
        pane.Fit(true);
        var fit=pane.Apply(false);
        await DialogAction(host,file,fit,"Apply physics","Apply","Fit");
        await fit;
        var root=p.Find(3).Parent;
        Require(root!=0 && p.Find(root).Body?.Shape.Size==new Vector3(3.2f,.22f,24.5f),"Fitted collider mismatch.");
        s.Select(4);
        var frame=pane.Form!;
        frame.Choices["Shape"].SelectedIndex=1;
        frame.Choices["Motion"].SelectedIndex=2;
        frame.Inputs["Radius · m"].Text=".5";
        frame.Options["Continuous"].IsChecked=true;
        await pane.Apply(false);
        Require(p.Find(4).Body is {Motion:BodyMotion.Dynamic,Shape.Type:ColliderKind.Sphere},"No rolling body.");
        await Screen("Physics",true);
        host.Dock.Show("inspector");
        host.Dock.Show("scene");
        var lampRoots=new List<ulong>();
        browser.Browse(Shelf.Models);
        foreach (var lamp in file.Lanterns)
        {
            var model=browser.Matches.Single(i=>i.Index==0 && i.Model!=null);
            lampRoots.Add(await Insert(model,lamp.Name,lamp.Base,new(.105f),new(0,lamp.Heading*180/MathF.PI,0)));
        }
        foreach (var lamp in file.Lanterns)
        {
            host.Invoke("scene.light");
            var id=p.State.Selection;
            Move(id,lamp.Position);
            Name(id,lamp.Name+" flame");
            for (int i=0;i<3;i++) Number(id,new(PropertyKind.Intensity,i),new[]{5.1f,2.1f,.48f}[i]);
            Number(id,new(PropertyKind.Range),4.8f);
            await Task.Delay(1);
        }
        foreach (ulong lamp in lampRoots) s.Select(lamp,lamp!=lampRoots[0]);
        uint old=p.State.Count;
        host.Invoke("group");
        var grouped=p.State.Selection;
        Require(p.State.Count==old+1 && lampRoots.All(id=>p.Find(id).Parent==grouped),"Group failed.");
        host.Invoke("undo");
        Require(p.State.Count==old && lampRoots.All(id=>p.Find(id).Parent==0),"Undo did not restore the lamps.");
        host.Invoke("redo");
        Require(lampRoots.All(id=>p.Find(id).Parent==grouped),"Incorrect redo.");
        Name(grouped,"Lanterns");
        file.Pass("Physics, imported models and grouped undo",new{p.State.Count,root,grouped,lampRoots});
        s.Select(4);
        host.Dock.Show("inspector");
        host.Dock.Show("project");
        browser.Browse(Shelf.Materials);
        await View(new(new(4.6f,4.1f,6.6f),new(0,.35f,-2.1f),Vector3.UnitY,.87f),"Overview");
        await Screen("Workspace",true);
        host.Invoke("save");
        // Dirty clears once the scene commits. Placement data still belongs
        // to the same save and must be included in the authored file digest.
        await Until(()=>!s.Writing && !s.Dirty,"Studio did not finish saving the game.");
        Require(p.State.Count==file.Parts.Count+4+file.Lanterns.Count*6,"Unexpected object count.");
        file.Save("Saved",new{p.State.Count,game.Id,s.ActiveCode,file.Kit,hash=ProjectProof(game.Root,true)});
        file.Pass("Saved",new{p.State.Count,game.Scene});
    }
}
