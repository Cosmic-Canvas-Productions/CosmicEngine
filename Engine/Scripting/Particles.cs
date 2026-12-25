using System.Numerics;
using System.Runtime.InteropServices;

namespace Cosmic;

public enum ParticlePlayback : uint { Playing, Paused, Stopped }

/// <summary>Local-space GPU emitter. Time fields use 120 Hz ticks. Velocity,
/// acceleration, spread, radius, depth fade and stretch use metres and seconds.
/// Use new ParticleEmitter() to obtain a valid editable preset.</summary>
[StructLayout(LayoutKind.Sequential)]
public readonly record struct ParticleEmitter
{
    public const uint TicksPerSecond=120,MaxParticles=262144,MaxEmitters=4096;
    public ParticleEmitter() { }

    public uint Seed { get; init; }=1;
    /// <summary>Stream births per second. A nonzero stream begins at age zero.</summary>
    public uint Rate { get; init; }=60;
    /// <summary>Additional particles at initial activation or restart.</summary>
    public uint Burst { get; init; }
    public uint Lifetime { get; init; }=120;
    /// <summary>Stream length in ticks. Zero means continuous.</summary>
    public uint Duration { get; init; }
    public uint Delay { get; init; }
    /// <summary>Start already in motion. Cannot be combined with a delay.</summary>
    public uint Warmup { get; init; }
    private readonly uint additive=1;
    /// <summary>Additive light when true. Otherwise blend tinted particles by optical depth.</summary>
    public bool Additive { get=>additive!=0; init=>additive=value ? 1u : 0; }
    /// <summary>Half dimensions of a local spawn box, relative to the owning object.</summary>
    public Vector3 Extent { get; init; }
    public Vector3 Velocity { get; init; }=new(0,2,0);
    public Vector3 Acceleration { get; init; }=new(0,-2,0);
    public float Spread { get; init; }=1;
    public float Drag { get; init; }
    public float Radius { get; init; }=.04f;
    public float EndRadius { get; init; }=.01f;
    /// <summary>Linear RGB luminance in cd/m² and opacity from zero to one.</summary>
    public Vector4 Color { get; init; }=new(1800,680,80,1);
    public Vector4 EndColor { get; init; }=new(800,60,8,0);
    public float Edge { get; init; }=.6f;
    public float Fade { get; init; }=.08f;
    public float Stretch { get; init; }

    /// <summary>Upper bound charged to the scene for this emitter, including its initial burst.</summary>
    public ulong Capacity=>Burst+((ulong)(Duration==0 ? Lifetime : Math.Min(Duration,Lifetime))*Rate+
        TicksPerSecond-1)/TicksPerSecond;
}

/// <summary>Serializable playback position relative to the level or pooled activation.</summary>
public readonly record struct ParticleState(ParticleEmitter Emitter,ParticlePlayback Playback=ParticlePlayback.Playing,
    ulong Age=0);

// Keep snapshots of ordinary objects small. The value is boxed only
// when an object actually carries an immutable emitter sample.
internal sealed record StoredParticles(ParticleState State);

internal static unsafe partial class Native
{
    internal enum ParticleOp : uint { Read, Set, Update, Pause, Play, Stop, Restart, Clear }

    [StructLayout(LayoutKind.Sequential)]
    internal struct ParticlePacket
    {
        internal ParticleEmitter Emitter;
        internal ulong Age;
        internal ParticlePlayback Playback;
        internal uint Present;
        internal ParticlePacket(ParticleState state)
            =>(Emitter,Age,Playback,Present)=(state.Emitter,state.Age,state.Playback,1);
        internal readonly ParticleState? State=>Present!=0 ? new(Emitter,Playback,Age) : null;
    }

    // Older hosts can still inspect or create ordinary objects. Only an
    // explicit particle operation requires this extension.
    internal static partial class Particles
    {
        internal static readonly bool Available=Probe();
        private static bool Probe()
        {
            try
            {
                if (cosmic_particle_profile_version()!=1 || sizeof(ParticlePacket)!=144 || sizeof(ParticleEmitter)!=128)
                    throw new InvalidOperationException("Incompatible particle settings layout");
                NativeBindings.Prepare(typeof(Particles));
                return true;
            }
            catch (EntryPointNotFoundException) { return false; }
        }

        internal static void Require()
        {
            if (!Available) throw new NotSupportedException("This host does not support GPU particle components");
        }

        [LibraryImport(Library)] private static partial uint cosmic_particle_profile_version();
        [LibraryImport(Library)] internal static partial int cosmic_object_v3(RuntimeHandle owner,ulong id,
            uint slot,out Item item,out LampProfile profile,out CameraSettings lens,out ParticlePacket result,uint bytes);
        [LibraryImport(Library)] internal static partial int cosmic_write_objects_v2(RuntimeHandle owner,Revision stamp,
            Creation* items,uint count,LampProfile* profiles,CameraSettings* cameras,uint* particleRows,
            ParticlePacket* particles,uint particleCount,uint stride,ulong* firstId,ulong* restored);
        [LibraryImport(Library)]
        internal static partial int cosmic_read_particles(RuntimeHandle owner,Revision stamp,ulong id,
            out ParticlePacket result,uint bytes);
        [LibraryImport(Library)]
        internal static partial int cosmic_set_particles(RuntimeHandle owner,Revision stamp,ulong id,
            in ParticlePacket source,uint bytes);
        [LibraryImport(Library)]
        internal static partial int cosmic_check_particles(RuntimeHandle owner,Revision stamp,ulong id,
            in ParticlePacket source,uint bytes,out uint total);
        [LibraryImport(Library)]
        internal static partial int cosmic_gameplay_particles(ulong generation,ulong id,uint slot,
            ParticleOp operation,ref ParticlePacket data,uint bytes);
    }
}

public sealed unsafe partial class Project
{
    public ParticleState? ReadParticles(Revision expected,ulong id)
    {
        Native.Particles.Require();
        lock (gate)
        {
            Native.Check(Native.Particles.cosmic_read_particles(owner,expected,id,out var result,(uint)sizeof(Native.ParticlePacket)));
            return result.State;
        }
    }

    /// <summary>Validate a proposed emitter and return the resulting peak scene capacity without editing.</summary>
    public uint CheckParticles(Revision expected,ulong id,ParticleState state)
    {
        Native.Particles.Require();
        Native.ParticlePacket packet=new(state);
        lock (gate)
        {
            Native.Check(Native.Particles.cosmic_check_particles(owner,expected,id,in packet,(uint)sizeof(Native.ParticlePacket),out var total));
            return total;
        }
    }

    /// <summary>Save an emitter on any object as one undoable edit. Null removes it.</summary>
    public void SetParticles(Revision expected,ulong id,ParticleEmitter? emitter,
        ParticlePlayback playback=ParticlePlayback.Playing,ulong age=0)
    {
        Native.Particles.Require();
        var data=emitter is { } e ? new Native.ParticlePacket(new(e,playback,age)) : default;
        lock (gate)
            Native.Check(Native.Particles.cosmic_set_particles(owner,expected,id,in data,(uint)sizeof(Native.ParticlePacket)));
    }
}

public readonly unsafe ref partial struct SceneItem
{
    /// <summary>The committed sample from the start of this callback.</summary>
    public ParticleState? Particles
    {
        get
        {
            if ((snapshot.Item.Parts.Flags&(uint)SceneParts.Particles)==0) return null;
            Native.Particles.Require();
            Native.ParticlePacket data=default;
            Native.Check(Native.Particles.cosmic_gameplay_particles(generation,Id,snapshot.Slot,Native.ParticleOp.Read,
                ref data,(uint)sizeof(Native.ParticlePacket)));
            return data.State;
        }
    }

    private void StageParticles(Native.ParticleOp op,Native.ParticlePacket data=default)
    {
        if (Id==0) throw new InvalidOperationException("Empty scene item");
        Native.Particles.Require();
        Native.Check(Native.Particles.cosmic_gameplay_particles(generation,Id,snapshot.Slot,op,ref data,
            (uint)sizeof(Native.ParticlePacket)));
        if (snapshot.Member!=uint.MaxValue) scope.ResetPooledScene=true;
    }

    /// <summary>Add an emitter or change its settings. Keep the existing playback position unless restarted.</summary>
    public void SetParticles(ParticleEmitter emitter,bool restart=false)
        =>StageParticles(restart ? Native.ParticleOp.Set : Native.ParticleOp.Update,new(new(emitter)));

    /// <summary>Set or restore a complete playback state. Age zero is the current simulation tick.</summary>
    public void SetParticleState(ParticleState state)=>StageParticles(Native.ParticleOp.Set,new(state));
    public void PlayParticles()=>StageParticles(Native.ParticleOp.Play);
    public void PauseParticles()=>StageParticles(Native.ParticleOp.Pause);
    public void StopParticles()=>StageParticles(Native.ParticleOp.Stop);
    public void RestartParticles()=>StageParticles(Native.ParticleOp.Restart);
    public void ClearParticles()=>StageParticles(Native.ParticleOp.Clear);
}
