using System;
using System.Numerics;
using Cosmic;

namespace Cosmic.Studio.Motion;

// This file also ships as source in each generated gameplay component.
// Keys use parent-space meters and local Euler degrees about the authored
// transform. Shortest-arc rotation and scale are evaluated in fixed ticks.
internal enum Ease { Linear, Smooth, Hold }
internal interface IKey {int Tick {get;}}
internal readonly record struct RootKey(int Tick,Vector3 Position,Vector3 Rotation,Vector3 Scale,Ease Ease):IKey;
internal readonly record struct ClipKey(int Tick,int Clip,int Start,int Fade,bool Loop):IKey;
internal readonly record struct CueKey(int Tick,string Name):IKey;

internal static class MotionCurve
{
    internal static int At<T>(T[] keys,int tick) where T:struct,IKey
    {
        int begin=0,end=keys.Length;
        while (begin<end)
        {
            int mid=(begin+end)>>1;
            if (keys[mid].Tick>tick) end=mid;
            else begin=mid+1;
        }
        return begin-1;
    }

    private static Quaternion Orientation(Vector3 degrees)
    {
        var radians=degrees*(MathF.PI/180);
        return Quaternion.CreateFromYawPitchRoll(radians.Y,radians.X,radians.Z);
    }

    internal static Matrix4x4 Root(RootKey[] keys,int tick,in Matrix4x4 rest)
    {
        int current=At(keys,tick);
        if (current<0) return rest;
        var a=keys[current];
        var b=current+1<keys.Length ? keys[current+1] : a;
        float t=b.Tick==a.Tick ? 0 : (float)(tick-a.Tick)/(b.Tick-a.Tick);
        t=a.Ease switch {Ease.Hold=>0,Ease.Smooth=>t*t*(3-2*t),_=>t};
        var scale=Vector3.Lerp(a.Scale,b.Scale,t);
        var rotation=Quaternion.Slerp(Orientation(a.Rotation),Orientation(b.Rotation),t);
        var local=Matrix4x4.CreateScale(scale)*Matrix4x4.CreateFromQuaternion(rotation)*rest;
        local.Translation+=Vector3.Lerp(a.Position,b.Position,t);
        return local;
    }

    internal static void Transition(ClipKey[] states,int tick,AnimationControl track)
    {
        int index=At(states,tick);
        if (index<0 || states[index].Tick!=tick) return;
        var key=states[index];
        if (key.Fade==0)
        {
            if (key.Clip<0) track.Stop();
            else track.Play(key.Clip,key.Loop,(ulong)key.Start);
            return;
        }
        if (!(key.Clip<0 ? track.TryFadeOut((uint)key.Fade) :
            track.TryCrossFade(key.Clip,(uint)key.Fade,key.Loop,(ulong)key.Start)))
            throw new InvalidOperationException("The previous animation transition is unfinished.");
    }
}
