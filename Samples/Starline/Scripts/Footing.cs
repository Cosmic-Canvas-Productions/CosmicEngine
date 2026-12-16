using Cosmic;
using static System.MathF;

namespace Starline;

// Boots.cs stores one sample per fixed tick of the grounded leg motions.
// The game reads this curve once. The renderer evaluates the full rig as usual.
internal static partial class Footing
{
    private static float Sole(float center,float pitch,float lateral,float upright)
    {
        // Support of the two lower elliptical rings of the boot in the direction
        // of the deck normal. Axial rotation of the boot is its pitch.
        float along=1.49f*upright*pitch;
        float reach=Sqrt(lateral*lateral+along*along);
        return center*upright-.093f*reach+Min(0,.007f*upright-.019f*reach);
    }

    public static float Offset(in AnimationSample pose,float lateral,float upright)
    {
        int row;
        int n=(int)pose.ElapsedTicks;
        if(pose.From.Clip==0 && pose.To.Clip==3 && pose.FadeTicks==12 && n<12)
            row=60+n;
        else if(pose.From.Clip==3 && pose.To.Clip==0 && pose.FadeTicks==26 && n<26)
        {
            int start=((int)(pose.From.Tick%60)+60-n)%60;
            if(start>12) throw new InvalidDataException("A stop must start at a beat or landing");
            row=72+start*26+n;
        }
        else if(pose.To.Clip==3 && !pose.Fading) row=(int)(pose.To.Tick%60);
        else if(pose.From.Clip==3 && pose.To.Clip==4 && n==0) row=(int)(pose.From.Tick%60);
        else return .258f*Abs(lateral);
        var data=Curve.Slice(4*row,4);
        float right=data[0]/50000f,rp=data[1]/30000f;
        float left=data[2]/50000f,lp=data[3]/30000f;
        float level=Min(Sole(right,rp,0,1),Sole(left,lp,0,1));
        float bank=Min(Sole(right,rp,lateral,upright)-.165f*lateral,
                       Sole(left,lp,lateral,upright)+.165f*lateral);
        // Keep the natural gap when neither foot is planted.
        return Max(0,level)-bank;
    }
}
