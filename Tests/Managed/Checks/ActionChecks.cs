using Cosmic;
using System.Reflection;
using System.Reflection.Emit;
using System.Text.Json;
using static Checks.Program;

[assembly: GameAction(64, "Use", "Key.Space", "Mouse.Left", "Pad.RightTrigger")]
[assembly: GameAction(1, "Jump", "Key.W", "Pad.South")]

namespace Checks;

[Script(2151)]
public sealed class ButtonProbe : Behaviour
{
    public override void OnStart(ScriptContext item)
    {
        if (item.Buttons.Sample != default || item.Buttons.Released(1) || item.Buttons.Pressed(64))
            throw new Exception("Startup inherited button state");
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var buttons = item.Buttons;
        item.Local.M41 += (buttons.Pressed(1) ? 1 : 0) + (buttons.Pressed(64) ? 2 : 0);
        item.Local.M42 += (buttons.Released(1) ? 1 : 0) + (buttons.Released(64) ? 2 : 0);
        item.Local.M43 += (buttons.Down(1) ? 1 : 0) + (buttons.Down(64) ? 2 : 0);
        var sample = buttons.Sample;
        if (((sample.Held & 1) != 0) != buttons.Down(1) ||
            ((sample.Pulses >> 63) != 0) != (buttons.Pressed(64) && buttons.Released(64)))
            throw new Exception("Inconsistent action sample");
    }
}

internal static class ActionChecks
{
    private const ulong High = 1UL << 63;

    private static void Reject(Action operation)
    {
        try { operation(); }
        catch (Exception error) when (error is InvalidOperationException or ArgumentException or JsonException) { return; }
        throw new Exception("Invalid control or action was accepted");
    }

    private static void Declarations(string empty)
    {
        static Assembly Scripts(params GameActionAttribute[] attributes)
        {
            string name = "CosmicButtons" + Guid.NewGuid().ToString("N");
            var builder = new PersistedAssemblyBuilder(new AssemblyName(name), typeof(object).Assembly);
            builder.DefineDynamicModule(name);
            foreach (var a in attributes)
                builder.SetCustomAttribute(new CustomAttributeBuilder(
                    typeof(GameActionAttribute).GetConstructor([typeof(int), typeof(string), typeof(string[])])!,
                    [a.Id, a.Name, a.Controls]));
            using var buffer = new MemoryStream();
            builder.Save(buffer);
            return Assembly.Load(buffer.ToArray());
        }
        void Invalid(params GameActionAttribute[] attributes)
        {
            var code = Scripts(attributes);
            Reject(() => { using var game = new Project(empty, code); });
        }
        Invalid(new GameActionAttribute(0,"Use"));
        Invalid(new GameActionAttribute(GameActions.MaximumId+1,"Use"));
        Invalid(new GameActionAttribute(1,"MoveLeft"));
        Invalid(new GameActionAttribute(1,"1st"));
        Invalid(new GameActionAttribute(2,"A-B"));
        Invalid(new GameActionAttribute(1,""));
        Invalid(new GameActionAttribute(1,new string('X',49)));
        Invalid(new GameActionAttribute(1,"Use","Pad.Bad"));
        Invalid(new GameActionAttribute(1,"Use","Key.Esc"));
        Invalid(new GameActionAttribute(1,"Use","Key.F0"));
        Invalid(new GameActionAttribute(1,"Use","Mouse.Left","Mouse.Left"));
        Invalid(new(1,"Use"), new(1,"Open"));
        Invalid(new(1,"Use"), new(64,"use"));
        using var broad=new Project(empty,Scripts(new GameActionAttribute(1,"Use",GameActions.PhysicalControls.ToArray())));
        Check(broad.Actions.Buttons[0].Controls.Count>16 && broad.Actions.Buttons[0].Controls.SequenceEqual(GameActions.PhysicalControls),
              "Action could not bind all distinct physical controls");
        using var all = new Project(empty, Scripts(Enumerable.Range(1,GameActions.MaximumId)
            .Select(i => new GameActionAttribute(i, $"Button_{i}", "Key.A")).ToArray()));
        Check(all.Actions.Sample(all.Actions.Buttons.Select(b => b.Name).ToArray()).Held == ulong.MaxValue,
              "Incomplete range of action IDs");
        InputChecks.Extended(all.Actions);
    }

    private static void Bindings(GameActions actions, string directory)
    {
        Check(actions.Buttons.Count == 2 && actions.Buttons[0].Name == "Jump" && actions.Id("Use") == 64 &&
              actions.Movement.Count == 4 && actions.Sample(["Use"], ["Jump","Use"]) == new ButtonInput(High, High|1),
              "Incorrect action declarations");
        Reject(() => actions.Sample(["Use","Use"]));
        Reject(() => actions.Sample(taps: ["Unknown"]));
        Reject(() => actions.Sample(["use"]));
        Reject(() => actions.Sample(["MoveLeft"]));
        Reject(() => actions.Sample([null!]));
        Reject(() => actions.Sample(new string[65]));
        Reject(() => default(ButtonState).Pressed(0));
        Reject(() => default(ButtonState).Released(GameActions.MaximumId+1));
        string path = Path.Combine(directory,"Controls Ω.json");
        GameActions Apply(string text)
        {
            File.WriteAllText(path, text);
            return actions.WithBindings(path);
        }
        var modified = Apply("""{"cosmicBindings":1,"controls":{"Jump":[],"MoveLeft":["Key.J"],"Use":["Pad.East","Key.Space"]}}""");
        var analogue=Apply("""{"cosmicBindings":2,"controls":{},"deadZone":0.4,"injectLeftStick":false,"gamepadOrder":[2,0]}""");
        Check(analogue.Analog==new AnalogOptions(.4f,false) && analogue.GamepadOrder.SequenceEqual([2,0,1,3,4,5,6,7]),
            "Configured analog options or slot priority lost");
        Check(!modified.Buttons[0].Controls.Any() && modified.Movement[0].Controls.Single() == "Key.J" &&
              modified.Buttons[1].Controls.SequenceEqual(["Pad.East", "Key.Space"]) &&
              modified.Id("Use") == 64 && modified.Sample(["Jump"]) == new ButtonInput(1) &&
              actions.Buttons[0].Controls.SequenceEqual(["Key.W","Pad.South"]) &&
              actions.Movement[0].Controls.Contains("Key.A"), "Binding override leaked into original");
        foreach (var bad in new[]
        {
            "{", "[]", "{}", new string(' ',65537), """{"cosmicBindings":1,"controls":null}""",
            """{"cosmicBindings":1,"controls":{},"unknown":0}""",
            """{"cosmicBindings":1,"cosmicBindings":1,"controls":{}}""",
            """{"cosmicBindings":3,"controls":{}}""",
            """{"cosmicBindings":2,"controls":{},"deadZone":1}""",
            """{"cosmicBindings":2,"controls":{},"injectLeftStick":"false"}""",
            """{"cosmicBindings":2,"controls":{},"gamepadOrder":[2,2]}""",
            """{"cosmicBindings":1,"controls":{"Jump":null}}""",
            """{"cosmicBindings":1,"controls":{"Jump":[null]}}""",
            """{"cosmicBindings":1,"controls":{"Jump":["Mouse.Left","Mouse.Left"]}}""",
            """{"cosmicBindings":1,"controls":{"Jump":[],"Jump":[]}}""",
            """{"cosmicBindings":1,"controls":{"jump":["Key.K"]}}""",
            """{"cosmicBindings":1,"controls":{"MoveDown":["Key.F13"]}}""",
            """{"cosmicBindings":1,"controls":{"Jump":["Key.F0"]}}"""
        }) Reject(() => Apply(bad));
    }

    internal static void Run(string empty, string root)
    {
        Declarations(empty);
        using var game = new Project(empty, typeof(ButtonProbe).Assembly, true);
        Bindings(game.Actions, root);
        game.CreateBatch(game.State.Revision, [new("One", Scripts: [2151]),new("Two", Scripts: [2151])]);
        game.Play(game.State.Revision);
        var stale = game.State.Revision;
        game.Advance(stale, 65536, default, game.Actions.Sample(["Use"], ["Jump"]));
        var stamp = game.State.Revision;
        Reject(() => game.Advance(stale, 1, default, default));
        Reject(() => game.Advance(stamp, 1, default, new(2)));
        Reject(() => game.Advance(stamp, 1, default, new(0,2)));
        Reject(() => game.Advance(stamp, 0, default, new(1)));
        Check(game.State.Revision == stamp, "Invalid action advanced play");
        // Counters independently weight the first and last button by 1 and 2.
        int down = 65536 * 2, pressed = 3, released = 1, previous = 2;
        void Verify()
        {
            var one = game.Find(1).Local;
            Check(one == game.Find(2).Local && one.M41 == pressed && one.M42 == released && one.M43 == down,
                  "Lost or repeated button transition");
        }
        Verify();
        var random = new Random(7021);
        static ulong Bits(int x) => (ulong)(uint)(x & 1) | ((x & 2) != 0 ? High : 0);
        for (int step = 0; step < 4096; ++step)
        {
            int hold = random.Next(4), tap = random.Next(4), ticks = random.Next(1,17);
            pressed += (hold & ~previous) | tap;
            released += (previous & ~hold) | tap;
            down += hold * ticks;
            previous = hold;
            game.Advance(stamp, (uint)ticks, default, new(Bits(hold), Bits(tap)));
            stamp = game.State.Revision;
            Verify();
        }
        Check(game.ScriptAllocatedBytes == 0, "A button callback allocated");
        game.Advance(stamp, 1, default, new(High | 1));
        game.Stop(game.State.Revision);
        game.Play(game.State.Revision);
        game.Advance(game.State.Revision, 1);
        down = pressed = released = 0;
        Verify();
        game.Stop(game.State.Revision);
        Console.WriteLine($"Action bindings, {GameActions.MaximumId} IDs, two listeners and {stamp.Tick} ticks passed with zero callback bytes");
        InputChecks.Exercise(empty,root);
    }
}
