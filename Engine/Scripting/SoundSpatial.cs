using System.Numerics;

namespace Cosmic;

/// <summary>A world-space listening point. The right axis is normalized when sampled.</summary>
public readonly record struct SoundListener(Vector3 Position,Vector3 Right,float Weight=1,ulong ObjectId=0)
{
    public SoundListener(Matrix4x4 world,float weight=1,ulong objectId=0)
        :this(world.Translation,new Vector3(world.M11,world.M12,world.M13),weight,objectId) {}
}

/// <summary>
/// A point source. Distance uses scene units. Gain is full through Near, then
/// follows (Near / distance)^Rolloff with a smooth taper to silence at Far.
/// A zero Occluders mask disables ray tests, even in a field with physics.
/// </summary>
public readonly record struct SoundEmitter(Vector3 Position,float Near=1,float Far=100,
    float Rolloff=1,ulong ObjectId=0,uint Occluders=255,float BlockedGain=.25f);

public readonly record struct SoundLevel(float Gain,float Pan);

/// <summary>
/// A stereo mix of one or more listeners, evaluated from a single simulation
/// snapshot. Weights combine sound energy, so adding a listener never doubles
/// the level. With physics enabled, one segment per audible listener checks
/// for a blocking solid while ignoring the source and listener themselves.
/// </summary>
public readonly ref struct SoundField
{
    private readonly ReadOnlySpan<SoundListener> listeners;
    private readonly PhysicsContext physics;
    private readonly bool trace;

    public SoundField(ReadOnlySpan<SoundListener> listeners)
    {
        if (listeners.IsEmpty) throw new ArgumentException("Supply at least one listener",nameof(listeners));
        this.listeners=listeners;
        physics=default;
        trace=false;
    }

    /// <summary>Use in OnReady or FixedUpdate with an active physics world.</summary>
    public SoundField(ReadOnlySpan<SoundListener> listeners,PhysicsContext physics):this(listeners)
    {
        if (!physics.Available) throw new InvalidOperationException("Sound occlusion requires an active physics world");
        this.physics=physics;
        trace=true;
    }

    private static bool Finite(Vector3 v) =>
        float.IsFinite(v.X) && float.IsFinite(v.Y) && float.IsFinite(v.Z);

    public SoundLevel Sample(SoundEmitter emitter,float gain=1)
    {
        if (listeners.IsEmpty) throw new InvalidOperationException("Create a sound field with at least one listener");
        if (!(gain>=0 && gain<=4)) throw new ArgumentOutOfRangeException(nameof(gain));
        if (!Finite(emitter.Position) || !(emitter.Near>0 && emitter.Far>emitter.Near && float.IsFinite(emitter.Far)) ||
            !(emitter.Rolloff>=0 && float.IsFinite(emitter.Rolloff)) || emitter.Occluders>255 ||
            !(emitter.BlockedGain>=0 && emitter.BlockedGain<=1))
            throw new ArgumentOutOfRangeException(nameof(emitter));

        double energy=0,balance=0,weights=0;
        foreach (ref readonly var listener in listeners)
        {
            float axis=listener.Right.Length();
            if (!Finite(listener.Position) || !(listener.Weight>=0 && float.IsFinite(listener.Weight)) ||
                !(axis>0 && float.IsFinite(axis)))
                throw new ArgumentException("Invalid sound listener pose or weight",nameof(listeners));
            if (listener.Weight==0) continue;
            weights+=listener.Weight;
            var delta=emitter.Position-listener.Position;
            float distance=delta.Length();
            if (distance>=emitter.Far || gain==0) continue;
            float amplitude=1;
            if (distance>emitter.Near)
            {
                float t=(emitter.Far-distance)/(emitter.Far-emitter.Near);
                amplitude=MathF.Pow(emitter.Near/distance,emitter.Rolloff)*t*t*(3-2*t);
            }
            if (trace && distance>0 && emitter.Occluders!=0 && emitter.BlockedGain!=1)
            {
                var hit=physics.Raycast(new PhysicsRay(listener.Position,delta,listener.ObjectId,emitter.Occluders));
                if (hit.Hit && hit.ObjectId!=emitter.ObjectId) amplitude*=emitter.BlockedGain;
            }
            double part=listener.Weight*(double)amplitude*amplitude;
            energy+=part;
            if (distance>0) balance+=part*Vector3.Dot(delta/distance,listener.Right/axis);
        }
        if (energy==0) return default;
        return new(Math.Min(gain,gain*(float)Math.Sqrt(energy/weights)),(float)Math.Clamp(balance/energy,-1,1));
    }
}

public readonly ref partial struct SoundControl
{
    /// <summary>Start a spatial voice. Call AdjustAt as listeners or the source move.</summary>
    public void PlayAt(ulong sound,scoped SoundField field,SoundEmitter emitter,bool loop=false,float gain=1,
        SoundBus bus=SoundBus.Effects,byte priority=128,uint fadeFrames=0,uint firstFrame=0)
    {
        var level=field.Sample(emitter,gain);
        Play(sound,loop,level.Gain,level.Pan,bus,priority,fadeFrames,firstFrame);
    }

    /// <summary>Play an anonymous sound with a fixed projection at emission time.</summary>
    public void OneShotAt(ulong sound,scoped SoundField field,SoundEmitter emitter,float gain=1,
        SoundBus bus=SoundBus.Effects,byte priority=128,uint fadeFrames=0,uint firstFrame=0)
    {
        var level=field.Sample(emitter,gain);
        OneShot(sound,level.Gain,level.Pan,bus,priority,fadeFrames,firstFrame);
    }

    /// <summary>Move the channel smoothly over one game tick by default.</summary>
    public void AdjustAt(scoped SoundField field,SoundEmitter emitter,float gain=1,uint fadeFrames=SoundCatalog.FramesPerTick)
    {
        var level=field.Sample(emitter,gain);
        Adjust(level.Gain,level.Pan,fadeFrames);
    }
}
