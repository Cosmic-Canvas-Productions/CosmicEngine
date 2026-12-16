using Cosmic;
using System.Numerics;

namespace Switchyard;

[Script(5101)]
public sealed class Controller : Behaviour, IPlayReady
{
    [Expose(1, Minimum=60, Maximum=300)] public int Period = 144;
    [Expose(2, Minimum=0, Maximum=5)] public int Pattern;

    [Observe(10)] public string Phase = "Waiting";
    [Observe(11)] public int Score;
    [Observe(12)] public int Delivered;
    [Observe(13)] public int Gate;
    [Observe(14)] public int Next;
    [Observe(15)] public int TicksToSwitch;
    [Observe(16)] public int Active;
    [Observe(17)] public int CorrectMask;
    [Observe(18)] public int Elapsed;
    [Observe(19)] public int TicksPerCart;
    [Observe(20)] public int Manifest;

    private Dispatch game = null!;
    public override void OnStart(ScriptContext item)
    {
        game = item.Shared<Dispatch>();
        game.Open(Period,Pattern);
    }

    public void OnReady(ScriptContext item)
    {
        Publish(game.Initial());
        item.Log($"Yard ready period={Period} manifest={Pattern}");
    }

    public override void FixedUpdate(ScriptContext item)
    {
        int previous = Delivered;
        Publish(game.Read(item));
        if (item.Buttons.Pressed(2)) item.Log("Yard reset");
        else if (Elapsed == 1) item.Log("Dispatch started");
        if (Delivered > previous)
        {
            bool matched = (CorrectMask & (1 << (Delivered-1))) != 0;
            item.Log($"Delivery {Delivered} matched={matched} score={Score}",matched ? LogLevel.Info : LogLevel.Warning);
        }
    }

    private void Publish(in Frame frame)
    {
        Phase = frame.Phase switch { 0 => "Waiting", 1 => "Running", _ => "Complete" };
        Score = (int)frame.Score;
        Delivered = (int)frame.Delivered;
        Gate = (int)frame.State.Gate;
        Next = (int)frame.Next;
        TicksToSwitch = (int)frame.Countdown;
        Active = Math.Min(12,1+(int)(frame.State.Elapsed/frame.State.Period))-Delivered;
        CorrectMask = (int)frame.Matched;
        Elapsed = (int)frame.State.Elapsed;
        TicksPerCart = (int)frame.State.Period;
        Manifest = (int)frame.State.Pattern;
    }
}

[Script(5102)]
public sealed class Freight : Behaviour, IPlayReady
{
    [Expose(1,Minimum=0,Maximum=11)] public int Slot;
    private Dispatch game = null!;
    private ulong actor = ulong.MaxValue;
    private uint age;
    public override void OnStart(ScriptContext item)
    {
        game = item.Shared<Dispatch>();
        game.Register(Slot);
    }

    public void OnReady(ScriptContext item) => Place(item,game.Initial());
    public override void FixedUpdate(ScriptContext item) => Place(item,game.Read(item));

    private void Place(ScriptContext item, in Frame view)
    {
        ref readonly var cart = ref view.Carts[Slot];
        if (actor == cart.Actor && age == cart.Age) return;
        actor = cart.Actor;
        age = cart.Age;
        item.Local = actor != 0 ? Track.Pose(age,cart.Route,view.State.Period)
                                : Matrix4x4.CreateTranslation(0,0,Track.Below);
    }
}

[Script(5103)]
public sealed class Turnout : Behaviour
{
    private Dispatch game = null!;
    private Matrix4x4 pivot;
    private uint route;
    public override void OnStart(ScriptContext item)
    {
        game = item.Shared<Dispatch>();
        game.Register(24);
        pivot = item.Local;
    }

    public override void FixedUpdate(ScriptContext item)
    {
        uint next = game.Read(item).State.Gate;
        if (route == next) return;
        route = next;
        item.Local = route == 2 ? pivot : Matrix4x4.CreateRotationZ((2f-route)*.50f) * pivot;
    }
}

// A brass frame moves with the lever. It marks the destination the
// next cart would take if it reached the switch on this tick.
[Script(5106)]
public sealed class Selector : Behaviour
{
    private Dispatch game = null!;
    private float middle;
    private uint route = 2;
    public override void OnStart(ScriptContext item)
    {
        game = item.Shared<Dispatch>();
        game.Register(25);
        middle = item.Local.M42;
    }

    public override void FixedUpdate(ScriptContext item)
    {
        uint next = game.Read(item).State.Gate;
        if (route == next) return;
        route = next;
        item.Local.M42 = middle + (2f-route)*Track.Spacing;
    }
}

[Script(5104)]
public sealed class Receipt : Behaviour
{
    [Expose(1,Minimum=0,Maximum=11)] public int Order;
    private Dispatch game = null!;
    private Vector3 center;
    private int shown = -1;

    public override void OnStart(ScriptContext item)
    {
        game = item.Shared<Dispatch>();
        game.Register(12+Order);
        center = item.Local.Translation;
    }

    public override void FixedUpdate(ScriptContext item)
    {
        ref readonly var view = ref game.Read(item);
        int face = Order >= view.Delivered ? 0 : (view.Matched & (1u<<Order)) != 0 ? 1 : 2;
        if (face == shown) return;
        shown = face;
        var pose = face == 2 ? Matrix4x4.CreateScale(1,-1,-1) : Matrix4x4.Identity;
        center.Z = face == 0 ? Track.Below : Track.FlagLevel;
        pose.Translation = center;
        item.Local = pose;
    }
}

// Rotate only when a delivery, dispatch or reset changes the display.
// Each patterned cylinder is a single mesh. Its authored face is zero.
[Script(5107)]
public sealed class DisplayDrum : Behaviour
{
    [Expose(1, Minimum=0, Maximum=2)] public int Wheel;
    private Dispatch game = null!;
    private Matrix4x4 pivot;
    private uint position;

    public override void OnStart(ScriptContext item)
    {
        game = item.Shared<Dispatch>();
        game.Register(27+Wheel);
        pivot = item.Local;
    }

    public override void FixedUpdate(ScriptContext item)
    {
        ref readonly var view = ref game.Read(item);
        uint next = Wheel switch
        {
            0 => view.Phase == 2 && view.Score == 12 ? 3u : view.Phase,
            1 => view.Score / 10,
            _ => view.Score % 10
        };
        if (next == position) return;
        position = next;
        int sides = Wheel == 0 ? 4 : 10;
        item.Local = position == 0 ? pivot
            : Matrix4x4.CreateRotationX(-MathF.Tau*position/sides) * pivot;
    }
}

[Script(5105)]
public sealed class Countdown : Behaviour
{
    private Dispatch game = null!;
    private Matrix4x4 pivot;
    private uint remaining = uint.MaxValue;

    public override void OnStart(ScriptContext item)
    {
        game = item.Shared<Dispatch>();
        game.Register(26);
        pivot = item.Local;
    }

    public override void FixedUpdate(ScriptContext item)
    {
        ref readonly var view = ref game.Read(item);
        if (remaining == view.Countdown) return;
        remaining = view.Countdown;
        uint period = view.State.Period;
        uint duration = view.State.Elapsed < 2*period ? 2*period : period;
        float turns = (float)remaining/duration;
        item.Local = remaining == 0 || remaining == duration ? pivot
            : Matrix4x4.CreateRotationZ(MathF.Tau*(turns-1)) * pivot;
    }
}
