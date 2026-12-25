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

    internal void Write(StateWriter writer,ClipDirectory? clips)
    {
        writer.Write(clips==null || IsRest ? slot : clips.Occurrence(Clip));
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
    /// <summary>A retargeted transition starts from a captured pose. From has no clip in this case.</summary>
    public bool FrozenFrom { get; internal init; }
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
        return new AnimationSample(From.Advance(delta),next,ElapsedTicks+(uint)delta,FadeTicks,false) { FrozenFrom=FrozenFrom };
    }
}

// One anchor per character. Idle simulation steps need no animation
// bookkeeping. Reads, including renderer and tooling reads, never move it.
internal readonly record struct AnimationTrack(ulong Origin,AnimationSample AtOrigin)
{
    internal AnimationSample At(ulong tick) => AtOrigin.Advance(checked(tick-Origin));

    // The clock stays anchored during gameplay. Persist a finished fade
    // from its exact end tick so an old clip or frozen pose can no longer
    // block a checkpoint after the source model changes. Keep live fades
    // and paused clocks untouched.
    internal AnimationTrack ForSave(ulong? tick)
    {
        if (!AtOrigin.Fading || AtOrigin.Paused || tick is not ulong now || now<Origin) return this;
        uint remaining=AtOrigin.FadeTicks-AtOrigin.ElapsedTicks;
        return now-Origin<remaining ? this : new(Origin+remaining,AtOrigin.Advance(remaining));
    }

    internal void Write(StateWriter writer,ClipDirectory? clips,in AnimationLayers layers)
    {
        bool layered=AtOrigin.FrozenFrom || layers.Count!=0;
        // Version 4 scopes both clocks and layers to their authored models.
        // Keep the layout of older single-model saves without morphs and of unbound saves.
        byte format=clips==null ? (byte)1 : clips.Scoped ? (byte)4 : layered ? (byte)3 : (byte)2;
        writer.Write(format);
        writer.Write(Origin);
        AtOrigin.From.Write(writer,clips);
        AtOrigin.To.Write(writer,clips);
        writer.Write(AtOrigin.ElapsedTicks);
        writer.Write(AtOrigin.FadeTicks);
        writer.Write(AtOrigin.Paused);
        clips?.Write(AtOrigin.From.Clip,writer);
        clips?.Write(AtOrigin.To.Clip,writer);
        if (format>=3)
        {
            writer.Write(AtOrigin.FrozenFrom);
            if (format==4) layers.WriteSources(writer,clips!,AtOrigin.FrozenFrom);
            else layers.Write(writer,clips!,AtOrigin.FrozenFrom);
        }
    }

    internal static AnimationTrack Read(ref StateReader reader,ulong tick,ClipDirectory? clips,bool trustLegacyOrder,
                                        out AnimationLayers layers)
    {
        byte format=reader.ReadByte();
        if (format!=1 && !(format is 2 or 3 or 4 && clips!=null)) throw new InvalidDataException("Unknown animation save format for this rig");
        ulong origin=reader.ReadUInt64();
        var from=AnimationTime.Read(ref reader);
        var to=AnimationTime.Read(ref reader);
        uint elapsed=reader.ReadUInt32(), duration=reader.ReadUInt32();
        bool paused=reader.ReadBoolean();
        if (format>=2)
        {
            from=clips!.Resolve(from,ref reader,format);
            to=clips.Resolve(to,ref reader,format);
        }
        else if (clips!=null && !trustLegacyOrder && (!from.IsRest || !to.IsRest))
            throw new InvalidDataException("This legacy animation uses clip indices. Confirm the original clip order before restoring.");
        bool frozen=format>=3 && reader.ReadBoolean();
        if (origin>tick || (frozen && (!from.IsRest || duration==0)) ||
            (duration==0 ? elapsed!=0 || !from.IsRest || (to.IsRest && paused)
                         : elapsed>=duration || (!frozen && from.IsRest && to.IsRest)))
            throw new InvalidDataException("Invalid saved animation timeline");
        var sample=new AnimationSample(from,to,elapsed,duration,paused) { FrozenFrom=frozen };
        layers=format switch
        {
            4=>AnimationLayers.ReadSources(ref reader,clips!,sample),
            3=>AnimationLayers.Read(ref reader,clips!,sample),
            _=>default
        };
        return new(origin,sample);
    }
}

/// <summary>Owned by this component. Valid only for the current callback.</summary>
public readonly ref partial struct AnimationControl
{
    private readonly AnimatedBehaviour controller;
    private ref AnimationTrack track=>ref controller.Track;
    private readonly ulong now;
    public CharacterInfo? Character { get; }
    internal AnimationControl(AnimatedBehaviour controller,ulong now,CharacterInfo? character)
    {
        this.controller=controller;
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
/// Optional for AnimatedBehaviour. Receives the final playback target
/// after startup, pool activation and any SetMesh or ClearMesh change.
/// A cleared mesh reports zero. The callback runs before publication.
/// </summary>
public interface IAnimationTargetListener
{
    void OnAnimationTargetChanged(AnimationControl animation,ulong target);
}

/// <summary>
/// One animation controller per object. Cosmic persists its clock and fade
/// in the same record as the component's optional additional state.
/// </summary>
public abstract class AnimatedBehaviour : Behaviour,ISaveState
{
    internal AnimationTrack Track;
    internal AnimationLayers Layers;
    internal ClipDirectory? BoundClips;
    internal bool TrustLegacyOrder;
    protected virtual uint StateVersion => 1;
    protected virtual void WriteState(StateWriter writer) { }
    protected virtual void ReadState(ref StateReader reader,uint version,ulong savedTick) { }

    uint ISaveState.StateVersion => StateVersion;
    void ISaveState.WriteState(StateWriter writer)
    {
        Track.ForSave(writer.GameTick).Write(writer,BoundClips,in Layers);
        WriteState(writer);
    }
    void ISaveState.ReadState(ref StateReader reader,uint version,ulong savedTick)
    {
        var restored=AnimationTrack.Read(ref reader,savedTick,BoundClips,TrustLegacyOrder,out var layers);
        ReadState(ref reader,version,savedTick);
        Track=restored;
        Layers=layers;
    }
}
