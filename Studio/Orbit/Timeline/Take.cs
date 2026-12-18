using System.Buffers.Binary;
using System.Numerics;
using System.Text.Json;
using System.Text.Json.Serialization;
using Cosmic.Studio.Motion;

namespace Cosmic.Studio;

internal sealed record Take(int Version,Guid Id,string Name,int Duration,bool Loop,RootKey[] Roots,
    ClipKey[] States,CueKey[] Events)
{
    internal static readonly JsonSerializerOptions Format=new()
    {
        WriteIndented=true,IncludeFields=true,UnmappedMemberHandling=JsonUnmappedMemberHandling.Disallow,
        AllowDuplicateProperties=false,RespectRequiredConstructorParameters=true,RespectNullableAnnotations=true,MaxDepth=12,
        Converters={new JsonStringEnumConverter<Ease>()}
    };

    internal bool Skinned=>States.Length!=0;
    internal string Type=>"Timeline_"+Id.ToString("N");
    internal ulong Script=>BinaryPrimitives.ReadUInt64LittleEndian(Id.ToByteArray()) | 1ul<<63;

    internal static Take New(string name,CharacterInfo? rig)
    {
        int clip=rig is {Clips.Count:>0} ? 0 : -1;
        return new(1,Guid.NewGuid(),name,480,false,[],
            rig==null ? [] : [new(0,clip,0,0,clip>=0)],[]);
    }

    internal void Validate(CharacterInfo? rig)
    {
        if (Version!=1 || Id==Guid.Empty || string.IsNullOrWhiteSpace(Name) || Name.Length>64 ||
            Name.Any(char.IsControl) || Duration is <1 or >432000) throw new InvalidDataException(
                "Use a 1–64 character name and 1–432,000 fixed ticks.");
        void Sequence<T>(T[] keys,string track,int end) where T:struct,IKey
        {
            if (keys==null || keys.Length>1024) throw new InvalidDataException(track+" needs up to 1,024 keys.");
            for (int i=0;i<keys.Length;i++)
                if (keys[i].Tick<0 || keys[i].Tick>end || i>0 && keys[i-1].Tick>=keys[i].Tick)
                    throw new InvalidDataException(track+" needs distinct ordered keys from 0 to "+end+".");
        }
        Sequence(Roots,"Root",Duration);
        int last=Loop ? Duration-1 : Duration;
        Sequence(States,"Clips",last);
        Sequence(Events,"Events",last);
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
            if (rig==null || key.Clip < -1 || key.Clip>=rig.Clips.Count || key.Start is <0 or >432000 ||
                key.Clip<0 && (key.Loop || key.Start!=0 || key.Fade>0 && (i==0 || States[i-1].Clip<0)))
                throw new InvalidDataException("Choose a clip in this rig or a rest pose without a source offset or loop.");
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
}
