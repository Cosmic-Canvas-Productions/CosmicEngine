using System.Runtime.CompilerServices;
using System.Buffers.Binary;
using System.Numerics;
using System.Text;

namespace Cosmic;

internal sealed class SaveBuffer
{
    // The native commit fills the directory and trailer. A builder with
    // no size hint waits for its first payload before allocating either.
    private readonly int start;
    private byte[]? storage;
    internal byte[] Data => storage ??= GC.AllocateUninitializedArray<byte>(start + trailer);
    internal int Position;
    internal ulong? GameTick;
    internal readonly int Limit;
    private readonly int trailer;

    internal SaveBuffer(int start, int trailer, int maximum, int hint)
    {
        if (hint < 0 || maximum < start + trailer || hint > maximum - start - trailer)
            throw new ArgumentOutOfRangeException(nameof(hint), "Save buffer exceeds the byte limit");
        this.start = start;
        this.trailer = trailer;
        Limit = maximum - trailer;
        Position = start;
        if (hint > 0) storage = GC.AllocateUninitializedArray<byte>(start + hint + trailer);
    }

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    internal Span<byte> Reserve(int length)
    {
        int position=Position;
        var data=storage;
        // Every allocation includes space for the trailer and fits the
        // declared limit. Only growth needs the separate limit check.
        if (data==null || (uint)length>(uint)(data.Length-trailer-position))
        {
            if (length==0) return Span<byte>.Empty;
            data=Grow(length);
        }
        Position=position+length;
        return data.AsSpan(position,length);
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private byte[] Grow(int length)
    {
        if ((uint)length>(uint)(Limit-Position)) throw new InvalidDataException("Save data exceeds the byte limit");
        var data=storage;
        int available=data==null ? start : data.Length-trailer;
        int capacity=Math.Min(Limit,Math.Max(Position+length,Math.Max(1024,available*2)));
        var grown=GC.AllocateUninitializedArray<byte>(capacity+trailer);
        if (data!=null) data.AsSpan(start,Position-start).CopyTo(grown.AsSpan(start));
        return storage=grown;
    }
}

// Buffers belong to the builder. Keep writes scoped to the current
// callback. No writable views escape into game code.
public readonly ref struct StateWriter
{
    internal static readonly UTF8Encoding Utf8 = new(false,true);
    private readonly SaveBuffer output;
    internal StateWriter(SaveBuffer target) => output = target;
    internal ulong? GameTick => output.GameTick;
    public int Remaining => output.Limit - output.Position;
    internal Span<byte> Reserve(int length) => output.Reserve(length);

    // A single checkpoint can call these methods hundreds of thousands
    // of times. Use optimized scalar writes from the first record.
    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    public void Write(bool value) => Write(value ? (byte)1 : (byte)0);
    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    public void Write(byte value) => output.Reserve(1)[0] = value;
    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    public void Write(short value) => BinaryPrimitives.WriteInt16LittleEndian(output.Reserve(2),value);
    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    public void Write(ushort value) => BinaryPrimitives.WriteUInt16LittleEndian(output.Reserve(2),value);
    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    public void Write(int value) => BinaryPrimitives.WriteInt32LittleEndian(output.Reserve(4),value);
    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    public void Write(uint value) => BinaryPrimitives.WriteUInt32LittleEndian(output.Reserve(4),value);
    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    public void Write(long value) => BinaryPrimitives.WriteInt64LittleEndian(output.Reserve(8),value);
    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    public void Write(ulong value) => BinaryPrimitives.WriteUInt64LittleEndian(output.Reserve(8),value);
    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    public void Write(float value) => BinaryPrimitives.WriteSingleLittleEndian(output.Reserve(4),value);
    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    public void Write(double value) => BinaryPrimitives.WriteDoubleLittleEndian(output.Reserve(8),value);
    public void Write(Vector2 value) { Write(value.X); Write(value.Y); }
    public void Write(Vector3 value) { Write(value.X); Write(value.Y); Write(value.Z); }
    public void Write(Vector4 value) { Write(value.X); Write(value.Y); Write(value.Z); Write(value.W); }
    public void Write(Quaternion value) { Write(value.X); Write(value.Y); Write(value.Z); Write(value.W); }
    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    public void WriteBytes(scoped ReadOnlySpan<byte> bytes) => bytes.CopyTo(output.Reserve(bytes.Length));

    public void Write(string value, int maxBytes)
    {
        ArgumentNullException.ThrowIfNull(value);
        ArgumentOutOfRangeException.ThrowIfNegative(maxBytes);
        if (value.Length > maxBytes || value.AsSpan().Contains('\0')) throw new InvalidDataException("Invalid saved text");
        int bytes = Utf8.GetByteCount(value);
        if (bytes > maxBytes) throw new InvalidDataException("Saved text exceeds the byte limit");
        var target = output.Reserve(checked(bytes + 4));
        Utf8.GetBytes(value,target[4..]);
        BinaryPrimitives.WriteInt32LittleEndian(target,bytes);
    }
}

public ref struct StateReader
{
    private ReadOnlySpan<byte> source;
    public StateReader(ReadOnlySpan<byte> data) => source = data;
    public readonly int Remaining => source.Length;

    public ReadOnlySpan<byte> ReadBytes(int count)
    {
        if ((uint)count > (uint)source.Length) throw new InvalidDataException("Truncated save record");
        var result = source[..count];
        source = source[count..];
        return result;
    }

    public bool ReadBoolean()
    {
        if (source.IsEmpty || source[0] > 1) throw new InvalidDataException("Invalid saved boolean");
        return ReadByte() != 0;
    }
    public byte ReadByte() => ReadBytes(1)[0];
    public short ReadInt16() => BinaryPrimitives.ReadInt16LittleEndian(ReadBytes(2));
    public ushort ReadUInt16() => BinaryPrimitives.ReadUInt16LittleEndian(ReadBytes(2));
    public int ReadInt32() => BinaryPrimitives.ReadInt32LittleEndian(ReadBytes(4));
    public uint ReadUInt32() => BinaryPrimitives.ReadUInt32LittleEndian(ReadBytes(4));
    public long ReadInt64() => BinaryPrimitives.ReadInt64LittleEndian(ReadBytes(8));
    public ulong ReadUInt64() => BinaryPrimitives.ReadUInt64LittleEndian(ReadBytes(8));
    public float ReadSingle() => BinaryPrimitives.ReadSingleLittleEndian(ReadBytes(4));
    public double ReadDouble() => BinaryPrimitives.ReadDoubleLittleEndian(ReadBytes(8));
    public Vector2 ReadVector2() => new(ReadSingle(),ReadSingle());
    public Vector3 ReadVector3() => new(ReadSingle(),ReadSingle(),ReadSingle());
    public Vector4 ReadVector4() => new(ReadSingle(),ReadSingle(),ReadSingle(),ReadSingle());
    public Quaternion ReadQuaternion() => new(ReadSingle(),ReadSingle(),ReadSingle(),ReadSingle());

    public string ReadString(int maxBytes)
    {
        ArgumentOutOfRangeException.ThrowIfNegative(maxBytes);
        var copy = this;
        uint length = copy.ReadUInt32();
        if (length > maxBytes) throw new InvalidDataException("Saved text exceeds the byte limit");
        var bytes = copy.ReadBytes((int)length);
        if (bytes.Contains((byte)0)) throw new InvalidDataException("Embedded null in save record");
        string result = StateWriter.Utf8.GetString(bytes);
        this = copy;
        return result;
    }

    public readonly void RequireEnd()
    {
        if (!source.IsEmpty) throw new InvalidDataException("Unexpected trailing save data");
    }
}
