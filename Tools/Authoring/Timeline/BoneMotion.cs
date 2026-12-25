using System;
using System.Numerics;
using Cosmic;

namespace Cosmic.Studio.Motion;

// One complete local transform per key. The curve is shared by the editor,
// the exported game and independently compiled controller previews.
internal readonly record struct BoneKey(int Tick,BoneLocal Local,Ease Ease):IKey;

internal sealed record BoneChannel(int Node,BoneKey[] Keys)
{
    internal BoneLocal Sample(int tick)
    {
        int i=MotionCurve.At(Keys,tick);
        var a=Keys[i];
        if (i+1==Keys.Length || tick==a.Tick || a.Ease==Ease.Hold) return a.Local;
        var b=Keys[i+1];
        float t=(float)(tick-a.Tick)/(b.Tick-a.Tick);
        if (a.Ease==Ease.Smooth) t=t*t*(3-2*t);
        return new(Vector3.Lerp(a.Local.Translation,b.Local.Translation,t),
            Quaternion.Normalize(Quaternion.Slerp(a.Local.Rotation,b.Local.Rotation,t)),
            Vector3.Lerp(a.Local.Scale,b.Local.Scale,t));
    }
}
