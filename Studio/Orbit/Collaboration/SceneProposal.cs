using Cosmic.Tools;
using ModelContextProtocol;
using System.Globalization;
using System.Numerics;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Cosmic.Studio;

[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed record ProposedMaterial([property:JsonRequired] int Slot,string Id);

[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed record ProposedProfile([property:JsonRequired] float InnerRadians,
    [property:JsonRequired] float OuterRadians,[property:JsonRequired] bool Moving,bool Directional=false);

[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed record ProposedObject(string Id,string? Parent=null,float[]? Local=null,float[]? Position=null,
    float[]? RotationDegrees=null,float[]? Scale=null,ProposedMaterial[]? Materials=null,ProposedProfile? LightProfile=null);

// Convert wire values to detached, typed edits once. The request owns no
// references to the queued transforms, material lists or environment.
internal sealed record SceneProposal(TransformChange[] Poses,VisualParts[] Components,bool ChangeEnvironment,
    SceneLighting? Environment,string[] Preview,string Target,long Bytes)
{
    private static Vector3 Triple(float[] v)=>v is [var x,var y,var z] &&
        float.IsFinite(x) && float.IsFinite(y) && float.IsFinite(z) ? new(x,y,z) :
        throw new McpException("Use three finite numbers for a position, rotation or scale.");

    private static Matrix4x4 Pose(SceneObject item,ProposedObject change)
    {
        var result=item.Local;
        if (change.Local!=null)
        {
            if (change.Position!=null || change.RotationDegrees!=null || change.Scale!=null)
                throw new McpException("Supply either a local matrix or individual transform values.");
            result=SceneTools.ReadMatrix(change.Local);
        }
        else
        {
            if (change.RotationDegrees!=null || change.Scale!=null)
            {
                if (!Matrix4x4.Decompose(result,out var scale,out var rotation,out var position))
                    throw new McpException("This transform contains shear. Supply a complete local matrix.");
                if (change.RotationDegrees!=null)
                {
                    var angles=Triple(change.RotationDegrees)*(MathF.PI/180);
                    rotation=Quaternion.CreateFromYawPitchRoll(angles.Y,angles.X,angles.Z);
                }
                if (change.Scale!=null) scale=Triple(change.Scale);
                result=Matrix4x4.CreateScale(scale)*Matrix4x4.CreateFromQuaternion(rotation);
                result.Translation=position;
            }
            if (change.Position!=null) result.Translation=Triple(change.Position);
        }
        if (!EditService.Matrix(result).All(float.IsFinite) || result.M14!=0 || result.M24!=0 ||
            result.M34!=0 || result.M44!=1) throw new McpException("Use a finite affine local transform.");
        return result;
    }

    private static string Numbers(float[] values)=>string.Join(", ",values.Select(f=>f.ToString("R",CultureInfo.InvariantCulture)));
    internal static string Beam(LightSettings light)=>FormattableString.Invariant(
        $"({light.InnerRadians}, {light.OuterRadians} rad, moving {light.Moving}, directional {light.Directional})");

    internal static SceneProposal Prepare(Session s,string revision,ProposedObject[]? changes,
        EnvironmentEdit? environment,bool resetEnvironment)
    {
        bool update=environment!=null || resetEnvironment;
        if (environment!=null && resetEnvironment) throw new McpException("Set environment values or reset to defaults.");
        if (changes is {Length:>1024} || !update && changes is null or {Length:0})
            throw new McpException("Propose up to 1,024 objects and/or an environment edit.");
        var poses=new List<TransformChange>();
        var parts=new List<VisualParts>();
        var lines=new List<string>();
        var ids=new HashSet<ulong>();
        HashSet<ulong>? materials=null;
        long bytes=1024;
        void Reserve(long amount)
        {
            bytes+=amount;
            if (bytes>8*1024*1024) throw new McpException("Proposal exceeds 8 MiB. Submit smaller groups for review.");
        }
        void Add(string line)
        {
            Reserve(64+line.Length*2);
            lines.Add(line);
        }
        foreach (var change in changes ?? [])
        {
            if (change==null) throw new McpException("Supply an object edit.");
            ulong id=SceneTools.Id(change.Id);
            if (id==0 || !ids.Add(id)) throw new McpException("Choose distinct nonzero object IDs.");
            var item=s.Project.Find(id);
            bool pose=change.Local!=null || change.Parent!=null || change.Position!=null ||
                change.RotationDegrees!=null || change.Scale!=null;
            if (!pose && change.Materials==null && change.LightProfile==null)
                throw new McpException("Supply an edit for each object.");
            if (pose)
            {
                var parent=change.Parent==null ? item.Parent : SceneTools.Id(change.Parent);
                if (parent==id) throw new McpException("An object cannot parent itself.");
                if (parent!=0 && parent!=item.Parent) _=s.Project.Find(parent);
                var local=Pose(item,change);
                if (parent!=item.Parent) Add($"#{id}  parent {item.Parent} → {parent}");
                if (change.Local!=null || change.RotationDegrees!=null || change.Scale!=null)
                {
                    if (change.RotationDegrees!=null) Add($"#{id}  XYZ rotation (degrees) → {Numbers(change.RotationDegrees)}");
                    Add($"#{id}  local [{Numbers(EditService.Matrix(item.Local))}] → [{Numbers(EditService.Matrix(local))}]");
                }
                else if (change.Position!=null)
                {
                    var p=item.Local.Translation;
                    Add($"#{id}  local position ({Numbers([p.X,p.Y,p.Z])}) → ({Numbers(change.Position)})");
                }
                Reserve(128);
                poses.Add(new(id,parent,local));
            }
            if (change.Materials==null && change.LightProfile==null) continue;
            var mesh=item.Mesh;
            Reserve(256+(mesh?.Materials.Length ?? 0)*sizeof(ulong));
            if (change.Materials!=null)
            {
                if (mesh==null || change.Materials.Length==0 || change.Materials.Length>mesh.Materials.Length)
                    throw new McpException("Use existing material slots.");
                materials??=s.Assets.Where(x=>x.Kind==AssetKind.Material).Select(x=>x.Id).ToHashSet();
                var seen=new HashSet<int>();
                foreach (var slot in change.Materials)
                {
                    if (slot==null || (uint)slot.Slot>=mesh.Materials.Length || !seen.Add(slot.Slot))
                        throw new McpException("Use each material slot at most once.");
                    ulong material=SceneTools.Id(slot.Id);
                    if (!materials.Contains(material)) throw new McpException("Select a material from scene_assets.");
                    Add($"#{id}  material [{slot.Slot}] {mesh.Materials[slot.Slot]} → {material}");
                    mesh.Materials[slot.Slot]=material;
                }
            }
            var profile=item.LightProfile;
            if (change.LightProfile is { } light)
            {
                if (profile is not { } before) throw new McpException("Select an object with a light.");
                var (inner,outer,moving,directional)=light;
                if (directional && (inner!=0 || outer!=0))
                    throw new McpException("Use two zero angles for a directional light.");
                if ((inner!=0 || outer!=0) && !(inner>=0 && inner<=outer && outer<=MathF.PI))
                    throw new McpException("Use 0 ≤ inner ≤ outer ≤ π radians. Two zero angles select a point or directional light.");
                profile=before with {InnerRadians=inner,OuterRadians=outer,Moving=moving,Directional=directional,
                    ExplicitCone=false,Shape=LightShape.Punctual};
                Add($"#{id}  light {Beam(before)} → {Beam(profile.Value)}");
            }
            parts.Add(new(id,mesh,item.Camera,item.Light,profile));
        }
        SceneLighting? settings=null;
        if (update)
        {
            var current=s.Tools.Lighting(revision);
            if (resetEnvironment) Add("Environment → renderer defaults (remove authored settings)");
            else
            {
                settings=environment!.Apply(current.Settings);
                if (!current.Saved) Add("Environment → author settings in this scene");
                foreach (var line in EnvironmentChanges(current.Settings,settings.Value)) Add(line);
            }
        }
        if (lines.Count==0) throw new McpException("The proposed values already match this scene.");
        var target=ids.Count==0 ? "Environment" : "Objects "+string.Join(", ",ids.Take(16))+
            (ids.Count>16 ? $" and {ids.Count-16} more" : "")+(update ? " and environment" : "");
        return new(poses.ToArray(),parts.ToArray(),update,settings,lines.ToArray(),target,bytes);
    }

    internal static IEnumerable<string> EnvironmentChanges(SceneLighting from,SceneLighting to)
    {
        var before=JsonSerializer.SerializeToElement(EnvironmentEdit.From(from));
        var after=JsonSerializer.SerializeToElement(EnvironmentEdit.From(to));
        foreach (var field in after.EnumerateObject())
        {
            var old=before.GetProperty(field.Name).GetRawText();
            var next=field.Value.GetRawText();
            if (old!=next) yield return $"Environment {field.Name} {old} → {next}";
        }
    }
}
