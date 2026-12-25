namespace Cosmic;

public enum SoundBus : uint { Effects, Music, Interface }

/// <summary>
/// Commands are ordered by script execution and applied together at the
/// next committed sample boundary. Each script attachment has its own
/// default channel. Local channels end on despawn and level exit on every
/// bus. Anonymous one-shots play to completion subject to voice stealing.
/// Fades use 48 kHz frames. The output device is optional.
/// </summary>
public readonly ref partial struct SoundControl
{
    private readonly SoundSession? session;
    private readonly ulong owner,script,channel;

    internal SoundControl(SoundSession? session,ulong owner,ulong script,ulong channel=0) =>
        (this.session,this.owner,this.script,this.channel)=(session,owner,script,channel);

    /// <summary>Address another channel of this attachment. Channel zero is the default.</summary>
    public SoundControl Channel(ulong id)
    {
        if (owner==0) throw new InvalidOperationException("For game-owned channels use Persistent");
        return new(session,owner,script,id);
    }

    /// <summary>
    /// Address a game-owned channel on any bus. The nonzero key is deliberately
    /// shared by all scripts in the game and survives level changes.
    /// </summary>
    public SoundControl Persistent(ulong key)
    {
        if (key==0) throw new ArgumentOutOfRangeException(nameof(key));
        return new(session,0,0,key);
    }

    /// <summary>Read the last committed cursor. Queued controls take effect at the next boundary.</summary>
    public bool TryPosition(out SoundPosition position) => Target.TryPosition(owner,script,channel,out position);

    public bool Available => session!=null;
    public SoundCatalog? Catalog => session?.Catalog;
    private SoundSession Target => session ?? throw new InvalidOperationException("This project has no audio bank");

    public void OneShot(ulong sound,float gain=1,float pan=0,SoundBus bus=SoundBus.Effects,
                        byte priority=128,uint fadeFrames=0,uint firstFrame=0) =>
        Start(sound,false,false,gain,pan,bus,priority,fadeFrames,firstFrame);

    public void Play(ulong sound,bool loop=false,float gain=1,float pan=0,SoundBus bus=SoundBus.Effects,
                     byte priority=128,uint fadeFrames=0,uint firstFrame=0) =>
        Start(sound,true,loop,gain,pan,bus,priority,fadeFrames,firstFrame);

    private void Start(ulong sound,bool owned,bool loop,float gain,float pan,SoundBus bus,
                       byte priority,uint fadeFrames,uint firstFrame)
    {
        if (bus>SoundBus.Interface) throw new ArgumentOutOfRangeException(nameof(bus));
        var target=Target;
        if (!target.Catalog.TryFind(sound,out var clip)) throw new ArgumentOutOfRangeException(nameof(sound));
        if (firstFrame>=clip.Frames) throw new ArgumentOutOfRangeException(nameof(firstFrame));
        target.Enqueue(new SoundCommand { Id=sound, Op=1,
            Voice=owned ? owner : 0, Script=owned ? script : 0, Channel=owned ? channel : 0, Gain=gain, Pan=pan, Fade=fadeFrames,
            First=firstFrame, Flags=(uint)bus|(loop ? 4u : 0u)|((uint)priority<<8) });
    }

    public void Adjust(float gain,float pan=0,uint fadeFrames=0) =>
        Target.Enqueue(new SoundCommand { Voice=owner, Script=script, Channel=channel, Op=2, Gain=gain, Pan=pan, Fade=fadeFrames });
    public void Pause() => Target.Enqueue(new SoundCommand { Voice=owner, Script=script, Channel=channel, Op=3 });
    public void Resume() => Target.Enqueue(new SoundCommand { Voice=owner, Script=script, Channel=channel, Op=4 });
    public void Stop(uint fadeFrames=240) =>
        Target.Enqueue(new SoundCommand { Voice=owner, Script=script, Channel=channel, Op=5, Fade=fadeFrames });

    public void Volume(SoundBus bus,float gain,uint fadeFrames=240)
    {
        if (bus>SoundBus.Interface) throw new ArgumentOutOfRangeException(nameof(bus));
        Target.Enqueue(new SoundCommand { Op=6, Flags=(uint)bus, Gain=gain, Fade=fadeFrames });
    }
    public void Master(float gain,uint fadeFrames=240) =>
        Target.Enqueue(new SoundCommand { Op=7, Gain=gain, Fade=fadeFrames });
}

/// <summary>Mix totals include previous game levels and checkpoint history.</summary>
public readonly record struct SoundReport(ulong Ticks, ulong Hash, ulong Ignored, ulong Clipped,
                                           float Peak, SoundMeter Last)
{
    /// <summary>A committed stereo block is available for ReadSoundSamples.</summary>
    public bool HasSamples { get; internal init; }
}
