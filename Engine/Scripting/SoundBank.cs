using System.Buffers.Binary;
using System.IO.MemoryMappedFiles;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using static Cosmic.SoundNative;

namespace Cosmic;

/// <summary>Resident PCM uses the explicit heap budget. Mapped PCM is paged from the cooked file.</summary>
public enum SoundStorage : uint { Resident, Mapped, Auto }

public readonly record struct WaveSource(ulong Id, string Name, string File)
{
    public SoundStorage Storage { get; init; }
}
public readonly record struct SoundClip(ulong Id, string Name, uint Frames, uint Channels)
{
    public SoundStorage Storage { get; init; }
    public ulong DecodedBytes => (ulong)Frames*Channels*sizeof(float);
    public double Seconds => (double)Frames / SoundCatalog.Rate;
}

/// <summary>Immutable audio metadata shared by the editor, scripts and player.</summary>
public sealed class SoundCatalog
{
    public const int Rate=48000, FramesPerTick=400, SamplesPerTick=2*FramesPerTick;
    public const int MaxClips=65535;
    public const uint MaxVoices=1024;
    /// <summary>Compatibility name for the maximum resident PCM budget.</summary>
    public const ulong MaxDecodedBytes=256UL<<20;
    public const ulong MaxMappedBytes=16UL<<30;
    public const long MaxWaveSourceBytes=(long)uint.MaxValue+8;
    public const long MaxBankBytes=(long)(MaxDecodedBytes+MaxMappedBytes)+MaxClips*(24+256)+40+32;
    public const ulong AutoMapThreshold=16UL<<20;
    private readonly SoundClip[] entries;
    public IReadOnlyList<SoundClip> Clips { get; }
    public uint Voices { get; }
    public ulong DecodedBytes { get; }
    public ulong ResidentBytes { get; }
    public ulong MappedBytes => DecodedBytes-ResidentBytes;
    /// <summary>Decoded bank identity used together with Voices for mixer checkpoint compatibility.</summary>
    public ulong MixerIdentity { get; }
    /// <summary>SHA-256 of the entire bank before its checksum footer.</summary>
    public string ContentHash { get; }
    /// <summary>Lowercase SHA-256 of the file including its footer, for pinning exports.</summary>
    public string FileHash { get; }

    internal SoundCatalog(SoundClip[] sounds,uint voices,ulong bytes,ulong resident,ulong identity,string hash,string fileHash)
    {
        entries=sounds;
        Clips=Array.AsReadOnly(sounds);
        Voices=voices;
        DecodedBytes=bytes;
        ResidentBytes=resident;
        MixerIdentity=identity;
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
    private const int Header=40, Row=24, Footer=32, MaxName=255, MaxCount=SoundCatalog.MaxClips;
    private const int BlockBytes=1<<20;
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
        new(file,FileMode.Open,FileAccess.Read,FileShare.Read|FileShare.Delete,65536,FileOptions.SequentialScan);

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

    internal static SoundCatalog CookNew(string destination,IReadOnlyCollection<WaveSource> waves,
                                         uint voices,ulong limit,CancellationToken cancel)
    {
        ArgumentNullException.ThrowIfNull(waves);
        if (voices is 0 or > SoundCatalog.MaxVoices) throw new ArgumentOutOfRangeException(nameof(voices));
        if (limit is 0 or > SoundCatalog.MaxDecodedBytes) throw new ArgumentOutOfRangeException(nameof(limit));
        if (waves.Count is 0 or > MaxCount) throw new InvalidDataException("Expected 1 to 65535 WAVE sources");
        cancel.ThrowIfCancellationRequested();
        string path=Path.GetFullPath(destination);
        if (File.Exists(path) || Directory.Exists(path)) throw new IOException("The audio destination already exists");
        var sources=waves.OrderBy(x=>x.Id).ToArray();
        if (sources.Length is 0 or > MaxCount) throw new InvalidDataException("Invalid audio source count");
        ulong previous=0;
        foreach (var source in sources)
        {
            if (source.Id<=previous) throw new InvalidDataException("Sound IDs must be positive and unique");
            if (source.Storage>SoundStorage.Auto) throw new InvalidDataException("Invalid PCM storage mode");
            NameLength(source.Name);
            previous=source.Id;
        }
        Prepare();
        string temp=Path.Combine(Path.GetDirectoryName(path)!, $".{Guid.NewGuid():N}.caudio.tmp");
        bool owned=false;
        try
        {
            SoundCatalog catalog;
            using (var output=new FileStream(temp,FileMode.CreateNew,FileAccess.ReadWrite,FileShare.None,65536))
            {
                owned=true;
                catalog=Write(output,sources,voices,limit,cancel);
                output.Flush(true);
            }
            cancel.ThrowIfCancellationRequested();
            File.Move(temp,path);
            owned=false;
            return catalog;
        }
        finally { if (owned) File.Delete(temp); }
    }

    private static void WriteRow(FileStream output,SoundClip clip,bool aligned)
    {
        Span<byte> row=stackalloc byte[Row+MaxName+3];
        int length=Utf8.GetBytes(clip.Name,row[Row..]);
        int padded=aligned ? (length+3)&~3 : length;
        row.Slice(Row+length,padded-length).Clear();
        BinaryPrimitives.WriteUInt64LittleEndian(row,clip.Id);
        BinaryPrimitives.WriteUInt32LittleEndian(row[8..],clip.Frames);
        BinaryPrimitives.WriteUInt32LittleEndian(row[12..],clip.Channels);
        BinaryPrimitives.WriteUInt32LittleEndian(row[16..],(uint)length);
        BinaryPrimitives.WriteUInt32LittleEndian(row[20..],clip.Storage==SoundStorage.Mapped ? 1u : 0u);
        output.Write(row[..(Row+padded)]);
    }

    // One source mapping, a reusable conversion block and no intermediate
    // decoded bank. Source and output capacities are independent of RAM.
    private static SoundClip WriteClip(FileStream output,WaveSource source,bool aligned,float[] block,
        ulong maximum,ref ulong identity,CancellationToken cancel)
    {
        using var file=Input(source.File);
        if (file.Length is <12 or >SoundCatalog.MaxWaveSourceBytes)
            throw new InvalidDataException("WAVE input exceeds RIFF limits");
        using var mapping=MemoryMappedFile.CreateFromFile(file,null,0,MemoryMappedFileAccess.Read,
            HandleInheritability.None,true);
        using var view=mapping.CreateViewAccessor(0,0,MemoryMappedFileAccess.Read);
        byte* data=null;
        view.SafeMemoryMappedViewHandle.AcquirePointer(ref data);
        try
        {
            using var reader=new SoundWaveHandle();
            Check(cosmic_sound_wave_open(source.Id,data+view.PointerOffset,(ulong)file.Length,
                                         out nint value,out uint frames,out uint channels));
            reader.Adopt(value);
            var clip=new SoundClip(source.Id,source.Name,frames,channels) { Storage=source.Storage };
            if (clip.DecodedBytes>maximum)
                throw new InvalidDataException($"Sound {source.Id} ({source.Name}) needs {clip.DecodedBytes} decoded bytes " +
                    $"but its {source.Storage} budget has {maximum} available");
            WriteRow(output,clip,aligned);
            fixed (float* pcm=block)
                while (frames>0)
                {
                    cancel.ThrowIfCancellationRequested();
                    uint count=Math.Min(frames,(uint)block.Length/channels);
                    Check(cosmic_sound_wave_read(reader,pcm,count,ref identity));
                    output.Write(MemoryMarshal.AsBytes(block.AsSpan(0,checked((int)(count*channels)))));
                    frames-=count;
                }
            return clip;
        }
        finally { view.SafeMemoryMappedViewHandle.ReleasePointer(); }
    }

    private static SoundCatalog Write(FileStream output,WaveSource[] sources,uint voices,ulong limit,CancellationToken cancel)
    {
        // Fully resident legacy recipes retain byte-identical CAUDIO01 output.
        bool aligned=sources.Any(x=>x.Storage!=SoundStorage.Resident);
        output.Position=Header;
        var block=new float[BlockBytes/sizeof(float)];
        var entries=new SoundClip[sources.Length];
        var flags=new long[sources.Length];
        ulong size=0,resident=0,mapped=0,identity=cosmic_sound_digest();
        for (int i=0;i<entries.Length;++i)
        {
            cancel.ThrowIfCancellationRequested();
            var source=sources[i];
            flags[i]=output.Position+20;
            ulong maximum=limit+SoundCatalog.MaxMappedBytes-size;
            if (source.Storage==SoundStorage.Resident) maximum=Math.Min(maximum,limit-resident);
            if (source.Storage==SoundStorage.Mapped) maximum=Math.Min(maximum,SoundCatalog.MaxMappedBytes-mapped);
            var clip=entries[i]=WriteClip(output,source,aligned,block,maximum,ref identity,cancel);
            size+=clip.DecodedBytes;
            if (source.Storage==SoundStorage.Resident) resident+=clip.DecodedBytes;
            if (source.Storage==SoundStorage.Mapped) mapped+=clip.DecodedBytes;
        }

        // Explicit choices take priority regardless of the IDs or selection
        // order. Admit automatic short clips in ID order while space remains.
        for (int i=0;i<entries.Length;++i)
        {
            ref var clip=ref entries[i];
            if (clip.Storage!=SoundStorage.Auto) continue;
            ulong bytes=clip.DecodedBytes;
            bool fits=bytes<=limit-resident, fitsFile=bytes<=SoundCatalog.MaxMappedBytes-mapped;
            if (fits && (bytes<SoundCatalog.AutoMapThreshold || !fitsFile))
            {
                clip=clip with { Storage=SoundStorage.Resident };
                resident+=bytes;
            }
            else if (fitsFile)
            {
                clip=clip with { Storage=SoundStorage.Mapped };
                mapped+=bytes;
                output.Position=flags[i];
                output.WriteByte(1);
            }
            else throw new InvalidDataException($"Sound {clip.Id} exceeds both remaining PCM budgets");
        }
        Span<byte> header=stackalloc byte[Header];
        (aligned ? "CAUDIO02"u8 : "CAUDIO01"u8).CopyTo(header);
        BinaryPrimitives.WriteUInt32LittleEndian(header[8..],SoundCatalog.Rate);
        BinaryPrimitives.WriteUInt32LittleEndian(header[12..],voices);
        BinaryPrimitives.WriteUInt32LittleEndian(header[16..],(uint)entries.Length);
        BinaryPrimitives.WriteUInt32LittleEndian(header[20..],0);
        BinaryPrimitives.WriteUInt64LittleEndian(header[24..],size);
        BinaryPrimitives.WriteUInt64LittleEndian(header[32..],identity);
        output.Position=0;
        output.Write(header);

        using var hash=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        output.Position=0;
        var buffer=MemoryMarshal.AsBytes(block.AsSpan());
        while (output.Position<output.Length)
        {
            var chunk=buffer[..(int)Math.Min(buffer.Length,output.Length-output.Position)];
            Read(output,chunk,cancel);
            hash.AppendData(chunk);
        }
        byte[] footer=hash.GetCurrentHash();
        output.Write(footer);
        hash.AppendData(footer);
        return new SoundCatalog(entries,voices,size,resident,identity,Convert.ToHexString(footer),
            Convert.ToHexStringLower(hash.GetHashAndReset()));
    }

    internal static SoundBank Open(string file,ulong limit,CancellationToken cancel)
    {
        cancel.ThrowIfCancellationRequested();
        using var input=Input(file);
        if (input.Length>SoundCatalog.MaxBankBytes) throw new InvalidDataException("Audio bank exceeds file limit");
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
        bool aligned=header[..8].SequenceEqual("CAUDIO02"u8);
        if ((!aligned && !header[..8].SequenceEqual("CAUDIO01"u8)) ||
            BinaryPrimitives.ReadUInt32LittleEndian(header[8..])!=SoundCatalog.Rate ||
            voices is 0 or > 1024 || count is 0 or > MaxCount ||
            BinaryPrimitives.ReadUInt32LittleEndian(header[20..])!=0 ||
            size>SoundCatalog.MaxDecodedBytes+(aligned ? SoundCatalog.MaxMappedBytes : 0) || size<4UL*count || size%4!=0)
            throw new InvalidDataException("Invalid audio bank header or decoded size");
        long extra=input.Length-Header-Footer-(long)size-count*Row;
        if (extra<count || extra>count*(aligned ? MaxName+1 : MaxName) || (aligned && input.Length%4!=0))
            throw new InvalidDataException("Inconsistent audio bank length");
        var handle=Create(limit);
        try
        {
            var entries=new SoundClip[count];
            ulong remaining=size,previous=0,resident=0,mapped=0;
            byte* verification=null;
            if (aligned) Check(cosmic_sound_map(handle,input.SafeFileHandle,(ulong)input.Length,out verification));
            Span<byte> row=stackalloc byte[Row];
            Span<byte> name=stackalloc byte[MaxName+1];
            for (int i=0;i<count;++i)
            {
                Consume(row);
                ulong id=BinaryPrimitives.ReadUInt64LittleEndian(row);
                uint frames=BinaryPrimitives.ReadUInt32LittleEndian(row[8..]);
                uint channels=BinaryPrimitives.ReadUInt32LittleEndian(row[12..]);
                uint length=BinaryPrimitives.ReadUInt32LittleEndian(row[16..]);
                var storage=(SoundStorage)BinaryPrimitives.ReadUInt32LittleEndian(row[20..]);
                if (id<=previous || frames==0 || channels is not (1 or 2) ||
                    length is 0 or > MaxName || (storage!=SoundStorage.Resident && (!aligned || storage!=SoundStorage.Mapped)))
                    throw new InvalidDataException("Invalid audio clip description");
                ulong bytes=(ulong)frames*channels*sizeof(float);
                if (bytes>remaining) throw new InvalidDataException("Audio clip exceeds declared storage");
                remaining-=bytes;
                previous=id;
                int padded=aligned ? ((int)length+3)&~3 : (int)length;
                Consume(name[..padded]);
                if (name[(int)length..padded].ContainsAnyExcept((byte)0))
                    throw new InvalidDataException("Invalid audio clip padding");
                string label=Utf8.GetString(name[..(int)length]);
                NameLength(label);
                entries[i]=new(id,label,frames,channels) { Storage=storage };
                if (storage==SoundStorage.Mapped)
                {
                    if (bytes>SoundCatalog.MaxMappedBytes-mapped || (ulong)input.Position+bytes>(ulong)input.Length-Footer)
                        throw new InvalidDataException("Mapped sound exceeds its file or budget");
                    mapped+=bytes;
                    long start=input.Position;
                    Check(cosmic_sound_mapped(handle,id,(ulong)start,frames,channels));
                    for (long offset=0;offset<(long)bytes;offset+=BlockBytes)
                    {
                        cancel.ThrowIfCancellationRequested();
                        int part=(int)Math.Min(BlockBytes,(long)bytes-offset);
                        hash.AppendData(new ReadOnlySpan<byte>(verification+start+offset,part));
                    }
                    input.Position=start+(long)bytes;
                }
                else
                {
                    if (bytes>limit-resident)
                        throw new InvalidDataException($"Resident audio exceeds the configured {limit} byte budget");
                    resident+=bytes;
                    Check(cosmic_sound_buffer(handle,id,frames,channels,out float* pcm));
                    Consume(new Span<byte>(pcm,checked((int)bytes)));
                    Check(cosmic_sound_commit(handle));
                }
            }
            Span<byte> footer=stackalloc byte[Footer];
            input.ReadExactly(footer);
            if (remaining!=0 || input.ReadByte()!=-1 || !CryptographicOperations.FixedTimeEquals(hash.GetCurrentHash(),footer))
                throw new InvalidDataException("Audio bank checksum or length mismatch");
            Check(cosmic_sound_finish(handle,out ulong actual));
            if (actual!=expected) throw new InvalidDataException("Audio sample identity mismatch");
            cancel.ThrowIfCancellationRequested();
            hash.AppendData(footer);
            return new SoundBank(handle,new SoundCatalog(entries,voices,size,resident,actual,Convert.ToHexString(footer),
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
