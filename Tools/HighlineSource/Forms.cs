using System.Numerics;
using MeridianSource;
using static System.MathF;

namespace HighlineSource;

// Surfaces of revolution about Y. Each section joins two rings. Duplicate
// vertices on a profile break deliberately separate the normals of an edge.
internal static class Forms
{
    internal static void Turn(this Mesh mesh, Finish finish, Vector3 center, ReadOnlySpan<Vector2> profile,
        float stretch = 1, int segments = 32, bool smooth = false)
    {
        if (!mesh.Parts.TryGetValue(finish,out var part)) mesh.Parts.Add(finish,part=new());
        for (int i=1;i<profile.Length;++i)
        {
            var lower=profile[i-1];
            var upper=profile[i];
            var lo=smooth && i>1 ? upper-profile[i-2] : upper-lower;
            var hi=smooth && i+1<profile.Length ? profile[i+1]-lower : upper-lower;
            int Vertex(bool top,int slice)
            {
                var point=top ? upper : lower;
                var tangent=top ? hi : lo;
                float angle=Tau*slice/segments;
                var radial=new Vector3(Cos(angle),0,Sin(angle));
                var p=new Vector3(radial.X*point.X,point.Y,radial.Z*point.X*stretch);
                var n=new Vector3(radial.X*tangent.Y,-tangent.X,radial.Z*tangent.Y/stretch);
                if (smooth && point.X==0) n=new(0,Sign(n.Y),0);
                return part.Add(center+p,Vector3.Normalize(n));
            }
            int a=Vertex(false,0),b=Vertex(true,0);
            for (int k=1;k<=segments;++k)
            {
                int c=Vertex(true,k%segments),d=Vertex(false,k%segments);
                if (profile[i].X!=0) part.Triangles.AddRange([a,b,c]);
                if (profile[i-1].X!=0) part.Triangles.AddRange([a,c,d]);
                (a,b)=(d,c);
            }
        }
    }

    internal static void Oval(this Mesh mesh, Finish finish, float x,float y,float z,
        float width,float height,float depth,int segments=24)
    {
        const int steps=12;
        Span<Vector2> profile=stackalloc Vector2[steps+1];
        for (int i=0;i<=steps;++i)
        {
            float angle=PI*(i/(float)steps-.5f);
            profile[i]=new(i==0||i==steps ? 0 : width*.5f*Cos(angle),height*.5f*Sin(angle));
        }
        mesh.Turn(finish,new(x,y,z),profile,depth/width,segments,true);
    }

    internal static void Post(this Mesh mesh, Finish finish,float x,float y,float z,
        float radius,float height,int segments=24)
    {
        float e=Min(.014f,.25f*Min(radius,height));
        mesh.Turn(finish,new(x,y,z),[new(0,0),new(radius-e,0),new(radius,e),
            new(radius,height-e),new(radius-e,height),new(0,height)],1,segments);
    }
}
