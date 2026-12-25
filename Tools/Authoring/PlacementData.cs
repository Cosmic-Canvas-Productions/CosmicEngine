using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Cosmic.Tools;

// Hash-checked placement baselines survive scene saves, verified
// revisions and project copies. Reading them never invokes project code.
internal abstract class PlacementData
{
    internal sealed record Baseline(ulong Id,ulong Parent,string Name,float[] Local,Components Components,
        BodySpec? Body,Dictionary<ulong,Setting[]> Scripts,StoredParticles? Particles=null,JsonElement? NodeData=null);

    internal const int CurrentVersion=3;

    // Node properties, actor links and per-instance mesh data come from
    // the same native codec as the prefab and the restored scene. Only
    // affected members add bytes to the sealed placement manifest.
    internal static JsonElement?[]? Nodes(Prefab prefab)
    {
        var encoded=prefab.PlacementData();
        if (encoded.Length==0) return null;
        var rows=JsonSerializer.Deserialize<JsonElement?[]>(encoded,Options);
        if (rows==null || rows.Length!=prefab.Objects || rows.Any(row=>row is { ValueKind:not JsonValueKind.Object }))
            throw new InvalidDataException("Invalid placement node data.");
        return rows;
    }

    // Vector3/4 expose fields. Opt in for this component alone so adding
    // particles leaves the bytes of every earlier baseline unchanged.
    private sealed class ParticleSettings : JsonConverter<StoredParticles>
    {
        private static readonly JsonSerializerOptions Settings=new(JsonSerializerDefaults.Web)
        {
            IncludeFields=true,IgnoreReadOnlyProperties=true,AllowDuplicateProperties=false,
            UnmappedMemberHandling=JsonUnmappedMemberHandling.Disallow
        };
        public override StoredParticles Read(ref Utf8JsonReader reader,Type type,JsonSerializerOptions options)
            =>new(JsonSerializer.Deserialize<ParticleState>(ref reader,Settings));
        public override void Write(Utf8JsonWriter writer,StoredParticles value,JsonSerializerOptions options)
            =>JsonSerializer.Serialize(writer,value.State,Settings);
    }
    // An older placement may be loaded before its original source is
    // available. Retain that distinction across saves and project copies.
    // A sparse row without a native light block can mean either a simple
    // lamp or a baseline written before full lamp capture. Mark only the
    // former so the proof of every pre-existing manifest remains valid.
    internal sealed record Record(Guid Prefab,string Asset,string Digest,ulong Root,Baseline[] Members,
        bool? PendingNodes=null,bool? ExactLights=null);
    internal static readonly JsonSerializerOptions Options=new(JsonSerializerDefaults.Web)
    {
        AllowDuplicateProperties=false,MaxDepth=20,DefaultIgnoreCondition=JsonIgnoreCondition.WhenWritingNull,
        Converters={new ParticleSettings()}
    };
    internal sealed record Manifest(int Version,Guid Game,string Scene,Record[] Records,
        string? Location=null,uint? Level=null,string? LevelName=null,string? Proof=null);
    internal static string Hash(string value)=>Convert.ToHexStringLower(SHA256.HashData(Encoding.UTF8.GetBytes(value)));
    internal static string Proof(Manifest value)=>Convert.ToHexString(SHA256.HashData(
        JsonSerializer.SerializeToUtf8Bytes(value with {Proof=null},Options)));

    internal static Manifest ReadSealed(Guid game,string file,string location,string digest,bool legacy=false)
    {
        using var stream=Metadata.Read(file,64<<20);
        var doc=JsonSerializer.Deserialize<Manifest>(stream,Options);
        if (doc is not {Records.Length:<=262144} || doc.Game!=game || doc.Scene!=digest ||
            (legacy ? doc.Version!=1 : doc.Version is not (2 or CurrentVersion) || doc.Location!=location || doc.Level==null ||
                doc.LevelName is not {Length:>0 and <=256} || doc.Proof!=Proof(doc)))
            throw new InvalidDataException("Placement index belongs to a different or changed scene.");
        var known=new HashSet<ulong>();
        foreach (var record in doc.Records)
        {
            if (record==null || record.Root==0 || record.Prefab==Guid.Empty || record.Digest is not {Length:64} ||
                record.Members is not {Length:>0 and <=262144} ||
                (record.PendingNodes.HasValue && (doc.Version<CurrentVersion || record.PendingNodes!=true)) ||
                (record.ExactLights.HasValue && (doc.Version<CurrentVersion || record.ExactLights!=true || record.PendingNodes==true)))
                throw new InvalidDataException("Invalid placement.");
            GameWorkspace.CheckPrefabName(record.Asset);
            int n=0;
            foreach (var row in record.Members)
                if (row==null || row.Id!=checked(record.Root+(ulong)n++) || !known.Add(row.Id) || known.Count>262144 ||
                    row.Name==null || row.Local is not {Length:16} || row.Components==null || row.Scripts is not {Count:<=64} ||
                    (row.NodeData is {} data && (doc.Version<CurrentVersion || record.PendingNodes==true || data.ValueKind!=JsonValueKind.Object ||
                        (data.TryGetProperty("light",out var lamp) && (record.ExactLights!=true || row.Components.Light==null ||
                            lamp.ValueKind!=JsonValueKind.Object)))) ||
                    row.Scripts.Any(x=>x.Key==0 || x.Value is not {Length:<=64} ||
                        x.Value.Any(f=>f==null || f.Field==0 || f.Script!=null || f.TargetIndex!=null)))
                    throw new InvalidDataException("Invalid placement member.");
        }
        return doc;
    }
}
