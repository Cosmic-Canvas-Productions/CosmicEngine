using System.Collections.Immutable;
using System.Numerics;
using System.Runtime.InteropServices;

namespace Cosmic;

public enum CollisionFitKind { CompoundBoxes, CompoundHulls, ConvexHull, TriangleMesh }

/// <summary>One shape, its local bounds and the visual object IDs from which it was baked.</summary>
public readonly record struct CollisionFit(Collider Shape,VisualBounds Bounds,uint OmittedTriangles,
    ImmutableArray<ulong> Sources);

internal static unsafe partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct CollisionRange
    {
        public ulong Object;
        public uint FirstVertex,VertexCount,FirstIndex,IndexCount;
    }
    [StructLayout(LayoutKind.Sequential)]
    internal struct CollisionStream
    {
        public Vector3* Vertices;
        public uint* Indices;
        public CollisionRange* Ranges;
        public uint CapacityVertices,CapacityIndices,CapacityRanges;
        public uint VerticesWritten,IndicesWritten,RangesWritten,Objects;
    }
    [LibraryImport(Library)]
    internal static partial int cosmic_collision_geometry(RuntimeHandle owner,Revision stamp,ulong id,uint descendants,
        Matrix4x4* frame,uint clip,double seconds,CollisionStream* output);
}

public sealed unsafe partial class Project
{
    /// <summary>Copy indexed geometry from an editable library into a rigid frame in metres.
    /// The resulting collider is self-contained. Updating the visual later leaves it unchanged.</summary>
    public CollisionFit FitCollider(Revision expected,ulong id,CollisionFitKind kind,bool descendants=true,
                                    Matrix4x4? frame=null,CollisionPose? pose=null)
    {
        if (sizeof(Native.CollisionStream)!=56 || sizeof(Native.CollisionRange)!=24)
            throw new InvalidOperationException("Unsupported collision geometry layout");
        if (!Enum.IsDefined(kind)) throw new ArgumentOutOfRangeException(nameof(kind));
        var sample=pose??CollisionPose.Rest;
        if (sample.Clip<0 && sample!=CollisionPose.Rest) throw new ArgumentOutOfRangeException(nameof(pose));
        uint clip=unchecked((uint)sample.Clip);
        var basis=frame??Matrix4x4.Identity;
        var stream=default(Native.CollisionStream);
        Vector3[] vertices;
        uint[] indices;
        Native.CollisionRange[] ranges;
        lock (gate)
        {
            Native.Check(Native.cosmic_collision_geometry(owner,expected,id,descendants?1u:0u,&basis,clip,
                sample.Seconds,&stream));
            if (stream.RangesWritten==0) throw new InvalidOperationException("No visual mesh on this selection");
            if (kind is CollisionFitKind.CompoundBoxes or CollisionFitKind.CompoundHulls && stream.RangesWritten>1024)
                throw new InvalidOperationException("Split the selection into compounds of up to 1024 parts");
            vertices=new Vector3[stream.CapacityVertices=stream.VerticesWritten];
            indices=new uint[stream.CapacityIndices=stream.IndicesWritten];
            ranges=new Native.CollisionRange[stream.CapacityRanges=stream.RangesWritten];
            fixed (Vector3* positions=vertices)
            fixed (uint* faces=indices)
            fixed (Native.CollisionRange* parts=ranges)
            {
                stream.Vertices=positions;
                stream.Indices=faces;
                stream.Ranges=parts;
                Native.Check(Native.cosmic_collision_geometry(owner,expected,id,descendants?1u:0u,&basis,clip,
                    sample.Seconds,&stream));
            }
        }
        if (stream.VerticesWritten!=vertices.Length || stream.IndicesWritten!=indices.Length ||
            stream.RangesWritten!=ranges.Length) throw new InvalidOperationException("Collision source changed during copy");

        var bounds=Extent(vertices,stream.Objects,stream.RangesWritten);
        Collider shape;
        uint omitted=0;
        if (kind==CollisionFitKind.TriangleMesh)
        {
            // Imported strips and seams can contain zero-area triangles.
            // Report their number to the author and retain all other faces.
            int used=0;
            for (int i=0;i<indices.Length;i+=3)
            {
                var a=vertices[indices[i]];
                var b=vertices[indices[i+1]];
                var c=vertices[indices[i+2]];
                if (Vector3.Cross(b-a,c-a).LengthSquared()<=1e-24f) { ++omitted;continue; }
                indices[used++]=indices[i];
                indices[used++]=indices[i+1];
                indices[used++]=indices[i+2];
            }
            if (used==0) throw new InvalidOperationException("The selected mesh has no non-degenerate triangles");
            shape=Collider.TriangleMesh(vertices,indices.AsSpan(0,used));
        }
        else if (kind==CollisionFitKind.ConvexHull) shape=Collider.ConvexHull(vertices);
        else
        {
            var parts=new ColliderPart[ranges.Length];
            for (int i=0;i<parts.Length;++i)
            {
                var range=ranges[i];
                var points=vertices.AsSpan((int)range.FirstVertex,(int)range.VertexCount);
                if (kind==CollisionFitKind.CompoundHulls) parts[i]=new(Collider.ConvexHull(points));
                else
                {
                    var box=Extent(points,1,1);
                    var center=box.Center;
                    var half=Vector3.Max(new(.01f),Vector3.Max(center-box.Minimum,box.Maximum-center));
                    parts[i]=new(Collider.Box(half),center);
                }
            }
            shape=Collider.Compound(parts);
        }
        return new(shape,bounds,omitted,[..ranges.Select(range=>range.Object)]);
    }

    private static VisualBounds Extent(ReadOnlySpan<Vector3> vertices,uint objects,uint meshes)
    {
        if (vertices.IsEmpty) throw new InvalidOperationException("Empty visual mesh");
        var min=vertices[0];
        var max=min;
        foreach (var vertex in vertices[1..])
        {
            min=Vector3.Min(min,vertex);
            max=Vector3.Max(max,vertex);
        }
        return new(min,max,objects,meshes);
    }
}
