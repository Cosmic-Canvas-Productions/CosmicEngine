using System.Buffers.Binary;
using System.Numerics;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;

namespace Cosmic;

// A fixed-rate input trace for an already loaded project. It never contains
// paths, assemblies, asset data, device handles or executable commands.
public sealed partial class InputReplay
{
    /// <summary>One day of fixed updates. The byte budget also applies.</summary>
    public const int MaximumTicks = 24 * 60 * 60 * Hertz;
    public const int Hertz = 120;
    private const int Header = 32, Stride = 24, Footer = 32;
    private const int MaximumBytes = Header + 64 * (2 + 48) + LegacyTicks * Stride + Footer;

    private readonly GameActions actions;
    private readonly TickInput[] samples;
    internal readonly CompactTick[] Compact;
    internal readonly bool Extended;
    /// <summary>Contiguous view for shorter traces. Use the indexer or CopyTo for long recordings.</summary>
    public ReadOnlySpan<TickInput> Samples => All();
    public ulong ExpectedWorld { get; }
    public int Ticks => pages==null ? samples.Length : duration;

    internal bool Compatible(GameActions other)
    {
        var existing = actions.Buttons;
        if (existing.Count != other.Buttons.Count) return false;
        for (int i = 0; i < existing.Count; ++i)
            if (existing[i].Id != other.Buttons[i].Id || existing[i].Name != other.Buttons[i].Name) return false;
        return true;
    }

    private InputReplay(GameActions actions, TickInput[] samples, ulong expected)
    {
        this.actions = actions;
        this.samples = samples;
        Compact=new CompactTick[samples.Length];
        int index=0;
        Extended=actions.Buttons.Any(a=>a.Id>64);
        ExpectedWorld = expected;
        foreach (ref readonly var input in samples.AsSpan())
        {
            actions.Validate(input);
            Compact[index++]=input.Compact;
            Extended|=input.Extended;
        }
    }

    public static InputReplay Capture(GameActions actions, ReadOnlySpan<TickInput> samples, ulong expectedWorld)
    {
        ArgumentNullException.ThrowIfNull(actions);
        if (samples.Length is < 1 or > MaximumTicks)
            throw new ArgumentException($"A recording requires 1 to {MaximumTicks} simulation ticks");
        if (samples.Length<=LegacyTicks) return new(actions, samples.ToArray(), expectedWorld);
        var writer=new Recorder(actions);
        writer.AddRange(samples);
        return writer.Finish(expectedWorld);
    }

    // One run is equivalent to one Project.Advance call. Preserve the sign
    // of zero and never hide a second tap inside the run.
    public int RunLength(int offset, int maximum = MaximumTicks)
    {
        if ((uint)offset >= (uint)Ticks) throw new ArgumentOutOfRangeException(nameof(offset));
        if (maximum < 1) throw new ArgumentOutOfRangeException(nameof(maximum));
        int count = 1, limit = Math.Min(maximum, Ticks-offset);
        var first = this[offset];
        if (first.Extended) return 1;
        while (count < limit)
        {
            var next = this[offset+count];
            if (next.Extended || next.Buttons.Pulses != 0 || next.Buttons.Held != first.Buttons.Held ||
                BitConverter.SingleToUInt32Bits(first.Move.X) != BitConverter.SingleToUInt32Bits(next.Move.X) ||
                BitConverter.SingleToUInt32Bits(first.Move.Y) != BitConverter.SingleToUInt32Bits(next.Move.Y)) break;
            ++count;
        }
        return count;
    }

    // Explicit little-endian layout. The digest covers the complete header,
    // action dictionary and every tick. The checksum detects accidental corruption.
    private byte[] Encode()
    {
        if (Extended) return EncodeExtended();
        var buttons = actions.Buttons;
        int dictionary = buttons.Sum(a => 2 + a.Name.Length);
        byte[] file = new byte[Header + dictionary + Stride * Ticks + Footer];
        var bytes = file.AsSpan();
        "COSMICR1"u8.CopyTo(bytes);
        BinaryPrimitives.WriteInt32LittleEndian(bytes[8..], Hertz);
        BinaryPrimitives.WriteInt32LittleEndian(bytes[12..], Ticks);
        BinaryPrimitives.WriteUInt64LittleEndian(bytes[16..], ExpectedWorld);
        BinaryPrimitives.WriteInt32LittleEndian(bytes[24..], buttons.Count);
        BinaryPrimitives.WriteInt32LittleEndian(bytes[28..], dictionary);
        int start = Header;
        foreach (var action in buttons)
        {
            bytes[start++] = checked((byte)action.Id);
            bytes[start++] = checked((byte)action.Name.Length);
            start += Encoding.ASCII.GetBytes(action.Name, bytes[start..]);
        }
        foreach (ref readonly var input in samples.AsSpan())
        {
            BinaryPrimitives.WriteSingleLittleEndian(bytes[start..], input.Move.X);
            BinaryPrimitives.WriteSingleLittleEndian(bytes[(start+4)..], input.Move.Y);
            BinaryPrimitives.WriteUInt64LittleEndian(bytes[(start+8)..], input.Buttons.Held);
            BinaryPrimitives.WriteUInt64LittleEndian(bytes[(start+16)..], input.Buttons.Pulses);
            start += Stride;
        }
        SHA256.HashData(bytes[..start], bytes[start..]);
        return file;
    }

    public void SaveNew(string path)
    {
        var target = Path.GetFullPath(path);
        string temporary = Path.Combine(Path.GetDirectoryName(target)!, $"Replay-{Guid.NewGuid():N}.tmp");
        bool staged = false;
        try
        {
            using (var file = new FileStream(temporary, FileMode.CreateNew, FileAccess.Write, FileShare.None))
            {
                staged = true;
                if (pages==null) file.Write(Encode());
                else WritePages(file);
                file.Flush(flushToDisk: true);
            }
            File.Move(temporary, target, overwrite: false);
            staged = false;
        }
        finally { if (staged) File.Delete(temporary); }
    }

    public static InputReplay Load(string path, GameActions actions)
    {
        ArgumentNullException.ThrowIfNull(actions);
        using var file = File.OpenRead(path);
        Span<byte> header=stackalloc byte[Header];
        if (file.Length<Header) throw new InvalidDataException("Invalid input recording size");
        file.ReadExactly(header);
        if (header[..8].SequenceEqual("COSMICR3"u8)) return ReadPages(file,header,actions);
        file.Position=0;
        long length = file.Length;
        if (length is < Header + Stride + Footer or > MaximumExtendedBytes)
            throw new InvalidDataException("Invalid input recording size");
        byte[] raw = new byte[(int)length];
        file.ReadExactly(raw);
        return Decode(raw,actions);
    }

    private static InputReplay Decode(byte[] raw,GameActions actions)
    {
        int length=raw.Length;
        Span<byte> bytes = raw;
        Span<byte> digest = stackalloc byte[Footer];
        SHA256.HashData(bytes[..^Footer], digest);
        if (!bytes[^Footer..].SequenceEqual(digest)) throw new InvalidDataException("Recording checksum failed");
        if (bytes[..8].SequenceEqual("COSMICR2"u8)) return DecodeExtended(raw,actions);
        if (length>MaximumBytes) throw new InvalidDataException("Invalid input recording size");
        int count = BinaryPrimitives.ReadInt32LittleEndian(bytes[12..]);
        ulong expected = BinaryPrimitives.ReadUInt64LittleEndian(bytes[16..]);
        int dictionary = BinaryPrimitives.ReadInt32LittleEndian(bytes[28..]);
        if (!bytes[..8].SequenceEqual("COSMICR1"u8) || BinaryPrimitives.ReadInt32LittleEndian(bytes[8..]) != Hertz ||
            count is < 1 or > LegacyTicks || dictionary is < 0 or > 64 * 50 ||
            Header + dictionary + count * Stride + Footer != length)
            throw new InvalidDataException("Invalid recording version, rate or tick count");
        var buttons = actions.Buttons;
        if (buttons.Count != BinaryPrimitives.ReadInt32LittleEndian(bytes[24..]))
            throw new InvalidDataException("Different game action count");
        int start = Header;
        Span<byte> name = stackalloc byte[48];
        foreach (var action in buttons)
        {
            int size = Encoding.ASCII.GetBytes(action.Name, name);
            if (start + 2 + size > Header + dictionary || bytes[start] != action.Id ||
                bytes[start+1] != size || !bytes.Slice(start+2, size).SequenceEqual(name[..size]))
                throw new InvalidDataException("Different game action names or IDs");
            start += 2 + size;
        }
        if (start != Header + dictionary) throw new InvalidDataException("Unexpected recording metadata");
        var samples = new TickInput[count];
        for (int i = 0; i < count; ++i)
        {
            samples[i] = new(
                new(BinaryPrimitives.ReadSingleLittleEndian(bytes[start..]),
                    BinaryPrimitives.ReadSingleLittleEndian(bytes[(start+4)..])),
                new(BinaryPrimitives.ReadUInt64LittleEndian(bytes[(start+8)..]),
                    BinaryPrimitives.ReadUInt64LittleEndian(bytes[(start+16)..])));
            start += Stride;
        }
        return new(actions, samples, expected);
    }
}
