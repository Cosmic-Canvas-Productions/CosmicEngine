using System.IO.MemoryMappedFiles;

namespace Cosmic.Studio;

// Snapshots must survive source replacement, a closed native project and undo.
// A large snapshot has a private, preallocated file. Views live for one copy,
// decode or write, so keeping a graph open does not pin the files in memory.
internal sealed class GraphImage : IDisposable
{
    private readonly byte[]? inline;
    private readonly MemoryMappedFile? backing;
    internal int Length {get;}
    internal long ResidentBytes=>inline?.LongLength ?? 0;
    internal GraphImage(byte[] bytes) {inline=bytes;Length=bytes.Length;}
    private GraphImage(MemoryMappedFile file,int length) {backing=file;Length=length;}

    private static unsafe T Access<T>(MemoryMappedFile file,int length,bool write,Func<Span<byte>,T> action)
    {
        using var view=file.CreateViewAccessor(0,length,write ? MemoryMappedFileAccess.ReadWrite : MemoryMappedFileAccess.Read);
        byte* address=null;
        view.SafeMemoryMappedViewHandle.AcquirePointer(ref address);
        try
        {
            var result=action(new Span<byte>(address+view.PointerOffset,length));
            if (write) view.Flush();
            return result;
        }
        finally {view.SafeMemoryMappedViewHandle.ReleasePointer();}
    }
    internal T Read<T>(Func<ReadOnlySpan<byte>,T> action)=>inline!=null ? action(inline) :
        Access(backing!,Length,false,span=>action(span));
    public void Dispose()=>backing?.Dispose();
    // A canceled export must not leave a partial image at a shared
    // digest path, where a later retry would find a corrupt input.
    internal static void WriteNew(string path,ReadOnlySpan<byte> bytes,CancellationToken cancel)
    {
        string temporary=Path.Combine(Path.GetDirectoryName(path)!,Guid.NewGuid().ToString("N")+".tmp");
        bool owned=false;
        try
        {
            using (var file=new FileStream(temporary,FileMode.CreateNew,FileAccess.Write,FileShare.None))
            {
                owned=true;
                while (!bytes.IsEmpty)
                {
                    cancel.ThrowIfCancellationRequested();
                    int size=Math.Min(bytes.Length,1<<20);
                    file.Write(bytes[..size]);
                    bytes=bytes[size..];
                }
                file.Flush(true);
            }
            cancel.ThrowIfCancellationRequested();
            File.Move(temporary,path,overwrite:false);
            owned=false;
        }
        finally
        {
            if (owned)
            {
                try {File.Delete(temporary);}
                catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
                {Console.Error.WriteLine($"Unable to remove temporary material output {temporary}. {ex.Message}");}
            }
        }
    }

    internal static GraphImage Snapshot(int length,bool keepInline,Action<Span<byte>> copy,DiskBudget space,string? scratch)
    {
        if (keepInline)
        {
            var data=GC.AllocateUninitializedArray<byte>(length);
            copy(data);
            return new(data);
        }
        string path=Path.Combine(scratch ?? Path.GetTempPath(),"CosmicMap-"+Guid.NewGuid().ToString("N")+".tmp");
        using var ticket=space.Reserve(path,length);
        var file=new FileStream(path,new FileStreamOptions
        {
            Access=FileAccess.ReadWrite,Mode=FileMode.CreateNew,Share=FileShare.None,
            Options=FileOptions.DeleteOnClose,PreallocationSize=length,BufferSize=1
        });
        MemoryMappedFile? mapped=null;
        try
        {
            file.SetLength(length);
            mapped=MemoryMappedFile.CreateFromFile(file,null,length,MemoryMappedFileAccess.ReadWrite,
                HandleInheritability.None,leaveOpen:false);
            Access(mapped,length,true,span=>{copy(span);return true;});
            return new(mapped,length);
        }
        catch
        {
            mapped?.Dispose();
            file.Dispose();
            throw;
        }
    }
}

// One load owns every new snapshot until the complete set is handed off.
// Explicit byte quotas apply to distinct logical images, independent of where
// they are stored. The editor's memory budget applies to resident bytes only.
internal sealed class GraphInputs(long available=long.MaxValue,DiskBudget? space=null,long resident=0,string? scratch=null) : IDisposable
{
    private const int InlineImage=8<<20;
    private static readonly long InlineLimit=Math.Min(64L<<20,GraphLibrary.MapLimit/4);
    private static readonly DiskBudget Scratch=new();
    private readonly Dictionary<string,GraphMap> maps=[];
    internal Dictionary<string,GraphMap> Maps=>maps;
    private bool transferred;
    private long remaining=available,used=resident;
    internal Dictionary<string,GraphMap> Take()
    {
        transferred=true;
        return maps;
    }
    public void Dispose()
    {
        if (!transferred) foreach (var map in maps.Values) map.Dispose();
    }
    internal GraphMap Add(GraphMap image)
    {
        if (maps.TryGetValue(image.Digest,out var prior))
        {
            if (prior!=image) image.Dispose();
            return prior;
        }
        if (image.Bytes>remaining || image.ResidentBytes>GraphLibrary.MapLimit-used)
        {
            image.Dispose();
            throw new InvalidDataException("A material input exceeds the available graph budget.");
        }
        remaining-=image.Bytes;
        used+=image.ResidentBytes;
        maps.Add(image.Digest,image);
        return image;
    }
    internal GraphMap Capture(long bytes,bool source,Action<Span<byte>> copy,CancellationToken cancel)
    {
        cancel.ThrowIfCancellationRequested();
        // The native owner table aliases identical allocations. Two other
        // files can still contain the same bytes and count only once.
        if (bytes is <8 or >GraphMap.MaximumEncodedBytes ||
            bytes>remaining && !maps.Values.Any(map=>map.EncodedBytes==bytes))
            throw new InvalidDataException($"Use an image within the graph budget and at most {GraphMap.MaximumEncodedMiB} MiB.");
        long allowance=Math.Max(0,InlineLimit-used);
        var image=GraphImage.Snapshot((int)bytes,bytes<=Math.Min(InlineImage,allowance),copy,space ?? Scratch,scratch);
        try
        {
            cancel.ThrowIfCancellationRequested();
            var map=image.Read(data=>new GraphMap(image,data,source,allowance));
            cancel.ThrowIfCancellationRequested();
            return Add(map);
        }
        catch {image.Dispose();throw;}
    }
    internal GraphMap Read(string path,bool source,CancellationToken cancel)
    {
        using var input=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.Read);
        return Capture(input.Length,source,span=>
        {
            while (!span.IsEmpty)
            {
                cancel.ThrowIfCancellationRequested();
                int size=Math.Min(span.Length,1<<20);
                input.ReadExactly(span[..size]);
                span=span[size..];
            }
        },cancel);
    }
}
