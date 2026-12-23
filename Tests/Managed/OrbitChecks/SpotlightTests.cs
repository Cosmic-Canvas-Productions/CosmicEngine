using System.Numerics;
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
