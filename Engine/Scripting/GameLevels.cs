using System.Collections.ObjectModel;
using System.Globalization;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Cosmic;

/// <summary>A registered gameplay scene. Zero always means the initial play document.</summary>
public sealed record GameLevel(uint Id,string Name);

/// <summary>Result visible on the next script callback after an entry request.</summary>
public enum LevelResult { None, Entered, LoadFailed, StartupFailed, CleanupFailed }

/// <summary>
/// Issue at most one scene change per committed fixed step. Preparation can
/// start earlier. Worker completion time never controls gameplay decisions.
/// </summary>
public readonly ref struct LevelControl
{
    private readonly LevelActions? actions;
    private readonly bool fixedStep;
    internal LevelControl(LevelActions? source,LogPhase phase)
    {
        actions=source;
        fixedStep=phase is LogPhase.FixedUpdate or LogPhase.AfterPhysics;
    }

    public bool Enabled => actions!=null;
    public uint Current => actions?.Current ?? 0;
    public uint? Pending => actions?.Pending;
    public uint? LastTarget => actions?.LastTarget;
    public LevelResult Result => actions?.Result ?? LevelResult.None;
    public bool Contains(uint id) => actions?.Library.Contains(id)==true;
    /// <summary>Whether travel from the current level to this destination is permitted.</summary>
    public bool CanEnter(uint id) => actions?.CanEnter(id)==true;
    /// <summary>The winning entry priority during this callback batch, or null during prefetch.</summary>
    public int? EntryPriority => actions?.EntryPriority;

    /// <summary>
    /// Begin loading after this callback batch succeeds. Repeating the same
    /// request shares the one pending job. No game code runs on its worker.
    /// </summary>
    public bool TryPrepare(uint id) => actions?.Queue(id,false)==true;

    /// <summary>Redirect a speculative load. Committed entry requests take precedence.</summary>
    public bool TryReplacePrefetch(uint id) => actions?.Queue(id,false,replace:true)==true;

    /// <summary>
    /// Change levels after this fixed tick commits. The host can wait at
    /// that boundary if preparation is late. A true return accepts the
    /// request. Inspect Result in the next callback for its outcome.
    /// </summary>
    public bool TryEnter(uint id) => fixedStep && actions?.Queue(id,true)==true;

    /// <summary>
    /// Redirect a prefetch or supersede a lower priority entry this step.
    /// The first request wins ties. The single-argument overload has priority zero.
    /// A later request can supersede an accepted entry until the step commits.
    /// </summary>
    public bool TryEnter(uint id,int priority) => fixedStep && actions?.Queue(id,true,true,priority)==true;

    /// <summary>Withdraw a prefetch that has no entry request yet.</summary>
    public bool TryCancel() => actions?.Cancel()==true;
}

// One control block per generation. No script sees the loader, filesystem,
// timer or another world's request. A rejected candidate never becomes live.
internal sealed class LevelActions(LevelLibrary library,uint current,ulong origin)
{
    internal LevelLibrary Library { get; }=library;
    internal uint Current { get; }=current;
    internal ulong Origin { get; }=origin;
    internal uint? Pending { get; private set; }
    internal uint? LastTarget { get; set; }
    internal LevelResult Result { get; set; }
    internal LevelIntent Intent { get; private set; }
    internal int? EntryPriority { get; private set; }
    internal bool CanEnter(uint id)=>Library.Allows(Current,id);

    internal bool Queue(uint id,bool enter,bool replace=false,int priority=0)
    {
        if (Intent==LevelIntent.Cancel || !CanEnter(id) ||
            (Intent==LevelIntent.Enter && (!replace || !enter || priority<=EntryPriority)) ||
            (!replace && Pending.HasValue && Pending!=id)) return false;
        if (enter)
        {
            Intent=LevelIntent.Enter;
            EntryPriority=priority;
        }
        else if (Pending!=id) Intent=LevelIntent.Prepare;
        Pending=id;
        return true;
    }

    internal bool Cancel()
    {
        if (Intent==LevelIntent.Enter || !Pending.HasValue) return false;
        Intent=LevelIntent.Cancel;
        Pending=null;
        return true;
    }

    internal LevelIntent Consume()
    {
        var result=Intent;
        Intent=LevelIntent.None;
        EntryPriority=null;
        if (result==LevelIntent.Enter) Pending=null;
        return result;
    }
}

internal enum LevelIntent { None, Prepare, Enter, Cancel }

// Only IDs cross the script boundary. The manifest contains display names,
// never paths. The optional digest pins immutable, exported level bytes.
internal sealed class LevelLibrary
{
    internal const string Manifest="Game.levels.json";
    internal const string Folder="Levels";
    internal const int MaximumLevels=128;
    internal const int MaximumManifestBytes=65536;
    // Canonical exports add a digest for every entry and escape non-ASCII names.
    internal const int MaximumPackedBytes=128*1024;
    internal const uint External=uint.MaxValue;
    internal sealed record Entry(uint Id,string Name,
        [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] string? Sha256=null);
    internal sealed record Route(uint From,uint[] To);
    internal sealed record Index(int CosmicLevels,Entry[] Levels,
        [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] Route[]? Routes=null);
    internal static readonly JsonSerializerOptions Format=new()
    {
        PropertyNamingPolicy=JsonNamingPolicy.CamelCase,WriteIndented=true,MaxDepth=5,
        RespectNullableAnnotations=true,RespectRequiredConstructorParameters=true,AllowDuplicateProperties=false,
        UnmappedMemberHandling=JsonUnmappedMemberHandling.Disallow
    };

    internal readonly string Root;
    internal readonly string Digest;
    internal readonly ReadOnlyCollection<GameLevel> Levels;
    private readonly Dictionary<uint,Entry> entries;
    private readonly Dictionary<uint,int>? ordinals;
    private readonly byte[]? edges;
    internal ReadOnlySpan<byte> Edges=>edges;
    internal Index Publish(Entry[] items)
    {
        if (edges==null) return new(1,items);
        // A newly registered scene in a restricted graph starts disconnected.
        // A rename or reordering must preserve the existing directed edges.
        var ids=items.Select(x=>x.Id).Prepend(0u).ToArray();
        return new(2,items,ids.Select(from=>new Route(from,ids.Where(to=>Allows(from,to)).ToArray())).ToArray());
    }

    private LevelLibrary(string root,string digest,Index data)
    {
        Root=root;
        Digest=digest;
        if (data.CosmicLevels is not (1 or 2) || (data.CosmicLevels==2)!=(data.Routes!=null) ||
            data.Levels is not { Length:>0 and <=MaximumLevels })
            throw new InvalidDataException("Expected 1 to 128 levels, version 1 without routes or version 2 with routes");
        // The first successful lookup may happen inside FixedUpdate on
        // a game with no prefetch. Bind the value-type comparer while
        // opening the index so lazy generic setup stays outside that tick.
        entries=new(data.Levels.Length,EqualityComparer<uint>.Default);
        HashSet<string> names=new(StringComparer.OrdinalIgnoreCase) { "Start" };
        var list=new GameLevel[data.Levels.Length];
        for (int i=0;i<list.Length;++i)
        {
            var item=data.Levels[i];
            if (item==null || item.Id is 0 or External || !entries.TryAdd(item.Id,item) ||
                string.IsNullOrWhiteSpace(item.Name) || item.Name.Length>80 || item.Name.Trim()!=item.Name ||
                item.Name.Any(char.IsControl) || !names.Add(item.Name) ||
                (item.Sha256!=null && (item.Sha256.Length!=64 || !item.Sha256.All(char.IsAsciiHexDigit))))
                throw new InvalidDataException($"Invalid or duplicate level at index {i}");
            list[i]=new(item.Id,item.Name);
        }
        Levels=Array.AsReadOnly(list);
        if (data.Routes is not { } routes) return;
        int count=list.Length+1;
        ordinals=new(count) { [0]=0 };
        for (int i=0;i<list.Length;++i) ordinals.Add(list[i].Id,i+1);
        edges=new byte[count*count];
        var sources=new HashSet<uint>();
        foreach (var route in routes)
        {
            if (route?.To==null || !ordinals.TryGetValue(route.From,out int from) || !sources.Add(route.From))
                throw new InvalidDataException("Unknown or duplicate level route origin");
            foreach (uint id in route.To)
            {
                if (!ordinals.TryGetValue(id,out int to) || edges[from*count+to]!=0)
                    throw new InvalidDataException($"Unknown or duplicate destination {id} from level {route.From}");
                edges[from*count+to]=1;
            }
        }
        if (sources.Count!=count) throw new InvalidDataException("List routes for every level, including Start (0)");
    }

    internal static string Leaf(uint id) => id.ToString(CultureInfo.InvariantCulture)+".scene.json";
    internal bool Contains(uint id) => id==0 || entries.ContainsKey(id);
    internal bool Allows(uint from,uint to) => edges==null ? Contains(to) && (from==External || Contains(from)) :
        ordinals!.TryGetValue(from,out int source) && ordinals.TryGetValue(to,out int target) &&
        edges[source*ordinals.Count+target]!=0;
    internal Entry Get(uint id) => entries[id];
    internal string FileName(uint id) => id==0 ? Path.Combine(Root,"Game.scene.json") :
        Path.Combine(Root,Folder,Leaf(id));

    // Construct the exact bytes that will be installed. The immutable
    // object and its digest can be published together after the file move.
    internal static (LevelLibrary Library,byte[] Bytes) Encode(string root,Entry[] levels,LevelLibrary? previous=null)
    {
        if (levels.Length is 0 or >MaximumLevels)
            throw new InvalidDataException("A version 1 level list needs 1 to 128 entries");
        var data=previous?.Publish(levels) ?? new Index(1,levels);
        byte[] bytes=JsonSerializer.SerializeToUtf8Bytes(data,Format);
        if (bytes.Length>MaximumManifestBytes) throw new InvalidDataException("Level list exceeds input limits");
        string digest=Convert.ToHexStringLower(System.Security.Cryptography.SHA256.HashData(bytes));
        return (new(root,digest,data),bytes);
    }

    internal static void Regular(string path,bool directory=false)
    {
        if ((File.GetAttributes(path)&(FileAttributes.ReparsePoint|FileAttributes.Directory))!=
            (directory ? FileAttributes.Directory : 0))
            throw new InvalidDataException("Choose a regular level source");
    }

    internal static LevelLibrary? Discover(string root,bool packed=false)
    {
        string path=Path.Combine(root,Manifest);
        try { Regular(path); }
        catch (FileNotFoundException) { return null; }
        using var file=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.Read|FileShare.Delete);
        if (file.Length<1 || file.Length>(packed ? MaximumPackedBytes : MaximumManifestBytes))
            throw new InvalidDataException("Level list exceeds input limits");
        var bytes=GC.AllocateUninitializedArray<byte>((int)file.Length);
        file.ReadExactly(bytes);
        if (file.Length!=bytes.Length) throw new IOException("Level list changed while reading");
        string digest=Convert.ToHexStringLower(System.Security.Cryptography.SHA256.HashData(bytes));
        try
        {
            return new(root,digest,JsonSerializer.Deserialize<Index>(bytes,Format)
                ?? throw new InvalidDataException("Missing level list"));
        }
        catch (JsonException error) { throw new InvalidDataException("Invalid level list",error); }
    }
}
