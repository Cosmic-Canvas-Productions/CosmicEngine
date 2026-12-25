using Avalonia.Input;
using Cosmic;
using Cosmic.Studio;
using Cosmic.Tools;
using Cosmic.UI;

[assembly:GameAction(1,"Sprint","Key.Space","Pad.South")]
[assembly:GameAction(65,"Apply","Key.K")]
[assembly:GameAction(256,"Boost","Key.H")]

namespace Cosmic.OrbitChecks;

[Script(19903)]
public sealed class MenuProbe : Behaviour,IGameUI
{
    private static readonly Component Definition=Component.Load(new UiDocument("""
        <UI version="1">
          <Panel id="settings" minHeight="1420">
            <Button id="buy" action="1" shortcut="Equip" text="Buy" y="4" width="240" height="44" />
            <TextInput id="name" y="128" width="460" height="42" bind="name" fill="#171717" />
            <Label id="value" y="200" width="460" height="44" bind="submitted" />
            <Button id="apply" action="65" shortcut="Apply" text="Apply" y="1200" width="240" height="44" />
          </Panel>
        </UI>
        """).Component.Cook("settings"));
    private readonly GameSurface screen=new(Definition){InputMode=UiInputMode.Scoped};
    public override void OnStart(ScriptContext item)
    {
        screen.Resize(1280,720,new UiInsets(32,40,52,84),scale:1.5f);
    }
    public override void FixedUpdate(ScriptContext item)
    {
        foreach (var activation in screen.Handle(item))
        {
            if (activation.Element=="buy") ++item.Local.M41;
            else if (activation.Element=="apply") ++item.Local.M42;
        }
        if (screen.Submitted is {} id) screen.Bind("submitted",screen.Text(id));
        if (screen.Cancelled) item.Input.CaptureBinding("Apply");
        if (item.Input.Binding is {Action:"Apply",Control:{} source}) screen.Bind("submitted",source);
        item.Local.M43=screen.ScrollOffset;
    }
    public void DrawUI(GameUI ui)=>screen.Draw(ui);
}

[Script(19904)]
public sealed class GameplayProbe : Behaviour,IGameUI
{
    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Buttons.Pressed(1)) ++item.Local.M41;
        item.Local.M42+=item.Move.X;
        if (item.Buttons.Down(256)) ++item.Local.M43;
    }
    public void DrawUI(GameUI ui)
    {
        ui.Button("launch",new(700,300,260,52),256,"Hold",20,UiColor.White,UiColor.Black,mode:UiInputMode.Shared);
    }
}

[Script(19905)]
public sealed class ModalProbe : Behaviour,IGameUI
{
    private readonly GameSurface screen=new(new Component(new Element("message",Kind.Label,
        new Cosmic.UI.Layout{Width=320,Height=48},new Appearance("Paused")))){InputMode=UiInputMode.Modal};
    public override void FixedUpdate(ScriptContext item)
    {
        screen.Handle(item);
        if (item.Input.MenuFocus && item.Buttons.Pressed(1)) ++item.Local.M41;
    }
    public void DrawUI(GameUI ui)=>screen.Draw(ui);
}

internal static partial class Checks
{
    private static int ControlInput(string repo,string folder)
    {
        Directory.CreateDirectory(folder);
        RawInputModifiers[] mouse=[RawInputModifiers.LeftMouseButton,RawInputModifiers.MiddleMouseButton,
            RawInputModifiers.RightMouseButton,RawInputModifiers.XButton1MouseButton,RawInputModifiers.XButton2MouseButton];
        for (int mask=0;mask<32;mask++)
        {
            var flags=RawInputModifiers.None;
            for (int i=0;i<5;i++) if ((mask&(1<<i))!=0) flags|=mouse[i];
            var point=new PointerPointProperties(flags,PointerUpdateKind.Other);
            Require(WorldView.MouseMask(point)==mask,"A Studio mouse chord was aliased");
        }
        MarkupTests(File.ReadAllText(Path.Combine(repo,"Templates","Inventory.cui")));
        string path=Path.Combine(folder,"Input.scene.json");
        File.WriteAllText(path,"""{"cosmicScene":1,"lastId":"0","objects":[]}""");
        using var project=new Project(path,typeof(MenuProbe).Assembly,true);
        project.CreateBatch(project.State.Revision,[new("Gameplay",Scripts:[19904]),
            new("Menu",Scripts:[19903]),new("Second",Scripts:[19903])]);
        var tools=new SceneTools(project,null,null,project.Actions,null);
        string Now()=>tools.Status().Revision;
        tools.Play(Now());
        GameInputRouter router=new(project.Actions);
        void Step(TickInput sample)=>project.AdvanceInput(project.State.Revision,1,sample);
        var page=tools.GameInterface(Now(),x:46,y:57);
        Require(page.Control is {Owner:"3",Element:"buy",Action:1} && page.InputMode=="Scoped",
            "The topmost button lost its identity");
        tools.Step(Now(),click:page.Click);
        Require(project.Find(3).Local.M41==1 && project.Find(2).Local.M41==0 && project.Find(1).Local.M41==0,
            "A pointer click reached a second screen or gameplay");
        tools.Step(Now(),taps:["Sprint"]);
        Require(project.Find(1).Local.M41==1 && project.Find(3).Local.M41==1,
            "Sprint activated an unmatched Equip shortcut");
        tools.Step(Now(),taps:["Apply"]);
        Require(project.Find(3).Local.M42==1 && project.Find(2).Local.M42==0,
            "One shortcut activated two screens");
        var field=tools.GameInterface(Now(),x:46,y:182);
        Require(field.Control is {Element:"name",Action:0},"Editable field missing");
        tools.Step(Now(),click:field.Click);
        tools.Step(Now(),horizontal:1,taps:["Sprint"],extra:new(Text:"Αé界🚀"));
        Require(project.Find(1).Local.M41==1 && project.Find(1).Local.M42==0,"Editing leaked input to gameplay");
        tools.Step(Now(),extra:new(Menu:["Backspace"]));
        tools.Step(Now(),extra:new(Menu:["Left"]));
        tools.Step(Now(),extra:new(Text:"!",Menu:["Accept"]));
        var elements=new UiElement[160];
        int n=project.ReadUIElements(project.State.Revision,1280,720,0,elements);
        Require(elements[..n].Any(e=>e.Text=="Αé!界" && e.Value==27 && e.Area.X==32 && e.Area.Y==240),
            "Text, Unicode deletion, safe area or accessibility scale changed");
        router.Key(43,true);router.Key(43,false);
        Step(router.Advance());
        Require(project.Find(3).Local.M43>500,"Tab did not reveal the offscreen button");
        Require(project.HitTestControl(project.State.Revision,1280,720,44,610) is {Element:"apply",OwnsKeyboard:true},
            "Scroll offset differs from the committed game's hit regions");
        router.Connect(7);router.PadButton(7,0,true);router.PadButton(7,0,false);
        Step(router.Advance());
        Require(project.Find(3).Local.M42==2 && project.Find(2).Local.M42==0 && project.Find(1).Local.M41==1,
            $"Controller focus crossed screens or activated Sprint (seen {project.Find(3).Local.M42}, {project.Find(2).Local.M42}, sprint {project.Find(1).Local.M41})");
        router.Wheel(new(0,20));Step(router.Advance());
        Require(project.Find(3).Local.M43==0,"Wheel did not return to top");
        router.Rebind("Apply","Mouse.X2");
        router.MouseButton(5,true);router.MouseButton(5,false);Step(router.Advance());
        Require(project.Find(3).Local.M42==3,"Rebinding lost the focused shortcut");
        var hold=project.HitTestControl(project.State.Revision,1280,720,750,320)
            ?? throw new Exception("Lost the gameplay button");
        using var stream=new PlayStream(project,tools);
        stream.Resume(Now());
        var generation=project.State.Revision.Generation;
        stream.Key(41,true);stream.Key(41,false);
        stream.Advance(8_333_334);
        stream.Key(516,true);stream.Key(516,false);
        stream.Advance(8_333_334);
        n=project.ReadUIElements(project.State.Revision,1280,720,0,elements);
        Require(elements[..n].Any(e=>e.Text=="Mouse.X2") && project.Find(3).Local.M42==3,
            "Captured binding activated gameplay or lost the selected control");
        stream.Key(516,true);stream.Key(516,false);
        stream.Advance(8_333_334);
        Require(project.Find(3).Local.M42==4,"Script-requested rebind did not reach Studio");
        stream.Pause();stream.Resume(Now());
        stream.Key(516,true);stream.Key(516,false);
        stream.Advance(8_333_334);
        Require(project.Find(3).Local.M42==5,"Pause discarded the session binding");
        stream.Pointer(generation,1,true,hold);
        for (int i=0;i<120;i++) Require(stream.Advance(8_333_334).Count==1,"Studio hold clock drift");
        stream.Motion(new(2,-1),new(900,-30));
        stream.Pointer(generation,1,false,null);
        stream.Advance(8_333_334);
        Require(project.Find(1).Local.M43==120,"Studio hold ended early or failed to release outside");
        stream.Pointer(generation,1,true,hold);stream.Advance(8_333_334);
        stream.Cancel();stream.Advance(8_333_334);
        Require(project.Find(1).Local.M43==121,"Studio focus loss retained a hold");
        stream.Key(11,true);
        for (int i=0;i<120;i++) stream.Advance(8_333_334);
        stream.Key(11,false);
        stream.Advance(8_333_334);
        Require(project.Find(1).Local.M43==241,"Pointer and keyboard holds differed");
        stream.Pause();
        tools.Stop(Now());
        // Inspect a real recording with play_inputs and feed each returned
        // step back into play_step, including two seats and a precise target.
        tools.Play(Now());
        var sample=new InputDetails(Gamepad:new(8,0,0,.5f,-1,.3f,.9f),
            Pointer:new(.25f,.75f,9,-7,.5f,1),Text:"Γειά 🌏",Menu:["Home"],
            AdditionalPlayers:[new(-1,.5f,["Boost"],["Apply"],new(9,0,0,-1,.5f,0,.5f))],
            Interactions:[new("3","19903","buy",1,false,true,true)])
            .Apply(project.Actions,new(default,project.Actions.Sample(["Boost"],null)));
        Step(sample);
        ulong world=project.WorldDigest(project.State.Revision);
        tools.Stop(Now());
        var recording=InputReplay.Capture(project.Actions,[sample],world);
        tools.UseRecording(recording);
        var step=tools.Inputs().Steps.Single();
        var first=new TickInput(new(step.Horizontal,step.Vertical),project.Actions.Sample(step.Held,step.Taps));
        Require(step.Extra?.Apply(project.Actions,first)==sample,"play_inputs lost extended data");
        tools.Play(Now());
        tools.Step(Now(),step.Ticks,step.Horizontal,step.Vertical,step.Held,step.Taps,extra:step.Extra);
        Require(project.WorldDigest(project.State.Revision)==world && project.Find(3).Local.M41==1,
            "play_step failed to reproduce the recorded input");
        tools.Stop(Now());
        tools.UseRecording(null);
        tools.Play(Now());
        tools.Step(Now(),click:tools.GameInterface(Now(),x:46,y:182).Click);
        tools.Step(Now(),extra:new(Text:"Base👩🚀"));
        tools.Step(Now(),extra:new(Menu:["Left"]));
        tools.Step(Now(),extra:new(Text:"\u200d"));
        tools.Step(Now(),extra:new(Menu:["Backspace","Accept"]));
        n=project.ReadUIElements(project.State.Revision,1280,720,0,elements);
        Require(elements[..n].Any(e=>e.Text=="Base" && e.Area.Y==240),
            "A mid-string edit split a joined emoji");
        tools.Stop(Now());
        project.CreateBatch(project.State.Revision,[new("Pause",Scripts:[19905])]);
        tools.Play(Now());
        Require(project.HitTestControl(project.State.Revision,1280,720,750,320)==null,
            "A dialog without buttons allowed clicks through it");
        tools.Step(Now(),taps:["Sprint"]);
        Require(project.Find(1).Local.M41==0 && project.Find(4).Local.M41==1,
            "A dialog without buttons leaked input to gameplay");
        tools.Stop(Now());
        Console.WriteLine("Cooked menu, scoped dispatch, text, binding, modal input, scroll, focus and Studio hold passed.");
        return 0;
    }
}
