using Cosmic;
using System.Runtime.InteropServices;

internal static unsafe partial class Program
{
    private static void LoadSounds(Project project,string file,string? expected)
    {
        project.LoadSounds(file);
        if (expected!=null && project.Sounds?.FileHash!=expected)
            throw new InvalidDataException("Game file check failed for "+BuiltGame.Bank);
    }

    private static void ReportSound(SoundReport report)
    {
        Console.WriteLine(FormattableString.Invariant(
            $"Audio ticks={report.Ticks} hash={report.Hash:x16} peak={report.Peak:G9} clipped={report.Clipped} ignored={report.Ignored} voices={report.Last.Active} started={report.Last.Started} stolen={report.Last.Stolen} refused={report.Last.Refused}"));
    }

    private static void VerifySound(Project project,SoundReport? played)
    {
        var other=project.LastSound;
        if (played.HasValue!=other.HasValue)
            throw new InvalidDataException("Audio was present in only one execution");
        if (played is not { } expected) return;
        // A physical sink has no bearing on the rendered sample stream.
        var offline=expected with { Last=expected.Last with { Submitted=0 } };
        if (offline!=other) throw new InvalidDataException("Headless and rendered audio disagree");
        Console.WriteLine($"Headless audio matched through tick {expected.Ticks} hash={expected.Hash:x16}");
    }

    // Explicit, offline capture only. No disk work is added to the
    // interactive player or to the audio device callback.
    private sealed class SoundCapture : IDisposable
    {
        private const int Header=58;
        private readonly string target,temporary;
        private readonly FileStream stream;
        private readonly float[] buffer=new float[SoundCatalog.SamplesPerTick];
        private ulong ticks;
        private bool saved;

        internal SoundCapture(string file,ulong duration)
        {
            // The RIFF size field counts bytes after its first eight bytes.
            const uint maxTicks=(uint.MaxValue-(Header-8))/(SoundCatalog.SamplesPerTick*sizeof(float));
            if (duration>maxTicks)
                throw new ArgumentException($"A single WAV track can contain at most {maxTicks} ticks. Choose a shorter capture.");
            if (!Path.GetExtension(file).Equals(".wav",StringComparison.OrdinalIgnoreCase) ||
                Path.Exists(file) || !Directory.Exists(Path.GetDirectoryName(file)))
                throw new ArgumentException("Supply a new WAVE path in an existing folder for --audio-out");
            target=file;
            temporary=Path.Combine(Path.GetDirectoryName(file)!,$".cosmic-{Guid.NewGuid():N}.wav.tmp");
            stream=new FileStream(temporary,FileMode.CreateNew,FileAccess.Write,FileShare.None,128<<10);
            try { stream.Position=Header; }
            catch { Dispose(); throw; }
        }

        internal void Append(Project game,Revision stamp)
        {
            game.ReadSoundSamples(stamp,buffer);
            stream.Write(MemoryMarshal.AsBytes(buffer.AsSpan()));
            ++ticks;
        }

        internal void Publish(ulong expected,bool announce)
        {
            if (ticks==0 || ticks!=expected) throw new InvalidDataException("Audio capture missed a tick");
            uint frames=checked((uint)ticks*SoundCatalog.FramesPerTick);
            uint bytes=checked(frames*8);
            if (stream.Position!=Header+bytes) throw new IOException("Incomplete sound capture");
            stream.Position=0;
            using (var wav=new BinaryWriter(stream,System.Text.Encoding.UTF8,true))
            {
                wav.Write("RIFF"u8);
                wav.Write(bytes+Header-8);
                wav.Write("WAVEfmt "u8);
                wav.Write(18u);
                wav.Write((ushort)3);
                wav.Write((ushort)2);
                wav.Write((uint)SoundCatalog.Rate);
                wav.Write((uint)SoundCatalog.Rate*8);
                wav.Write((ushort)8);
                wav.Write((ushort)32);
                wav.Write((ushort)0);
                wav.Write("fact"u8);
                wav.Write(4u);
                wav.Write(frames);
                wav.Write("data"u8);
                wav.Write(bytes);
            }
            if (stream.Position!=Header) throw new IOException("Incorrect WAVE header length");
            stream.Flush(true);
            stream.Dispose();
            File.Move(temporary,target);
            saved=true;
            if (announce) Console.WriteLine($"Saved {frames} stereo frames to {target}");
        }

        public void Dispose()
        {
            stream.Dispose();
            if (!saved) File.Delete(temporary);
        }
    }
}
