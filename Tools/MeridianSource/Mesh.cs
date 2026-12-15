using System.Numerics;
using static System.MathF;

namespace MeridianSource;

internal readonly record struct Vertex(Vector3 Position, Vector3 Normal, Vector2 Uv);
internal sealed class Primitive
{
    internal readonly List<Vertex> Vertices = [];
    internal readonly List<int> Triangles = [];
    private readonly Dictionary<Vertex,int> index = [];

    internal int Add(Vector3 position, Vector3 normal)
    {
        // A metric planar mapping per dominant face. Keep adjacent front
        // details in the same grain without stretching the turned edges.
        var axis = Vector3.Abs(normal);
        Vector2 st = axis.Z >= Max(axis.X,axis.Y) ? new(position.X,-position.Y) :
                     axis.X > axis.Y ? new(position.Z,-position.Y) : new(position.X,position.Z);
        var vertex = new Vertex(position,normal,st * .68f);
        if (!index.TryGetValue(vertex, out int row))
        {
            row = Vertices.Count;
            index.Add(vertex,row);
            Vertices.Add(vertex);
        }
        return row;
    }
}

internal sealed class Mesh(string name)
{
    internal string Name { get; } = name;
    internal readonly Dictionary<Finish,Primitive> Parts = [];
    private Primitive Part(Finish finish)
    {
        if (!Parts.TryGetValue(finish,out var p)) Parts.Add(finish,p = new());
        return p;
    }

    private static Vector2 Unit(float angle) => new(Cos(angle),Sin(angle));
    private static Vector2 Rotate(Vector2 v, float angle) => v.X * Unit(angle) + v.Y * Unit(angle + PI/2);
    private void Triangle(Finish m, Vector3 a, Vector3 b, Vector3 c)
    {
        var n = Vector3.Cross(b-a,c-a);
        if (n.LengthSquared() < 1e-20f) return;
        n = Vector3.Normalize(n);
        var p = Part(m);
        p.Triangles.Add(p.Add(a,n));
        p.Triangles.Add(p.Add(b,n));
        p.Triangles.Add(p.Add(c,n));
    }
    private void Face(Finish m, Vector3 a, Vector3 b, Vector3 c, Vector3 d)
    {
        Triangle(m,a,b,c);
        Triangle(m,a,c,d);
    }

    // Revolve a profile in radius/depth space. Give each segment its own
    // normal across a chamfer, with a continuous normal around the rim.
    private void Lathe(Finish m, Vector2 center, ReadOnlySpan<Vector2> profile, int steps, float start, float sweep)
    {
        var p = Part(m);
        for (int j = 0; j < profile.Length; ++j)
        {
            Vector2 a = profile[j], b = profile[(j+1)%profile.Length];
            if (a == b || (a.X == 0 && b.X == 0)) continue;
            var slope = Vector2.Normalize(new Vector2(b.Y-a.Y,a.X-b.X));
            int from = -1, to = -1;
            for (int i = 0; i <= steps; ++i)
            {
                var radial = Unit(i == steps && sweep == Tau ? start : start + sweep * i / steps);
                var normal = new Vector3(radial*slope.X,slope.Y);
                var u = p.Add(new(center+radial*a.X,a.Y),normal);
                var v = p.Add(new(center+radial*b.X,b.Y),normal);
                if (i > 0)
                {
                    if (a.X > 0) { p.Triangles.Add(from); p.Triangles.Add(u); p.Triangles.Add(v); }
                    if (b.X > 0) { p.Triangles.Add(from); p.Triangles.Add(v); p.Triangles.Add(to); }
                }
                (from,to) = (u,v);
            }
        }
        if (sweep == Tau) return;
        Vector2 mean = default;
        foreach (var point in profile) mean += point;
        mean /= profile.Length;
        for (int side = 0; side < 2; ++side)
        {
            var r = Unit(start+side*sweep);
            Vector3 At(Vector2 v) => new(center+r*v.X,v.Y);
            for (int i = 0; i < profile.Length; ++i)
            {
                var a = At(profile[i]);
                var b = At(profile[(i+1)%profile.Length]);
                if (a != b) Triangle(m,At(mean),side == 0 ? a : b,side == 0 ? b : a);
            }
        }
    }

    // z is always the front face. Positive depth extends away from the camera.
    internal void Ring(Finish m, float inner, float outer, float z, float depth, float bevel = .008f,
                       int steps = 128, float x = 0, float y = 0, float start = 0, float sweep = Tau)
    {
        if (inner < 0 || outer <= inner || depth <= 0) throw new ArgumentOutOfRangeException(nameof(inner));
        float e = Min(bevel,.45f*Min(depth,outer-inner));
        float f = inner == 0 ? 0 : e;
        Span<Vector2> profile = stackalloc Vector2[] {
            new(inner+f,z-depth), new(outer-e,z-depth), new(outer,z-depth+e),
            new(outer,z-e), new(outer-e,z), new(inner+f,z), new(inner,z-f), new(inner,z-depth+f)
        };
        Lathe(m,new(x,y),profile,steps,start,sweep);
    }
    internal void Disc(Finish m, float x, float y, float z, float radius, float depth, float bevel = .006f, int steps = 28)
        => Ring(m,0,radius,z,depth,bevel,steps,x,y);
    internal void Wire(Finish m, float radius, float z, float thickness, float x = 0, float y = 0, int steps = 128)
    {
        Span<Vector2> profile = stackalloc Vector2[8];
        for (int i = 0; i < profile.Length; ++i)
            profile[i] = new Vector2(radius,z) + Unit(Tau*i/profile.Length) * thickness;
        Lathe(m,new(x,y),profile,steps,0,Tau);
    }

    // Convex or star-shaped outline, wound counterclockwise about the center.
    internal void Plate(Finish m, Vector2 center, ReadOnlySpan<Vector2> shape, float z, float depth,
                        float bevel = 0, float inset = 0)
    {
        for (int i = 0; i < shape.Length; ++i)
        {
            var a = shape[i];
            var b = shape[(i+1)%shape.Length];
            var c = Vector2.Lerp(a,center,inset);
            var d = Vector2.Lerp(b,center,inset);
            Triangle(m,new(center,z),new(c,z),new(d,z));
            Triangle(m,new(center,z-depth),new(b,z-depth),new(a,z-depth));
            Face(m,new(a,z-depth),new(b,z-depth),new(b,z-bevel),new(a,z-bevel));
            if (bevel > 0) Face(m,new(a,z-bevel),new(b,z-bevel),new(d,z),new(c,z));
        }
    }

    // Chamfer all twelve edges of a brass rail or key.
    internal void Box(Finish m, float x, float y, float z, float width, float height, float depth,
                      float angle = 0, float bevel = .008f)
    {
        float e = Min(bevel, .44f * Min(Min(width,height),depth));
        var origin = new Vector3(x,y,z-depth*.5f);
        var a = new Vector3(Unit(angle),0);
        Vector3[] axes = [a,new(-a.Y,a.X,0),Vector3.UnitZ];
        float[] half = [width*.5f,height*.5f,depth*.5f];
        for (int axis = 0; axis < 3; ++axis)
        {
            int u = (axis+1)%3, v = (axis+2)%3;
            var r = axes[u]*(half[u]-e);
            var t = axes[v]*(half[v]-e);
            for (int sign = -1; sign <= 1; sign += 2)
            {
                var n = axes[axis]*sign;
                var face = origin+n*half[axis];
                Face(m,face-sign*r-t,face+sign*r-t,face+sign*r+t,face-sign*r+t);
                if (e == 0) continue;
                for (int end = -1; end <= 1; end += 2)
                {
                    var anchor = face+end*r;
                    var slope = (axes[u]*end-n)*e;
                    var s = t*sign*end;
                    Face(m,anchor-s,anchor+slope-s,anchor+slope+s,anchor+s);
                }
            }
        }
        if (e == 0) return;
        for (int corner = 0; corner < 8; ++corner)
        {
            int sx = (corner&1)==0 ? -1 : 1, sy = (corner&2)==0 ? -1 : 1, sz = (corner&4)==0 ? -1 : 1;
            var ca = origin + axes[0]*(sx*(half[0]-e)) + axes[1]*(sy*(half[1]-e)) + axes[2]*(sz*(half[2]-e));
            var u = ca + axes[0]*(e*sx);
            var v = ca + axes[1]*(e*sy);
            var w = ca + axes[2]*(e*sz);
            if (sx*sy*sz > 0) Triangle(m,u,v,w);
            else Triangle(m,u,w,v);
        }
    }
    internal void Line(Finish m, Vector2 a, Vector2 b, float z, float width, float depth)
    {
        var center = (a+b)*.5f;
        var delta = b-a;
        Box(m,center.X,center.Y,z,delta.Length()+width*.42f,width,depth,Atan2(delta.Y,delta.X),width*.2f);
    }

    internal void Star(Finish m, float x, float y, float z, float radius, float fraction, int count,
                       float rotation = 0, float depth = .014f, float peak = .005f)
    {
        var center = new Vector2(x,y);
        var points = new Vector2[count*2];
        for (int i = 0; i < points.Length; ++i)
            points[i] = center + Unit(rotation+i*PI/count) * (radius * (i%2 == 0 ? 1 : fraction));
        Plate(m,center,points,z,depth,peak,.82f);
    }

    internal void Moon(Finish m, float x, float y, float z, float radius)
    {
        var c = new Vector2(x,y);
        float start = Acos(.31f);
        Vector3 a = new(c + Rotate(Unit(start)*radius, .48f),z);
        Vector3 b = a;
        for (int i = 1; i <= 42; ++i)
        {
            float t = i/42f;
            Vector3 outer = new(c + Rotate(Unit(start+(Tau-2*start)*t)*radius,.48f),z);
            Vector3 inner = i == 42 ? outer :
                new(c + Rotate((Unit(PI-start+2*start*t)+new Vector2(.62f,0))*radius,.48f),z);
            var d = Vector3.UnitZ*.016f;
            Face(m,a,outer,inner,b);
            Face(m,outer,a,a-d,outer-d);
            Face(m,b,inner,inner-d,b-d);
            Face(m,a-d,b-d,inner-d,outer-d);
            a = outer;
            b = inner;
        }
    }
}

