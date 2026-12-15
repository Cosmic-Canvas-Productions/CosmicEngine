using MeridianSource;
using System.Numerics;
using static System.MathF;

namespace MoonwakeSource;

internal static class Forms
{
    internal static Primitive Paint(this Mesh target,Finish metal)
    {
        if (!target.Parts.TryGetValue(metal,out var part)) target.Parts.Add(metal,part=new());
        return part;
    }

    // Only rigid transforms and uniform positive scale are used here.
    // Rebuild planar UVs after placement, just as on the other pieces.
    internal static void Copy(this Mesh target,Mesh source,Matrix4x4 placement)
    {
        foreach (var (finish,original) in source.Parts)
        {
            var part=target.Paint(finish);
            int[] map=new int[original.Vertices.Count];
            for (int i=0;i<map.Length;++i)
            {
                var v=original.Vertices[i];
                map[i]=part.Add(Vector3.Transform(v.Position,placement),
                    Vector3.Normalize(Vector3.TransformNormal(v.Normal,placement)));
            }
            foreach (int i in original.Triangles) part.Triangles.Add(map[i]);
        }
    }

    internal static void Triangle(this Mesh mesh,Finish finish,Vector3 a,Vector3 b,Vector3 c)
    {
        var normal=Vector3.Cross(b-a,c-a);
        if (normal.LengthSquared()<1e-14f) return;
        normal=Vector3.Normalize(normal);
        var part=mesh.Paint(finish);
        part.Triangles.AddRange([part.Add(a,normal),part.Add(b,normal),part.Add(c,normal)]);
    }

    internal static void Quad(this Mesh mesh,Finish finish,Vector3 a,Vector3 b,Vector3 c,Vector3 d)
    {
        mesh.Triangle(finish,a,b,c);
        mesh.Triangle(finish,a,c,d);
    }

    // Tapered polygonal spar built on the segment from a to b.
    internal static void Spar(this Mesh mesh,Finish finish,Vector3 a,Vector3 b,float ra,float rb,int n=7)
    {
        Vector3 axis=Vector3.Normalize(b-a);
        Vector3 p=Vector3.Normalize(Vector3.Cross(axis,Abs(axis.Z)>.8f ? Vector3.UnitY : Vector3.UnitZ));
        Vector3 q=Vector3.Cross(axis,p);
        Vector3 Arm(int i)=>p*Cos(Tau*i/n)+q*Sin(Tau*i/n);
        for (int i=0;i<n;++i)
        {
            var t=Arm(i);
            var u=Arm((i+1)%n);
            mesh.Quad(finish,a+t*ra,a+u*ra,b+u*rb,b+t*rb);
            mesh.Triangle(finish,a,a+u*ra,a+t*ra);
            mesh.Triangle(finish,b,b+t*rb,b+u*rb);
        }
    }

    internal static void Petal(this Mesh mesh,Finish finish,Vector3 at,float r,float angle,float width=.47f)
    {
        Vector2 v=new(Cos(angle),Sin(angle)),w=new(-v.Y,v.X);
        var a=new Vector2(at.X,at.Y);
        mesh.Plate(finish,a+v*(r*.54f),[a,a+v*r*.57f-w*r*width,a+v*r*.92f-w*r*width*.63f,
            a+v*r,a+v*r*.92f+w*r*width*.63f,a+v*r*.57f+w*r*width],at.Z,r*.13f);
    }

    internal static void Blossom(this Mesh mesh,Finish finish,Vector3 at,float radius,float phase)
    {
        for (int i=0;i<5;++i) mesh.Petal(finish,at,radius,phase+Tau*i/5,.41f);
        mesh.Disc(Finish.Gold,at.X,at.Y,at.Z+radius*.10f,radius*.21f,radius*.23f,0,6);
    }
}
