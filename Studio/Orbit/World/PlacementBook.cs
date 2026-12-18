using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;
using Cosmic.Tools;

namespace Cosmic.Studio;

// The runtime keeps independent editable objects. This optional, digest-bound
// editor metadata records the actual values after input remapping at placement.
// It cannot instantiate an object, run a script or modify a scene on open.
internal sealed class PlacementBook(Session s)
{
    internal sealed record Baseline(ulong Id,ulong Parent,string Name,float[] Local,Components Components,
        BodySpec? Body,Dictionary<ulong,Setting[]> Scripts);
    internal sealed record Record(Guid Prefab,string Asset,string Digest,ulong Root,Baseline[] Members);
    private sealed record Manifest(int Version,Guid Game,string Scene,Record[] Records);
    internal sealed record Difference(ulong Object,string Kind,string Initial,string Current,Action? Restore);
    private readonly Dictionary<ulong,Record> roots=[];
    private readonly Dictionary<ulong,Record> members=[];
    private static readonly JsonSerializerOptions Options=new(JsonSerializerDefaults.Web)
    {
        AllowDuplicateProperties=false,MaxDepth=20,DefaultIgnoreCondition=JsonIgnoreCondition.WhenWritingNull
    };
    internal Record? Origin(ulong id)
    {
        lock (s.Tools.Commands) return s.State.Playing ? null : members.GetValueOrDefault(id);
    }
    internal void Replace(Record[] records)
    {
        roots.Clear();
        members.Clear();
        foreach (var record in records) Index(record);
    }
    private void Index(Record record)
    {
        roots[record.Root]=record;
        foreach (var row in record.Members) members[row.Id]=record;
    }
    private Baseline ReadObject(ulong id)
    {
        var row=s.Project.Find(id);
        var data=SceneTools.Describe(row);
        return new(id,row.Parent,row.Name,data.Local,data.Components,data.Body,
            row.Scripts.ToDictionary(script=>script,script=>s.Project.GetScriptFields(id,script).Select(SceneTools.DescribeField).ToArray()));
    }
    // Called inside SceneTools' placement gate for human and MCP commands.
    // Once the engine has committed, optional metadata must not mask success.
    internal void Added(Prefab prefab,string digest,PrefabInstances added)
    {
        try
        {
            for (uint i=0;i<added.Count;++i)
            {
                ulong root=added.RootAt(i);
                var rows=new Baseline[added.Stride];
                for (uint j=0;j<rows.Length;++j) rows[j]=ReadObject(root+j);
                Index(new(prefab.Id,prefab.Name,digest,root,rows));
            }
        }
        catch (Exception ex) {s.Report("Placed. Comparison unavailable · "+ex.Message,true);}
    }
    internal Record[] Snapshot()
    {
        if (roots.Count==0) return [];
        var snapshot=new List<Record>();
        foreach (var entry in roots.Values)
            if (s.Tree.Objects.ContainsKey(entry.Root)) snapshot.Add(entry);
        return snapshot.ToArray();
    }
    private string? FileFor(DiskScene disk)
    {
        if (s.Game is not { } game) return null;
        var path=Path.GetRelativePath(game.Root,disk.FileName).Replace('\\','/');
        if (Path.IsPathRooted(path) || path.StartsWith("../",StringComparison.Ordinal)) return null;
        // A copy in another checkout uses the same portable relative path.
        var key=SHA256.HashData(Encoding.UTF8.GetBytes(path.ToUpperInvariant()+"\n"+disk.Digest));
        return AssetOperations.Child(game.Root,"Settings/Placement/"+Convert.ToHexStringLower(key)+".json");
    }
    internal Record[] Read(DiskScene? disk)
    {
        try
        {
            if (disk==null || FileFor(disk) is not { } file || !File.Exists(file)) return [];
            using var stream=File.OpenRead(file);
            if (stream.Length>64<<20) throw new InvalidDataException("Placement index exceeds 64 MiB.");
            var doc=JsonSerializer.Deserialize<Manifest>(stream,Options);
            if (doc is not {Version:1,Records.Length:<=262144} || doc.Game!=s.Game!.Id || doc.Scene!=disk.Digest)
                throw new InvalidDataException("Placement index belongs to a different scene.");
            var known=new HashSet<ulong>();
            foreach (var record in doc.Records)
            {
                if (record==null || record.Root==0 || record.Prefab==Guid.Empty || record.Digest is not {Length:64} ||
                    record.Members is not {Length:>0 and <=262144}) throw new InvalidDataException("Invalid placement.");
                GameWorkspace.CheckPrefabName(record.Asset);
                int n=0;
                foreach (var row in record.Members)
                    if (row==null || row.Id!=checked(record.Root+(ulong)n++) || !known.Add(row.Id) || known.Count>262144 ||
                        row.Name==null || row.Local is not {Length:16} || row.Components==null || row.Scripts is not {Count:<=64} ||
                        row.Scripts.Any(x=>x.Key==0 || x.Value is not {Length:<=64} ||
                            x.Value.Any(f=>f==null || f.Field==0 || f.Script!=null || f.TargetIndex!=null)))
                        throw new InvalidDataException("Invalid placement member.");
            }
            return doc.Records;
        }
        catch (Exception e) {s.Report("Ignored placement metadata · "+e.Message,true);return [];}
    }
    internal async Task Remember(DiskScene disk,Record[] records)
    {
        if (records.Length==0) return;
        try
        {
            await Task.Run(()=>
            {
                if (FileFor(disk) is not { } file) return;
                var bytes=JsonSerializer.SerializeToUtf8Bytes(new Manifest(1,s.Game!.Id,disk.Digest,records),Options);
                if (bytes.Length>64<<20) throw new IOException("Placement index exceeds 64 MiB.");
                if (File.Exists(file))
                {
                    if (new FileInfo(file).Length!=bytes.Length || !File.ReadAllBytes(file).AsSpan().SequenceEqual(bytes))
                        throw new IOException("A different placement index exists. Review "+file);
                    return;
                }
                Directory.CreateDirectory(Path.GetDirectoryName(file)!);
                if (FileFor(disk)!=file) throw new IOException("Project path changed.");
                SceneStorage.Create(file,stream=>stream.Write(bytes),s.Token);
            });
        }
        catch (Exception e) {s.Report("Scene saved. Placement metadata unavailable · "+e.Message,true);}
    }

    private string AssetName(AssetKind kind,string value)=>
        s.Assets.FirstOrDefault(x=>x.Kind==kind && x.Id.ToString()==value)?.Name ?? "#"+value;

    private string DisplayValue(object? value)
    {
        static string XYZ(float[] v)=>string.Join("   ",v.Select(n=>n.ToString("0.#####",System.Globalization.CultureInfo.InvariantCulture)));
        return value switch
        {
            null=>"None",
            string text=>text,
            Setting f when f.Target!=null=>ulong.TryParse(f.Target,out var id) && s.Tree.Objects.TryGetValue(id,out var item) ?
                item.Label+"   #"+id : f.Target=="0" ? "None" : "#"+f.Target,
            Setting f when f.Vector!=null=>XYZ(f.Vector),
            Setting f=>f.Boolean?.ToString() ?? f.Integer?.ToString() ?? f.Text ??
                (f.Number.HasValue ? EditService.Number(f.Number.Value) : "Unset"),
            Model mesh=>AssetName(AssetKind.Mesh,mesh.Asset)+"    /    "+
                string.Join(", ",mesh.Materials.Select(m=>AssetName(AssetKind.Material,m))),
            Lamp light=>$"RGB {XYZ(light.Intensity)}    ·    Range {light.Range:G5} m    ·    Radius {light.Radius:G5} m",
            CameraComponent camera=>$"Field of view {camera.VerticalFovRadians*180/MathF.PI:0.##}°",
            Placement pose=>$"Parent #{pose.Parent}    ·    Position {XYZ(pose.Local[12..15])}    ·    "+
                $"Basis  {XYZ(pose.Local[0..3])}  /  {XYZ(pose.Local[4..7])}  /  {XYZ(pose.Local[8..11])}",
            ulong[] ids=>string.Join(", ",ids.Select(id=>s.Project.ScriptTypes.FirstOrDefault(t=>t.Id==id).Name ?? "#"+id)),
            _=>JsonSerializer.Serialize(value,Options)
        };
    }

    internal Difference[] Compare(Record record)
    {
        lock (s.Tools.Commands)
        {
            if (s.State.Playing || roots.GetValueOrDefault(record.Root)!=record)
                throw new InvalidOperationException("Choose a placed prefab in the current edit scene.");
            string revision=s.Tools.Status().Revision;
            var changes=new List<Difference>();
            static string Value<T>(T value)=>value==null ? "None" : JsonSerializer.Serialize(value,Options);
            foreach (var previous in record.Members)
            {
                ulong id=previous.Id;
                string key=id.ToString();
                if (!s.Tree.Objects.ContainsKey(id))
                {
                    changes.Add(new(id,"Object",previous.Name,"Deleted",null));
                    continue;
                }
                var current=ReadObject(id);
                void Add<T>(string kind,T old,T next,Func<SceneTools,Snapshot>? revert)
                {
                    string first=Value(old),last=Value(next);
                    if (first==last) return;
                    void Restore()=>s.Edit((tools,_)=>revert!(tools));
                    string a=DisplayValue(old),b=DisplayValue(next);
                    changes.Add(new(id,kind,a==b ? first : a,a==b ? last : b,revert==null ? null : Restore));
                }
                Add("Name",previous.Name,current.Name,t=>t.Rename(revision,key,previous.Name));
                var pose=new Placement(key,previous.Parent.ToString(),previous.Local);
                Add("Transform",pose,new Placement(key,current.Parent.ToString(),current.Local),
                    t=>t.TransformBatch(revision,[pose]));
                var old=previous.Components;
                var now=current.Components;
                Add("Mesh and materials",old.Mesh,now.Mesh,t=>t.SetComponents(revision,key,now with {Mesh=old.Mesh}));
                Add("Camera",old.Camera,now.Camera,t=>t.SetComponents(revision,key,now with {Camera=old.Camera}));
                Add("Light",old.Light,now.Light,t=>t.SetComponents(revision,key,now with {Light=old.Light}));
                Add("Body",previous.Body,current.Body,t=>t.SetBodies(revision,[new(key,previous.Body)]));
                Add("Attached scripts",previous.Scripts.Keys.ToArray(),current.Scripts.Keys.ToArray(),null);
                foreach (var (script,values) in previous.Scripts)
                {
                    if (!current.Scripts.TryGetValue(script,out var saved)) continue;
                    foreach (var field in values.Select(x=>x.Field).Union(saved.Select(x=>x.Field)))
                    {
                        var prior=values.SingleOrDefault(x=>x.Field==field);
                        var updated=saved.SingleOrDefault(x=>x.Field==field);
                        string name=s.Project.ScriptTypes.FirstOrDefault(t=>t.Id==script).Name ?? "#"+script;
                        string member=s.Project.DescribeScript(script).FirstOrDefault(f=>f.Id==field).Name ?? "#"+field;
                        Add($"Script    {name}  /  {member}",prior,updated,t=>t.PatchScriptFields(revision,
                            [new(key,script.ToString(),prior==null ? null : [prior],prior==null ? [field] : null)]));
                    }
                }
            }
            return changes.ToArray();
        }
    }
}
