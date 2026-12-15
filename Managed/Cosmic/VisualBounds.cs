using System.Numerics;
using System.Runtime.InteropServices;

namespace Cosmic;

[StructLayout(LayoutKind.Sequential)]
public readonly record struct VisualBounds(Vector3 Minimum,Vector3 Maximum,uint ObjectCount,uint MeshCount)
{
    public bool HasGeometry => MeshCount!=0;
    public Vector3 Center
    {
        get
        {
            static float Midpoint(float a,float b) => (float)(((double)a+b)*.5);
            return new(Midpoint(Minimum.X,Maximum.X),Midpoint(Minimum.Y,Maximum.Y),Midpoint(Minimum.Z,Maximum.Z));
        }
    }
}

// Offset is in frame axes. Pivot is the complete world transform of the
// proposed body. A box can be absent, for example on a camera-only branch.
public readonly record struct BoxFit(Matrix4x4 Pivot,Vector3 Offset,Vector3 HalfExtents);
public readonly record struct MeasuredBox(VisualBounds Bounds,BoxFit? Fit);

internal static unsafe partial class Native
{
    [LibraryImport(Library)]
    internal static partial int cosmic_bounds(RuntimeHandle owner,Revision stamp,ulong id,uint descendants,
        Matrix4x4* frame,out VisualBounds result);
}

public sealed unsafe partial class Project
{
    // The returned range encloses the transformed local bounds of each
    // mesh instance. With no frame the result is in world coordinates.
    // Character meshes use the indexed rest pose with inverse bind applied.
    // Use CharacterBounds for a sample at a specific clip time.
    public VisualBounds Bounds(Revision expected,ulong id,bool descendants=true,Matrix4x4? frame=null)
    {
        var axes=frame.GetValueOrDefault();
        lock (gate) return Measure(expected,id,descendants,frame.HasValue ? &axes : null);
    }

    private VisualBounds Measure(Revision expected,ulong id,bool descendants,Matrix4x4* axes)
    {
        Native.Check(Native.cosmic_bounds(owner,expected,id,descendants?1u:0u,axes,out var result));
        return result;
    }

    // Existing bodies retain their pivot. A new root may instead use
    // the visual center. Remeasure against the actual rounded world
    // position because far from the origin that rounding is visible.
    public MeasuredBox FitBox(Revision expected,ulong id,bool descendants=true,Matrix4x4? frame=null,bool recenter=false)
    {
        var pivot=frame??Matrix4x4.Identity;
        lock (gate)
        {
            var bounds=Measure(expected,id,descendants,&pivot);
            if (!bounds.HasGeometry) return new(bounds,null);
            var extent=bounds;
            var offset=recenter ? bounds.Center : Vector3.Zero;
            if (offset!=Vector3.Zero)
            {
                pivot.Translation+=Vector3.TransformNormal(offset,pivot);
                if (Native.cosmic_body_root_issue(0,in pivot)!=0) return new(bounds,null);
                extent=Measure(expected,id,descendants,&pivot);
            }
            // Keep planar meshes editable. Never truncate an oversized box.
            var half=Vector3.Max(new(.01f),Vector3.Max(-extent.Minimum,extent.Maximum));
            if (half.X>10000 || half.Y>10000 || half.Z>10000) return new(bounds,null);
            return new(bounds,new BoxFit(pivot,offset,half));
        }
    }
}
