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

    /// <summary>
    /// Begin loading after this callback batch succeeds. Repeating the same
    /// request shares the one pending job. No game code runs on its worker.
    /// </summary>
    public bool TryPrepare(uint id) => actions?.Queue(id,false)==true;

    /// <summary>
    /// Change levels after this fixed tick commits. The host can wait at
    /// that boundary if preparation is late. A true return accepts the
    /// request. Inspect Result in the next callback for its outcome.
    /// </summary>
    public bool TryEnter(uint id) => fixedStep && actions?.Queue(id,true)==true;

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

    internal bool Queue(uint id,bool enter)
    {
        if (Intent is LevelIntent.Enter or LevelIntent.Cancel || !Library.Contains(id) ||
            (Pending.HasValue && Pending!=id)) return false;
        if (enter) Intent=LevelIntent.Enter;
        else if (!Pending.HasValue) Intent=LevelIntent.Prepare;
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
    internal sealed record Index(int CosmicLevels,Entry[] Levels);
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

    private LevelLibrary(string root,string digest,Index data)
    {
        Root=root;
        Digest=digest;
        if (data.CosmicLevels!=1 || data.Levels is not { Length:>0 and <=MaximumLevels })
            throw new InvalidDataException("A version 1 level list needs 1 to 128 entries");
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
    }

    internal static string Leaf(uint id) => id.ToString(CultureInfo.InvariantCulture)+".scene.json";
    internal bool Contains(uint id) => id==0 || entries.ContainsKey(id);
    internal Entry Get(uint id) => entries[id];
    internal string FileName(uint id) => id==0 ? Path.Combine(Root,"Game.scene.json") :
        Path.Combine(Root,Folder,Leaf(id));

    // Construct the exact bytes that will be installed. The immutable
    // object and its digest can be published together after the file move.
    internal static (LevelLibrary Library,byte[] Bytes) Encode(string root,Entry[] levels)
    {
        if (levels.Length is 0 or >MaximumLevels)
            throw new InvalidDataException("A version 1 level list needs 1 to 128 entries");
        var data=new Index(1,levels);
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
