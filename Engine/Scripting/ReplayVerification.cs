using System.Buffers.Binary;
using System.Security.Cryptography;

namespace Cosmic;

/// <summary>
/// Optional, read-only checksum of gameplay values a transform cannot describe.
/// Return the same value for the same simulation state on every machine. Avoid
/// process-local GetHashCode, wall clocks, global state and modifying the game.
/// </summary>
public interface IReplayState
{
    ulong ReplayChecksum { get; }
}

public readonly record struct ReplayOrigin(Guid Game,Guid ScriptModule,ulong Seed,string? Build,
                                            ulong? RestoredTick,string? Checkpoint);
public readonly record struct ReplayCheck(int Tick,ulong World,ulong Gameplay,int Contributors);

/// <summary>Replay stopped at a verification point. The current world remains
/// available for inspection at the tick identified by Actual.</summary>
public sealed class ReplayMismatchException(ReplayCheck expected,ReplayCheck actual) : InvalidOperationException(
    $"Replay diverged at tick {expected.Tick}. "+
    $"Expected world {expected.World:x16}, gameplay {expected.Gameplay:x16} ({expected.Contributors} contributors). "+
    $"Got tick {actual.Tick}, world {actual.World:x16}, gameplay {actual.Gameplay:x16} ({actual.Contributors} contributors).")
{
    public ReplayCheck Expected {get;}=expected;
    public ReplayCheck Actual {get;}=actual;
}

public sealed partial class InputReplay
{
    public ReplayOrigin? Origin=>evidence?.Origin;
    public ReadOnlySpan<ReplayCheck> Checks=>evidence?.Checks;
    public static bool SupportsPath(string path)=>Path.GetExtension(path).ToLowerInvariant() is ".creplay" or ".replay";

    internal sealed record Evidence(ReplayOrigin Origin,ReplayCheck[] Checks)
    {
        internal void Validate(int ticks,ulong expected)
        {
            static bool Digest(string? value)=>value==null || value.Length==64 && value.All(char.IsAsciiHexDigit);
            if (!Digest(Origin.Build) || !Digest(Origin.Checkpoint) ||
                Origin.RestoredTick.HasValue!=(Origin.Checkpoint!=null) ||
                Checks is not {Length:>=2 and <=MaximumChecks} || Checks[0].Tick!=0 ||
                Checks[^1].Tick!=ticks || Checks[^1].World!=expected)
                throw new InvalidDataException("Invalid replay origin or verification endpoints.");
            int last=-1;
            foreach (var mark in Checks)
            {
                if (mark.Tick<=last || mark.Contributors<0)
                    throw new InvalidDataException("Out-of-order replay checks.");
                last=mark.Tick;
            }
        }
    }

    private const int MaximumChecks=100_000;
    internal void MatchStart(in ReplayOrigin actual)
    {
        if (Origin is not {} start) return;
        if (start.Game!=actual.Game) throw new InvalidOperationException("Replay belongs to another game.");
        if (start.ScriptModule!=actual.ScriptModule)
            throw new InvalidOperationException("Replay requires the recorded game assembly.");
        if (start.Build!=null && start.Build!=actual.Build)
            throw new InvalidOperationException("Replay requires the recorded export.");
        if (start.Seed!=actual.Seed) throw new InvalidOperationException("Replay seed differs.");
        if (start.RestoredTick!=actual.RestoredTick || start.Checkpoint!=actual.Checkpoint)
            throw new InvalidOperationException("Replay requires the same starting checkpoint and restore settings.");
    }

    internal int IndexAtOrAfter(int tick)
    {
        var entries=Checks;
        int first=0,last=entries.Length;
        while (first<last)
        {
            int mid=(first+last)/2;
            if (entries[mid].Tick<tick) first=mid+1;
            else last=mid;
        }
        return first;
    }

    internal static void Compare(in ReplayCheck expected,in ReplayCheck actual)
    {
        if (expected==actual) return;
        throw new ReplayMismatchException(expected,actual);
    }

    // Recording hooks run between settled simulation ticks. The callback
    // batch can span several ticks, so retain the observed index explicitly.
    public sealed partial class Recorder
    {
        private ReplayOrigin? start;
        private readonly List<ReplayCheck> checks=[];

        /// <summary>Call at tick zero and at convenient batch boundaries. Records at most once per simulated second.</summary>
        public void Observe(Project project)
        {
            ArgumentNullException.ThrowIfNull(project);
            if (checks.Count>0 && Count-checks[^1].Tick<Hertz) return;
            if (checks.Count==0 && Count!=0) throw new InvalidOperationException("Observe the starting state before recording.");
            var mark=project.ReadReplayCheck(Count);
            start??=project.ReplayStart;
            checks.Add(mark);
        }

        public InputReplay Finish(Project project)
        {
            if (start==null) throw new InvalidOperationException("Start with Observe before adding inputs.");
            var final=project.ReadReplayCheck(Count);
            ReplayCheck[] all=checks[^1].Tick==Count ? [..checks] : [..checks,final];
            all[^1]=final;
            return Finish(final.World,new(start.Value,all));
        }
    }
}

internal sealed unsafe partial class Dispatcher
{
    internal Guid ReplayModule {get;}
    internal ulong ReplaySeed {get=>scope.Seed;set=>scope.Seed=value;}

    internal ReplayCheck MeasureReplay(int tick,ulong world)
    {
        ulong hash=14695981039346656037;
        int count=0;
        for (int i=0;i<instances.Length;i++)
            if (instances[i] is IReplayState state)
            {
                hash=unchecked((hash^(ulong)i)*1099511628211);
                hash=unchecked((hash^state.ReplayChecksum)*1099511628211);
                ++count;
            }
        return new(tick,world,count==0 ? 0 : hash,count);
    }
}

public sealed unsafe partial class Project
{
    private ReplayOrigin replayOrigin;
    internal string? ReplayBuild { get; set; }
    internal ReplayOrigin ReplayStart {get {lock (gate) return replayOrigin;}}

    /// <summary>Game-defined deterministic seed. Set before Play. Zero is the default.</summary>
    public ulong ReplaySeed
    {
        get {lock (gate) return dispatcher.ReplaySeed;}
        set
        {
            lock (ScriptGate)
            {
                if (State.Playing) throw new InvalidOperationException("Set the replay seed before starting Play.");
                dispatcher.ReplaySeed=value;
            }
        }
    }

    private ReplayOrigin OriginFor(SaveSnapshot? restore)=>
        new(GameId,dispatcher.ReplayModule,dispatcher.ReplaySeed,ReplayBuild,restore?.Tick,restore?.RecordingDigest());

    /// <summary>Check the recorded game and starting checkpoint before running scripts.</summary>
    public void PrepareReplay(InputReplay recording,SaveSnapshot? restore=null)
    {
        ArgumentNullException.ThrowIfNull(recording);
        lock (ScriptGate)
        {
            if (State.Playing) throw new InvalidOperationException("Prepare a replay before Play.");
            if (!recording.Compatible(dispatcher.Actions)) throw new InvalidOperationException("Different replay actions.");
            if (recording.Origin is {} origin)
            {
                recording.MatchStart(OriginFor(restore) with {Seed=origin.Seed});
                dispatcher.ReplaySeed=origin.Seed;
            }
        }
    }

    internal ReplayCheck ReadReplayCheck(int tick)
    {
        lock (ScriptGate) return MeasureLocked(tick);
    }

    private ReplayCheck MeasureLocked(int tick)
    {
        var scene=State;
        if (!scene.Playing || scene.EnteringLevel.HasValue || scene.RunTick!=(ulong)tick)
            throw new InvalidOperationException($"Replay check requires settled tick {tick}.");
        return dispatcher.MeasureReplay(tick,DigestLocked(scene.Revision));
    }
}

public sealed partial class SaveSnapshot
{
    // Use ordered, length-delimited logical records so local slot names and
    // envelope generations never become dependencies of the recording.
    internal string RecordingDigest()
    {
        using var sha=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        Span<byte> data=stackalloc byte[24];
        BinaryPrimitives.WriteUInt64LittleEndian(data,Tick);
        BinaryPrimitives.WriteUInt32LittleEndian(data[8..],(uint)Options);
        BinaryPrimitives.WriteInt32LittleEndian(data[12..],Count);
        sha.AppendData(data[..16]);
        for (int i=0;i<Count;i++)
        {
            var row=this[i];
            BinaryPrimitives.WriteUInt64LittleEndian(data,row.Key.Owner);
            BinaryPrimitives.WriteUInt64LittleEndian(data[8..],row.Key.Type);
            BinaryPrimitives.WriteUInt32LittleEndian(data[16..],row.Version);
            BinaryPrimitives.WriteInt32LittleEndian(data[20..],row.Payload.Length);
            sha.AppendData(data);
            sha.AppendData(row.Payload);
        }
        return Convert.ToHexString(sha.GetHashAndReset());
    }
}
