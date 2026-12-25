using System.Collections.Immutable;
using System.Numerics;

namespace Cosmic;

/// <summary>A collision shape in the owning body's local coordinate system.</summary>
public readonly record struct ColliderPart(Collider Shape,Vector3 Position,Quaternion Rotation)
{
    public ColliderPart(Collider shape,Vector3 position=default):this(shape,position,Quaternion.Identity) { }
}

/// <summary>Geometry is immutable. A body can share a collider with other instances.</summary>
public readonly partial record struct Collider
{
    // ImmutableArray compares the identity of its backing array. Shape and
    // joint values also need to compare equal after a scene round trip.
    private sealed class Contents(ImmutableArray<ColliderPart> parts,ImmutableArray<Vector3> vertices,
        ImmutableArray<uint> indices) : IEquatable<Contents>
    {
        internal readonly ImmutableArray<ColliderPart> Parts=parts;
        internal readonly ImmutableArray<Vector3> Vertices=vertices;
        internal readonly ImmutableArray<uint> Indices=indices;
        public bool Equals(Contents? other)=>ReferenceEquals(this,other) ||
            (other!=null && Parts.AsSpan().SequenceEqual(other.Parts.AsSpan()) &&
             Vertices.AsSpan().SequenceEqual(other.Vertices.AsSpan()) && Indices.AsSpan().SequenceEqual(other.Indices.AsSpan()));
        public override bool Equals(object? other)=>other is Contents data && Equals(data);
        public override int GetHashCode()
        {
            var hash=new HashCode();
            foreach (var part in Parts) hash.Add(part);
            foreach (var vertex in Vertices) hash.Add(vertex);
            foreach (var index in Indices) hash.Add(index);
            return hash.ToHashCode();
        }
    }

    public ImmutableArray<ColliderPart> Parts=>data?.Parts ?? [];
    public ImmutableArray<Vector3> Vertices=>data?.Vertices ?? [];
    public ImmutableArray<uint> Indices=>data?.Indices ?? [];
    private Collider(ColliderKind kind,Contents contents)
    {
        Kind=(uint)kind;
        data=contents;
    }

    /// <summary>One or more positioned shapes. Nested compounds are flattened to rigid local frames.</summary>
    public static Collider Compound(params ReadOnlySpan<ColliderPart> parts)
    {
        if (parts.Length is <1 or >1024) throw new ArgumentOutOfRangeException(nameof(parts));
        var flat=ImmutableArray.CreateBuilder<ColliderPart>(parts.Length);
        foreach (var part in parts)
        {
            if (part.Rotation.LengthSquared() is not (>=.999f and <=1.001f))
                throw new ArgumentException("A collision part needs a unit rotation",nameof(parts));
            if (part.Shape.Type==ColliderKind.Compound)
            {
                if (part.Shape.Parts.Length>1024-flat.Count) throw new ArgumentOutOfRangeException(nameof(parts));
                var orientation=Quaternion.Normalize(part.Rotation);
                foreach (var child in part.Shape.Parts)
                    flat.Add(new(child.Shape,Vector3.Transform(child.Position,orientation)+part.Position,
                        Quaternion.Normalize(orientation*child.Rotation)));
            }
            else
            {
                if (flat.Count==1024) throw new ArgumentOutOfRangeException(nameof(parts));
                flat.Add(part);
            }
        }
        return new(ColliderKind.Compound,new(flat.ToImmutable(),[],[]));
    }

    /// <summary>Build a moving or static convex hull from local points.
    /// The solver can retain up to 256 extreme points on the final hull.</summary>
    public static Collider ConvexHull(ReadOnlySpan<Vector3> points)
    {
        if (points.Length is <4 or >1048576) throw new ArgumentOutOfRangeException(nameof(points));
        return new(ColliderKind.ConvexHull,new([],[..points],[]));
    }

    /// <summary>A static surface. Indices form counterclockwise front faces in body coordinates.</summary>
    public static Collider TriangleMesh(ReadOnlySpan<Vector3> vertices,ReadOnlySpan<uint> indices)
    {
        if (vertices.Length is <3 or >1048576) throw new ArgumentOutOfRangeException(nameof(vertices));
        if (indices.Length is <3 or >3145728 || indices.Length%3!=0)
            throw new ArgumentOutOfRangeException(nameof(indices));
        return new(ColliderKind.TriangleMesh,new([],[..vertices],[..indices]));
    }
}

public enum JointKind : uint { Hinge=1, Slider=2, Point=3, Fixed=4 }

/// <summary>Attach a dynamic owner to the world (Other zero) or a body ID.
/// Pivot and axis are local to the owner. The initial pose defines the joint's zero.</summary>
public readonly record struct BodyJoint(JointKind Kind,Vector3 Pivot,Vector3 Axis=default,
    float Minimum=0,float Maximum=0,float Friction=0,ulong Other=0,bool CollideConnected=false)
{
    public static BodyJoint Hinge(Vector3 pivot,Vector3 axis,float minimum=-MathF.PI,float maximum=MathF.PI,
                                  float frictionTorque=0,ulong other=0)=>
        new(JointKind.Hinge,pivot,axis,minimum,maximum,frictionTorque,other);
    public static BodyJoint Slider(Vector3 pivot,Vector3 axis,float minimum,float maximum,
                                   float frictionForce=0,ulong other=0)=>
        new(JointKind.Slider,pivot,axis,minimum,maximum,frictionForce,other);
    public static BodyJoint Point(Vector3 pivot,ulong other=0)=>new(JointKind.Point,pivot,Other:other);
    public static BodyJoint Fixed(ulong other=0)=>new(JointKind.Fixed,default,Other:other);
}

public readonly partial record struct BodyDefinition
{
    private sealed class JointSet(ImmutableArray<BodyJoint> value) : IEquatable<JointSet>
    {
        internal readonly ImmutableArray<BodyJoint> Items=value;
        public bool Equals(JointSet? other)=>ReferenceEquals(this,other) ||
            (other!=null && Items.AsSpan().SequenceEqual(other.Items.AsSpan()));
        public override bool Equals(object? other)=>other is JointSet set && Equals(set);
        public override int GetHashCode()
        {
            var hash=new HashCode();
            foreach (var joint in Items) hash.Add(joint);
            return hash.ToHashCode();
        }
    }
    public ImmutableArray<BodyJoint> Joints=>Constraints?.Items ?? [];

    /// <summary>Replace all joints on this body. Give no arguments to remove them.</summary>
    public BodyDefinition WithJoints(params ReadOnlySpan<BodyJoint> joints)
    {
        if (joints.Length>256) throw new ArgumentOutOfRangeException(nameof(joints));
        return this with { Constraints=joints.IsEmpty ? null : new([..joints]) };
    }
}
