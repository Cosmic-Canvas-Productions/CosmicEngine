using System.Numerics;
using System.Runtime.InteropServices;

namespace Cosmic;

// Sweep a primitive without rotating it. Omit displacement to test for
// overlap. Rotations use XYZW unit quaternions. Masks select layers 0..31. The default 255 selects 0..7.
[StructLayout(LayoutKind.Sequential)]
public readonly struct ShapeQuery
{
    public readonly ulong Ignore;
    public readonly Vector3 Origin;
    public readonly ColliderKind Shape;
    public readonly Vector3 Size;
    public readonly uint Mask;
    public readonly Quaternion Rotation;
    public readonly Vector3 Displacement;
    private readonly uint sensors;
    public bool IncludeSensors => sensors!=0;

    public ShapeQuery(Collider shape, Vector3 origin, Vector3 displacement=default, Quaternion? rotation=null,
                      ulong ignore=0, uint mask=255, bool includeSensors=false)
    {
        if (shape.Type>ColliderKind.Capsule)
            throw new ArgumentException("Sweep a box, sphere or capsule against any world geometry",nameof(shape));
        Ignore = ignore;
        Origin = origin;
        Shape = shape.Type;
        Size = shape.Size;
        Mask = mask;
        Rotation = rotation ?? Quaternion.Identity;
        Displacement = displacement;
        sensors = includeSensors ? 1u : 0u;
    }
}

[StructLayout(LayoutKind.Sequential)]
public readonly struct ShapeHit
{
    public readonly ulong ObjectId;
    public readonly Vector3 Point;    // point on the hit body in world space
    public readonly float Fraction;   // 0..1, zero for starting overlaps
    public readonly Vector3 Normal;   // outward from hit body, zero if undefined
    public readonly float Depth;      // initial penetration in metres
    private readonly uint sensor, reserved;
    public bool Hit => ObjectId!=0;
    public bool Sensor => sensor!=0;
}

// Only the first Count elements have been written. Total includes all
// matches, even with an empty destination. At most one hit per body.
public readonly record struct ShapeResults(int Count, int Total)
{
    public bool Truncated => Count<Total;
}

// Inspect a completed play step from a host. Never expose a mutable
// world or a pointer to a script or an external query client.
public sealed unsafe partial class Project
{
    private PhysicsWorld QueryWorld(Revision expected) => LivePhysics(expected)
        ?? throw new InvalidOperationException("The current game has no active physics world");

    public void Raycast(Revision expected, ReadOnlySpan<PhysicsRay> rays, Span<PhysicsHit> hits)
    {
        lock (ScriptGate) QueryWorld(expected).Raycast(rays,hits);
    }

    public ShapeHit QueryShape(Revision expected, in ShapeQuery query)
    {
        lock (ScriptGate) return QueryWorld(expected).QueryShape(in query);
    }

    public void QueryShapes(Revision expected, ReadOnlySpan<ShapeQuery> queries, Span<ShapeHit> hits)
    {
        lock (ScriptGate) QueryWorld(expected).QueryShapes(queries,hits);
    }

    public ShapeResults QueryAll(Revision expected, in ShapeQuery query, Span<ShapeHit> hits)
    {
        lock (ScriptGate) return QueryWorld(expected).QueryAll(in query,hits);
    }
}
