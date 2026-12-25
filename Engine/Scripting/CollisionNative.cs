using System.Numerics;
using System.Runtime.InteropServices;

namespace Cosmic;

internal static unsafe partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct CollisionPart
    {
        public ColliderKind Shape;
        public Vector3 Size,Position;
        public Quaternion Rotation;
        public uint Vertices,Indices;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Joint
    {
        public ulong Other;
        public JointKind Kind;
        public uint Flags;
        public Vector3 Pivot,Axis;
        public float Minimum,Maximum,Friction;
        public uint Reserved;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Geometry
    {
        public CollisionPart* Parts;
        public Vector3* Vertices;
        public uint* Indices;
        public Joint* Joints;
        public uint PartCount,VertexCount,IndexCount,JointCount;

        private static Collider Primitive(ColliderKind kind,Vector3 size)=>kind switch
        {
            ColliderKind.Box=>Collider.Box(size),
            ColliderKind.Sphere=>Collider.Sphere(size.X),
            ColliderKind.Capsule=>Collider.Capsule(size.X,size.Y),
            _=>throw new InvalidOperationException("Unknown collider type")
        };

        // Copy immutable managed values while the native owner still holds the view.
        internal static Collider Shape(nint pointer,ColliderKind kind,Vector3 size)
        {
            if (kind<=ColliderKind.Capsule) return Primitive(kind,size);
            var view=(Geometry*)pointer;
            if (view==null || view->PartCount is <1 or >1024 || view->VertexCount>1048576 ||
                view->IndexCount>3145728 || (kind!=ColliderKind.Compound && view->PartCount!=1))
                throw new InvalidOperationException("Invalid body geometry");
            var parts=new ColliderPart[view->PartCount];
            var vertices=new ReadOnlySpan<Vector3>(view->Vertices,(int)view->VertexCount);
            var indices=new ReadOnlySpan<uint>(view->Indices,(int)view->IndexCount);
            for (int i=0;i<parts.Length;++i)
            {
                ref readonly var part=ref view->Parts[i];
                int n=checked((int)part.Vertices),m=checked((int)part.Indices);
                var shape=part.Shape switch
                {
                    ColliderKind.TriangleMesh=>Collider.TriangleMesh(vertices[..n],indices[..m]),
                    ColliderKind.ConvexHull=>Collider.ConvexHull(vertices[..n]),
                    _=>Primitive(part.Shape,part.Size)
                };
                parts[i]=new(shape,part.Position,part.Rotation);
                vertices=vertices[n..];
                indices=indices[m..];
            }
            return kind==ColliderKind.Compound ? Collider.Compound(parts) : parts[0].Shape;
        }

        internal static BodyDefinition Attach(nint pointer,in BodyDefinition body)
        {
            var view=(Geometry*)pointer;
            if (view==null || view->JointCount==0) return body;
            if (view->JointCount>256) throw new InvalidOperationException("Invalid joint count");
            var joints=new BodyJoint[view->JointCount];
            for (int i=0;i<joints.Length;++i)
            {
                ref readonly var j=ref view->Joints[i];
                joints[i]=new(j.Kind,j.Pivot,j.Axis,j.Minimum,j.Maximum,j.Friction,j.Other,j.Flags!=0);
            }
            return body.WithJoints(joints);
        }
    }

    // One lease spans a synchronous command. The common primitive-only
    // path rents no arrays or pins. Complex geometry is flattened once
    // for the borrowing API and all pins are released on failure too.
    internal sealed class BodyPins : IDisposable
    {
        private List<GCHandle>? handles;
        private long bytes;
        private readonly long maximum;
        internal BodyPins(long maximumBytes=64L<<20)=>maximum=maximumBytes;
        private T* Pin<T>(T[] data) where T:unmanaged
        {
            if (data.Length==0) return null;
            handles??=[];
            handles.EnsureCapacity(handles.Count+1);
            var pin=GCHandle.Alloc(data,GCHandleType.Pinned);
            handles.Add(pin);
            return (T*)pin.AddrOfPinnedObject();
        }
        public void Dispose()
        {
            if (handles==null) return;
            foreach (var handle in handles) handle.Free();
            handles=null;
        }

        internal nint Pack(in BodyDefinition body)
        {
            var root=body.Shape;
            bool compound=root.Type==ColliderKind.Compound;
            int count=compound ? root.Parts.Length : root.Type>ColliderKind.Capsule ? 1 : 0;
            if (count==0 && body.Joints.IsEmpty) return 0;
            int vertices=0,indices=0;
            for (int i=0;i<count;++i)
            {
                var shape=compound ? root.Parts[i].Shape : root;
                vertices+=shape.Vertices.Length;
                indices+=shape.Indices.Length;
                if (vertices>1048576 || indices>3145728)
                    throw new ArgumentException("A collision body exceeds the vertex or triangle budget",nameof(body));
            }
            bytes+=sizeof(Geometry)+count*sizeof(CollisionPart)+vertices*sizeof(Vector3)+indices*sizeof(uint)+
                   body.Joints.Length*sizeof(Joint);
            if (bytes>maximum) throw new ArgumentException("Collision data exceeds the command byte budget",nameof(body));
            var parts=new CollisionPart[count];
            var points=new Vector3[vertices];
            var triangles=new uint[indices];
            var joints=new Joint[body.Joints.Length];
            int first=0,index=0;
            for (int i=0;i<count;++i)
            {
                var part=compound ? root.Parts[i] : new ColliderPart(root);
                var shape=part.Shape;
                parts[i]=new CollisionPart { Shape=shape.Type,Size=shape.Size,Position=part.Position,
                    Rotation=part.Rotation,Vertices=(uint)shape.Vertices.Length,Indices=(uint)shape.Indices.Length };
                shape.Vertices.AsSpan().CopyTo(points.AsSpan(first));
                shape.Indices.AsSpan().CopyTo(triangles.AsSpan(index));
                first+=shape.Vertices.Length;
                index+=shape.Indices.Length;
            }
            for (int i=0;i<joints.Length;++i)
            {
                var joint=body.Joints[i];
                joints[i]=new Joint { Other=joint.Other,Kind=joint.Kind,Flags=joint.CollideConnected ? 1u : 0,
                    Pivot=joint.Pivot,Axis=joint.Axis,Minimum=joint.Minimum,Maximum=joint.Maximum,Friction=joint.Friction };
            }
            var view=new Geometry { Parts=Pin(parts),Vertices=Pin(points),Indices=Pin(triangles),Joints=Pin(joints),
                PartCount=(uint)count,VertexCount=(uint)vertices,IndexCount=(uint)indices,JointCount=(uint)joints.Length };
            return (nint)Pin<Geometry>([view]);
        }
    }
}
