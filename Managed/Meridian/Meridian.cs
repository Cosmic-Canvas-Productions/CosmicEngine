using Cosmic;
using System.Numerics;

[assembly: GameAction(1, "Reset", "Key.R", "Mouse.Middle", "Pad.North")]

namespace Meridian;

// The two faces start sixty and minus one hundred twenty degrees from
// north. Each component resolves the same drive on startup. Whichever
// part runs first integrates the controls exactly once per simulation tick.
internal sealed class Drive
{
    private ulong tick;
    private double sun = 60, moon = -120;
    private int held;
    private const float Degrees = MathF.PI / 180;

    internal float Sun => (float)(sun - 60) * Degrees;
    internal float Moon => (float)(moon + 120) * Degrees;
    internal float Lift { get; private set; }
    internal float Aperture { get; private set; }
    internal float Spin { get; private set; }
    internal Vector2 Keys { get; private set; }
    private Vector2 travel;

    private static double Turn(double angle, double impulse)
    {
        angle = Math.IEEERemainder(angle + impulse, 360);
        // A spring detent seats either face if it is released near north.
        if (impulse == 0 && Math.Abs(angle) <= 7)
            angle = Math.CopySign(Math.Max(0, Math.Abs(angle) - 1), angle);
        return angle;
    }

    private static float Ease(float t)
    {
        t = Math.Clamp(t, 0, 1);
        return t * t * (3 - 2 * t);
    }

    internal void Update(ScriptContext item)
    {
        if (tick == item.Time.Tick) return;
        tick = item.Time.Tick;
        if (item.Buttons.Pressed(1))
        {
            sun = 60;
            moon = -120;
            held = 0;
            Lift = Aperture = Spin = 0;
            travel = Keys = Vector2.Zero;
            return;
        }
        // Keycaps take 50 ms to bottom out. Drive both the key and the
        // mechanism from the same fixed-tick input, including in replay.
        travel += Vector2.Clamp(item.Move - travel, new(-1f / 6), new(1f / 6));
        Keys = new(MathF.CopySign(Ease(MathF.Abs(travel.X)), travel.X),
                   MathF.CopySign(Ease(MathF.Abs(travel.Y)), travel.Y));
        if (held < 24)
        {
            double step = 120 * item.Time.DeltaSeconds;
            sun = Turn(sun, -item.Move.X * step);
            moon = Turn(moon, item.Move.Y * step);
            held = item.Move == Vector2.Zero && sun == 0 && moon == 0 ? held + 1 : 0;
            return;
        }
        // Unlock once. The two leaves must clear the jewel before it rises.
        if (held < 264) ++held;
        Aperture = Ease((held - 24) / 96f);
        Lift = Ease((held - 120) / 120f);
        Spin = (Spin + Lift * (float)item.Time.DeltaSeconds * .43f) % MathF.Tau;
    }
}

public abstract class Part : Behaviour
{
    private Drive drive = null!;
    private Matrix4x4 rest;
    private protected abstract Matrix4x4 Motion(Drive mechanism);
    public sealed override void OnStart(ScriptContext item)
    {
        rest = item.Local;
        drive = item.Shared<Drive>();
    }
    public sealed override void FixedUpdate(ScriptContext item)
    {
        drive.Update(item);
        item.Local = Motion(drive) * rest;
    }
}

[Script(4101)] public sealed class SunRing : Part
{
    private protected override Matrix4x4 Motion(Drive d) => Matrix4x4.CreateRotationZ(d.Sun);
}
[Script(4102)] public sealed class MoonRing : Part
{
    private protected override Matrix4x4 Motion(Drive d) => Matrix4x4.CreateRotationZ(d.Moon);
}
[Script(4103)] public sealed class SolarPinion : Part
{
    private protected override Matrix4x4 Motion(Drive d) => Matrix4x4.CreateRotationZ(-3 * d.Sun);
}
[Script(4104)] public sealed class SolarIdler : Part
{
    private protected override Matrix4x4 Motion(Drive d) => Matrix4x4.CreateRotationZ(5 * d.Sun);
}
[Script(4105)] public sealed class LunarPinion : Part
{
    private protected override Matrix4x4 Motion(Drive d) => Matrix4x4.CreateRotationZ(-3 * d.Moon);
}
[Script(4106)] public sealed class LunarIdler : Part
{
    private protected override Matrix4x4 Motion(Drive d) => Matrix4x4.CreateRotationZ(5 * d.Moon);
}
[Script(4107)] public sealed class LeftShutter : Part
{
    private protected override Matrix4x4 Motion(Drive d) => Matrix4x4.CreateTranslation(-.57f * d.Aperture, 0, 0);
}
[Script(4108)] public sealed class RightShutter : Part
{
    private protected override Matrix4x4 Motion(Drive d) => Matrix4x4.CreateTranslation(.57f * d.Aperture, 0, 0);
}
[Script(4109)] public sealed class Jewel : Part
{
    [Expose(1, Minimum = .2, Maximum = 1.2)] public float Height = .52f;
    [Expose(2)] public bool Reverse;
    private protected override Matrix4x4 Motion(Drive d) =>
        Matrix4x4.CreateRotationZ(Reverse ? -d.Spin : d.Spin) * Matrix4x4.CreateTranslation(0, 0, Height * d.Lift);
}

public abstract class Keycap : Part
{
    protected abstract float Offset(Vector2 keys);
    private protected sealed override Matrix4x4 Motion(Drive d)
    {
        float travel = MathF.Max(0, Offset(d.Keys));
        return Matrix4x4.CreateRotationX(.065f * travel) * Matrix4x4.CreateTranslation(0, -.006f * travel, -.046f * travel);
    }
}

[Script(4110)] public sealed class SunLeft : Keycap
{
    protected override float Offset(Vector2 keys) => -keys.X;
}
[Script(4111)] public sealed class SunRight : Keycap
{
    protected override float Offset(Vector2 keys) => keys.X;
}
[Script(4112)] public sealed class MoonUp : Keycap
{
    protected override float Offset(Vector2 keys) => keys.Y;
}
[Script(4113)] public sealed class MoonDown : Keycap
{
    protected override float Offset(Vector2 keys) => -keys.Y;
}

