using System.Numerics;

namespace Switchyard;

// The model generator and the game use one centerline. The diverging rails
// have horizontal tangents at both the switch nose and the platform.
internal static class Track
{
    internal const float Entry = -2.54f, Switch = -.34f, Curve = 1.91f, End = Curve;
    internal const float Level = .08f, Spacing = .94f, Rail = .096f, Height = .093f;
    internal const float FlagLevel = .173f, Below = -.87f;

    internal static (Vector2 Point, float Angle) RailAt(float x, int route)
    {
        float t = Math.Clamp((x-Switch)/(Curve-Switch),0,1);
        float offset = (2-route)*Spacing;
        float slope = offset*(6*t*(1-t))/(Curve-Switch);
        return (new(x, Level+offset*t*t*(3-2*t)), MathF.Atan(slope));
    }

    internal static Matrix4x4 Pose(uint age, uint route, uint period)
    {
        float u = age / (2f * period);
        float x = u < 1 ? float.Lerp(Entry,Switch,u) : float.Lerp(Switch,End,u-1);
        var (point,angle) = RailAt(x,route == 0 ? 2 : (int)route);
        // Match the authored basis bit for bit when a cart returns to
        // a straight rail. A sine of +0 would put -0 in M21 on reset.
        var pose = angle == 0 ? Matrix4x4.Identity : Matrix4x4.CreateRotationZ(angle);
        pose.Translation = new(point,Height);
        return pose;
    }
}
