using System.Buffers.Binary;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Cosmic;

public sealed partial class InputReplay
{
    // The full-size semantic TickInput contains references, device state
    // and up to eight local players. Keep only the active page expanded.
    internal const int PageTicks=4096,LegacyTicks=65536;
    public const int MaximumRecordedBytes=512<<20;
    private const int MaximumManifestBytes=16<<20;
    private readonly byte[][]? pages;
    private readonly int duration;
    private readonly object pageGate=new();
    private int cachedIndex=-1;
    private InputReplay? cached;
    private readonly Evidence? evidence;

    private InputReplay(GameActions actions,byte[][] pages,int ticks,ulong expected,Evidence? proof)
    {
        this.actions=actions;
        this.pages=pages;
        duration=ticks;
        samples=[];
        Compact=[];
        ExpectedWorld=expected;
        evidence=proof;
        proof?.Validate(ticks,expected);
    }

    /// <summary>Read one logical input without expanding the whole recording.</summary>
    public TickInput this[int index]
    {
        get
        {
            var page=Page(index,out int offset);
            return page.samples[offset];
        }
    }

    internal InputReplay Page(int index,out int offset)
    {
        if ((uint)index>=(uint)Ticks) throw new ArgumentOutOfRangeException(nameof(index));
        if (pages==null) {offset=index;return this;}
        offset=index%PageTicks;
        int number=index/PageTicks;
        lock (pageGate)
        {
            if (cachedIndex!=number)
            {
                cached=Decode(pages[number],actions);
                cachedIndex=number;
            }
            return cached!;
        }
    }

    /// <summary>Read an arbitrary slice, including across page boundaries.</summary>
    public void CopyTo(int start,Span<TickInput> target)
    {
        if (start<0 || start>Ticks-target.Length) throw new ArgumentOutOfRangeException(nameof(start));
        while (!target.IsEmpty)
        {
            var page=Page(start,out int offset);
            int count=Math.Min(target.Length,page.Ticks-offset);
            page.samples.AsSpan(offset,count).CopyTo(target);
            start+=count;
            target=target[count..];
        }
    }

    private TickInput[]? materialized;
    private ReadOnlySpan<TickInput> All()
    {
        if (pages==null) return samples;
        if (duration>1<<20)
            throw new InvalidOperationException("Use the replay indexer or CopyTo for recordings over 1,048,576 inputs.");
        lock (pageGate)
        {
            if (materialized==null)
            {
                var values=new TickInput[duration];
                CopyTo(0,values);
                materialized=values;
            }
            return materialized;
        }
    }

    /// <summary>Collect inputs in pages. The workspace grows with recorded data.</summary>
    public sealed partial class Recorder
    {
        private readonly GameActions actions;
        private readonly TickInput[] block=new TickInput[PageTicks];
        private readonly List<byte[]> chunks=[];
        private int used;
        private long bytes;
        public int Count { get; private set; }
        public long SealedBytes=>bytes;
        public Recorder(GameActions actions)=>this.actions=actions ?? throw new ArgumentNullException(nameof(actions));

        public void Add(in TickInput value)
        {
            if (Count==MaximumTicks)
                throw new InvalidOperationException("Recording reached 24 hours. Finish this recording and begin another.");
            if (used==PageTicks)
            {
                var page=Seal();
                chunks.Add(page);
                bytes+=sizeof(int)+page.Length;
                Array.Clear(block);
                used=0;
            }
            actions.Validate(value);
            block[used++]=value;
            Count++;
        }

        public void AddRange(ReadOnlySpan<TickInput> values)
        {
            if (values.Length>MaximumTicks-Count) throw new ArgumentException("The recording would exceed 24 hours.");
            foreach (ref readonly var value in values) Add(value);
        }

        private byte[] Seal()
        {
            var page=new InputReplay(actions,block.AsSpan(0,used).ToArray(),0).Encode();
            if (bytes+sizeof(int)+page.Length>MaximumRecordedBytes)
                throw new InvalidOperationException("Recording exceeded 512 MiB of stored input.");
            return page;
        }

        public InputReplay Finish(ulong expectedWorld)=>Finish(expectedWorld,null);
        internal InputReplay Finish(ulong expectedWorld,Evidence? proof)
        {
            if (used==0) throw new InvalidOperationException("Record at least one tick.");
            return new(actions,[..chunks,Seal()],Count,expectedWorld,proof);
        }
    }

    private static readonly JsonSerializerOptions ManifestFormat=new()
    {
        AllowDuplicateProperties=false,MaxDepth=8,RespectRequiredConstructorParameters=true,RespectNullableAnnotations=true,
        UnmappedMemberHandling=JsonUnmappedMemberHandling.Disallow,PropertyNamingPolicy=JsonNamingPolicy.CamelCase
    };

    private void WritePages(Stream output)
    {
        using var checksum=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        void Write(ReadOnlySpan<byte> bytes)
        {
            checksum.AppendData(bytes);
            output.Write(bytes);
        }
        byte[] manifest=evidence==null ? [] : JsonSerializer.SerializeToUtf8Bytes(evidence,ManifestFormat);
        if (manifest.Length>MaximumManifestBytes) throw new InvalidDataException("Replay checks exceed 16 MiB.");
        Span<byte> header=stackalloc byte[Header];
        "COSMICR3"u8.CopyTo(header);
        BinaryPrimitives.WriteInt32LittleEndian(header[8..],Hertz);
        BinaryPrimitives.WriteInt32LittleEndian(header[12..],Ticks);
        BinaryPrimitives.WriteUInt64LittleEndian(header[16..],ExpectedWorld);
        BinaryPrimitives.WriteInt32LittleEndian(header[24..],manifest.Length);
        BinaryPrimitives.WriteInt32LittleEndian(header[28..],pages!.Length);
        Write(header);
        Write(manifest);
        Span<byte> size=stackalloc byte[4];
        foreach (var page in pages)
        {
            BinaryPrimitives.WriteInt32LittleEndian(size,page.Length);
            Write(size);
            Write(page);
        }
        output.Write(checksum.GetHashAndReset());
    }

    private static InputReplay ReadPages(Stream stream,ReadOnlySpan<byte> header,GameActions actions)
    {
        static void Check(bool success)
        {
            if (!success) throw new InvalidDataException("Invalid paged input recording.");
        }
        int ticks=BinaryPrimitives.ReadInt32LittleEndian(header[12..]);
        ulong expected=BinaryPrimitives.ReadUInt64LittleEndian(header[16..]);
        int size=BinaryPrimitives.ReadInt32LittleEndian(header[24..]);
        int count=BinaryPrimitives.ReadInt32LittleEndian(header[28..]);
        Check(BinaryPrimitives.ReadInt32LittleEndian(header[8..])==Hertz && ticks is >=1 and <=MaximumTicks &&
              size is >=0 and <=MaximumManifestBytes && count==(ticks+PageTicks-1)/PageTicks &&
              size<=stream.Length-Header-Footer && stream.Length-Header-Footer-size<=MaximumRecordedBytes);
        using var checksum=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        checksum.AppendData(header);
        void Read(Span<byte> bytes)
        {
            stream.ReadExactly(bytes);
            checksum.AppendData(bytes);
        }
        var manifest=new byte[size];
        Read(manifest);
        byte[][] blocks=new byte[count][];
        Span<byte> length=stackalloc byte[4];
        for (int i=0;i<count;i++)
        {
            Read(length);
            int bytes=BinaryPrimitives.ReadInt32LittleEndian(length);
            Check(bytes is >=Header+Stride+Footer and <=MaximumExtendedBytes && bytes<=stream.Length-stream.Position-Footer);
            var block=blocks[i]=new byte[bytes];
            Read(block);
            Check(BinaryPrimitives.ReadInt32LittleEndian(block.AsSpan(12))==Math.Min(PageTicks,ticks-i*PageTicks));
            _=Decode(block,actions);
        }
        Span<byte> tail=stackalloc byte[Footer];
        stream.ReadExactly(tail);
        if (!tail.SequenceEqual(checksum.GetHashAndReset()) || stream.Position!=stream.Length)
            throw new InvalidDataException("Recording checksum failed.");
        Evidence? proof=null;
        if (size>0)
        {
            try
            {
                proof=JsonSerializer.Deserialize<Evidence>(manifest,ManifestFormat) ??
                    throw new InvalidDataException("Missing replay metadata.");
            }
            catch (JsonException ex) {throw new InvalidDataException("Invalid replay metadata.",ex);}
        }
        return new(actions,blocks,ticks,expected,proof);
    }
}
