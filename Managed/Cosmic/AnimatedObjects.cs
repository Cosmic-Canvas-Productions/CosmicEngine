namespace Cosmic;

/// <summary>An immutable sample of one attachment at the current simulation tick.</summary>
public readonly record struct AnimatedObject(ulong ObjectId,ulong ScriptId,AnimationSample Animation);

// Same layout as content::CharacterFrame. No lifetime crosses the call.
[System.Runtime.InteropServices.StructLayout(System.Runtime.InteropServices.LayoutKind.Sequential)]
internal readonly struct CharacterFrame(AnimatedObject entry)
{
    internal readonly ulong Object=entry.ObjectId, Script=entry.ScriptId;
    internal readonly ulong FirstTick=entry.Animation.From.Tick, SecondTick=entry.Animation.To.Tick;
    internal readonly uint FirstClip=unchecked((uint)entry.Animation.From.Clip), SecondClip=unchecked((uint)entry.Animation.To.Clip);
    internal readonly uint Loops=(entry.Animation.From.Loop ? 1u : 0u)|(entry.Animation.To.Loop ? 2u : 0u);
    internal readonly float Mix=entry.Animation.Weight;
}

internal sealed unsafe partial class Dispatcher
{
    private readonly record struct Actor(ulong ObjectId,ulong ScriptId,AnimatedBehaviour Component)
    {
        internal AnimatedObject Sample(ulong tick) => new(ObjectId,ScriptId,Component.Track.At(tick));
    }

    private readonly bool hasAnimationTypes;
    private Actor[] actors=[];
    internal int AnimationCount => actors.Length;

    private static void CheckAnimationType(Type type,int capacity)
    {
        if (capacity!=0)
            throw new ArgumentException($"An animation controller needs a persistent owner ({type.FullName})");
        // A reimplementation would silently bypass the saved clock and the
        // engine's validation. Override the protected state hooks instead.
        foreach (var target in type.GetInterfaceMap(typeof(ISaveState)).TargetMethods)
            if (target.DeclaringType!=typeof(AnimatedBehaviour))
                throw new ArgumentException($"Override the animation state hooks on {type.FullName}");
    }

    private void BindAnimations(Native.Call* call,ref uint binding)
    {
        int count=0;
        foreach (var behaviour in instances)
            if (behaviour is AnimatedBehaviour) ++count;
        if (count==0) return;
        actors=new Actor[count];
        int used=0;
        for (int i=0;i<instances.Length;++i)
        {
            if (instances[i] is not AnimatedBehaviour component) continue;
            binding=(uint)i;
            ref readonly var link=ref call->Bindings[i];
            ulong id=call->Rows[link.Row].Id;
            if (used!=0 && actors[used-1].ObjectId>=id)
                throw new InvalidOperationException($"Object {id} needs a single animation controller");
            actors[used++]=new(id,link.Script,component);
        }
        scope.AnimationBindings=instances;
        binding=uint.MaxValue;
    }

    internal int ReadFrames(ulong tick,Span<CharacterFrame> destination)
    {
        if (destination.Length<actors.Length) throw new ArgumentException("Animation buffer is too small",nameof(destination));
        for (int i=0;i<actors.Length;++i) destination[i]=new(actors[i].Sample(tick));
        return actors.Length;
    }

    // Hash only integer simulation state. Renderer cadence, float samples
    // and worker scheduling cannot change the gameplay replay identity.
    internal ulong AnimationDigest(ulong hash,ulong tick)
    {
        static ulong Mix(ulong value,ulong word) => unchecked((value^word)*1099511628211ul);
        if (actors.Length==0) return hash;
        hash=Mix(Mix(hash,0x414e494d0001ul),(uint)actors.Length);
        foreach (ref readonly var actor in actors.AsSpan())
        {
            var entry=actor.Sample(tick);
            var state=entry.Animation;
            hash=Mix(Mix(hash,entry.ObjectId),entry.ScriptId);
            hash=Mix(Mix(hash,(uint)(state.From.Clip+1)),state.From.Tick);
            hash=Mix(Mix(hash,(uint)(state.To.Clip+1)),state.To.Tick);
            hash=Mix(Mix(hash,state.ElapsedTicks),state.FadeTicks);
            hash=Mix(hash,(state.From.Loop ? 1u : 0u)|(state.To.Loop ? 2u : 0u)|(state.Paused ? 4u : 0u));
        }
        return hash;
    }

    internal int ReadAnimations(ulong tick,Span<AnimatedObject> destination)
    {
        if (destination.Length<actors.Length) throw new ArgumentException("Animation buffer is too small",nameof(destination));
        for (int i=0;i<actors.Length;++i) destination[i]=actors[i].Sample(tick);
        return actors.Length;
    }

    internal bool TryReadAnimation(ulong tick,ulong objectId,out AnimatedObject item)
    {
        int start=0,end=actors.Length;
        while (start<end)
        {
            int middle=start+((end-start)>>1);
            ref readonly var slot=ref actors[middle];
            if (slot.ObjectId==objectId)
            {
                item=slot.Sample(tick);
                return true;
            }
            if (slot.ObjectId<objectId) start=middle+1;
            else end=middle;
        }
        item=default;
        return false;
    }
}

public sealed unsafe partial class Project
{
    /// <summary>Number of active controllers. Zero outside play.</summary>
    public int AnimationCount { get { lock (gate) return dispatcher.AnimationCount; } }

    private ulong AnimationTick(Revision expected)
    {
        var state=State;
        if (!state.Playing || state.Revision!=expected)
            throw new InvalidOperationException("Animation inspection requires the current play revision");
        return state.GameTick;
    }

    /// <summary>Read all actors in ascending object order, without allocating or calling gameplay code.</summary>
    public int ReadAnimations(Revision expected,Span<AnimatedObject> destination)
    {
        lock (ScriptGate) return dispatcher.ReadAnimations(AnimationTick(expected),destination);
    }

    // The Studio display thread copies script cursors and native transforms
    // under one gate. Never retain the dispatcher or call gameplay code here.
    internal T WithAnimationHandle<T>(Func<RuntimeHandle,Dispatcher,ulong,T> publish)
    {
        lock (gate) return publish(owner,dispatcher,dispatcher.AnimationCount==0 ? 0 : State.GameTick);
    }

    internal int ReadFrames(Revision expected,Span<CharacterFrame> destination)
    {
        lock (ScriptGate) return dispatcher.ReadFrames(AnimationTick(expected),destination);
    }

    public bool TryReadAnimation(Revision expected,ulong objectId,out AnimatedObject sample)
    {
        lock (ScriptGate) return dispatcher.TryReadAnimation(AnimationTick(expected),objectId,out sample);
    }
}
