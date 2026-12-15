namespace Cosmic;

/// <summary>Fixed ticks since a clip started. Clip -1 identifies the original rest pose.</summary>
public readonly record struct AnimationTime
{
    internal const int Limit=4096;
    private readonly ushort slot;
    public int Clip => slot-1;
    public bool IsRest => slot==0;
    public bool Loop { get; }
    public ulong Tick { get; private init; }

    internal AnimationTime(int clip,bool loop,ulong tick)
    {
        if ((uint)clip>=Limit) throw new ArgumentOutOfRangeException(nameof(clip));
        slot=(ushort)(clip+1);
        Tick=tick;
        Loop=loop;
    }

    internal AnimationTime Advance(ulong delta)
    {
        if (IsRest || delta==0) return this;
        // An explicit seek may be ahead of the game clock. Never let a
        // subsequent fixed step silently wrap a clip back to its start.
        return this with { Tick=Tick+Math.Min(delta,ulong.MaxValue-Tick) };
    }

    internal void Write(StateWriter writer)
    {
        writer.Write(slot);
        writer.Write(Loop);
        writer.Write(Tick);
    }

    internal static AnimationTime Read(ref StateReader reader)
    {
        ushort slot=reader.ReadUInt16();
        bool loop=reader.ReadBoolean();
        ulong tick=reader.ReadUInt64();
        if (slot>Limit || (slot==0 && (loop || tick!=0))) throw new InvalidDataException("Invalid saved clip cursor");
        return slot==0 ? default : new(slot-1,loop,tick);
    }
}

/// <summary>From is the outgoing clip during a fade. To is the requested clip.</summary>
public readonly record struct AnimationSample(AnimationTime From, AnimationTime To, uint ElapsedTicks,
                                              uint FadeTicks, bool Paused)
{
    public bool Fading => FadeTicks!=0;
    public bool Stopped => !Fading && To.IsRest;
    /// <summary>Weight of To at the committed simulation tick.</summary>
    public float Weight
    {
        get
        {
            if (!Fading) return 1;
            double f=ElapsedTicks/(double)FadeTicks;
            return (float)(f*f*(3-2*f));
        }
    }

    internal AnimationSample Advance(ulong delta)
    {
        if (Paused || Stopped || delta==0) return this;
        var next=To.Advance(delta);
        if (!Fading || delta>=FadeTicks-ElapsedTicks)
            return new(default,next,0,0,false);
        return new(From.Advance(delta),next,ElapsedTicks+(uint)delta,FadeTicks,false);
    }
}

// One anchor per character. Idle simulation steps need no animation
// bookkeeping. Reads, including renderer and tooling reads, never move it.
internal readonly record struct AnimationTrack(ulong Origin,AnimationSample AtOrigin)
{
    internal AnimationSample At(ulong tick) => AtOrigin.Advance(checked(tick-Origin));

    internal void Write(StateWriter writer)
    {
        writer.Write((byte)1);
        writer.Write(Origin);
        AtOrigin.From.Write(writer);
        AtOrigin.To.Write(writer);
        writer.Write(AtOrigin.ElapsedTicks);
        writer.Write(AtOrigin.FadeTicks);
        writer.Write(AtOrigin.Paused);
    }

    internal static AnimationTrack Read(ref StateReader reader,ulong tick)
    {
        if (reader.ReadByte()!=1) throw new InvalidDataException("Unknown animation save format");
        ulong origin=reader.ReadUInt64();
        var from=AnimationTime.Read(ref reader);
        var to=AnimationTime.Read(ref reader);
        uint elapsed=reader.ReadUInt32(), duration=reader.ReadUInt32();
        bool paused=reader.ReadBoolean();
        if (origin>tick || (duration==0 ? elapsed!=0 || !from.IsRest || (to.IsRest && paused)
                                         : elapsed>=duration || (from.IsRest && to.IsRest)))
            throw new InvalidDataException("Invalid saved animation timeline");
        return new(origin,new(from,to,elapsed,duration,paused));
    }
}

/// <summary>Owned by this component. Valid only for the current callback.</summary>
public readonly ref struct AnimationControl
{
    private readonly ref AnimationTrack track;
    private readonly ulong now;
    public CharacterInfo? Character { get; }
    internal AnimationControl(ref AnimationTrack track,ulong now,CharacterInfo? character)
    {
        this.track=ref track;
        this.now=now;
        Character=character;
    }

    public AnimationSample Current => track.At(now);

    private AnimationTime Cursor(int clip,bool loop,ulong start)
    {
        if (Character!=null && (uint)clip>=(uint)Character.Clips.Count)
            throw new ArgumentOutOfRangeException(nameof(clip),"The character has no such clip");
        return new(clip,loop,start);
    }

    /// <summary>Start immediately. Discards an active fade and resumes playback.</summary>
    public void Play(int clip,bool loop=true,ulong startTick=0) =>
        track=new(now,new(default,Cursor(clip,loop,startTick),0,0,false));

    /// <summary>Returns false during an unfinished fade. Pause is preserved.</summary>
    public bool TryCrossFade(int clip,uint ticks,bool loop=true,ulong startTick=0) =>
        Fade(Cursor(clip,loop,startTick),ticks);

    /// <summary>Blend back to the original rest pose.</summary>
    public bool TryFadeOut(uint ticks) => Fade(default,ticks);

    private bool Fade(AnimationTime target,uint ticks)
    {
        if (ticks==0) throw new ArgumentOutOfRangeException(nameof(ticks));
        var state=Current;
        if (state.Fading) return false;
        if (state.Stopped && target.IsRest) return true;
        track=new(now,new(state.To,target,0,ticks,state.Paused));
        return true;
    }

    public void Stop() => track=default;
    public void Pause()
    {
        var state=Current;
        if (!state.Stopped && !state.Paused) track=new(now,state with { Paused=true });
    }
    public void Resume()
    {
        var state=Current;
        if (state.Paused) track=new(now,state with { Paused=false });
    }

    /// <summary>Seek the requested clip while keeping the outgoing clip and fade progress.</summary>
    public void Seek(ulong tick)
    {
        var state=Current;
        if (state.To.IsRest) throw new InvalidOperationException("The rest pose has no timeline");
        track=new(now,state with { To=new(state.To.Clip,state.To.Loop,tick) });
    }
}

/// <summary>
/// One animation controller per object. Cosmic persists its clock and fade
/// in the same record as the component's optional additional state.
/// </summary>
public abstract class AnimatedBehaviour : Behaviour,ISaveState
{
    internal AnimationTrack Track;
    protected virtual uint StateVersion => 1;
    protected virtual void WriteState(StateWriter writer) { }
    protected virtual void ReadState(ref StateReader reader,uint version,ulong savedTick) { }

    uint ISaveState.StateVersion => StateVersion;
    void ISaveState.WriteState(StateWriter writer)
    {
        Track.Write(writer);
        WriteState(writer);
    }
    void ISaveState.ReadState(ref StateReader reader,uint version,ulong savedTick)
    {
        var restored=AnimationTrack.Read(ref reader,savedTick);
        ReadState(ref reader,version,savedTick);
        Track=restored;
    }
}
