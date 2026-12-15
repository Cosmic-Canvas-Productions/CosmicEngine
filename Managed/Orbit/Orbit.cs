using Cosmic;
using System.Numerics;

namespace Orbit;

// The scene attaches this component to the parent. Its children inherit
// the orbit without crossing the scripting boundary individually.
[Script(1001)]
public sealed class Turntable : Behaviour
{
    [Expose(1, Minimum = -16, Maximum = 16)] public float Rate = 1;
    private Matrix4x4 rest;
    private double adjustment;
    public override void OnStart(ScriptContext context) => rest = context.Local;

    public override void FixedUpdate(ScriptContext context)
    {
        adjustment += context.Move.X * context.Time.DeltaSeconds * Math.PI;
        float radians = (float)(context.Time.Seconds * Math.PI / 2 * Rate + adjustment);
        context.Local = Matrix4x4.CreateRotationY(radians) * rest;
    }
}

// Both moving pieces use the same stroke. The post remains seated on
// the drive arm throughout the complete range of player input.
internal struct Stroke
{
    private double adjustment;

    public float Advance(ScriptContext context)
    {
        adjustment = Math.Clamp(adjustment + context.Move.Y * context.Time.DeltaSeconds, -0.5, 0.5);
        return (float)adjustment + 0.25f * MathF.Sin((float)context.Time.Seconds * MathF.PI);
    }
}

[Script(1002)]
public sealed class Float : Behaviour
{
    private float height;
    private Stroke stroke;
    public override void OnStart(ScriptContext context) => height = context.Local.M42;

    public override void FixedUpdate(ScriptContext context) => context.Local.M42 = height + stroke.Advance(context);
}

[Script(1003)]
public sealed class Telescope : Behaviour
{
    private Matrix4x4 rest;
    private Stroke stroke;
    public override void OnStart(ScriptContext context)
    {
        rest = context.Local;
        if (rest.M22 <= 0.75f) throw new InvalidOperationException("The telescope requires more than 0.75 m of travel");
    }

    public override void FixedUpdate(ScriptContext context)
    {
        var displacement = stroke.Advance(context);
        context.Local.M22 = rest.M22 + displacement;
        context.Local.M42 = rest.M42 + displacement / 2;
    }
}
