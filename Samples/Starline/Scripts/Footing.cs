using Cosmic;
using System.Numerics;
using static System.MathF;
using M=System.Numerics.Matrix4x4;

namespace Starline;

public sealed partial class Transit
{
    // Character-specific calibration in ankle-local coordinates. Leave both
    // names blank on a floating character or a rig without separate feet.
    [Expose(106)] public string RightAnkle="AnkleR";
    [Expose(107)] public string LeftAnkle="AnkleL";
    [Expose(108)] public Vector3 SoleCenter=new(0,-.092f,.047f);
    [Expose(109,Minimum=0)] public float SoleRadius=.093f;
    [Expose(110,Minimum=0)] public float DepthRatio=1.49f;
    [Expose(111,Minimum=0)] public float RimHeight=.007f;
    [Expose(112,Minimum=0)] public float RimExtra=.019f;
    private int right,left;

    private void BindFeet(CharacterInfo rig)
    {
        right=RightAnkle.Length==0 ? -1 : rig.Bone(RightAnkle);
        left=LeftAnkle.Length==0 ? -1 : rig.Bone(LeftAnkle);
    }

    private float Sole(in M foot,float lateral,float upright)
    {
        // Support of two elliptical sole rings along the deck's normal.
        var center=Vector3.Transform(SoleCenter,foot);
        float across=foot.M11*lateral+foot.M12*upright;
        float up=foot.M21*lateral+foot.M22*upright;
        float along=DepthRatio*(foot.M31*lateral+foot.M32*upright);
        float reach=Sqrt(across*across+along*along);
        return center.X*lateral+center.Y*upright-SoleRadius*reach+Min(0,RimHeight*up-RimExtra*reach);
    }

    private float FootOffset(AnimationControl animation,float lateral,float upright)
    {
        if (right<0 && left<0) return 0;
        var a=animation.Bone(right>=0 ? right : left).Model;
        var b=left>=0 && right>=0 ? animation.Bone(left).Model : a;
        float level=Min(Sole(a,0,1),Sole(b,0,1));
        float bank=Min(Sole(a,lateral,upright),Sole(b,lateral,upright));
        // Preserve the animator's gap when neither foot is planted.
        return Max(0,level)-bank;
    }
}
