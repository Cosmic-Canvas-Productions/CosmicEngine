using System.Numerics;
using System.Text.Json.Nodes;
using Avalonia.Automation;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Cosmic.Tools;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // Exercise the same project creator, native importer and inspector a
    // level artist uses. Keep generated art separate from the sample.
    private static int ImportedLighting(string repo,string output)
    {
        if (Path.Exists(output)) throw new IOException("Choose a new lighting test directory.");
        string art=Path.Combine(output,"Source");
        Directory.CreateDirectory(art);
        foreach (string file in Directory.EnumerateFiles(Path.Combine(repo,"Samples/Games/Meridian/Assets/Source")))
            File.Copy(file,Path.Combine(art,Path.GetFileName(file)));
        string model=Path.Combine(art,"Meridian.gltf");
        var data=JsonNode.Parse(File.ReadAllBytes(model))!.AsObject();
        var nodes=data["nodes"]!.AsArray();
        int n=nodes.Count;
        data["extensionsUsed"]=new JsonArray("KHR_lights_punctual");
        data["extensionsRequired"]=new JsonArray("KHR_lights_punctual");
        data["extensions"]=JsonNode.Parse("""
            {"KHR_lights_punctual":{"lights":[
                {"type":"spot","name":"Amber","color":[1,0.5,0.125],"intensity":1600,"range":12,
                 "spot":{"innerConeAngle":0.275,"outerConeAngle":0.625}},
                {"type":"point","name":"Ice","color":[0.125,0.5,1],"intensity":820,"range":10}
            ]}}
            """);
        data["scenes"]![0]!["nodes"]!.AsArray().Add(n);
        nodes.Add(new JsonObject {["name"]="Stage",["translation"]=new JsonArray(0,.5,2.25),
            ["children"]=new JsonArray(n+1,n+2)});
        nodes.Add(JsonNode.Parse("""
            {"translation":[-1.25,0,0],"extensions":{"KHR_lights_punctual":{"light":0}}}
            """));
        nodes.Add(JsonNode.Parse("""
            {"translation":[2.25,-0.5,-1],"extensions":{"KHR_lights_punctual":{"light":1}}}
            """));
        File.WriteAllText(model,data.ToJsonString());
        var game=GameWorkspace.FromModel(Path.Combine(output,"Rig"),"Rig",new(model,256))
            .GetAwaiter().GetResult().Workspace;
        string folder=Path.Combine(output,"Studio");
        Directory.CreateDirectory(Path.Combine(output,"Frames"));
        return Program.Launch(["--project",game.Root,"--trust-project","--cache",
            Path.Combine(repo,"out/Phase3/Cache"),"--check",folder,"--validation"],async host=>
        {
            var s=host.Session;
            var p=s.Project;
            var view=host.Game;
            string Stamp()=>s.Tools.Status().Revision;
            var env=s.Tools.Lighting(Stamp()).Settings;
            // Imported IDs are persistent but not row indices. A transform-only
            // parent may receive its ID after the first light beneath it.
            var lamps=Enumerable.Range(0,(int)p.State.Count).Select(i=>p.At((uint)i))
                .Where(item=>item.Light!=null).ToArray();
            var spot=lamps.Single(item=>item.Name=="Amber");
            var point=lamps.Single(item=>item.Name=="Ice");
            ulong amber=spot.Id;
            var profile=new LightProfile(.275f,.625f,0);
            Require(s.Ready && !s.Dirty && p.Library.Models==1 && env.SunLux==0 && env.SkyLux==0 &&
                env.Metering==MeterMode.Automatic && lamps.Length==2 && spot.Light?.Range==12 &&
                spot.Light.Intensity[1]==800 && spot.Light.Intensity[2]==200 &&
                spot.World.Translation==new Vector3(-1.25f,.5f,2.25f) && point.Light?.Range==10 &&
                s.Tools.LampProfile(Stamp(),amber)==profile && s.Tools.LampProfile(Stamp(),point.Id)==default,
                "The game did not retain the imported lamps or their level lighting");
            host.Dock.Show("game");
            host.Dock.Show("inspector");
            s.Select(amber);
            await Until(()=>view.Failed || view.Settled,"No imported lighting in Game",90);
            await Flush();
            Require(!view.Failed && host.Inspector.Fields[new(PropertyKind.SpotOuter)].IsEnabled,
                "No editable spotlight on the imported hierarchy");
            StudioWindow.Capture(host.Shell,Path.Combine(folder,"Imported.png"));
            using (var file=File.Create(Path.Combine(output,"Frames","Rig.png"))) view.SaveImage(file);
            // The lamp stores linear RGB. Derived inspector edits must
            // preserve brightness and change all three channels atomically.
            var color=new Property(PropertyKind.LampColor);
            var peak=new Property(PropertyKind.Candela);
            Vector3 Rgb()=>p.Find(amber).Light!.Intensity;
            void Enter(Property property,string text)
            {
                var field=(TextBox)host.Inspector.Fields[property];
                field.BringIntoView();
                field.Focus();
                field.Text=text;
                KeyPress(field,Key.Return);
                Require(s.Edits.Pending==0,"Could not commit "+text);
            }
            var initial=Rgb();
            Require(initial==new Vector3(1600,800,200) && ((TextBox)host.Inspector.Fields[color]).Text=="#FFBC63" &&
                Math.Abs(LightTint.Candela(initial)-926.76f)<.001f,"Wrong imported light display");
            Enter(peak,"475");
            var scaled=Rgb();
            Require(Math.Abs(LightTint.Candela(scaled)-475)<.001f && scaled.X==scaled.Y*2 && scaled.X==scaled.Z*8,
                "Editing candela changed hue");
            Enter(color,"#6699FF");
            Require(Math.Abs(LightTint.Candela(Rgb())-475)<.001f && Rgb().Z>Rgb().Y && Rgb().Y>Rgb().X &&
                ((TextBox)host.Inspector.Fields[color]).Text=="#6699FF","A color edit changed brightness or the sRGB tint");
            Enter(color,"2700 K");
            var warm=Rgb();
            Require(Math.Abs(LightTint.Candela(warm)-475)<.001f && warm.X>warm.Y && warm.Y>warm.Z &&
                s.Tools.LampProfile(Stamp(),amber)==profile,"Temperature edit lost output or spotlight shape");
            await Until(()=>view.Failed || view.Settled,"No tinted lighting in Game",90);
            await Flush();
            Require(!view.Failed,"Failed to draw the warm spotlight");
            StudioWindow.Capture(host.Shell,Path.Combine(folder,"Warm.png"));
            Enter(peak,"0");
            Require(Rgb()==Vector3.Zero && !host.Inspector.Fields[color].IsEnabled,"A zero-intensity lamp kept its hue");
            Enter(peak,"200");
            Require(Rgb()==new Vector3(200) && host.Inspector.Fields[color].IsEnabled,"An unlit lamp did not come back neutral");
            for (int i=0;i<5;i++) host.Invoke("undo");
            Require(Rgb()==initial && !s.Dirty,"A derived lamp edit split history or lost the imported light");
            var digest=p.WorldDigest(p.State.Revision);
            var prior=p.State.Count;
            var placed=await s.Tools.PlaceModel(game,Stamp(),0,p.ModelAt(0).Id,
                [new(Local:Matrix4x4.CreateTranslation(10,0,0))],default);
            s.Refresh();
            var root=placed.Instances.FirstId;
            var lights=Enumerable.Range(1,(int)placed.Instances.Stride-1)
                .Select(i=>p.Find(root+(ulong)i)).Where(item=>item.Light!=null).ToArray();
            var duplicate=lights.Single(item=>item.Name=="Amber");
            Require(lights.Length==2 && duplicate.World.Translation==spot.World.Translation+new Vector3(10,0,0) &&
                s.Tools.LampProfile(Stamp(),duplicate.Id)==profile && s.Tools.Lighting(Stamp()).Settings==env,
                "Placing the rig lost its spotlight or overwrote level lighting");
            host.Invoke("undo");
            // Creating objects permanently advances the document's ID high
            // water mark. Compare the restored world and its lighting.
            Require(p.State.Count==prior && p.WorldDigest(p.State.Revision)==digest &&
                s.Tools.LampProfile(Stamp(),amber)==profile && s.Tools.Lighting(Stamp()).Settings==env,
                "Placement did not restore the world and original lighting");
            Console.WriteLine("Passed full-project light import, Game view, inspector, placement and undo.");
        });
    }

    private static void AimMath()
    {
        var local=Matrix4x4.CreateScale(-.5f,1.5f,-3)*Matrix4x4.CreateRotationY(.8f)*
            Matrix4x4.CreateTranslation(1,2,3);
        local.M13+=.24f;
        var parent=Matrix4x4.CreateScale(1.7f,.5f,-1.2f)*Matrix4x4.CreateRotationZ(.5f)*
            Matrix4x4.CreateTranslation(-3,4,0);
        Vector3 Forward(Matrix4x4 m)=>Vector3.Normalize(-new Vector3(m.M31,m.M32,m.M33));
        var world=local*parent;
        foreach (var target in new[]{world.Translation-Forward(world),new Vector3(3,2,-4)})
        {
            var next=WorldView.AimTransform(local,parent,target);
            var toward=Vector3.Normalize(target-world.Translation);
            Require(next.Translation==local.Translation && Vector3.Dot(Forward(next*parent),toward)>.99999f &&
                Math.Abs(next.GetDeterminant()-local.GetDeterminant())<.0001f,"Aim lost the parent, reflection or local volume");
        }
    }

    private static async Task SpotlightAuthoring(StudioWindow host,string output,SceneLighting defaults,
        Func<WorldView,string,Task> frame)
    {
        AimMath();
        var s=host.Session;
        var p=s.Project;
        const ulong camera=18,lamp=19;
        string Stamp()=>s.Tools.Status().Revision;
        LightProfile Read()=>s.Tools.LampProfile(Stamp(),lamp);
        T Find<T>(Func<T,bool> match) where T:Control=>host.Inspector.Root.GetVisualDescendants().OfType<T>()
            .Single(c=>c.IsEffectivelyVisible && match(c));
        void Set(Property prop,string text)
        {
            var box=(TextBox)host.Inspector.Fields[prop];
            Require(box.IsEffectivelyVisible && box.IsEnabled,"Missing spotlight property "+prop);
            box.BringIntoView();
            box.Focus();
            box.Text=text;
            KeyPress(box,Key.Return);
            Require(s.Edits.Pending==0,"Uncommitted light property "+prop);
        }
        void Shape(int index)=>Find<ComboBox>(c=>AutomationProperties.GetName(c)=="Light shape").SelectedIndex=index;
        void Aim()
        {
            var button=Find<Button>(c=>c.Content is "Aim at surface");
            button.BringIntoView();
            button.RaiseEvent(new RoutedEventArgs(Button.ClickEvent,button));
        }

        host.Dock.Show("inspector");
        s.Select(camera);
        s.Edits.Component(Stamp(),camera,"Spotlight");
        Require(s.Tools.LampProfile(Stamp(),camera)==LightProfile.Spot && p.Find(camera).Camera!=null,
            "Adding a spotlight removed a component");
        host.Invoke("undo");
        Require(p.Find(camera).Light==null && !s.Dirty,"Adding a spotlight took multiple edits");
        s.Edit((t,r)=>t.SetLighting(r,defaults with {SunLux=0,SkyLux=35,Ev100=7.6f,
            Bloom=.065f,ToneMap=DisplayCurve.AgX,Vignette=.35f}));
        s.Select(lamp);
        await Flush();
        Require(Read()==default && p.Find(lamp).Light!=null,"Legacy point light was not omnidirectional");
        Set(new(PropertyKind.Radius),"0.12");
        Set(new(PropertyKind.Intensity,0),"12500");
        await frame(host.Game,"Point");
        Shape(1);
        Require(Read()==LightProfile.Spot,"Inspector did not convert the light");
        Set(new(PropertyKind.SpotInner),"6");
        Set(new(PropertyKind.SpotOuter),"14");
        var track=Find<CheckBox>(b=>b.Content is "Track motion");
        track.IsChecked=true;
        track.RaiseEvent(new RoutedEventArgs(Button.ClickEvent,track));
        var profile=new LightProfile(6*(MathF.PI/180),14*(MathF.PI/180),1);
        Require(Read()==profile,"Wrong spotlight half angles or tracking option");
        Set(new(PropertyKind.Range),"8.75");
        Require(Read()==profile && p.Find(lamp).Light!.Range==8.75f,"Ordinary component edit cleared the spotlight");
        Shape(0);
        Require(Read()==new LightProfile(0,0,1),"Returning to a sphere discarded the motion setting");
        host.Invoke("undo");
        Require(Read()==profile,"Undo did not restore the spotlight");
        var before=p.Find(lamp).Local;
        var view=host.Game;
        await frame(view,"Unaimed");
        var mouse=new Mouse(view.Area,MouseButton.Left);
        var rect=view.Region();
        var point=new Avalonia.Point(rect.X+rect.Width*.44,rect.Y+rect.Height*.52);
        Aim();
        Require(view.PickingLight && !view.PickingFocus,"Lamp aiming did not arm in Game");
        mouse.Down(point);
        KeyPress(view.Area,Key.Escape);
        mouse.Up(point);
        Require(!view.PickingLight && p.Find(lamp).Local==before,"Cancelled aim changed the transform");
        Aim();
        mouse.Down(point);
        mouse.Up(point);
        await Until(()=>view.Failed || !view.PickingLight,"Light aiming did not finish",30);
        Require(!view.Failed && view.LastPick is {Object:>0} && s.Selection.SequenceEqual(new[]{lamp}),
            "Aim missed the subject or changed selection");
        var hit=view.LastPick!.Value;
        var aimed=p.Find(lamp);
        var actual=Vector3.Normalize(-new Vector3(aimed.World.M31,aimed.World.M32,aimed.World.M33));
        var direction=Vector3.Normalize(hit.Point.World-aimed.World.Translation);
        Require(Vector3.Dot(actual,direction)>.99999f && aimed.Local.Translation==before.Translation &&
            Read()==profile,"Light missed the selected surface");
        await frame(view,"Aimed");
        bool Same(string a,string b)=>File.ReadAllBytes(Path.Combine(output,"Studio",a+".screen.png"))
            .SequenceEqual(File.ReadAllBytes(Path.Combine(output,"Studio",b+".screen.png")));
        Require(!Same("Unaimed","Aimed") && !Same("Point","Aimed"),"Aimed light had no visible effect");
        host.Invoke("undo");
        Require(p.Find(lamp).Local==before,"Aim did not undo as one edit");
        host.Invoke("redo");
        Require(p.Find(lamp).Local==aimed.Local,"Redo lost the aimed pose");
        var path=Path.Combine(output,"Spotlight.scene.json");
        await s.Save(path);
        host.Dock.Show("scene");
        await frame(host.Scene,"Beam");
        host.Dock.Show("game");
        await s.Open(path);
        Require(Read()==profile && p.Find(lamp).Local==aimed.Local && !s.Dirty,"Reopen lost the spotlight");
        await frame(view,"Spotlight");
        Require(Same("Aimed","Spotlight"),"The first settled light edit disagreed with the saved shot");
        Console.WriteLine($"Spotlight hit #{hit.Object}, alignment {Vector3.Dot(actual,direction):F7}");
    }
}
