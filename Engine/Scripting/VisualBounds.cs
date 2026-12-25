using System.Numerics;
using System.Runtime.InteropServices;

namespace Cosmic;

[StructLayout(LayoutKind.Sequential)]
public readonly record struct VisualBounds(Vector3 Minimum,Vector3 Maximum,uint ObjectCount,uint MeshCount)
{
    public bool HasGeometry => MeshCount!=0;

    /// <summary>The center of the lower face in the measured coordinate system.</summary>
    public Vector3 BaseCenter=>Center with {Y=Minimum.Y};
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

/// <summary>Sample a private pose of the accepted character asset without changing playback.</summary>
public readonly record struct CollisionPose(int Clip,double Seconds=0)
{
    public static CollisionPose Rest=>new(-1);
    public static CollisionPose[] Interval(int clip,double start,double end,int samples)
    {
        if (clip<0 || !(start>=0 && end>=start) || !double.IsFinite(end) || samples is <2 or >4096)
            throw new ArgumentException("Choose a clip interval and 2 to 4096 samples");
        var result=new CollisionPose[samples];
        for (int i=0;i<samples;++i)
            result[i]=new(clip,i==samples-1 ? end : start+(end-start)*((double)i/(samples-1)));
        return result;
    }
}

internal static unsafe partial class Native
{
    [LibraryImport(Library)]
    internal static partial int cosmic_model_bounds(RuntimeHandle owner,Revision stamp,PrefabHandle model,
        ulong mesh,out VisualBounds result);
    [LibraryImport(Library,EntryPoint="cosmic_model_bounds")]
    internal static partial int cosmic_mesh_bounds(RuntimeHandle owner,Revision stamp,nint model,
        ulong mesh,out VisualBounds result);
    [LibraryImport(Library)]
    internal static partial int cosmic_bounds(RuntimeHandle owner,Revision stamp,ulong id,uint descendants,
        Matrix4x4* frame,out VisualBounds result);
    [LibraryImport(Library)]
    internal static partial int cosmic_sample_bounds(RuntimeHandle owner,Revision stamp,ulong id,uint descendants,
        Matrix4x4* frame,uint clip,double seconds,out VisualBounds result);
}

public sealed unsafe partial class Project
{
    /// <summary>Rest-pose bounds before placement, with the assembly root at identity.</summary>
    public VisualBounds ModelBounds(Revision expected,Prefab model)
    {
        ArgumentNullException.ThrowIfNull(model);
        if (model.GameId!=GameId) throw new ArgumentException("Model belongs to another project",nameof(model));
        lock (gate)
        {
            Native.Check(Native.cosmic_model_bounds(owner,expected,model.Handle,0,out var result));
            return result;
        }
    }

    /// <summary>Rest-pose bounds of a single imported mesh, including skinning.</summary>
    public VisualBounds MeshBounds(Revision expected,ulong mesh)
    {
        lock (gate)
        {
            Native.Check(Native.cosmic_mesh_bounds(owner,expected,0,mesh,out var result));
            return result;
        }
    }

    // The returned range encloses the transformed local bounds of each
    // mesh instance. With no frame the result is in world coordinates.
    // Character meshes default to their indexed rest pose. A clip sample
    // measures each skin part in this instance's transformed hierarchy.
    public VisualBounds Bounds(Revision expected,ulong id,bool descendants=true,Matrix4x4? frame=null,
                               CollisionPose? pose=null)
    {
        var axes=frame.GetValueOrDefault();
        lock (gate) return Measure(expected,id,descendants,frame.HasValue ? &axes : null,pose??CollisionPose.Rest);
    }

    private VisualBounds Measure(Revision expected,ulong id,bool descendants,Matrix4x4* axes,CollisionPose pose)
    {
        if (pose.Clip<0 && pose!=CollisionPose.Rest) throw new ArgumentOutOfRangeException(nameof(pose));
        VisualBounds result;
        if (pose==CollisionPose.Rest)
            Native.Check(Native.cosmic_bounds(owner,expected,id,descendants?1u:0u,axes,out result));
        else
            Native.Check(Native.cosmic_sample_bounds(owner,expected,id,descendants?1u:0u,axes,
                checked((uint)pose.Clip),pose.Seconds,out result));
        return result;
    }

    private VisualBounds Measure(Revision expected,ulong id,bool descendants,Matrix4x4* axes,
                                 ReadOnlySpan<CollisionPose> poses)
    {
        if (poses.IsEmpty) throw new ArgumentException("Supply at least one collision pose",nameof(poses));
        var result=Measure(expected,id,descendants,axes,poses[0]);
        foreach (var sample in poses[1..])
        {
            var next=Measure(expected,id,descendants,axes,sample);
            result=result with { Minimum=Vector3.Min(result.Minimum,next.Minimum),
                Maximum=Vector3.Max(result.Maximum,next.Maximum) };
        }
        return result;
    }

    // Existing bodies retain their pivot. A new root may instead use
    // the visual center. Remeasure against the actual rounded world
    // position because far from the origin that rounding is visible.
    public MeasuredBox FitBox(Revision expected,ulong id,bool descendants=true,Matrix4x4? frame=null,
                              bool recenter=false,CollisionPose? pose=null)=>
        FitBoxForPoses(expected,id,[pose??CollisionPose.Rest],descendants,frame,recenter);

    /// <summary>Enclose the supplied discrete samples. Motion between samples is not inferred.</summary>
    public MeasuredBox FitBoxForPoses(Revision expected,ulong id,ReadOnlySpan<CollisionPose> poses,
                                     bool descendants=true,Matrix4x4? frame=null,bool recenter=false)
    {
        var pivot=frame??Matrix4x4.Identity;
        lock (gate)
        {
            var bounds=Measure(expected,id,descendants,&pivot,poses);
            if (!bounds.HasGeometry) return new(bounds,null);
            var extent=bounds;
            var offset=recenter ? bounds.Center : Vector3.Zero;
            if (offset!=Vector3.Zero)
            {
                pivot.Translation+=Vector3.TransformNormal(offset,pivot);
                if (Native.cosmic_body_root_issue(0,in pivot)!=0) return new(bounds,null);
                extent=Measure(expected,id,descendants,&pivot,poses);
            }
            // Keep planar meshes editable. Never truncate an oversized box.
            var half=Vector3.Max(new(.01f),Vector3.Max(-extent.Minimum,extent.Maximum));
            if (half.X>10000 || half.Y>10000 || half.Z>10000) return new(bounds,null);
            return new(bounds,new BoxFit(pivot,offset,half));
        }
    }
}
