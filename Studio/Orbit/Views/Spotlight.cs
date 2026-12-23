using System.Numerics;

namespace Cosmic.Studio;
internal sealed partial class WorldView
{
    // Rotate the linear part in the parent's space. A local-scale decomposition
    // would lose shear and could reverse a mirrored lamp. Keep translation fixed.
    internal static Matrix4x4 AimTransform(Matrix4x4 local,Matrix4x4 parent,Vector3 target)
    {
        if (!Matrix4x4.Invert(parent,out var inverse))
            throw new InvalidOperationException("The lamp's parent has a singular transform.");
        var toward=Vector3.Transform(target,inverse)-local.Translation;
        if (!(toward.LengthSquared()>1e-12f))
            throw new InvalidOperationException("Pick a surface away from the light.");
        var a=Vector3.Normalize(-new Vector3(local.M31,local.M32,local.M33));
        var b=Vector3.Normalize(toward);
        var axis=Vector3.Cross(a,b);
        float cosine=Vector3.Dot(a,b);
        float sine=axis.Length();
        if (sine<1e-7f)
        {
            if (cosine>0) return local;
            axis=Vector3.Normalize(Vector3.Cross(a,Math.Abs(a.Y)<.9f ? Vector3.UnitY : Vector3.UnitX));
        }
        else axis/=sine;
        var result=local*Matrix4x4.CreateFromAxisAngle(axis,MathF.Atan2(sine,cosine));
        result.Translation=local.Translation;
        return result;
    }

    private void AimSpotlight(ulong id,SurfaceHit hit)
    {
        if (hit.Object==0)
        {
            session.Report("No surface there. Pick a visible mesh to aim the light.");
            return;
        }
        var lamp=session.Project.Find(id);
        var parent=lamp.Parent==0 ? Matrix4x4.Identity : session.Project.Find(lamp.Parent).World;
        var next=AimTransform(lamp.Local,parent,hit.Point.World);
        if (next!=lamp.Local)
            session.Edit((editor,revision)=>editor.TransformBatch(revision,
                [new(id.ToString(),lamp.Parent.ToString(),EditService.Matrix(next))]));
        float distance=Vector3.Distance(hit.Point.World,lamp.World.Translation);
        string note=distance>=lamp.Light!.Range ? "   ·   Increase Range to reach this surface" : "";
        session.Report($"Aimed {lamp.Name}   ·   {distance:0.###} m"+note);
    }
}
