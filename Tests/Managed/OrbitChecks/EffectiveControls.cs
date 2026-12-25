using System.Text.Json;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Cosmic.Tools;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static int EffectiveControls(string output)
    {
        if (Path.Exists(output)) throw new IOException("Use a fresh controls workspace.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        var project=GameWorkspace.NewStudioProject(At("Relay"),"Relay",chartDensity:0,camera:true);
        File.WriteAllText(Path.Combine(project.Scripts,"Input.cs"),"""
            using Cosmic;
            [assembly:GameAction(1,"Fire","Key.F")]
            [assembly:GameAction(2,"Swap","Key.Q")]
            [assembly:GameAction(3,"Same","Key.J")]
            [Script(9469)]
            public sealed class Relay : Behaviour
            {
                public override void FixedUpdate(ScriptContext item)
                {
                    if (item.Buttons.Pressed(1)) ++item.Local.M41;
                    if (item.Buttons.Pressed(2)) item.Input.Rebind("Fire","Key.Z");
                }
            }
            """);
        var launch=At("Pilot.json");
        File.WriteAllText(launch,"""
            {"cosmicBindings":2,"controls":{"Fire":["Key.T"],"MoveLeft":["Key.K"],"Same":["Key.J"]},
             "deadZone":0.31,"injectLeftStick":false,"gamepadOrder":[2,0,1]}
            """);
        return Program.Launch(["--project",project.Root,"--trust-project","--raster","--cache",At("Cache"),
            "--check",At("Evidence"),"--profile",At("Profile"),"--bindings",launch],async host=>
        {
            var s=host.Session;
            var p=s.Project;
            var stream=s.Player.Stream;
            var controls=host.Builds.Controls;
            Require(s.ActiveCode!=null,"Missing assembly. "+s.CompilerOutput);
            string Stamp()=>s.Tools.Status().Revision;
            var receiver=p.CreateBatch(p.State.Revision,[new("Receiver",Scripts:[9469])]);
            s.Refresh();
            host.Invoke("settings");
            await Until(()=>host.Builds.File!=null && !host.Builds.Busy,"Settings did not open.");
            await Flush();
            var active=s.Tools.Controls;
            var original=s.Tools.Actions();
            ActionDefinition Fire(GameActions a)=>a.Buttons.Single(b=>b.Name=="Fire");
            Require(Fire(p.Actions).Controls.SequenceEqual(["Key.F"]) && Fire(active).Controls.SequenceEqual(["Key.T"]) &&
                original.Sources["Fire"]=="File" && original.Sources["Same"]=="File" && original.Sources["Swap"]=="Script" &&
                original.Sources["MoveLeft"]=="File" && original.Sources["MoveUp"]=="BuiltIn" &&
                original.Analog==new AnalogOptions(.31f,false) && original.GamepadOrder[0]==2,
                "Declared, built-in and explicit same-value launch settings were conflated.");
            var fromFile=p.Actions.WithBindings(launch);
            var player=new GameInputRouter(fromFile);
            Require(player.Connect(700)==2 && player.Connect(702)==0 && player.Connect(704)==1,
                "The Player input path ignored launch-file slot order.");
            void Tap(GameInputRouter router,Key key)
            {
                uint code=WorldView.Source(key);
                router.Key(code,true);
                router.Key(code,false);
            }
            Tap(player,Key.T);
            Require(player.Advance().Buttons.Pulses==1,"Player router did not sample the alternate binding.");
            static void Click(Button b)=>b.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            var dialog=controls.Rebind(active,Fire(active));
            await Until(()=>controls.Editor!=null,"No rebinding dialog.");
            await Flush();
            var editor=controls.Editor!;
            editor.Fields.Text="";
            Click(editor.Capture);
            KeyPress(editor.Fields,Key.R);
            Require(editor.Fields.Text=="Key.R","The dialog captured a different physical control.");
            editor.Fields.Text+=" Key.R";
            Click(editor.Apply);
            Require(!dialog.IsCompleted && editor.Message.Text!.Contains("repeated"),"Duplicate binding accepted.");
            editor.Fields.Text="Key.R Pad.South";
            StudioWindow.Capture(editor,At("Rebind.png"));
            Click(editor.Apply);
            await dialog;
            await Flush();
            var remapped=s.Tools.Controls;
            Require(Fire(remapped).Controls.SequenceEqual(["Key.R","Pad.South"]) &&
                s.Tools.Actions().Sources["Fire"]=="Studio","Rebind was not applied to the session.");
            try {s.UpdateControls(active,s.LaunchControls);throw new Exception("Stale settings accepted.");}
            catch (InvalidOperationException) {}
            try {s.UpdateControls(remapped,s.InputControls.Bind("Fire",["Key.Missing"]));throw new Exception("Unknown control accepted.");}
            catch (ArgumentException) {}
            Require(s.Tools.Controls==remapped,"A failed rebind replaced the valid map.");
            var saved=At("Saved.json");
            ControlOverrides.SaveNew(remapped,saved);
            var game=p.Actions.WithBindings(saved);
            Require(game.Analog==active.Analog && game.GamepadOrder.SequenceEqual(active.GamepadOrder) &&
                game.Movement.Concat(game.Buttons).Zip(remapped.Movement.Concat(remapped.Buttons))
                    .All(pair=>pair.First.Name==pair.Second.Name && pair.First.Controls.SequenceEqual(pair.Second.Controls)),
                "The Player file does not describe the effective Studio map.");
            try {ControlOverrides.SaveNew(active,saved);throw new Exception("An existing file was overwritten.");}
            catch (IOException) {}
            File.WriteAllText(launch,"{}");
            controls.Root.GetVisualDescendants().OfType<Button>().Last().BringIntoView();
            await Flush();
            StudioWindow.Capture(host.Shell,At("Settings.png"));
            s.Tools.Play(Stamp());
            s.Refresh();
            stream.Resume(Stamp());
            void Send(Key key)
            {
                uint code=WorldView.Source(key);
                stream.Key(code,true);
                stream.Key(code,false);
                Require(stream.Advance(8_333_334).Count==1,"Unexpected fixed clock.");
            }
            Send(Key.T);
            Send(Key.R);
            Require(p.Find(receiver).Local.M41==1,"Game view did not use the session binding.");
            Send(Key.Q);
            Send(Key.R);
            Send(Key.Z);
            stream.Pause();
            Require(p.Find(receiver).Local.M41==2 && Fire(stream.Controls()).Controls.SequenceEqual(["Key.Z"]) &&
                s.Tools.Actions().Sources["Fire"]=="Runtime","Script rebind or inspection during Pause failed.");
            s.Refresh();
            controls.Refresh(false);
            Require(controls.Root.GetVisualDescendants().OfType<TextBlock>().Any(label=>label.Text=="Running game"),
                "No visible runtime source.");
            s.PlayStop();
            Require(stream.Controls()==remapped,"Runtime-only rebind leaked after Stop.");
            s.UpdateControls(remapped,s.InputControls.Bind("Fire",[]));
            Require(Fire(s.Tools.Controls).Controls.Count==0,"Explicit unbind failed.");
            s.UpdateControls(s.Tools.Controls,s.InputControls.Bind("Fire",null));
            Require(Fire(s.Tools.Controls).Controls.SequenceEqual(["Key.T"]),"The reviewed launch snapshot was reread from disk.");
            s.UpdateControls(s.Tools.Controls,ControlOverrides.Open(null));
            Require(s.Tools.Actions().Sources["Fire"]=="Script" && Fire(s.Tools.Controls).Controls.SequenceEqual(["Key.F"]),
                "Project defaults could not be restored.");
            s.UpdateControls(s.Tools.Controls,s.LaunchControls);
            Require(Fire(s.Tools.Controls).Controls.SequenceEqual(["Key.T"]),"Launch defaults could not be restored.");
            File.WriteAllText(At("Controls.json"),JsonSerializer.Serialize(original,Json));
            Console.WriteLine("Passed launch file, player router, connected player slots, key capture, restore, export, Game and runtime rebind");
        });
    }
}
