using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;
using System.Numerics;
using System.Text.Json.Serialization;

namespace Cosmic.Tools;

[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed record ShapeSpec(string Type,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] float[]? HalfExtents=null,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] float? Radius=null,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] float? HalfCylinderLength=null,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] float[][]? Vertices=null,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] uint[]? Indices=null,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] CollisionPartSpec[]? Parts=null);

[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed record CollisionPartSpec(string Type,float[]? Position=null,float[]? Rotation=null,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] float[]? HalfExtents=null,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] float? Radius=null,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] float? HalfCylinderLength=null,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] float[][]? Vertices=null,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] uint[]? Indices=null);

[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed record JointSpec(string Type,float[] Pivot,float[]? Axis=null,float Minimum=0,float Maximum=0,
    float Friction=0,string Other="0",bool CollideConnected=false);

[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed record BodySpec(string Motion, ShapeSpec Collider, uint Layer=0, uint Mask=255,
    bool Sensor=false, bool Continuous=false, bool NeverSleep=false, bool LockRotation=false,
    float? Mass=null, float Friction=.5f, float Restitution=0, float LinearDamping=.05f, float AngularDamping=.05f,
    float GravityFactor=1, float[]? LinearVelocity=null, float[]? AngularVelocity=null, bool StartSuspended=false,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] JointSpec[]? Joints=null);

[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed record BodyAssignment(string Id,
    [property:JsonRequired, JsonIgnore(Condition=JsonIgnoreCondition.Never)] BodySpec? Body);

internal sealed record BodyReading(string Id, bool Active, bool Suspended, float[] Position, float[] Rotation,
    float[] LinearVelocity, float[] AngularVelocity);
internal sealed record HitReading(string First, string Second, string Transition, bool Sensor,
    float[] Normal, float[] Point);
internal sealed record SolverStats(uint Bodies, uint Active, uint Suspended, uint MembershipChanges,
                                  uint ContactEvents, string ScratchPeak,
    string ScratchFallbacks, string BufferFallbacks);
internal sealed record PhysicsPage(Snapshot State, SolverStats? Stats, BodyReading[] Bodies, HitReading[] Contacts, int Next);

internal sealed record BoxSuggestion(float[] Pivot,float[] Offset,ShapeSpec Collider);
internal sealed record BakedCollision(float[] Pivot,ShapeSpec Collider,uint OmittedTriangles,string[] Sources);
internal sealed record MeasuredVisuals(Snapshot State,string Id,uint Objects,uint Meshes,float[]? Minimum,
    float[]? Maximum,BoxSuggestion? Box,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] BakedCollision? Collision=null);

internal sealed partial class SceneTools
{
    private static float[] Coordinates(Vector3 value) => [value.X,value.Y,value.Z];

    [McpServerTool(Name="scene_bounds", ReadOnly=true, OpenWorld=false, UseStructuredContent=true)]
    [Description("Measure mesh bounds at this revision and tick, including descendants by default. Supply an optional right-handed rigid world frame of 16 numbers like scene_get.world. The default frame is world identity. Minimum and maximum are in that frame. Use a rigid object's world frame for scene_set_bodies. Set recenter=true for a new root, then use box.pivot and box.collider with scene_group. Box half extents are at least 0.01 metres. Missing mesh bounds fail the request. Empty branches and out-of-range sizes have no box. Character fitting defaults to rest. Set clip and seconds for a pose, or also endSeconds and samples for a sampled interval. For one pose, collision can be compoundBoxes, compoundHulls, convexHull or triangleMesh. A baked shape is local to the returned pivot.")]
    public MeasuredVisuals Bounds(string revision,string id,bool descendants=true,float[]? frame=null,bool recenter=false,
                                  int clip=-1,double seconds=0,double? endSeconds=null,int samples=16,string? collision=null) =>
        Access(() =>
        {
            var state=Expected(revision);
            var axes=frame==null ? Matrix4x4.Identity : ReadMatrix(frame);
            var pose=new CollisionPose(clip,seconds);
            var measurement=endSeconds.HasValue ?
                project.FitBoxForPoses(state.Revision,Id(id),CollisionPose.Interval(clip,seconds,endSeconds.Value,samples),
                    descendants,axes,recenter) :
                project.FitBox(state.Revision,Id(id),descendants,axes,recenter,pose);
            BakedCollision? baked=null;
            if (collision!=null)
            {
                if (endSeconds.HasValue) throw new McpException("Choose a single pose when baking a surface");
                var kind=collision switch
                {
                    "compoundBoxes"=>CollisionFitKind.CompoundBoxes,"compoundHulls"=>CollisionFitKind.CompoundHulls,
                    "convexHull"=>CollisionFitKind.ConvexHull,"triangleMesh"=>CollisionFitKind.TriangleMesh,
                    _=>throw new McpException("Unknown collision fit")
                };
                var pivot=recenter ? measurement.Fit?.Pivot ??
                    throw new McpException("Cannot recenter this branch in the selected frame") : axes;
                var surface=project.FitCollider(state.Revision,Id(id),kind,descendants,pivot,pose);
                baked=new(Matrix(pivot),DescribeShape(surface.Shape),surface.OmittedTriangles,surface.Sources.Select(Number).ToArray());
            }
            var b=measurement.Bounds;
            var box=measurement.Fit is { } fit ? new BoxSuggestion(Matrix(fit.Pivot),Coordinates(fit.Offset),
                new ShapeSpec("box",Coordinates(fit.HalfExtents))) : null;
            return new MeasuredVisuals(Describe(state),id,b.ObjectCount,b.MeshCount,
                b.HasGeometry ? Coordinates(b.Minimum) : null,b.HasGeometry ? Coordinates(b.Maximum) : null,box,baked);
        });

    internal static BodySpec Describe(BodyDefinition body)
    {
        var shape=DescribeShape(body.Shape);
        bool Has(BodyFlags flag) => (body.Flags & flag)!=0;
        var motion=body.Motion switch
        {
            BodyMotion.Static => "static",
            BodyMotion.Kinematic => "kinematic",
            BodyMotion.Dynamic => "dynamic",
            _ => throw new InvalidOperationException("Unknown motion type")
        };
        return new(motion,shape,body.Layer,body.Mask,Has(BodyFlags.Sensor),Has(BodyFlags.Continuous),
            Has(BodyFlags.NeverSleep),Has(BodyFlags.LockRotation),body.Mass,body.Friction,body.Restitution,
            body.LinearDamping,body.AngularDamping,body.GravityFactor,
            Coordinates(body.LinearVelocity),Coordinates(body.AngularVelocity),Has(BodyFlags.StartSuspended),
            body.Joints.IsEmpty ? null : body.Joints.Select(j=>new JointSpec(j.Kind.ToString().ToLowerInvariant(),
                Coordinates(j.Pivot),Coordinates(j.Axis),j.Minimum,j.Maximum,j.Friction,Number(j.Other),
                j.CollideConnected)).ToArray());
    }

    private static ShapeSpec DescribeShape(Collider shape)
    {
        var size=shape.Size;
        return shape.Type switch
        {
            ColliderKind.Box=>new("box",Coordinates(size)),
            ColliderKind.Sphere=>new("sphere",Radius:size.X),
            ColliderKind.Capsule=>new("capsule",Radius:size.X,HalfCylinderLength:size.Y),
            ColliderKind.ConvexHull=>new("convexHull",Vertices:shape.Vertices.Select(Coordinates).ToArray()),
            ColliderKind.TriangleMesh=>new("triangleMesh",Vertices:shape.Vertices.Select(Coordinates).ToArray(),
                Indices:shape.Indices.ToArray()),
            ColliderKind.Compound=>new("compound",Parts:shape.Parts.Select(p=>
            {
                var item=DescribeShape(p.Shape);
                var q=p.Rotation;
                return new CollisionPartSpec(item.Type,Coordinates(p.Position),[q.X,q.Y,q.Z,q.W],item.HalfExtents,
                    item.Radius,item.HalfCylinderLength,item.Vertices,item.Indices);
            }).ToArray()),
            _=>throw new InvalidOperationException("Unknown collider")
        };
    }

    private static ColliderPart ReadPart(CollisionPartSpec part)
    {
        if (part==null) throw new McpException("Missing collision part");
        var rotation=part.Rotation switch
        {
            null=>Quaternion.Identity,
            [var x,var y,var z,var w]=>new Quaternion(x,y,z,w),
            _=>throw new McpException("Supply an XYZW rotation for each collision part")
        };
        var shape=ReadCollider(new(part.Type,part.HalfExtents,part.Radius,part.HalfCylinderLength,
            part.Vertices,part.Indices));
        return new(shape,part.Position==null ? default : QueryVector(part.Position),rotation);
    }

    private static Collider ReadCollider(ShapeSpec collider)
    {
        if (collider==null) throw new McpException("Missing collider");
        if (collider is { HalfExtents:null,Radius:null,HalfCylinderLength:null })
        {
            if (collider is { Type:"compound",Parts:{ Length:>0 and <=1024 } parts,Vertices:null,Indices:null })
                return Collider.Compound(parts.Select(ReadPart).ToArray());
            if (collider is { Parts:null,Vertices:{ Length:>=3 and <=1048576 } points })
            {
                if (collider is { Type:"convexHull",Indices:null })
                    return Collider.ConvexHull(points.Select(QueryVector).ToArray());
                if (collider is { Type:"triangleMesh",Indices:{} indices })
                    return Collider.TriangleMesh(points.Select(QueryVector).ToArray(),indices);
            }
        }
        if (collider is not { Parts:null,Vertices:null,Indices:null })
            throw new McpException("Use parts for a compound, vertices for a hull or vertices and indices for a static mesh");
        return collider switch
        {
            { Type:"box",HalfExtents:{ } extents,Radius:null,HalfCylinderLength:null } =>
                Collider.Box(QueryVector(extents)),
            { Type:"sphere",HalfExtents:null,Radius:float radius,HalfCylinderLength:null } =>
                Collider.Sphere(radius),
            { Type:"capsule",HalfExtents:null,Radius:float radius,HalfCylinderLength:float half } =>
                Collider.Capsule(radius,half),
            _ => throw new McpException("A box needs halfExtents, a sphere needs radius and a capsule needs radius and halfCylinderLength")
        };
    }

    private static BodyJoint ReadJoint(JointSpec joint)
    {
        if (joint==null) throw new McpException("Missing body joint");
        var kind=joint.Type switch
        {
            "hinge"=>JointKind.Hinge,"slider"=>JointKind.Slider,"point"=>JointKind.Point,"fixed"=>JointKind.Fixed,
            _=>throw new McpException("Choose a hinge, slider, point or fixed joint")
        };
        return new(kind,QueryVector(joint.Pivot),joint.Axis==null ? default : QueryVector(joint.Axis),
            joint.Minimum,joint.Maximum,joint.Friction,Id(joint.Other),joint.CollideConnected);
    }

    internal static BodyDefinition? ReadBody(BodySpec? spec)
    {
        if (spec==null) return null;
        static Vector3 Vector(float[]? value) => value switch
        {
            null => default,
            [var x,var y,var z] => new(x,y,z),
            _ => throw new McpException("Supply three components for each physics vector")
        };
        var shape=ReadCollider(spec.Collider);
        var body=spec.Motion switch
        {
            "static" when spec.Mass is null or 0 => BodyDefinition.Static(shape),
            "kinematic" when spec.Mass is null or 0 => BodyDefinition.Kinematic(shape),
            "dynamic" => BodyDefinition.Dynamic(shape,spec.Mass??1),
            _ => throw new McpException("Choose static, kinematic or dynamic motion. Only dynamic bodies can have mass")
        };
        var flags=(spec.Sensor ? BodyFlags.Sensor : 0) | (spec.Continuous ? BodyFlags.Continuous : 0) |
            (spec.NeverSleep ? BodyFlags.NeverSleep : 0) | (spec.LockRotation ? BodyFlags.LockRotation : 0) |
            (spec.StartSuspended ? BodyFlags.StartSuspended : 0);
        if (spec.Joints!=null) body=body.WithJoints(spec.Joints.Select(ReadJoint).ToArray());
        return body with
        {
            Layer=spec.Layer, Mask=spec.Mask, Flags=flags, Friction=spec.Friction, Restitution=spec.Restitution,
            LinearDamping=spec.LinearDamping, AngularDamping=spec.AngularDamping, GravityFactor=spec.GravityFactor,
            LinearVelocity=Vector(spec.LinearVelocity), AngularVelocity=Vector(spec.AngularVelocity)
        };
    }

    internal Snapshot SetBodyDefinitions(string revision,BodyEdit[] changes)=>
        Change(revision,stamp=>project.SetBodies(stamp,changes));

    internal Snapshot WrapBody(string revision,ulong member,string name,Matrix4x4 pivot,BodyDefinition body) =>
        Change(revision,stamp=>project.Group(stamp,[member],name,pivot,body));

    internal Snapshot SetBody(string revision,ulong id,BodyDefinition? body) =>
        Change(revision,stamp=>project.SetBody(stamp,id,body));

    [McpServerTool(Name="scene_set_bodies", Destructive=true, OpenWorld=false, UseStructuredContent=true)]
    [Description("Replace or remove rigid bodies on 1 to 1024 root objects in one undo action. Each entry supplies an id and body as in scene_get. Use null to remove. A body needs motion (static, kinematic or dynamic) and a collider (box with halfExtents, sphere with radius, capsule with radius and halfCylinderLength, convexHull with vertices, static triangleMesh with vertices and indices, or compound with positioned parts and XYZW rotations). Add hinge, slider, point or fixed joints to dynamic owners. The pivot and unit axis are local, other is a body ID or 0 for the world. Hinge and slider limits include zero. Units are metres, seconds, kilograms and radians. Use rigid transforms with visual scale on children. Motion defaults to rest. With startSuspended set to true, velocities must be zero and the body waits outside simulation until a script calls Resume. A dynamic body defaults to 1 kg. Layers 0 to 31 collide through mutual mask bits. The default mask 255 includes 0 to 7. Use 4294967295 for all layers. Invalid batches change nothing.")]
    public Snapshot SetBodies(string revision,BodyAssignment[] changes) => Change(revision, stamp =>
    {
        if (changes is not { Length: >=1 and <=1024 }) throw new McpException("Supply 1 to 1024 body edits");
        var edits=new BodyEdit[changes.Length];
        for (int i=0; i<edits.Length; ++i)
        {
            var change=changes[i]??throw new McpException("Supply an object ID and body");
            edits[i]=new(Id(change.Id),ReadBody(change.Body));
        }
        project.SetBodies(stamp,edits);
    });

    private static BodyReading ReadPose(in BodyPose pose)
    {
        var rotation=pose.Rotation;
        return new(Number(pose.ObjectId),pose.Active,pose.Suspended,Coordinates(pose.Position),
            [rotation.X,rotation.Y,rotation.Z,rotation.W],Coordinates(pose.LinearVelocity),Coordinates(pose.AngularVelocity));
    }

    [McpServerTool(Name="play_physics", ReadOnly=true, OpenWorld=false, UseStructuredContent=true)]
    [Description("Inspect completed physics at the current play revision. Supply id for one body, or page up to 128 bodies in registration order. Set contacts to true for this tick's added and removed contact events. Contact normals run from first toward second on added events. Positions use metres, rotations use XYZW quaternions and velocities use metres or radians per second. Suspended bodies retain their pose but do not collide. Active counts awake bodies. Stats are absent when no solver is active.")]
    public PhysicsPage Physics(string revision,string? id=null,int offset=0,int limit=32,bool contacts=false) => Access(() =>
    {
        var state=Expected(revision);
        if (offset<0 || limit is <1 or >128 || id!=null && (contacts || offset!=0))
            throw new McpException("Choose a single body or a page of 1 to 128 poses or contacts");
        var stamp=state.Revision;
        SolverStats? stats=project.PhysicsStatus(stamp) is { } live ?
            new(live.Bodies,live.Active,live.Suspended,live.MembershipChanges,live.ContactEvents,Number(live.ScratchPeak),
                Number(live.ScratchFallbacks),Number(live.BufferFallbacks)) : null;
        var snapshot=Describe(state);
        if (id!=null)
        {
            if (!project.TryReadBody(stamp,Id(id),out var pose)) throw new McpException("No live body on this object");
            return new PhysicsPage(snapshot,stats,[ReadPose(in pose)],[],1);
        }
        if (contacts)
        {
            Span<Contact> data=stackalloc Contact[limit];
            int count=project.CopyContacts(stamp,offset,data);
            var events=new HitReading[count];
            for (int i=0; i<count; ++i)
            {
                ref readonly var hit=ref data[i];
                events[i]=new(Number(hit.First),Number(hit.Second),
                    hit.Transition==ContactTransition.Added ? "added" : "removed",hit.Sensor,
                    Coordinates(hit.Normal),Coordinates(hit.Point));
            }
            return new PhysicsPage(snapshot,stats,[],events,offset+count);
        }
        Span<BodyPose> rows=stackalloc BodyPose[limit];
        int n=project.CopyBodyPoses(stamp,offset,rows);
        var poses=new BodyReading[n];
        for (int i=0; i<n; ++i) poses[i]=ReadPose(in rows[i]);
        return new PhysicsPage(snapshot,stats,poses,[],offset+n);
    });
}
