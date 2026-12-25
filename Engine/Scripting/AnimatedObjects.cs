namespace Cosmic;

/// <summary>An immutable sample of one attachment at the current simulation tick.</summary>
public readonly record struct AnimatedObject(ulong ObjectId,ulong ScriptId,AnimationSample Animation);

// Same layout as content::CharacterFrame. Extra arrays stay pinned by the
// controller until its next update. Studio takes a copy under the gate.
[System.Runtime.InteropServices.StructLayout(System.Runtime.InteropServices.LayoutKind.Sequential)]
internal readonly struct CharacterFrame(AnimatedObject entry,AnimationLayers layers=default,bool includeEdits=true)
{
    internal readonly ulong Object=entry.ObjectId, Script=entry.ScriptId;
    internal readonly ulong FirstTick=entry.Animation.From.Tick, SecondTick=entry.Animation.To.Tick;
    internal readonly uint FirstClip=unchecked((uint)entry.Animation.From.Clip), SecondClip=unchecked((uint)entry.Animation.To.Clip);
    internal readonly uint Flags=(entry.Animation.From.Loop ? 1u : 0u)|(entry.Animation.To.Loop ? 2u : 0u)|
                                  (entry.Animation.FrozenFrom && layers.HasMorphs ? 4u : 0u);
    internal readonly float Mix=entry.Animation.Weight;
    internal readonly nint Frozen=entry.Animation.FrozenFrom ? layers.Frozen : 0;
    internal readonly nint Edits=includeEdits ? layers.Edits : 0;
    internal readonly uint FrozenCount=entry.Animation.FrozenFrom ? (uint)layers.Nodes : 0;
    internal readonly uint EditCount=includeEdits ? (uint)layers.Count : 0;
}

// Registered in binding order, which also gives deterministic object
// order. Games without listeners keep the existing actor and frame layout.
internal sealed class AnimationTargets
{
    internal sealed class Entry(uint binding,ulong objectId,ulong scriptId,AnimatedBehaviour component)
    {
        internal readonly uint Binding=binding;
        internal readonly ulong ObjectId=objectId,ScriptId=scriptId;
        internal readonly AnimatedBehaviour Component=component;
        internal bool InitialTarget=true;
        internal ulong? PendingTarget;
        internal bool Notified;
    }

    internal readonly List<Entry> Ordered=[];
    internal bool Dirty=true;

    // A scene item owns one contiguous range of script bindings.
    internal Entry? Find(uint first,uint count)
    {
        int begin=0,end=Ordered.Count;
        while (begin<end)
        {
            int middle=(begin+end)>>1;
            if (Ordered[middle].Binding<first) begin=middle+1;
            else end=middle;
        }
        return begin<Ordered.Count && Ordered[begin].Binding-first<count ? Ordered[begin] : null;
    }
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
        if (capacity!=0 && !typeof(ITransientWhenPooled).IsAssignableFrom(type) && !typeof(ISpawnState).IsAssignableFrom(type))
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
        scope.ActorRows=new AnimatedBehaviour?[call->RowCount];
        int used=0;
        for (int i=0;i<instances.Length;++i)
        {
            if (instances[i] is not AnimatedBehaviour component) continue;
            binding=(uint)i;
            component.BoundClips=scope.Character?.Identities;
            component.TrustLegacyOrder=((RestoreOnStart?.Options ?? RestoreOptions.Exact)&RestoreOptions.TrustLegacyClipOrder)!=0;
            ref readonly var link=ref call->Bindings[i];
            ulong id=call->Rows[link.Row].Id;
            if (used!=0 && actors[used-1].ObjectId>=id)
                throw new InvalidOperationException($"Object {id} needs a single animation controller");
            actors[used++]=new(id,link.Script,component);
            scope.ActorRows[link.Row]=component;
            if (component is IAnimationTargetListener)
                (scope.Targets??=new()).Ordered.Add(new((uint)i,id,link.Script,component));
        }
        scope.AnimationBindings=instances;
        binding=uint.MaxValue;
    }

    // Queue only the final mesh chosen for an actor. Run in stable owner
    // order after the ordinary, late, physics and startup callbacks. A
    // rejected change fails the same transaction before native publication.
    private void NotifyTargets(Native.Call* call,AnimationTargets targets)
    {
        targets.Dirty=false;
        var phase=call->Phase==0 ? LogPhase.Start : LogPhase.FixedUpdate;
        ulong tick=checked((scope.RestoredTick ?? 0)+(scope.Levels?.Origin ?? 0)+call->Tick);
        bool profile=call->Metrics!=null;
        long before=measure || profile ? GC.GetAllocatedBytesForCurrentThread() : 0;
        long start=profile ? System.Diagnostics.Stopwatch.GetTimestamp() : 0;
        try
        {
            foreach (var actor in targets.Ordered)
            {
                var listener=(IAnimationTargetListener)actor.Component;
                try
                {
                    bool initial=actor.InitialTarget;
                    actor.Notified=false;
                    actor.InitialTarget=false;
                    if (actor.PendingTarget is not ulong target)
                    {
                        if (!initial || !new GameplayScene(scope,generation).TryGet(actor.ObjectId,out var owner))
                            continue;
                        target=owner.AnimationTarget;
                    }
                    actor.PendingTarget=null;
                    var animation=new AnimationControl(actor.Component,tick,scope.Character);
                    if (call->ProfileMode==ProfileMode.Scripts)
                    {
                        var timer=new ScriptTimer();
                        try { listener.OnAnimationTargetChanged(animation,target); }
                        finally { timer.Record(ref *call->Metrics,actor.ObjectId,actor.ScriptId,phase); }
                    }
                    else listener.OnAnimationTargetChanged(animation,target);
                    actor.Notified=true;
                }
                catch (Exception error)
                {
                    call->Journal.Failure(actor.Binding,phase,error);
                    throw;
                }
            }
            scope.Spawns?.FinishTargetCaptures(in call->Journal,phase);
        }
        finally
        {
            if (call->Phase==1 && (measure || profile))
            {
                long bytes=GC.GetAllocatedBytesForCurrentThread()-before;
                if (measure) AllocatedBytes+=bytes;
                if (profile)
                {
                    call->Metrics->managedBytes+=(ulong)bytes;
                    call->Metrics->fixedNs+=ScriptTimer.Elapsed(start);
                }
            }
        }
    }

    internal int ReadFrames(ulong tick,Span<CharacterFrame> destination)
    {
        if (destination.Length<actors.Length) throw new ArgumentException("Animation buffer is too small",nameof(destination));
        for (int i=0;i<actors.Length;++i) destination[i]=new(actors[i].Sample(tick),actors[i].Component.Layers);
        return actors.Length;
    }

    // Include explicit local edits and saved snapshots. Transient sampled
    // matrices, renderer cadence and worker scheduling never enter the hash.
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
            hash=actor.Component.Layers.Digest(hash,state.FrozenFrom,actor.Component.BoundClips);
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
