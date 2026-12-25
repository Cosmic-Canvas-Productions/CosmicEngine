using System.Buffers;
using System.IO.Enumeration;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using Microsoft.Win32.SafeHandles;

namespace Cosmic.Studio;

internal sealed record PreviewPolicy(Guid Store,string Parent,string Secret,bool Automatic,long Limit,long KeepFree,
    string[] Pins,long Version);
internal sealed record PreviewEntry(string Key,long Bytes,string Status,string? Identity,long Date);
internal sealed record PreviewReport(Guid Store,long Version,bool Automatic,long Limit,long Reserve,long Free,
    long Occupied,long Pinned,long Active,long Reclaimable,long Other,PreviewEntry[] Entries);
internal sealed record TrimReceipt(long Requested,long Reclaimed,int Removed,int Skipped,long Shortfall);
internal sealed record PreviewRead(byte[] Bgra,FileStream? Lease,int RasterSide=PreviewStore.Side,bool Cached=false):IDisposable
{
    public void Dispose()=>Lease?.Dispose();
}

// Only this optional derivative store supports cleanup. Source art, package
// downloads, recovery data, the project import cache and builds never enter
// the candidate list. A live image holds a deny-delete lease across processes.
internal sealed partial class PreviewStore
{
    private readonly string file;
    private readonly DiskBudget budget;
    private readonly Func<string,bool> regenerable;
    private readonly object gate=new();
    private const int Header=8+16+32+4;
    private const int Signature=32;
    internal const int Side=152;
    private const int Size=Side*Side*4+Header+Signature;
    internal const long DefaultLimit=256L<<20;
    private static ReadOnlySpan<byte> Magic=>"COSIMG01"u8;
    private static string Root(PreviewPolicy p)=>Path.Combine(p.Parent,"CosmicPreviews-"+p.Store.ToString("N"));
    internal string Location=>Root(Policy);
    internal PreviewPolicy Policy=>Read();

    internal PreviewStore(string profile,DiskBudget disk,Func<string,bool> regenerate,bool create=true)
    {
        file=Path.Combine(profile,"PreviewPolicy.json");
        budget=disk;
        regenerable=regenerate;
        if (create && !Path.Exists(file))
        {
            Directory.CreateDirectory(profile);
            using var guard=Guard();
            if (!Path.Exists(file)) NewLocation(profile);
        }
        budget.KeepFree=Read().KeepFree;
    }
    private FileStream Guard()=>new(file+".cosmic-lock",FileMode.CreateNew,FileAccess.Write,FileShare.None,
        1,FileOptions.DeleteOnClose);
    private static void Plain(string directory)
    {
        var path=new DirectoryInfo(Path.GetFullPath(directory));
        if (path.FullName.StartsWith(@"\\",StringComparison.Ordinal) ||
            new DriveInfo(path.Root.FullName).DriveType!=DriveType.Fixed)
            throw new IOException("Choose a local fixed drive for preview storage.");
        for (;path!=null;path=path.Parent)
            if (!path.Exists || (path.Attributes&FileAttributes.ReparsePoint)!=0)
                throw new IOException("The preview path must be a regular directory without links.");
    }
    private PreviewPolicy Read()
    {
        var p=StudioProfile.Read<PreviewPolicy>(file) ?? throw new IOException("Preview storage has not been initialized.");
        if (p.Store==Guid.Empty || p.Parent==null || !Path.IsPathFullyQualified(p.Parent) ||
            !Key(p.Secret) || p.Pins is not {Length:<=16384} || p.Pins.Any(x=>!Key(x)) ||
            p.Version<1 || p.Limit is <1 or >1L<<40 || p.KeepFree is <0 or >1L<<50)
            throw new InvalidDataException("Invalid preview preferences. Disk caching is disabled.");
        Plain(Root(p));
        return p;
    }
    private static bool Key(string? text)=>text is {Length:64} && text.All(char.IsAsciiHexDigitUpper);
    internal static string Hash(string input)=>Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(input)));
    private static string Entry(PreviewPolicy p,string key)=>Key(key) ? Path.Combine(Root(p),key+".cthumb") :
        throw new ArgumentException("Expected a complete preview identifier.");

    private void NewLocation(string parent)
    {
        Plain(parent);
        var p=new PreviewPolicy(Guid.NewGuid(),Path.GetFullPath(parent),Convert.ToHexString(RandomNumberGenerator.GetBytes(32)),
            false,DefaultLimit,budget.KeepFree,[],1);
        if (Path.Exists(Root(p))) throw new IOException("The cache destination already exists.");
        Directory.CreateDirectory(Root(p));
        Plain(Root(p));
        StudioProfile.Store(file,p);
    }
    internal void Relocate(string directory,string? project)
    {
        lock (gate)
        {
            Plain(directory);
            if (project!=null)
            {
                string relative=Path.GetRelativePath(project,directory);
                if (!Path.IsPathFullyQualified(relative) && relative!=".." &&
                    !relative.StartsWith(".."+Path.DirectorySeparatorChar,StringComparison.Ordinal))
                    throw new IOException("Choose a cache location outside the project.");
            }
            using var guard=Guard();
            NewLocation(directory);
        }
    }
    private void Change(Func<PreviewPolicy,PreviewPolicy> update)
    {
        lock (gate)
        {
            using var guard=Guard();
            var old=Read();
            var next=update(old) with {Version=checked(old.Version+1)};
            StudioProfile.Store(file,next);
            budget.KeepFree=next.KeepFree;
        }
    }
    internal void Configure(Guid store,bool automatic,long limit,long reserve)
    {
        if (limit is <1 or >1L<<40 || reserve is <0 or >1L<<50) throw new ArgumentOutOfRangeException(nameof(limit));
        Change(p=>p.Store==store ? p with {Automatic=automatic,Limit=limit,KeepFree=reserve} :
            throw new IOException("The cache location changed. Review it again."));
    }
    internal void Pin(Guid store,string key,bool value)
    {
        Change(p=>
        {
            if (p.Store!=store || !Key(key)) throw new IOException("The preview location or entry changed.");
            var keys=new HashSet<string>(p.Pins);
            if (value) keys.Add(key); else keys.Remove(key);
            if (keys.Count>16384) throw new IOException("Preview pin limit reached.");
            return p with {Pins=keys.Order(StringComparer.Ordinal).ToArray()};
        });
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Information
    {
        public uint Attributes,CreatedLow,CreatedHigh,AccessLow,AccessHigh,WriteLow,WriteHigh,Volume,
            SizeHigh,SizeLow,Links,IndexHigh,IndexLow;
        internal readonly string Identity=>$"{Volume:X8}{IndexHigh:X8}{IndexLow:X8}{CreatedHigh:X8}{CreatedLow:X8}{WriteHigh:X8}{WriteLow:X8}";
    }
    [LibraryImport("kernel32.dll",EntryPoint="CreateFileW",StringMarshalling=StringMarshalling.Utf16,SetLastError=true)]
    private static partial SafeFileHandle OpenFile(string path,uint access,uint share,nint security,uint creation,uint flags,nint template);
    [LibraryImport("kernel32.dll",SetLastError=true)]
    private static partial int GetFileInformationByHandle(SafeFileHandle file,out Information info);
    [LibraryImport("kernel32.dll",SetLastError=true)]
    private static partial int SetFileInformationByHandle(SafeFileHandle file,int kind,ref uint value,uint length);
    [LibraryImport("kernel32.dll",EntryPoint="GetFinalPathNameByHandleW",SetLastError=true)]
    private static unsafe partial uint FinalName(SafeFileHandle file,char* path,uint capacity,uint flags);

    private static unsafe FileStream? Open(string path,bool exclusive,out Information info)
    {
        info=default;
        // OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT. No creation, truncation,
        // link traversal or delete-by-path. Check identity on the held handle.
        var handle=OpenFile(path,exclusive ? 0x80010000u : 0x80000000u,exclusive ? 0u : 1u,0,3,0x00200000,0);
        if (handle.IsInvalid) {handle.Dispose();return null;}
        try
        {
            Span<char> buffer=stackalloc char[4096];
            uint n;
            fixed (char* start=buffer) n=FinalName(handle,start,(uint)buffer.Length,0);
            if (n<5 || n>=buffer.Length || !buffer[..(int)n].Equals((@"\\?\"+path).AsSpan(),StringComparison.OrdinalIgnoreCase) ||
                GetFileInformationByHandle(handle,out info)==0 || info.Links!=1 || (info.Attributes&0x410)!=0 ||
                info.SizeHigh!=0 || info.SizeLow!=Size) throw new IOException("Unrecognized or linked preview file.");
            return new FileStream(handle,FileAccess.Read);
        }
        catch {handle.Dispose();throw;}
    }
    private static int Verify(FileStream input,PreviewPolicy p,string key,Span<byte> pixels=default)
    {
        byte[] buffer=ArrayPool<byte>.Shared.Rent(Size);
        try
        {
            Span<byte> bytes=buffer.AsSpan(0,Size);
            input.ReadExactly(bytes);
            Span<byte> signature=stackalloc byte[Signature];
            HMACSHA256.HashData(Convert.FromHexString(p.Secret),bytes[..^Signature],signature);
            int rasterSide=BitConverter.ToInt32(bytes.Slice(56,4));
            if (!bytes[..8].SequenceEqual(Magic) || new Guid(bytes.Slice(8,16))!=p.Store ||
                !bytes.Slice(24,32).SequenceEqual(Convert.FromHexString(key)) || rasterSide is <32 or >Side ||
                !CryptographicOperations.FixedTimeEquals(bytes[^Signature..],signature))
                throw new InvalidDataException("Unrecognized thumbnail fingerprint.");
            if (!pixels.IsEmpty) bytes[Header..^Signature].CopyTo(pixels);
            return rasterSide;
        }
        finally {ArrayPool<byte>.Shared.Return(buffer,clearArray:true);}
    }
    internal PreviewRead? TryRead(string key,bool cached=true)
    {
        var p=Read();
        var input=Open(Entry(p,key),false,out _);
        if (input==null) return null;
        try
        {
            byte[] pixels=GC.AllocateUninitializedArray<byte>(Size-Header-Signature);
            return new(pixels,input,Verify(input,p,key,pixels),cached);
        }
        catch {input.Dispose();throw;}
    }

    // Check inside the profile's writer lease. Another Studio may have filled
    // the same cache since our last write. Only read directory metadata here.
    private static bool HasRoom(PreviewPolicy p)
    {
        long left=p.Limit-Size;
        if (left<0) return false;
        int count=0;
        var lengths=new FileSystemEnumerable<long>(Root(p),static (ref FileSystemEntry entry)=>
            entry.IsDirectory || (entry.Attributes&FileAttributes.ReparsePoint)!=0 ? 0 : entry.Length,
            new EnumerationOptions{AttributesToSkip=0,IgnoreInaccessible=false});
        foreach (long bytes in lengths)
        {
            if (++count>=50000 || bytes>left) return false;
            left-=bytes;
        }
        return true;
    }

    private Guid waitingStore;
    private long waitingVersion,retryAfter;
    internal bool Store(string key,byte[] pixels,int rasterSide=Side)
    {
        if (pixels.Length!=Side*Side*4 || rasterSide is <32 or >Side) throw new ArgumentException("Mismatched thumbnail size.");
        lock (gate)
        {
            var p=Read();
            string path=Entry(p,key);
            for (int attempt=0;attempt<2;attempt++)
            {
                using (var guard=Guard())
                {
                    var current=Read();
                    if (p.Store!=current.Store || p.Version!=current.Version || Path.Exists(path)) return false;
                    if (HasRoom(p))
                    {
                        using var reservation=budget.Reserve(path,Size,p.KeepFree);
                        Publish(p,key,path,pixels,rasterSide);
                        return true;
                    }
                }
                if (!p.Automatic || attempt!=0 || p.Limit<Size ||
                    (p.Store==waitingStore && p.Version==waitingVersion && Environment.TickCount64<retryAfter))
                    return false;
                var preview=Scan();
                if (!preview.Automatic || p.Store!=preview.Store || p.Version!=preview.Version) return false;
                long target=Math.Min((32L<<20)/Size*Size,Math.Max(0,preview.Occupied+Size-p.Limit*3/4));
                var receipt=Clean(preview,target,true);
                Trimmed?.Invoke(receipt);
                // If only protected entries remain, skip optional caching
                // instead of hashing the entire directory for every tile.
                if (receipt.Shortfall>0)
                {
                    waitingStore=p.Store;
                    waitingVersion=p.Version;
                    retryAfter=Environment.TickCount64+30000;
                }
            }
            return false;
        }
    }

    private static void Publish(PreviewPolicy p,string key,string path,byte[] pixels,int rasterSide)
    {
        byte[] buffer=ArrayPool<byte>.Shared.Rent(Size);
        try
        {
            Span<byte> data=buffer.AsSpan(0,Size);
            Magic.CopyTo(data);
            p.Store.TryWriteBytes(data.Slice(8,16));
            Convert.FromHexString(key).CopyTo(data[24..]);
            BitConverter.TryWriteBytes(data.Slice(56,4),rasterSide);
            pixels.CopyTo(data[Header..]);
            HMACSHA256.HashData(Convert.FromHexString(p.Secret),data[..^Signature],data[^Signature..]);
            string temp=Path.Combine(Root(p),"."+Guid.NewGuid().ToString("N")+".part");
            using (var stream=new FileStream(temp,FileMode.CreateNew,FileAccess.Write,FileShare.None))
            {
                stream.Write(data);
                stream.Flush(true);
            }
            File.Move(temp,path);
        }
        finally {ArrayPool<byte>.Shared.Return(buffer,clearArray:true);}
    }
    internal event Action<TrimReceipt>? Trimmed;
    internal PreviewReport Scan(CancellationToken cancel=default)
    {
        var p=Read();
        var directory=Root(p);
        var pins=new HashSet<string>(p.Pins);
        var rows=new List<PreviewEntry>();
        long total=0,pinned=0,active=0,available=0;
        foreach (var path in Directory.EnumerateFiles(directory))
        {
            cancel.ThrowIfCancellationRequested();
            if (rows.Count==50000) throw new IOException("More than 50,000 entries. Automatic cleanup is suspended.");
            var info=new FileInfo(path);
            if (!info.Exists) continue;
            bool plain=(info.Attributes&FileAttributes.ReparsePoint)==0;
            long length=plain ? info.Length : 0;
            total+=length;
            string key=Path.GetFileNameWithoutExtension(path);
            string status="Protected";
            string? identity=null;
            if (plain && Key(key) && path==Entry(p,key) && length==Size)
            {
                try
                {
                    using (var input=Open(path,false,out var fingerprint))
                    {
                        if (input==null) throw new IOException();
                        Verify(input,p,key);
                        identity=fingerprint.Identity;
                    }
                    if (pins.Contains(key)) {status="Pinned";pinned+=length;}
                    else
                    {
                        using var exclusive=Open(path,true,out _);
                        if (exclusive==null) {status="Active";active+=length;}
                        else if (regenerable(key)) {status="Available";available+=length;}
                        else status="Inputs unavailable";
                    }
                }
                catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException) { }
            }
            rows.Add(new(key,length,status,identity,info.LastWriteTimeUtc.Ticks));
        }
        var free=new DriveInfo(Path.GetPathRoot(directory)!).AvailableFreeSpace;
        return new(p.Store,p.Version,p.Automatic,p.Limit,p.KeepFree,free,total,pinned,active,available,
            total-pinned-active-available,rows.OrderBy(x=>x.Date).ToArray());
    }
    internal TrimReceipt Clean(PreviewReport preview,long bytes,bool automatic=false,CancellationToken cancel=default)
    {
        if (bytes<0) throw new ArgumentOutOfRangeException(nameof(bytes));
        lock (gate)
        {
            using var guard=Guard();
            var p=Read();
            if (p.Store!=preview.Store || p.Version!=preview.Version || automatic && (!p.Automatic || !preview.Automatic))
                throw new InvalidOperationException("The location, pins or consent changed. Preview the cache again.");
            long reclaimed=0;
            int removed=0,skipped=0;
            foreach (var row in preview.Entries)
            {
                if (reclaimed>=bytes || cancel.IsCancellationRequested) break;
                if (row.Status!="Available" || row.Identity==null) continue;
                try
                {
                    if (p.Pins.Contains(row.Key) || !regenerable(row.Key)) {++skipped;continue;}
                    using var input=Open(Entry(p,row.Key),true,out var fingerprint);
                    if (input==null || fingerprint.Identity!=row.Identity) {++skipped;continue;}
                    Verify(input,p,row.Key);
                    uint delete=1;
                    if (cancel.IsCancellationRequested || !regenerable(row.Key) ||
                        SetFileInformationByHandle(input.SafeFileHandle,4,ref delete,4)==0) {++skipped;continue;}
                    ++removed;
                    reclaimed+=Size;
                }
                catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException) {++skipped;}
            }
            return new(bytes,reclaimed,removed,skipped,Math.Max(0,bytes-reclaimed));
        }
    }
}
