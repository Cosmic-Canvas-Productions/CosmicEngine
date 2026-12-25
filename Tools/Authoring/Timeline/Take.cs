using System.Buffers.Binary;
using System.Numerics;
using System.Text.Json;
using System.Text.Json.Serialization;
using Cosmic.Studio.Motion;

namespace Cosmic.Studio;

internal sealed record BodyTrack(BodyMotion Motion,int ThroughTick=0)
{
    internal void Match(BodyDefinition? body,RootKey[] roots)
    {
        if (body is not {} actual || actual.Motion!=Motion)
            throw new InvalidOperationException($"This take needs a {Motion} body on the target.");
        if (actual.Flags.HasFlag(BodyFlags.StartSuspended))
            throw new InvalidOperationException("Start the timeline's body in the world.");
        if (actual.Flags.HasFlag(BodyFlags.LockRotation) && roots.Any(key=>key.Rotation!=Vector3.Zero))
            throw new InvalidOperationException("Remove the rotation keys or unlock rotation on the body.");
    }
}

internal sealed record BoneTracks(string Skeleton,BoneChannel[] Channels);

internal sealed partial record Take(int Version,Guid Id,string Name,int Duration,bool Loop,RootKey[] Roots,
    ClipKey[] States,CueKey[] Events)
{
    [JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingDefault)]
    [JsonNumberHandling(JsonNumberHandling.WriteAsString | JsonNumberHandling.AllowReadingFromString)]
    public ulong SourceMesh { get; init; }

    // The last verified, compatible controller from the original hash-versioned format.
    [JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingDefault)]
    public uint LegacyStateVersion { get; init; }

    [JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)]
    public BoneTracks? Pose { get; init; }

    [JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)]
    public BodyTrack? Physics { get; init; }

    internal static readonly JsonSerializerOptions Format=new()
    {
        WriteIndented=true,IncludeFields=true,UnmappedMemberHandling=JsonUnmappedMemberHandling.Disallow,
        AllowDuplicateProperties=false,RespectRequiredConstructorParameters=true,RespectNullableAnnotations=true,MaxDepth=12,
        Converters={new JsonStringEnumConverter<Ease>(),new JsonStringEnumConverter<BodyMotion>()}
    };

    internal bool Skinned=>States.Length!=0;
    internal string Type=>"Timeline_"+Id.ToString("N");
    internal ulong Script=>BinaryPrimitives.ReadUInt64LittleEndian(Id.ToByteArray()) | 1ul<<63;

    internal static Take New(string name,CharacterInfo? rig,ulong mesh=0)
        =>new Take(1,Guid.NewGuid(),name,480,false,[],[],[]).StartOn(rig,mesh);

    // Every target of an imported model plays the same set of clips. Use a
    // stable source key even if a different part or track was selected.
    // In a multi-model library leave a blank take at rest until it has a target.
    internal Take StartOn(CharacterInfo? rig,ulong mesh)
    {
        if (rig==null)
        {
            if (mesh!=0) throw new InvalidOperationException("Choose an animated mesh or transform controller.");
            return this with {SourceMesh=0,States=[]};
        }
        var source=mesh==0 ? (rig.Sources.Count==1 ? rig.Sources[0] : null) :
            rig.SourceFor(mesh) ?? throw new InvalidOperationException("Choose an animated mesh or transform controller.");
        int clip=source is {Clips:>0} ? source.FirstClip : -1;
        return this with {SourceMesh=source?.ReferenceAsset ?? 0,
            States=[new(0,clip,0,0,clip>=0)]};
    }

    internal CharacterSource? Source(CharacterInfo? rig)
    {
        if (!Skinned) return null;
        if (rig==null) throw new InvalidDataException("This take needs an animated model.");
        if (SourceMesh!=0) return rig.SourceFor(SourceMesh) ??
            throw new InvalidDataException("This take's animated model is missing from the project.");

        // Legacy assets have global indices only. These remain stable when
        // another model is appended. Neither names nor digests are unique.
        foreach (var key in States)
            if (key.Clip>=0) return rig.Sources.FirstOrDefault(row=>row.ContainsClip(key.Clip));
        if (Pose?.Channels is [{Node:var node},..])
            return rig.Sources.FirstOrDefault(row=>row.ContainsNode(node));
        return rig.Sources.Count==1 ? rig.Sources[0] : null;
    }

    internal CharacterSource? Match(CharacterInfo? rig,ulong mesh)
    {
        if (!Skinned) return null;
        var target=rig?.SourceFor(mesh) ?? throw new InvalidOperationException("Choose an animated mesh or transform controller for this take.");
        if (Source(rig) is {} source && source!=target)
            throw new InvalidOperationException("This take belongs to a different animated model. Choose a matching actor or create a new take.");
        return target;
    }

    // The JSON API may supply an older template with no model key. Infer a
    // new take's model once. Do not silently redirect a published component
    // or change the schedule of a legacy controller on a cosmetic edit.
    internal Take BindForPublish(CharacterInfo? rig,Take? previous,ulong mesh)
    {
        if (!Skinned) return this with {Bindings=null};
        var source=mesh==0 ? Source(rig) : Match(rig,mesh);
        if (previous?.Source(rig) is {} prior && source!=prior)
            throw new InvalidOperationException("Create a new take to animate a different model.");
        if (previous is {Skinned:true,SourceMesh:0} && SourceMesh==0) return this with {Bindings=null};
        if (source==null) throw new InvalidOperationException("Choose an animated model before saving this take.");
        var current=this with {SourceMesh=source.ReferenceAsset};
        if (previous is {Skinned:true,Bindings:null} && previous.SourceMesh==current.SourceMesh &&
            previous.States.SequenceEqual(States)) return current with {Bindings=null};
        return current.WithBindings(rig);
    }

    internal void Validate(CharacterInfo? rig)
    {
        if (LegacyStateVersion!=0 && (LegacyStateVersion&1)==0)
            throw new InvalidDataException("Invalid legacy timeline version.");
        if (Version!=1 || Id==Guid.Empty || string.IsNullOrWhiteSpace(Name) || Name.Length>64 ||
            Name.Any(char.IsControl) || Duration is <1 or >432000) throw new InvalidDataException(
                "Use a 1–64 character name and 1–432,000 fixed ticks.");
        void Sequence<T>(T[] keys,string track,int end,bool simultaneous=false) where T:struct,IKey
        {
            if (keys==null || keys.Length>1024) throw new InvalidDataException(track+" needs up to 1,024 keys.");
            for (int i=0;i<keys.Length;i++)
                if (keys[i].Tick<0 || keys[i].Tick>end || i>0 &&
                    (keys[i-1].Tick>keys[i].Tick || !simultaneous && keys[i-1].Tick==keys[i].Tick))
                    throw new InvalidDataException(track+" needs "+(simultaneous ? "" : "distinct ")+"ordered keys from 0 to "+end+".");
        }
        Sequence(Roots,"Root",Duration);
        if (Physics is {} drive)
        {
            if (LegacyStateVersion!=0)
                throw new InvalidDataException("A legacy transform controller has no rigid body checkpoint to resume.");
            if (Roots.Length==0 || Roots.Any(key=>key.Scale!=Vector3.One))
                throw new InvalidDataException("A body track needs root keys with unit scale. Scale the visual child separately.");
            if (drive.Motion==BodyMotion.Dynamic)
            {
                if (Loop || drive.ThroughTick<1 || drive.ThroughTick>Duration || Roots[^1].Tick>drive.ThroughTick)
                    throw new InvalidDataException("Drive a dynamic body through an inclusive tick from 1 to the duration. Keep all root keys in that interval or at tick 0 and turn off Repeat.");
            }
            else if (drive.Motion!=BodyMotion.Kinematic || drive.ThroughTick!=0)
                throw new InvalidDataException("Choose kinematic motion or a dynamic handoff.");
        }
        int last=Loop ? Duration-1 : Duration;
        Sequence(States,"Clips",last);
        Sequence(Events,"Events",last,simultaneous:true);
        if (!Skinned && SourceMesh!=0) throw new InvalidDataException("A root-only take has no animated source.");
        var source=Source(rig);
        if (Pose is {} pose)
        {
            if (source==null || rig?.Identities is not {} directory ||
                pose.Skeleton!=source.SkeletonDigest && pose.Skeleton!=Convert.ToHexString(directory.Skeleton))
                throw new InvalidDataException("This take has joint keys for a different skeleton. Rebind the joints before publishing.");
            if (pose.Channels is not {Length:>0} || pose.Channels.Length>directory.Bones.Count)
                throw new InvalidDataException("Each joint track needs a distinct node.");
            int previous=-1;
            foreach (var channel in pose.Channels)
            {
                if (channel==null || channel.Node<=previous || channel.Node>=directory.Bones.Count ||
                    !source.ContainsNode(channel.Node) || directory.Bones[channel.Node].MatrixOnly)
                    throw new InvalidDataException("Choose distinct editable bones in node order.");
                previous=channel.Node;
                Sequence(channel.Keys,"Joint",Duration);
                if (channel.Keys.Length==0 || channel.Keys[0].Tick!=0)
                    throw new InvalidDataException("Keep the first joint key at tick zero.");
                var start=channel.Keys[0].Local.Scale;
                foreach (var key in channel.Keys)
                {
                    if (!Enum.IsDefined(key.Ease) || !key.Local.Valid() ||
                        !Within(key.Local.Translation,-100000,100000) || !Within(Vector3.Abs(key.Local.Scale),1e-6f,100000))
                        throw new InvalidDataException("Joint keys need a finite pose, a unit rotation and nonzero scale.");
                    if (!Within(start*key.Local.Scale,1e-13f,float.MaxValue))
                        throw new InvalidDataException("A joint curve cannot pass through a zero scale.");
                }
            }
        }
        static bool Within(Vector3 value,float low,float high)
            =>value.X>=low && value.X<=high && value.Y>=low && value.Y<=high && value.Z>=low && value.Z<=high;
        if (Roots.Length>0 && Roots[0].Tick!=0 || States.Length>0 && States[0].Tick!=0)
            throw new InvalidDataException("Keep the first root and clip keys at tick zero.");
        foreach (var key in Roots)
            if (!Enum.IsDefined(key.Ease) || !Within(key.Position,-100000,100000) ||
                !Within(key.Rotation,-36000,36000) || !Within(key.Scale,.001f,1000))
                throw new InvalidDataException("Check root values. Scale factors must be between 0.001 and 1,000.");
        for (int i=0;i<States.Length;i++)
        {
            var key=States[i];
            if (rig==null || key.Clip < -1 || key.Clip>=rig.Clips.Count ||
                key.Clip>=0 && source?.ContainsClip(key.Clip)!=true || key.Start is <0 or >432000 ||
                key.Clip<0 && (key.Loop || key.Start!=0 || key.Fade>0 && (i==0 || States[i-1].Clip<0)))
                throw new InvalidDataException("Choose a clip from this animated model or a rest pose without a source offset or loop.");
            int end=i+1<States.Length ? States[i+1].Tick : Duration;
            if (key.Fade<0 || i==0 && key.Fade!=0 || key.Fade>end-key.Tick)
                throw new InvalidDataException("Start with a cut. Each fade must finish before the next transition.");
        }
        foreach (var cue in Events)
            if (string.IsNullOrWhiteSpace(cue.Name) || cue.Name.Length>64 || cue.Name.Any(char.IsControl))
                throw new InvalidDataException("Use a 1–64 character event name.");
    }

    internal int Time(ulong elapsed)=>Loop ? (int)(elapsed%(ulong)Duration) : (int)Math.Min(elapsed,(ulong)Duration);

    internal AnimationSample Cursor(int tick)
    {
        int index=MotionCurve.At(States,tick);
        if (index<0) return default;
        var key=States[index];
        AnimationTime At(ClipKey item)=>item.Clip<0 ? default : new(item.Clip,item.Loop,(ulong)(item.Start+tick-item.Tick));
        int elapsed=tick-key.Tick;
        bool pause=!Loop && tick==Duration && key.Clip>=0;
        return elapsed>=key.Fade ? new(default,At(key),0,0,pause) :
            new(At(States[index-1]),At(key),(uint)elapsed,(uint)key.Fade,false);
    }

    internal Matrix4x4 Root(int tick,Matrix4x4 rest)=>MotionCurve.Root(Roots,tick,rest);

    internal AnimationLayers Layers(CharacterInfo? character,int tick)
    {
        AnimationLayers layers=default;
        if (Pose==null) return layers;
        var rig=character?.Identities ?? throw new InvalidOperationException("Open the matching character.");
        layers.Reserve(rig,Pose.Channels.Length,false);
        foreach (var channel in Pose.Channels) layers.Edit(rig,channel.Node,channel.Sample(tick));
        return layers;
    }
}
