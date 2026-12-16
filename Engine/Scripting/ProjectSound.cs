using System.Runtime.InteropServices;
using static Cosmic.SoundNative;

namespace Cosmic;

internal sealed class SoundEngine(SoundBank bank) : IDisposable
{
    internal SoundBank Bank { get; }=bank;
    internal SoundOutputHandle? Device { get; private set; }
    internal SoundDevice? Format { get; private set; }
    internal SoundReport? Last { get; set; }
    internal void Start()
    {
        if (Device is { } current)
        {
            Check(cosmic_sound_running(current,1));
            return;
        }
        var device=new SoundOutputHandle();
        Check(cosmic_sound_device(out nint value));
        device.Adopt(value);
        try
        {
            Check(cosmic_sound_format(device,out nint driver,out uint rate,out uint channels,out uint frames));
            var format=new SoundDevice(Marshal.PtrToStringUTF8(driver) ?? "",rate,channels,frames);
            Check(cosmic_sound_running(device,1));
            Format=format;
        }
        catch { device.Dispose(); throw; }
        Device=device;
    }
    internal void Close()
    {
        Device?.Dispose();
        Device=null;
        Format=null;
    }
    public void Dispose()
    {
        Close();
        Bank.Dispose();
    }
}

public sealed unsafe partial class Project
{
    private SoundEngine? audio;
    public SoundCatalog? Sounds { get { lock (gate) return audio?.Bank.Catalog; } }
    /// <summary>Most recent committed audio block, retained after stop for diagnostics.</summary>
    public SoundReport? LastSound { get { lock (gate) return audio?.Last; } }

    /// <summary>Install one immutable bank before starting the game. This does not open a device.</summary>
    public void LoadSounds(string file,ulong limit=SoundCatalog.MaxDecodedBytes,CancellationToken cancel=default)
    {
        lock (ScriptGate)
        {
            if (State.Playing || audio!=null)
                throw new InvalidOperationException("Load one sound bank in edit mode");
            var bank=SoundBank.Open(file,limit,cancel);
            try { audio=new SoundEngine(bank); }
            catch { bank.Dispose(); throw; }
            dispatcher.UseSounds(audio);
        }
    }

    /// <summary>Interactive hosts only. Playback remains optional for recording and verification.</summary>
    public void StartSoundOutput()
    {
        lock (ScriptGate)
        {
            ObjectDisposedException.ThrowIf(owner.IsClosed,this);
            (audio ?? throw new InvalidOperationException("Load a sound bank first")).Start();
        }
    }

    public void PauseSoundOutput()
    {
        lock (ScriptGate)
            if (audio?.Device is { } output) Check(cosmic_sound_running(output,0));
    }

    public void CloseSoundOutput()
    {
        lock (ScriptGate) audio?.Close();
    }

    public SoundDevice? SoundOutputFormat { get { lock (gate) return audio?.Format; } }

    public SoundDelivery? SoundOutput
    {
        get
        {
            lock (gate)
            {
                if (audio?.Device is not { } output) return null;
                Check(cosmic_sound_delivery(output,out var report));
                return report;
            }
        }
    }

    private SoundSession RequireSound(Revision expected)
    {
        var state=State;
        if (!state.Playing || state.Revision!=expected || dispatcher.ActiveSound is not { } sound)
            throw new InvalidOperationException("Expected the current play revision and a loaded sound bank");
        return sound;
    }

    public SoundReport ReadSound(Revision expected)
    {
        lock (ScriptGate) return RequireSound(expected).Report;
    }

    /// <summary>Read the last committed 400 stereo frames. The first update after a restore publishes a new block.</summary>
    public void ReadSoundSamples(Revision expected,Span<float> samples)
    {
        lock (ScriptGate) RequireSound(expected).Read(samples);
    }
}
