using Cosmic.Tools;
using System.Globalization;
using System.Numerics;

namespace Cosmic.Studio;

internal enum PropertyKind { Name, Position, Rotation, Scale, Script, CameraFov, Intensity, Range, Radius, SpotInner, SpotOuter, LampColor, Candela,
    CameraNearClip, CameraFarClip, CameraOrthographicHeight, CameraAspectRatio, CameraX, CameraY, CameraWidth, CameraHeight, CameraPriority }
internal readonly record struct Property(PropertyKind Kind,int Axis=0,ulong Script=0,uint Field=0);
internal sealed record DraftKey(string Panel,string Objects,Property Property);
internal sealed record FieldEdit(DraftKey Key,ulong[] Objects,string?[] Originals,string Text,ScriptFieldKind? Type=null,
    Vector3? OriginalLight=null);
internal enum RefKind { Object, Mesh, Material, Model, Script, Sound }
internal readonly record struct Reference(RefKind Kind,ulong Id,string Label,Guid Identity=default);
internal readonly record struct Slot(ulong Object,string Revision,RefKind Kind,int Index=0,ulong Script=0,uint Field=0,ulong[]? Group=null);

// Addresses are persistent IDs, never row numbers. Drafts are owned by the
// session so virtualized controls, docking and unrelated writes can disappear.
internal sealed partial class EditService(Session session)
{
    private readonly Dictionary<DraftKey,FieldEdit> drafts=[];
    internal int Pending => drafts.Count;
    internal IEnumerable<FieldEdit> Drafts => drafts.Values;
    internal event Action? DraftChanged;
    private static readonly CultureInfo Culture=CultureInfo.InvariantCulture;
    internal static string Number(float value)=>value.ToString("R",Culture);
    private static float Scalar(string text) => float.TryParse(text,NumberStyles.Float,Culture,out var n) &&
        float.IsFinite(n) ? n : throw new ArgumentException("Enter a finite number.");
    internal static float[] Matrix(Matrix4x4 m) =>
        [m.M11,m.M12,m.M13,m.M14,m.M21,m.M22,m.M23,m.M24,m.M31,m.M32,m.M33,m.M34,m.M41,m.M42,m.M43,m.M44];
    internal static Vector3 Euler(Quaternion q)
    {
        float s=2*(q.W*q.X-q.Z*q.Y);
        var v=MathF.Abs(s)>=.999999f ? new Vector3(MathF.CopySign(MathF.PI/2,s),2*MathF.Atan2(q.Y,q.W),0) :
            new Vector3(MathF.Asin(s),MathF.Atan2(2*(q.X*q.Z+q.Y*q.W),1-2*(q.X*q.X+q.Y*q.Y)),
                MathF.Atan2(2*(q.X*q.Y+q.Z*q.W),1-2*(q.X*q.X+q.Z*q.Z)));
        return v*(180/MathF.PI);
    }

    internal static string? Show(ScriptField value) => value.Kind switch
    {
        ScriptFieldKind.Bool=>value.Boolean ? "true" : "false",
        ScriptFieldKind.Int=>value.Integer.ToString(Culture),
        ScriptFieldKind.Float=>Number(value.Number),
        ScriptFieldKind.Vector3=>string.Join(", ",Number(value.Vector.X),Number(value.Vector.Y),Number(value.Vector.Z)),
        ScriptFieldKind.Text=>value.Text,
        ScriptFieldKind.Object=>value.Target.ToString(Culture),
        _=>null
    };
    internal static Setting Parse(Member field,string text) => field.Type switch
    {
        "boolean" => new(field.Field,Boolean:bool.Parse(text)),
        "integer" => new(field.Field,Integer:int.Parse(text,NumberStyles.Integer,Culture)),
        "number" => new(field.Field,Number:Scalar(text)),
        "vector" => new(field.Field,Vector:text.Split(',',StringSplitOptions.TrimEntries).Select(Scalar).ToArray()),
        "text" => new(field.Field,Text:text),
        "target" => new(field.Field,Target:text),
        _=>throw new InvalidOperationException("Unsupported script field.")
    };

    private string? Value(SceneObject o,Property p)
    {
        var local=o.Local;
        switch (p.Kind)
        {
            case PropertyKind.Name: return o.Name;
            case PropertyKind.Position: return Number(local.Translation[p.Axis]);
            case PropertyKind.Rotation:
            case PropertyKind.Scale:
                if (!Matrix4x4.Decompose(local,out var size,out var q,out _)) return "—";
                return Number((p.Kind==PropertyKind.Scale ? size : Euler(q))[p.Axis]);
            case PropertyKind.CameraFov: return Number(o.Camera!.VerticalFovRadians*(180/MathF.PI));
            case PropertyKind.CameraNearClip: return Number(o.Camera!.Settings.NearClip);
            case PropertyKind.CameraFarClip: return Number(o.Camera!.Settings.FarClip);
            case PropertyKind.CameraOrthographicHeight: return Number(o.Camera!.Settings.OrthographicHeight);
            case PropertyKind.CameraAspectRatio: return Number(o.Camera!.Settings.AspectRatio);
            case PropertyKind.CameraX: return Number(o.Camera!.Settings.X);
            case PropertyKind.CameraY: return Number(o.Camera!.Settings.Y);
            case PropertyKind.CameraWidth: return Number(o.Camera!.Settings.Width);
            case PropertyKind.CameraHeight: return Number(o.Camera!.Settings.Height);
            case PropertyKind.CameraPriority: return o.Camera!.Settings.Priority.ToString(Culture);
            case PropertyKind.Intensity: return Number(o.Light!.Intensity[p.Axis]);
            case PropertyKind.LampColor: return LightTint.Hex(o.Light!.Intensity);
            case PropertyKind.Candela: return LightTint.Candela(o.Light!.Intensity).ToString("G7",Culture);
            case PropertyKind.Range: return Number(o.Light!.Range);
            case PropertyKind.Radius: return Number(o.Light!.Radius);
            case PropertyKind.SpotInner:
            case PropertyKind.SpotOuter:
                if (o.Light==null) return null;
                var profile=session.Tools.LampProfile(session.Tools.Status().Revision,o.Id);
                if (!profile.IsSpot) return null;
                float radians=p.Kind==PropertyKind.SpotInner ? profile.InnerRadians : profile.OuterRadians;
                return (radians*(180/MathF.PI)).ToString("G7",Culture);
            case PropertyKind.Script:
                var fields=session.Project.GetScriptFields(o.Id,p.Script);
                foreach (var field in fields) if (field.Id==p.Field) return Show(field);
                return null;
            default: throw new ArgumentOutOfRangeException(nameof(p));
        }
    }

    internal FieldEdit Bind(string panel,SceneObject[] selection,Property p)
    {
        var ids=selection.Select(x=>x.Id).ToArray();
        var key=new DraftKey(panel,string.Join(',',ids),p);
        if (drafts.TryGetValue(key,out var draft)) return draft;
        var values=selection.Select(o=>Value(o,p)).ToArray();
        ScriptFieldKind? type=p.Kind==PropertyKind.Script ?
            session.Project.DescribeScript(p.Script).FirstOrDefault(f=>f.Id==p.Field).Kind : null;
        // A swatch and its displayed brightness round the three channels.
        // Keep all three source values for the same conflict check as a raw edit.
        Vector3? light=p.Kind is PropertyKind.LampColor or PropertyKind.Candela ? selection[0].Light!.Intensity : null;
        return new(key,ids,values,values.All(v=>v==values[0]) ? values[0] ?? "" : "",type,light);
    }
    internal bool PendingField(FieldEdit edit)=>drafts.ContainsKey(edit.Key);
    internal void Propose(FieldEdit edit,string text)
    {
        if (edit.Originals.All(x=>x==text)) drafts.Remove(edit.Key);
        else drafts[edit.Key]=edit with {Text=text};
        DraftChanged?.Invoke();
    }
    internal void Discard(FieldEdit edit)
    {
        if (drafts.Remove(edit.Key)) DraftChanged?.Invoke();
    }

    internal static Matrix4x4 Transform(SceneObject item,Property p,float value)
    {
        var local=item.Local;
        if (p.Kind==PropertyKind.Position)
        {
            var pos=local.Translation;
            pos[p.Axis]=value;
            local.Translation=pos;
            return local;
        }
        if (!Matrix4x4.Decompose(local,out var scale,out var rotation,out var position))
            throw new InvalidOperationException("This transform contains shear.");
        if (p.Kind==PropertyKind.Scale)
        {
            if (item.Body!=null) throw new InvalidOperationException("A rigid root needs unit scale.");
            scale[p.Axis]=value;
        }
        else
        {
            var angles=Euler(rotation);
            angles[p.Axis]=value;
            angles*=MathF.PI/180;
            rotation=Quaternion.CreateFromYawPitchRoll(angles.Y,angles.X,angles.Z);
        }
        return Matrix4x4.CreateScale(scale)*Matrix4x4.CreateFromQuaternion(rotation)*Matrix4x4.CreateTranslation(position);
    }

    // Rebase only when the exact edited value is unchanged. The final
    // comparison and the mutation share the same gate as the live MCP tool.
    internal void Commit(FieldEdit binding)
    {
        if (!drafts.TryGetValue(binding.Key,out var edit)) return;
        var p=edit.Key.Property;
        var text=edit.Text;
        lock (session.Tools.Commands)
        {
            var tools=session.Tools;
            var state=tools.Status();
            if (!session.Ready || state.Playing) throw new InvalidOperationException("Stop Play before editing.");
            var items=edit.Objects.Select(session.Project.Find).ToArray();
            for (int i=0;i<items.Length;i++)
                if (edit.OriginalLight is {} original ? items[i].Light?.Intensity!=original : Value(items[i],p)!=edit.Originals[i])
                    throw new InvalidOperationException($"Conflict on #{items[i].Id} · {p.Kind} changed. Your draft is retained. Esc reloads the current value.");
            var id=items[0].Id.ToString();
            if (items.Length>1 && p.Kind is not (PropertyKind.Position or PropertyKind.Scale or PropertyKind.Rotation or PropertyKind.Script))
                throw new InvalidOperationException("Choose a single object for this property.");
            switch (p.Kind)
            {
                case PropertyKind.Name: tools.Rename(state.Revision,id,text); break;
                case PropertyKind.Position:
                case PropertyKind.Rotation:
                case PropertyKind.Scale:
                    float value=Scalar(text);
                    tools.TransformBatch(state.Revision,items.Select(o=>
                        new Placement(o.Id.ToString(),o.Parent.ToString(),Matrix(Transform(o,p,value)))).ToArray());
                    break;
                case PropertyKind.Candela:
                case PropertyKind.LampColor:
                    var components=tools.Get(id).Objects[0].Components;
                    var color=items[0].Light!.Intensity;
                    var cd=LightTint.Candela(color);
                    if (p.Kind==PropertyKind.Candela) cd=Scalar(text);
                    else
                    {
                        if (cd==0) throw new ArgumentException("Set a positive peak intensity before choosing a color.");
                        color=LightTint.Parse(text);
                    }
                    var rgb=LightTint.AtCandela(color,cd);
                    tools.SetComponents(state.Revision,id,components with
                    {
                        Light=components.Light! with {Intensity=[rgb.X,rgb.Y,rgb.Z]}
                    });
                    break;
                case PropertyKind.SpotInner:
                case PropertyKind.SpotOuter:
                    var profile=tools.LampProfile(state.Revision,items[0].Id);
                    if (!profile.IsSpot) throw new InvalidOperationException("Select a spotlight to adjust its beam.");
                    float radians=Scalar(text)*(MathF.PI/180);
                    if (!(radians>=0 && radians<=MathF.PI))
                        throw new ArgumentException("Enter a half angle between 0 and 180 degrees.");
                    if (p.Kind==PropertyKind.SpotOuter && radians==0)
                        profile=profile with {Flags=profile.Flags|256u};
                    tools.SetLampProfile(state.Revision,items[0].Id,p.Kind==PropertyKind.SpotInner ?
                        profile with {InnerRadians=radians} : profile with {OuterRadians=radians});
                    break;
                case PropertyKind.Script:
                    var script=p.Script.ToString();
                    if (session.Project.DescribeScript(p.Script).FirstOrDefault(f=>f.Id==p.Field).Kind!=edit.Type)
                        throw new InvalidOperationException("The C# field type changed. Review the saved draft first.");
                    var schema=tools.ScriptFields(script,id).Schema.Single(f=>f.Field==p.Field);
                    var next=Parse(schema,text);
                    tools.PatchScriptFields(state.Revision,items.Select(o=>
                        new ComponentPatch(o.Id.ToString(),script,[next])).ToArray());
                    break;
                case PropertyKind.CameraFov:
                case PropertyKind.CameraNearClip:
                case PropertyKind.CameraFarClip:
                case PropertyKind.CameraOrthographicHeight:
                case PropertyKind.CameraAspectRatio:
                case PropertyKind.CameraX:
                case PropertyKind.CameraY:
                case PropertyKind.CameraWidth:
                case PropertyKind.CameraHeight:
                case PropertyKind.CameraPriority:
                    var parts=tools.Get(id).Objects[0].Components;
                    var camera=parts.Camera!;
                    var settings=camera.Settings;
                    if (p.Kind==PropertyKind.CameraFov) camera=camera with {VerticalFovRadians=Scalar(text)*(MathF.PI/180)};
                    else camera=camera with { Settings=p.Kind switch
                    {
                        PropertyKind.CameraNearClip=>settings with {NearClip=Scalar(text)},
                        PropertyKind.CameraFarClip=>settings with {FarClip=Scalar(text)},
                        PropertyKind.CameraOrthographicHeight=>settings with {OrthographicHeight=Scalar(text)},
                        PropertyKind.CameraAspectRatio=>settings with {AspectRatio=Scalar(text)},
                        PropertyKind.CameraX=>settings with {X=Scalar(text)},
                        PropertyKind.CameraY=>settings with {Y=Scalar(text)},
                        PropertyKind.CameraWidth=>settings with {Width=Scalar(text)},
                        PropertyKind.CameraHeight=>settings with {Height=Scalar(text)},
                        PropertyKind.CameraPriority=>settings with {Priority=uint.TryParse(text,NumberStyles.Integer,Culture,out var priority)
                            ? priority : throw new ArgumentException("Enter a nonnegative integer priority.")},
                        _=>throw new InvalidOperationException()
                    }};
                    tools.SetComponents(state.Revision,id,parts with {Camera=camera});
                    break;
                default:
                    var c=tools.Get(id).Objects[0].Components;
                    float scalar=Scalar(text);
                    c=p.Kind switch
                    {
                        PropertyKind.Range=>c with {Light=c.Light! with {Range=scalar}},
                        PropertyKind.Radius=>c with {Light=c.Light! with {Radius=scalar}},
                        PropertyKind.Intensity=>c with {Light=c.Light! with {Intensity=c.Light.Intensity
                            .Select((v,i)=>i==p.Axis ? scalar : v).ToArray()}},
                        _=>throw new InvalidOperationException()
                    };
                    tools.SetComponents(state.Revision,id,c);
                    break;
            }
        }
        Discard(edit);
        session.Refresh();
    }

    internal bool Compatible(Slot slot,Reference reference)
    {
        if (reference.Kind!=slot.Kind || !session.Tree.Objects.TryGetValue(slot.Object,out _)) return false;
        if (slot.Kind==RefKind.Object) return reference.Id==0 || session.Tree.Objects.TryGetValue(reference.Id,out _);
        if (slot.Kind==RefKind.Sound)
            return session.Project.DescribeScript(slot.Script).Any(f=>f.Id==slot.Field && f.Asset==AssetKind.Sound) &&
                (reference.Id==0 || session.Project.Sounds?.TryFind(reference.Id,out _)==true);
        return Compatible(slot).Any(r=>r.Id==reference.Id);
    }

    internal IEnumerable<Reference> Compatible(Slot slot)
    {
        if (slot.Kind==RefKind.Object)
        {
            yield return new(RefKind.Object,0,"None");
            for (int i=0;i<session.Tree.Objects.Count;i++)
            {
                var node=session.Tree.At(i);
                yield return new(RefKind.Object,node.Id,node.Label);
            }
            yield break;
        }
        if (slot.Kind==RefKind.Sound)
        {
            yield return new(RefKind.Sound,0,"None");
            if (session.Project.Sounds is { } bank)
                foreach (var clip in bank.Clips) yield return new(RefKind.Sound,clip.Id,clip.Name);
            yield break;
        }
        var component=session.Project.Find(slot.Object).Mesh ?? throw new InvalidOperationException("The mesh was removed.");
        foreach (var asset in session.Assets)
        {
            if (slot.Kind==RefKind.Mesh ? asset.Kind==AssetKind.Mesh && asset.Slots==component.Materials.Length :
                asset.Kind==AssetKind.Material) yield return new(slot.Kind,asset.Id,asset.Name);
        }
    }

    internal void Assign(Slot slot,Reference reference)
    {
        lock (session.Tools.Commands)
        {
            var tools=session.Tools;
            var current=tools.Status();
            if (!session.Ready || current.Playing || current.Revision!=slot.Revision)
                throw new InvalidOperationException("Stale assignment. Inspect the target again.");
            if (!Compatible(slot,reference))
                throw new InvalidOperationException("Incompatible reference. The previous assignment was kept.");
            var id=slot.Object.ToString();
            string target=reference.Id.ToString();
            if (slot.Kind is RefKind.Object or RefKind.Sound)
            {
                var ids=slot.Group ?? [slot.Object];
                var setting=slot.Kind==RefKind.Sound ? new Setting(slot.Field,Text:target) : new Setting(slot.Field,Target:target);
                tools.PatchScriptFields(current.Revision,ids.Select(o=>
                    new ComponentPatch(o.ToString(),slot.Script.ToString(),[setting])).ToArray());
            }
            else
            {
                var components=tools.Get(id).Objects[0].Components;
                var mesh=components.Mesh!;
                if (slot.Kind==RefKind.Material) mesh.Materials[slot.Index]=target;
                else mesh=mesh with {Asset=target};
                tools.SetComponents(current.Revision,id,components with {Mesh=mesh});
            }
        }
        session.Refresh();
        string destination=slot.Kind==RefKind.Material ? $"Material · Element {slot.Index}" : slot.Kind.ToString();
        session.Report($"{destination}   ·   {reference.Label}");
    }

    internal void Component(string expected,ulong target,string key,bool remove=false)
    {
        var id=target.ToString();
        lock (session.Tools.Commands)
        {
            var tools=session.Tools;
            if (!session.Ready || tools.Status().Revision!=expected || session.Project.State.Playing)
                throw new InvalidOperationException("The target changed. Open the component list again.");
            var row=tools.Get(id).Objects[0];
            var c=row.Components;
            switch (key)
            {
                case "Camera": tools.SetComponents(expected,id,c with {Camera=remove ? null : new(MathF.PI/3)}); break;
                case "Light": tools.SetComponents(expected,id,c with {Light=remove ? null : new([5,5,5],10,.08f)}); break;
                case "Spotlight" when !remove: tools.SetLampProfile(expected,target,LightProfile.Spot,true); break;
                case "Mesh":
                    Model? model=null;
                    if (!remove)
                    {
                        var asset=session.Assets.First(a=>a.Kind==AssetKind.Mesh);
                        var material=session.Assets.First(a=>a.Kind==AssetKind.Material);
                        model=new(asset.Id.ToString(),Enumerable.Repeat(material.Id.ToString(),(int)asset.Slots).ToArray());
                    }
                    tools.SetComponents(expected,id,c with {Mesh=model});
                    break;
                case "Particles":
                    tools.Change(expected,revision=>session.Project.SetParticles(revision,target,remove ? null : new ParticleEmitter()));
                    break;
                case "Rigid body":
                    tools.SetBodies(expected,[new(id,remove ? null : new("dynamic",new("box",[.5f,.5f,.5f]),Mass:1))]);
                    break;
                default:
                    tools.Scripts(expected,id,remove ? row.Scripts.Where(x=>x!=key).ToArray() : [..row.Scripts,key]);
                    break;
            }
        }
        session.Refresh();
    }
}
