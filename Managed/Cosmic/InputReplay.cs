using System.Buffers.Binary;
using System.Numerics;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;

namespace Cosmic;

[StructLayout(LayoutKind.Sequential)]
public readonly record struct TickInput(Vector2 Move, ButtonInput Buttons);

// A fixed-rate input trace for an already loaded project. It never contains
// paths, assemblies, asset data, device handles or executable commands.
public sealed class InputReplay
{
    public const int MaximumTicks = 65536;
    public const int Hertz = 120;
    private const int Header = 32, Stride = 24, Footer = 32;
    private const int MaximumBytes = Header + 64 * (2 + 48) + MaximumTicks * Stride + Footer;

    private readonly GameActions actions;
    private readonly TickInput[] samples;
    public ReadOnlySpan<TickInput> Samples => samples;
    public ulong ExpectedWorld { get; }
    public int Ticks => samples.Length;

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
        ExpectedWorld = expected;
        foreach (ref readonly var input in samples.AsSpan())
        {
            if (!(Math.Abs(input.Move.X) <= 1 && Math.Abs(input.Move.Y) <= 1))
                throw new ArgumentException("Expected finite input axes between -1 and 1");
            actions.Validate(input.Buttons);
        }
    }

    public static InputReplay Capture(GameActions actions, ReadOnlySpan<TickInput> samples, ulong expectedWorld)
    {
        ArgumentNullException.ThrowIfNull(actions);
        if (samples.Length is < 1 or > MaximumTicks)
            throw new ArgumentException($"A recording requires 1 to {MaximumTicks} simulation ticks");
        return new(actions, samples.ToArray(), expectedWorld);
    }

    // One run is equivalent to one Project.Advance call. Preserve the sign
    // of zero and never hide a second tap inside the run.
    public int RunLength(int offset, int maximum = MaximumTicks)
    {
        if ((uint)offset >= (uint)Ticks) throw new ArgumentOutOfRangeException(nameof(offset));
        if (maximum < 1) throw new ArgumentOutOfRangeException(nameof(maximum));
        int count = 1, limit = Math.Min(maximum, Ticks-offset);
        var first = samples[offset];
        while (count < limit)
        {
            ref readonly var next = ref samples[offset+count];
            if (next.Buttons.Pulses != 0 || next.Buttons.Held != first.Buttons.Held ||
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
                file.Write(Encode());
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
        long length = file.Length;
        if (length is < Header + Stride + Footer or > MaximumBytes)
            throw new InvalidDataException("Invalid input recording size");
        Span<byte> bytes = new byte[(int)length];
        file.ReadExactly(bytes);
        Span<byte> digest = stackalloc byte[Footer];
        SHA256.HashData(bytes[..^Footer], digest);
        if (!bytes[^Footer..].SequenceEqual(digest)) throw new InvalidDataException("Recording checksum failed");
        int count = BinaryPrimitives.ReadInt32LittleEndian(bytes[12..]);
        ulong expected = BinaryPrimitives.ReadUInt64LittleEndian(bytes[16..]);
        int dictionary = BinaryPrimitives.ReadInt32LittleEndian(bytes[28..]);
        if (!bytes[..8].SequenceEqual("COSMICR1"u8) || BinaryPrimitives.ReadInt32LittleEndian(bytes[8..]) != Hertz ||
            count is < 1 or > MaximumTicks || dictionary is < 0 or > 64 * 50 ||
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
        var samples = GC.AllocateArray<TickInput>(count, pinned: true);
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
