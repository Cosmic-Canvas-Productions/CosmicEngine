using System.Text.Json;
using Cosmic.Tools;

namespace Cosmic.Studio;

// The runtime keeps independent editable objects. This optional, digest-bound
// editor metadata records the actual values after input remapping at placement.
// It cannot instantiate an object, run a script or modify a scene on open.
internal sealed partial class PlacementBook(Session s) : PlacementData
{
    internal sealed record Difference(ulong Object,string Kind,string Initial,string Current,Action? Restore,
        string ActionLabel="Revert");
    private readonly Dictionary<ulong,Record> roots=[];
    private readonly Dictionary<ulong,Record> members=[];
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
            row.Scripts.ToDictionary(script=>script,script=>s.Project.GetScriptFields(id,script).Select(SceneTools.DescribeField).ToArray()),
            row.Particles is { } state ? new(state) : null);
    }
    // Called inside SceneTools' placement gate for human and MCP commands.
    // Once the engine has committed, optional metadata must not mask success.
    internal void Added(Prefab prefab,string digest,PrefabInstances added)
    {
        try
        {
            var nodes=Nodes(prefab);
            for (uint i=0;i<added.Count;++i)
            {
                ulong root=added.RootAt(i);
                var rows=new Baseline[added.Stride];
                for (uint j=0;j<rows.Length;++j) rows[j]=ReadObject(root+j) with {NodeData=nodes?[j]};
                Index(new(prefab.Id,prefab.Name,digest,root,rows,ExactLights:LightCapture(rows)));
            }
        }
        catch (Exception ex) {s.Report("Placed. Comparison unavailable · "+ex.Message,true);}
    }
    internal Record[] Snapshot()
    {
        if (roots.Count==0) return [];
        // A remote copy can follow a placement before the UI processes its
        // queued refresh. Match the native revision while holding the gate.
        var current=Outline.Read(s.Project);
        var tree=s.Tree.Version.Outline==current.Outline && s.Project.State.Revision.Generation==s.State.Revision.Generation
            ? s.Tree : Outline.Load(s.Project);
        var snapshot=new List<Record>();
        foreach (var entry in roots.Values)
            if (entry.Members.Any(row=>tree.Objects.ContainsKey(row.Id))) snapshot.Add(entry);
        return snapshot.ToArray();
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
            Lamp light when light.Profile is {Directional:true}=>$"RGB {XYZ(light.Intensity)} lux    ·    "+DisplayValue(light.Profile),
            Lamp light=>$"RGB {XYZ(light.Intensity)}    ·    Range {light.Range:G5} m    ·    Radius {light.Radius:G5} m    ·    "+
                DisplayValue(light.Profile),
            LightSettings beam=>(beam.Directional ? "Directional" : beam.Shape!=LightShape.Punctual ?
                beam.Shape.ToString() : beam.OuterRadians==0 && !beam.ExplicitCone ? "Point" :
                $"Spot {beam.InnerRadians*180/MathF.PI:G5}° / {beam.OuterRadians*180/MathF.PI:G5}°")+
                (beam.Moving ? "    ·    Moving" : "    ·    Stationary")+
                (beam.Directional ? "" : $"    ·    {beam.Decay}")+
                (beam.Unshadowed ? "    ·    No shadows" : "")+(beam.Disabled ? "    ·    Disabled" : ""),
            StoredParticles p=>$"{p.State.Playback}    ·    {p.State.Emitter.Rate}/s    ·    "+
                $"Burst {p.State.Emitter.Burst}    ·    {p.State.Emitter.Capacity:N0} peak",
            CameraComponent camera=>$"Field of view {camera.VerticalFovRadians*180/MathF.PI:0.##}°",
            Placement pose=>$"Parent #{pose.Parent}    ·    Position {XYZ(pose.Local[12..15])}    ·    "+
                $"Basis  {XYZ(pose.Local[0..3])}  /  {XYZ(pose.Local[4..7])}  /  {XYZ(pose.Local[8..11])}",
            ulong[] ids=>string.Join(", ",ids.Select(id=>s.Project.ScriptTypes.FirstOrDefault(t=>t.Id==id).Name ?? "#"+id)),
            _=>JsonSerializer.Serialize(value,Options)
        };
    }

    private static Setting[] Fields(Dictionary<ulong,Setting[]> baseline,Dictionary<ulong,Setting[]>? keep=null) =>
        baseline.SelectMany(pair=>(keep?.GetValueOrDefault(pair.Key) ?? pair.Value)
            .Select(field=>field with { Script=pair.Key.ToString() })).ToArray();

    private static Draft Restored(Baseline row) =>
        new(row.Name,row.Parent.ToString(),Local:row.Local,Components:row.Components,
            Scripts:row.Scripts.Keys.Select(id=>id.ToString()).ToArray(),Fields:Fields(row.Scripts),Body:row.Body) { Particles=row.Particles };

    internal Difference[] Compare(Record record)
    {
        lock (s.Tools.Commands)
        {
            if (s.State.Playing || roots.GetValueOrDefault(record.Root)!=record)
                throw new InvalidOperationException("Choose a placed prefab in the current edit scene.");
            string revision=s.Tools.Status().Revision;
            var changes=new List<Difference>();
            static string Value<T>(T value)=>value==null ? "None" : JsonSerializer.Serialize(value,Options);
            // Members can refer to each other in either direction. A single
            // transaction also handles cycles in script references.
            var missing=record.Members.Where(row=>!s.Tree.Objects.ContainsKey(row.Id)).ToArray();
            // Legacy records contain no local node flags, attachment links
            // or instance data. Only the exact source can fill those gaps.
            string? unavailable=record.PendingNodes==true ? "original node data unavailable" :
                missing.Any(row=>row.Components.Light is {} lamp && (lamp.Profile==null || record.ExactLights!=true))
                    ? "original light profile unavailable" : null;
            void RestoreMissing()
            {
                var nodeData=missing.Any(row=>row.NodeData!=null)
                    ? JsonSerializer.SerializeToUtf8Bytes(Array.ConvertAll(missing,row=>row.NodeData),Options) : null;
                s.Edit((tools,_)=>tools.RestoreMembers(revision,Array.ConvertAll(missing,row=>row.Id),
                    Array.ConvertAll(missing,Restored),nodeData));
            }
            // Compare each incoming edge crossing the placement boundary.
            // Detach the entire extra branch in world space without deleting
            // user-created objects or any descendants moved below it.
            for (int i=0;i<s.Tree.Objects.Count;++i)
            {
                var row=s.Tree.At(i);
                if (row.Parent==0 || members.GetValueOrDefault(row.Parent)!=record ||
                    members.GetValueOrDefault(row.Id)==record) continue;
                var pose=new Placement(row.Id.ToString(),"0",SceneTools.Describe(s.Project.Find(row.Id)).World);
                changes.Add(new(row.Id,"Added branch","Outside placement",row.Label+" under #"+row.Parent,
                    ()=>s.Edit((tools,_)=>tools.TransformBatch(revision,[pose])),"Detach"));
            }
            foreach (var previous in record.Members)
            {
                ulong id=previous.Id;
                string key=id.ToString();
                if (!s.Tree.Objects.ContainsKey(id))
                {
                    changes.Add(new(id,"Object",previous.Name,unavailable==null ? "Deleted" : $"Deleted · {unavailable}",
                        unavailable!=null ? null : RestoreMissing,missing.Length==1 ? "Restore" : $"Restore all {missing.Length}"));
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
                // A material-only revert preserves any live motion edits.
                // Reattaching the original mesh also needs its instance data.
                bool needsMesh=old.Mesh!=null && old.Mesh.Asset!=now.Mesh?.Asset;
                if (needsMesh && record.PendingNodes==true)
                    changes.Add(new(id,"Mesh and materials",DisplayValue(old.Mesh),
                        DisplayValue(now.Mesh)+" · original node data unavailable",null));
                else
                    Add("Mesh and materials",old.Mesh,now.Mesh,t=>needsMesh && old.Mesh is {} mesh &&
                        previous.NodeData is {} data && data.TryGetProperty("mesh",out _)
                        ? t.RestoreMesh(revision,id,mesh,JsonSerializer.SerializeToUtf8Bytes(new[]{data},Options))
                        : t.SetComponents(revision,key,now with {Mesh=old.Mesh}));
                Add("Camera",old.Camera,now.Camera,t=>t.SetComponents(revision,key,now with {Camera=old.Camera}));
                if (old.Light is { Profile:null } legacy)
                {
                    // Early manifests recorded only colour, radius and range.
                    // Keep the live profile on edits. Recreating a removed lamp
                    // would silently guess a beam and mobility.
                    changes.Add(new(id,"Light profile","Not recorded by this Studio version",
                        DisplayValue(now.Light?.Profile),null));
                    Add("Light",legacy,now.Light is { } live ? live with {Profile=null} : null,
                        now.Light==null ? null : t=>t.SetComponents(revision,key,now with {Light=legacy}));
                }
                else if (old.Light!=null && (record.PendingNodes==true || record.ExactLights!=true))
                {
                    // Equality of the float profiles cannot establish equality
                    // of an unavailable native beam or its emission settings.
                    changes.Add(new(id,"Light",DisplayValue(old.Light),
                        DisplayValue(now.Light)+" · original light data unavailable",null));
                }
                else if (old.Light is {} lamp)
                {
                    var bytes=previous.NodeData is {} extra && extra.TryGetProperty("light",out var light)
                        ? JsonSerializer.SerializeToUtf8Bytes(new[]{new {light}},Options) : Array.Empty<byte>();
                    Snapshot RevertLamp(SceneTools tools)=>tools.RestoreLight(revision,id,lamp,bytes);
                    if (Value(lamp)!=Value(now.Light)) Add("Light",lamp,now.Light,RevertLamp);
                    else if (!s.Tools.MatchesLightDetails(revision,id,bytes))
                        changes.Add(new(id,"Light","Original beam and emission","Changed beam or emission",
                            ()=>s.Edit((tools,_)=>RevertLamp(tools))));
                }
                else Add("Light",old.Light,now.Light,t=>t.SetComponents(revision,key,now with {Light=null}));
                Add("Body",previous.Body,current.Body,t=>t.SetBodies(revision,[new(key,previous.Body)]));
                Add("GPU particles",previous.Particles,current.Particles,t=>t.Change(revision,stamp=>
                {
                    if (previous.Particles is { State:var saved })
                        s.Project.SetParticles(stamp,id,saved.Emitter,saved.Playback,saved.Age);
                    else s.Project.SetParticles(stamp,id,null);
                }));
                Add("Attached scripts",previous.Scripts.Keys.ToArray(),current.Scripts.Keys.ToArray(),
                    t=>t.RestoreAttachments(revision,id,previous.Scripts.Keys.ToArray(),Fields(previous.Scripts,current.Scripts)));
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
