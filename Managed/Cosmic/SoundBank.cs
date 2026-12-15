using System.Buffers.Binary;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using static Cosmic.SoundNative;

namespace Cosmic;

public readonly record struct WaveSource(ulong Id, string Name, string File);
public readonly record struct SoundClip(ulong Id, string Name, uint Frames, uint Channels)
{
    public double Seconds => (double)Frames / SoundCatalog.Rate;
}

/// <summary>Immutable audio metadata shared by the editor, scripts and player.</summary>
public sealed class SoundCatalog
{
    public const int Rate=48000, FramesPerTick=400, SamplesPerTick=2*FramesPerTick;
    public const ulong MaxDecodedBytes=256UL<<20;
    private readonly SoundClip[] entries;
    public IReadOnlyList<SoundClip> Clips { get; }
    public uint Voices { get; }
    public ulong DecodedBytes { get; }
    /// <summary>SHA-256 of the entire bank before its checksum footer.</summary>
    public string ContentHash { get; }
    /// <summary>Lowercase SHA-256 of the file including its footer, for pinning exports.</summary>
    public string FileHash { get; }

    internal SoundCatalog(SoundClip[] sounds,uint voices,ulong bytes,string hash,string fileHash)
    {
        entries=sounds;
        Clips=Array.AsReadOnly(sounds);
        Voices=voices;
        DecodedBytes=bytes;
        ContentHash=hash;
        FileHash=fileHash;
    }

    public bool TryFind(ulong id,out SoundClip clip)
    {
        int lo=0, hi=entries.Length-1;
        while (lo<=hi)
        {
            int middle=(lo+hi)>>1;
            ulong key=entries[middle].Id;
            if (id==key) { clip=entries[middle]; return true; }
            if (id<key) hi=middle-1;
            else lo=middle+1;
        }
        clip=default;
        return false;
    }

    public static SoundCatalog CookNew(string destination,IReadOnlyCollection<WaveSource> waves,
        uint voices=64,ulong limit=MaxDecodedBytes,CancellationToken cancel=default) =>
        SoundBank.CookNew(destination,waves,voices,limit,cancel);

    public static SoundCatalog Inspect(string file,ulong limit=MaxDecodedBytes,CancellationToken cancel=default)
    {
        using var bank=SoundBank.Open(file,limit,cancel);
        return bank.Catalog;
    }
}

// One native bank per loaded project. Sample pointers never escape this
// type. Loading reads directly into the bank's final sample storage.
internal sealed unsafe class SoundBank : IDisposable
{
    private const int Header=40, Row=24, Footer=32, MaxName=255, MaxCount=65535;
    private static readonly UTF8Encoding Utf8=new(false,true);
    internal SoundBankHandle Handle { get; }
    internal SoundCatalog Catalog { get; }
    private SoundBank(SoundBankHandle handle,SoundCatalog catalog) => (Handle,Catalog)=(handle,catalog);
    public void Dispose() => Handle.Dispose();

    private static SoundBankHandle Create(ulong limit)
    {
        if (limit is 0 or > SoundCatalog.MaxDecodedBytes) throw new ArgumentOutOfRangeException(nameof(limit));
        Prepare();
        var handle=new SoundBankHandle();
        Check(cosmic_sound_create(limit,out nint value));
        handle.Adopt(value);
        return handle;
    }

    private static int NameLength(string name)
    {
        if (string.IsNullOrWhiteSpace(name) || name.Length>MaxName || name.Any(char.IsControl))
            throw new InvalidDataException("Expected a visible sound name without control characters");
        int length=Utf8.GetByteCount(name);
        if (length>MaxName) throw new InvalidDataException("Sound names must fit in 255 UTF-8 bytes");
        return length;
    }

    private static FileStream Input(string file) =>
        new(file,FileMode.Open,FileAccess.Read,FileShare.Read,65536,FileOptions.SequentialScan);

    private static void Read(FileStream input,Span<byte> destination,CancellationToken cancel)
    {
        while (!destination.IsEmpty)
        {
            cancel.ThrowIfCancellationRequested();
            int size=Math.Min(destination.Length,1<<20);
            input.ReadExactly(destination[..size]);
            destination=destination[size..];
        }
    }

    private static void Add(SoundBankHandle handle,WaveSource source,CancellationToken cancel)
    {
        using var file=Input(source.File);
        if (file.Length is < 12 or > (256L<<20)) throw new InvalidDataException("WAVE input exceeds file limits");
        int size=(int)file.Length;
        byte* data=(byte*)NativeMemory.Alloc((nuint)size);
        try
        {
            Read(file,new Span<byte>(data,size),cancel);
            if (file.ReadByte()!=-1) throw new IOException("WAVE input grew during import");
            Check(cosmic_sound_wave(handle,source.Id,data,(uint)size));
        }
        finally { NativeMemory.Free(data); }
    }

    internal static SoundCatalog CookNew(string destination,IReadOnlyCollection<WaveSource> waves,
                                         uint voices,ulong limit,CancellationToken cancel)
    {
        ArgumentNullException.ThrowIfNull(waves);
        if (voices is 0 or > 1024) throw new ArgumentOutOfRangeException(nameof(voices));
        if (waves.Count is 0 or > MaxCount) throw new InvalidDataException("Expected 1 to 65535 WAVE sources");
        cancel.ThrowIfCancellationRequested();
        string path=Path.GetFullPath(destination);
        if (File.Exists(path) || Directory.Exists(path)) throw new IOException("The audio destination already exists");
        var sources=waves.OrderBy(x=>x.Id).ToArray();
        if (sources.Length is 0 or > MaxCount) throw new InvalidDataException("Invalid audio source count");
        using var handle=Create(limit);
        ulong previous=0;
        foreach (var source in sources)
        {
            if (source.Id<=previous) throw new InvalidDataException("Sound IDs must be positive and unique");
            NameLength(source.Name);
            previous=source.Id;
        }
        foreach (var source in sources)
        {
            cancel.ThrowIfCancellationRequested();
            Add(handle,source,cancel);
        }
        Check(cosmic_sound_finish(handle,out ulong identity));
        var entries=new SoundClip[sources.Length];
        ulong size=0;
        for (int i=0;i<entries.Length;++i)
        {
            Check(cosmic_sound_info(handle,(uint)i,out var info));
            entries[i]=new(info.Id,sources[i].Name,info.Frames,info.Channels);
            size+=(ulong)info.Frames*info.Channels*sizeof(float);
        }
        string temp=Path.Combine(Path.GetDirectoryName(path)!, $".{Guid.NewGuid():N}.caudio.tmp");
        bool owned=false;
        try
        {
            SoundCatalog catalog;
            using (var output=new FileStream(temp,FileMode.CreateNew,FileAccess.Write,FileShare.None,65536))
            {
                owned=true;
                catalog=Write(output,handle,entries,voices,size,identity,cancel);
                output.Flush(true);
            }
            cancel.ThrowIfCancellationRequested();
            File.Move(temp,path);
            owned=false;
            return catalog;
        }
        finally { if (owned) File.Delete(temp); }
    }

    private static SoundCatalog Write(FileStream output,SoundBankHandle handle,SoundClip[] entries,
                                      uint voices,ulong size,ulong identity,CancellationToken cancel)
    {
        using var hash=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        void Append(ReadOnlySpan<byte> data)
        {
            hash.AppendData(data);
            output.Write(data);
        }

        Span<byte> header=stackalloc byte[Header];
        "CAUDIO01"u8.CopyTo(header);
        BinaryPrimitives.WriteUInt32LittleEndian(header[8..],SoundCatalog.Rate);
        BinaryPrimitives.WriteUInt32LittleEndian(header[12..],voices);
        BinaryPrimitives.WriteUInt32LittleEndian(header[16..],(uint)entries.Length);
        BinaryPrimitives.WriteUInt32LittleEndian(header[20..],0);
        BinaryPrimitives.WriteUInt64LittleEndian(header[24..],size);
        BinaryPrimitives.WriteUInt64LittleEndian(header[32..],identity);
        Append(header);
        Span<byte> row=stackalloc byte[Row+MaxName];
        for (int i=0;i<entries.Length;++i)
        {
            cancel.ThrowIfCancellationRequested();
            Check(cosmic_sound_info(handle,(uint)i,out var info));
            int length=Utf8.GetBytes(entries[i].Name,row[Row..]);
            BinaryPrimitives.WriteUInt64LittleEndian(row,info.Id);
            BinaryPrimitives.WriteUInt32LittleEndian(row[8..],info.Frames);
            BinaryPrimitives.WriteUInt32LittleEndian(row[12..],info.Channels);
            BinaryPrimitives.WriteUInt32LittleEndian(row[16..],(uint)length);
            BinaryPrimitives.WriteUInt32LittleEndian(row[20..],0);
            Append(row[..(Row+length)]);
            Append(new ReadOnlySpan<byte>(info.Samples,checked((int)(info.Frames*info.Channels*sizeof(float)))));
        }
        GC.KeepAlive(handle);
        byte[] footer=hash.GetCurrentHash();
        Append(footer);
        return new SoundCatalog(entries,voices,size,Convert.ToHexString(footer),
            Convert.ToHexStringLower(hash.GetHashAndReset()));
    }

    internal static SoundBank Open(string file,ulong limit,CancellationToken cancel)
    {
        cancel.ThrowIfCancellationRequested();
        using var input=Input(file);
        using var hash=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        void Consume(Span<byte> data)
        {
            Read(input,data,cancel);
            hash.AppendData(data);
        }
        Span<byte> header=stackalloc byte[Header];
        Consume(header);
        uint voices=BinaryPrimitives.ReadUInt32LittleEndian(header[12..]);
        uint count=BinaryPrimitives.ReadUInt32LittleEndian(header[16..]);
        ulong size=BinaryPrimitives.ReadUInt64LittleEndian(header[24..]);
        ulong expected=BinaryPrimitives.ReadUInt64LittleEndian(header[32..]);
        if (!header[..8].SequenceEqual("CAUDIO01"u8) ||
            BinaryPrimitives.ReadUInt32LittleEndian(header[8..])!=SoundCatalog.Rate ||
            voices is 0 or > 1024 || count is 0 or > MaxCount ||
            BinaryPrimitives.ReadUInt32LittleEndian(header[20..])!=0 ||
            size>limit || size>SoundCatalog.MaxDecodedBytes || size<4UL*count || size%4!=0)
            throw new InvalidDataException("Invalid audio bank header or decoded size");
        long extra=input.Length-Header-Footer-(long)size-count*Row;
        if (extra<count || extra>count*MaxName) throw new InvalidDataException("Inconsistent audio bank length");
        var handle=Create(limit);
        try
        {
            var entries=new SoundClip[count];
            ulong remaining=size, previous=0;
            Span<byte> row=stackalloc byte[Row];
            Span<byte> name=stackalloc byte[MaxName];
            for (int i=0;i<count;++i)
            {
                Consume(row);
                ulong id=BinaryPrimitives.ReadUInt64LittleEndian(row);
                uint frames=BinaryPrimitives.ReadUInt32LittleEndian(row[8..]);
                uint channels=BinaryPrimitives.ReadUInt32LittleEndian(row[12..]);
                uint length=BinaryPrimitives.ReadUInt32LittleEndian(row[16..]);
                if (id<=previous || frames==0 || channels is not (1 or 2) ||
                    length is 0 or > MaxName || BinaryPrimitives.ReadUInt32LittleEndian(row[20..])!=0)
                    throw new InvalidDataException("Invalid audio clip description");
                ulong bytes=(ulong)frames*channels*sizeof(float);
                if (bytes>remaining) throw new InvalidDataException("Audio clip exceeds declared storage");
                remaining-=bytes;
                previous=id;
                Consume(name[..(int)length]);
                string label=Utf8.GetString(name[..(int)length]);
                NameLength(label);
                entries[i]=new(id,label,frames,channels);
                Check(cosmic_sound_buffer(handle,id,frames,channels,out float* pcm));
                Consume(new Span<byte>(pcm,(int)bytes));
                Check(cosmic_sound_commit(handle));
            }
            Span<byte> footer=stackalloc byte[Footer];
            input.ReadExactly(footer);
            if (remaining!=0 || input.ReadByte()!=-1 || !CryptographicOperations.FixedTimeEquals(hash.GetCurrentHash(),footer))
                throw new InvalidDataException("Audio bank checksum or length mismatch");
            Check(cosmic_sound_finish(handle,out ulong actual));
            if (actual!=expected) throw new InvalidDataException("Audio sample identity mismatch");
            cancel.ThrowIfCancellationRequested();
            hash.AppendData(footer);
            return new SoundBank(handle,new SoundCatalog(entries,voices,size,Convert.ToHexString(footer),
                Convert.ToHexStringLower(hash.GetHashAndReset())));
        }
        catch (DecoderFallbackException error)
        {
            handle.Dispose();
            throw new InvalidDataException("Invalid UTF-8 in audio bank",error);
        }
        catch { handle.Dispose(); throw; }
    }
}
