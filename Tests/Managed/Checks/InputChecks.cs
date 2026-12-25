using Cosmic;
using System.Numerics;
using static Checks.Program;

namespace Checks;

[Script(2153)]
public sealed class LocalPlayerProbe : Behaviour,IGameUI
{
    public void DrawUI(GameUI ui)
    {
        ui.Button("sun.equip",new(0,0,180,60),1,"Equip",20,UiColor.White,UiColor.Black);
        ui.Button("moon.equip",new(200,0,180,60),1,"Equip",20,UiColor.White,UiColor.Black);
        ui.Button("launch",new(400,0,180,60),1,"Launch",20,UiColor.White,UiColor.Black,mode:UiInputMode.Shared);
    }
    public override void FixedUpdate(ScriptContext item)
    {
        var input=item.Input;
        var other=input.Player(1);
        item.Local.M41+=item.Buttons.Down(1) ? 1 : 0;
        item.Local.M42+=item.Buttons.Released(1) ? 1 : 0;
        if (input.MenuFocus && input.Text.SequenceEqual("汉字🚀") && input.Pointer.Wheel.Y==2 &&
            input.Pointer.Delta.X==12 && other.Gamepad.Right.X==1 && other.Buttons.Pressed(1)) item.Local.M43+=100;
        foreach (var hit in input.Interactions)
        {
            if (hit.Owner!=item.ObjectId || hit.Script!=item.ScriptId || !hit.Pressed) continue;
            if (hit.Element=="moon.equip") item.Local.M43+=5;
            if (hit.Element=="sun.equip") item.Local.M43+=9;
            if (hit.Element=="launch") item.Local.M43+=1;
        }
    }
}

internal static class InputChecks
{
    internal static void Extended(GameActions actions)
    {
        var router=new GameInputRouter(actions);
        router.Key(4,true);
        var all=router.Advance();
        for (int id=1;id<=GameActions.MaximumId;id++) Check(all.Buttons.IsHeld(id),"Missing action bank");
        router.Key(4,false);
        router.Key(4,true);
        all=router.Advance();
        for (int id=1;id<=GameActions.MaximumId;id++) Check(all.Buttons.IsPulsed(id),"Lost action edge");
        router.Cancel();
        for (int i=0;i<5;i++)
            router.Rebind($"Button_{65+i}",new[]{"Mouse.Left","Mouse.Middle","Mouse.Right","Mouse.X1","Mouse.X2"}[i]);
        for (int i=1;i<=5;i++)
        {
            router.MouseButton(i,true);
            var held=router.Advance().Buttons;
            for (int j=1;j<=5;j++) Check(held.IsHeld(64+j)==(j<=i),"Mouse chord mapped to wrong button");
        }
        for (int i=1;i<=5;i++)
        {
            router.MouseButton(i,false);
            var released=router.Advance().Buttons;
            for (int j=1;j<=5;j++) Check(released.IsHeld(64+j)==(j>i),"Mouse chord released wrong button");
            router.MouseButton(i,true);router.MouseButton(i,false);
            Check(router.Advance().Buttons.IsPulsed(64+i),"Mouse tap lost between frames");
        }
        router.Rebind("Button_256","Key.K","Pad.South");
        router.Connect(37);
        router.PadButton(37,0,true);
        router.Key(14,true);
        router.PadButton(37,0,false);
        var last=router.Advance().Buttons;
        Check(last.IsHeld(256) && !last.IsPulsed(256),"Overlapping input released a shared action");
        router.MouseButton(4,true);
        router.PadAxis(37,2,32767);
        router.MouseButton(5,true);
        router.MouseButton(5,false);
        router.Rebind("Button_256","Key.Z");
        var rebound=router.Advance();
        Check(!rebound.Buttons.IsHeld(256),"Rebind retained a held key");
        Check(rebound.Buttons.IsHeld(68) && rebound.Buttons.IsPulsed(69) && rebound.Gamepad.Right.X==1,
            "Rebinding discarded another action or analog channel");
        router.Key(29,true);
        Check(router.Advance().Buttons.IsHeld(256),"Rebound action unavailable");
        router.CaptureBinding("Button_256");
        router.Key(41,true);router.Key(41,false);
        Check(router.Advance().Binding is {Action:"Button_256",Control:null},"Escape did not cancel rebinding");
    }

    private static void Pads(GameActions actions)
    {
        var router=new GameInputRouter(actions);
        Check(router.Connect(99)==0 && router.Connect(40)==1,"Wrong local seats");
        router.PadAxis(99,0,32767);router.PadAxis(99,3,short.MinValue);
        router.PadAxis(99,4,12666);router.PadAxis(99,5,19999);
        router.PadAxis(40,0,short.MinValue);router.PadAxis(40,2,32767);
        router.PadButton(40,0,true);router.PadButton(40,0,false);
        var a=router.Advance();
        Check(a.Move.X==1 && a.Gamepad.Right.Y==1 && a.Player(1).Move.X==-1 && a.Player(1).Gamepad.Right.X==1 &&
            a.Gamepad.LeftTrigger==12666f/32767 && a.Gamepad.RightTrigger==19999f/32767 &&
            a.Buttons.IsHeld(64) && a.Player(1).Buttons.IsPulsed(1) && !a.Buttons.IsPulsed(1),
            "Mixed sticks, triggers or players");
        router.PadAxis(99,5,14500);
        Check(router.Advance().Buttons.IsHeld(64),"Trigger hysteresis lost");
        router.Assign(99,1);
        var b=router.Advance();
        Check(b.Gamepad.Connection==a.Player(1).Gamepad.Connection && b.Move.X==-1 && !b.Buttons.IsHeld(64) &&
            b.Player(1).Buttons.IsHeld(64) && b.Player(1).Gamepad.Connection==a.Gamepad.Connection,
            "Reassignment retained old owner");
        router.Disconnect(99);
        router.PadButton(99,0,true);
        Check(router.Connect(81)==1 && router.Advance().Player(1).Buttons==default,
            "Replacement gamepad inherited a hold");
        router.PadButton(81,0,true);
        router.Cancel();
        Check(router.Advance().Player(1).Buttons==default,"Focus loss retained a pad input");
        router=new(actions.WithGamepadOrder(3,1).WithAnalog(new(.5f,false)));
        Check(router.Connect(9)==3 && router.Connect(11)==1,"Configured gamepad order ignored");
        router.PadAxis(9,0,32767);
        router.PadAxis(11,0,15000);
        var c=router.Advance();
        Check(c.PlayerCount==4 && c.Player(3).Move==default && c.Player(3).Gamepad.Left.X==1 &&
            c.Player(1).Gamepad.Left==default,"Invalid analog configuration");
        var pad=new InputPad(7,0,0,0,0,0,0);
        bool rejected=false;
        try { new InputDetails(Gamepad:pad,AdditionalPlayers:[new(0,0,Gamepad:pad)]).Apply(actions,default); }
        catch (ArgumentException) { rejected=true; }
        Check(rejected,"A single gamepad was assigned to two players");
    }

    internal static void Run(string root)
    {
        Directory.CreateDirectory(root);
        string empty=Path.Combine(root,"Empty.scene.json");
        File.WriteAllText(empty,"""{"cosmicScene":1,"lastId":"0","objects":[]}""");
        ActionChecks.Run(empty,root);
    }

    internal static void Exercise(string empty,string root)
    {
        using var project=new Project(empty,typeof(LocalPlayerProbe).Assembly,true);
        project.CreateBatch(project.State.Revision,[new("A",Scripts:[2153]),new("B",Scripts:[2153])]);
        Pads(project.Actions);
        project.Play(project.State.Revision);
        UiControl Hit(int x)=>project.HitTestControl(project.State.Revision,1280,720,x,10) ??
            throw new Exception("Missing control");
        var moon=Hit(210);var sun=Hit(10);var hold=Hit(410);
        Check(sun.Action==moon.Action && moon.Element=="moon.equip" && moon.Owner==2 &&
              moon.Script==2153 && moon.Mode==UiInputMode.Scoped,"Hit lost its exact instance");
        var router=new GameInputRouter(project.Actions);
        router.CaptureBinding("Use");
        router.Key(515,true);router.Key(515,false);
        router.Connect(701);router.Connect(702);
        router.PadAxis(702,2,32767);
        router.PadButton(702,0,true);
        router.Motion(new(.9f,.8f),new(12,-5));
        router.Wheel(new(1,2));
        router.Text("汉字🚀");
        router.MouseButton(1,true,moon);
        router.MouseButton(1,false);
        var tap=router.Advance();
        Check(!tap.Buttons.IsPulsed(1) && tap.Interactions[0]==moon.Interact(),
            "A scoped control leaked into gameplay or lost the target");
        var samples=new List<TickInput> {tap};
        project.AdvanceInput(project.State.Revision,1,tap);
        Check(project.Find(1).Local.M43==0 && project.Find(2).Local.M43==105,"Wrong owner or text, wheel, second player lost");
        router.MouseButton(1,true,hold);
        router.Motion(new(2,-1),new(20,40));
        var first=router.Advance();
        samples.Add(first);
        project.AdvanceInput(project.State.Revision,120,first);
        for (int i=1;i<120;i++) samples.Add(router.Advance());
        router.MouseButton(1,false);
        var release=router.Advance();samples.Add(release);
        project.AdvanceInput(project.State.Revision,1,release);
        Check(project.Find(1).Local.M41==120 && project.Find(2).Local.M41==120 &&
            project.Find(2).Local.M42==1 && project.Find(2).Local.M43==106 &&
            release.Interactions[0]==hold.Interact(false,false,true),"Hold or release outside was lost");
        var digest=project.WorldDigest(project.State.Revision);
        var record=InputReplay.Capture(project.Actions,samples.ToArray(),digest);
        var path=Path.Combine(root,"Extended.creplay");
        record.SaveNew(path);
        var loaded=InputReplay.Load(path,project.Actions);
        Check(loaded.Ticks==122 && loaded.Samples.SequenceEqual(samples.ToArray()) &&
            loaded.Samples[0].GetHashCode()==samples[0].GetHashCode() &&
            loaded.Samples[0].Interactions[0]==moon.Interact() &&
            loaded.Samples[0].Text=="汉字🚀" && loaded.Samples[0].Player(1)==tap.Player(1) &&
            loaded.Samples[0].Binding is {Action:"Use",Control:"Mouse.X1"},
            "Extended recording changed its samples");
        project.Stop(project.State.Revision);
        project.Play(project.State.Revision);
        Check(project.AdvanceReplay(project.State.Revision,loaded)==digest,"Replay diverged");
        router.MouseButton(1,true,hold);
        project.AdvanceInput(project.State.Revision,1,router.Advance());
        router.Cancel();
        var cancel=router.Advance();
        project.AdvanceInput(project.State.Revision,1,cancel);
        Check(project.Find(2).Local.M42==2 && !router.PointerCaptured &&
              cancel.Interactions[0].Released && !cancel.Interactions[0].Pressed,"Focus loss retained a captured hold");
        project.Stop(project.State.Revision);
        Console.WriteLine("Extended game input, routing, scoped UI, 120-tick hold and replay passed.");
    }
}
