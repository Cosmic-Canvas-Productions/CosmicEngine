using static Cosmic.SoundNative;

namespace Cosmic;

internal sealed unsafe class SoundSession : ISaveState, IDisposable
{
    // Game state values use their uint ID plus one, including uint.MaxValue.
    internal static readonly SaveKey Key=new(2UL+uint.MaxValue,0);
    private readonly SoundMixHandle mix=new();
    private readonly SoundEngine engine;
    private readonly SoundCommand[] commands=new SoundCommand[1024];
    private int count;
    private SoundReport report=new(0,14695981039346656037UL,0,0,0,default);
    internal SoundReport Report=>report;
    internal SoundCatalog Catalog=>engine.Bank.Catalog;
    internal SoundSession(SoundEngine engine,SoundSession? previous)
    {
        this.engine=engine;
        Check(cosmic_sound_open(engine.Bank.Handle,Catalog.Voices,out nint value));
        mix.Adopt(value);
        if (previous==null) return;
        try
        {
            Check(cosmic_sound_enter(mix,previous.mix));
            report=previous.report;
        }
        catch { mix.Dispose(); throw; }
    }

    public void Dispose()=>mix.Dispose();

    internal void Enqueue(in SoundCommand command)
    {
        if (!(command.Gain>=0 && command.Gain<=4)) throw new ArgumentOutOfRangeException("gain");
        if (!(command.Pan>=-1 && command.Pan<=1)) throw new ArgumentOutOfRangeException("pan");
        if (count>=commands.Length) throw new InvalidOperationException("Audio command limit exceeded for this tick");
        commands[count++]=command;
    }

    internal void Start(bool restoring)
    {
        // A restored mix already includes its original startup. Scripts may
        // run their ordinary OnStart and OnReady calls without retriggering it.
        fixed (SoundCommand* first=commands)
        {
            Check(cosmic_sound_step(mix,first,restoring ? 0u : (uint)count,0,0,out var meter));
            var prior=report.Last;
            report=report with {
                Ignored=report.Ignored+meter.Ignored,
                Last=meter with { BlockHash=prior.BlockHash, Clipped=prior.Clipped, Peak=prior.Peak, Submitted=prior.Submitted }
            };
        }
        count=0;
    }

    internal void Commit(ulong gameTick)
    {
        if (report.Ticks==ulong.MaxValue || report.Ticks+1!=gameTick)
            throw new InvalidOperationException("Audio and game clocks disagree");
        var output=engine.Device;
        SoundMeter meter;
        // The project serializes device changes and simulation. The device
        // remains rooted for the full native call, including an offline tick.
        fixed (SoundCommand* first=commands)
            Check(cosmic_sound_step(mix,first,(uint)count,SoundCatalog.FramesPerTick,
                  output?.DangerousGetHandle() ?? 0,out meter));
        GC.KeepAlive(output);
        count=0;
        report=new(gameTick,unchecked((report.Hash^meter.BlockHash)*1099511628211UL),
            report.Ignored+meter.Ignored,report.Clipped+meter.Clipped,Math.Max(report.Peak,meter.Peak),meter) { HasSamples=true };
        engine.Last=report;
    }

    internal void Read(Span<float> samples)
    {
        if (samples.Length!=SoundCatalog.SamplesPerTick)
            throw new ArgumentException("Expected 400 interleaved stereo frames",nameof(samples));
        fixed (float* first=samples) Check(cosmic_sound_read(mix,first,SoundCatalog.FramesPerTick));
    }

    public uint StateVersion=>1;
    public void WriteState(StateWriter writer)
    {
        writer.Write(report.Ticks);
        writer.Write(report.Hash);
        writer.Write(report.Ignored);
        writer.Write(report.Clipped);
        writer.Write(report.Peak);
        uint size=cosmic_sound_size(mix);
        fixed (byte* destination=writer.Reserve(checked((int)size)))
            Check(cosmic_sound_capture(mix,destination,size));
    }

    public void ReadState(ref StateReader reader,uint version,ulong savedTick)
    {
        ulong ticks=reader.ReadUInt64(), hash=reader.ReadUInt64(), ignored=reader.ReadUInt64(), clipped=reader.ReadUInt64();
        float peak=reader.ReadSingle();
        if (version!=1 || ticks!=savedTick || !float.IsFinite(peak) || peak<0)
            throw new InvalidDataException("Invalid audio checkpoint clock or meter");
        var bytes=reader.ReadBytes(reader.Remaining);
        fixed (byte* source=bytes) Check(cosmic_sound_restore(mix,source,(uint)bytes.Length));
        report=new(ticks,hash,ignored,clipped,peak,default);
    }
}
