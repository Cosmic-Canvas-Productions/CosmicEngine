using MeridianSource;
using Switchyard;
using System.Numerics;
using static MeridianSource.Finish;
using static System.MathF;

namespace SwitchyardSource;

internal static partial class Yard
{
    // Sweep a closed, counterclockwise rail cross section along the same
    // curve the simulation uses. The head has a flat contact face with a
    // bevel on both sides. A tangent at every section keeps the shine
    // continuous over the bend.
    private static void RailSection(Mesh m, int route, float start, float end, int steps, float offset,
                                    Finish material, ReadOnlySpan<Vector2> section)
    {
        if (!m.Parts.TryGetValue(material,out var p)) m.Parts.Add(material,p = new());
        for (int j=0; j<section.Length; ++j)
        {
            var a = section[j];
            var b = section[(j+1)%section.Length];
            var normal = Vector2.Normalize(new Vector2(b.Y-a.Y,a.X-b.X));
            int lastA = -1, lastB = -1;
            for (int i=0; i<=steps; ++i)
            {
                var (center,angle) = Track.RailAt(float.Lerp(start,end,(float)i/steps),route);
                var lateral = new Vector2(-Sin(angle),Cos(angle));
                var n = new Vector3(lateral*normal.X,normal.Y);
                int ca = p.Add(new(center+lateral*(offset+a.X),a.Y),n);
                int cb = p.Add(new(center+lateral*(offset+b.X),b.Y),n);
                if (i!=0)
                {
                    p.Triangles.Add(lastA); p.Triangles.Add(lastB); p.Triangles.Add(cb);
                    p.Triangles.Add(lastA); p.Triangles.Add(cb); p.Triangles.Add(ca);
                }
                (lastA,lastB) = (ca,cb);
            }
        }
    }

    private static Mesh Rails(Model model)
    {
        var m = new Mesh("Nickel rails and turnouts");
        var sleeper = new Mesh("Walnut sleeper");
        sleeper.Box(Walnut,0,0,.052f,.082f,.364f,.039f,0,.007f);
        foreach (int side in new[] {-1,1})
        {
            sleeper.Box(Blackened,0,side*Track.Rail,.061f,.081f,.094f,.019f,0,.003f);
            sleeper.Disc(Copper,0,side*(Track.Rail+.035f),.072f,.011f,.013f,.001f,6);
        }
        int serial=0;
        const float h=Track.Height;
        for (int route=1; route<=3; ++route)
        {
            bool straight = route==2;
            float start = straight ? -3.155f : Track.Switch;
            float end = 2.33f;
            int steps = straight ? 1 : 56;
            float bias = route*.00057f;
            RailSection(m,route,start,end,steps,0,Iron,
                [new(-.226f,-.01f),new(.226f,-.01f),new(.193f,.02f+bias),new(-.193f,.02f+bias)]);
            // Keep the crossing bed common until the diverging sleepers
            // clear the straight track. Shorter ties fit between rails.
            int ties = straight ? 34 : 14;
            float tieStart = straight ? start+.025f : .518f;
            for (int i=0;i<ties;++i)
            {
                float x = float.Lerp(tieStart,end-.036f,(float)i/(ties-1));
                var (pt,angle) = Track.RailAt(x,route);
                model.Place(sleeper,pt.X,pt.Y,rotation:angle,
                    name:"Sleeper " + (++serial).ToString("00",System.Globalization.CultureInfo.InvariantCulture));
                if (straight && x>-.27f && x<.45f)
                    m.Box(Walnut,pt.X,pt.Y,.05f,.081f,.365f+.401f*(x+.34f),.039f,angle,.007f);
            }

            foreach (int side in new[] {-1,1})
            {
                float d=side*Track.Rail;
                float z=h+bias;
                RailSection(m,route,start,end,steps,d,Steel,[
                    new(-.027f,.058f),new(.027f,.058f),new(.027f,.067f),new(.009f,.071f),
                    new(.009f,z-.008f),new(-.009f,z-.008f),new(-.009f,.071f),new(-.027f,.067f)]);
                RailSection(m,route,start,end,steps,d,Nickel,[
                    new(-.016f,z-.012f),new(.016f,z-.012f),new(.016f,z-.004f),new(.012f,z),
                    new(-.012f,z),new(-.016f,z-.004f)]);
            }
        }
        // Guardrails, linkage and a chevron marking the scoring line.
        foreach (int k in new[] {-1,1})
        {
            m.Box(Nickel,.45f,Track.Level+k*.051f,.088f,.567f,.014f,.039f);
            m.Box(Iron,-.265f,Track.Level+k*.245f,.068f,.433f,.073f,.091f);
            m.Box(Brass,Track.Switch,Track.Level+k*.245f,.078f,.16f,.068f,.031f);
            Screw(m,-.126f,Track.Level+k*.245f,.091f,.021f,Steel);
            var p = new Vector2(Track.Switch,Track.Level+k*.207f);
            m.Plate(Cream,p,[p+new Vector2(0,-k*.063f),p+new Vector2(k*.051f,k*.033f),
                p+new Vector2(-k*.051f,k*.033f)],.095f,.023f);
        }
        for (int i=0;i<3;++i)
        {
            float x=-1.751f+i*.197f;
            m.Line(Brass,new(x,.024f),new(x+.064f,Track.Level),.04f,.022f,.023f);
            m.Line(Brass,new(x,.136f),new(x+.064f,Track.Level),.04f,.022f,.023f);
        }
        return m;
    }

    private static Mesh Platform(int route)
    {
        var m = new Mesh("Platform " + (char)('A'+route-1));
        var paint = Paint(route);
        // Keep the command and its destination together on one sign.
        // The buffer starts at x=2.228. The front of a cart at the end
        // of its travel reaches x=2.221. No part of it enters the sign.
        m.Box(Blackened,0,0,.063f,.956f,.692f,.097f,0,.027f);
        m.Box(Iron,.013f,0,.092f,.902f,.649f,.092f,0,.023f);
        m.Box(Walnut,.013f,0,.128f,.878f,.609f,.081f,0,.017f);
        Frame(m,Brass,.013f,0,.158f,.851f,.582f,.033f,.054f);
        m.Box(Lacquer,.013f,0,.146f,.802f,.531f,.029f);
        m.Disc(Iron,.166f,0,.173f,.229f,.039f,.009f,36);
        m.Ring(Nickel,.178f,.213f,.19f,.031f,.007f,40,.166f,0);
        m.Disc(paint,.166f,0,.196f,.173f,.038f,.009f,40);
        Emblem(m,route,Tar,.166f,0,.209f,.115f);
        foreach (int side in new[] {-1,1})
        {
            m.Box(Steel,-.579f,side*.267f,.097f,.318f,.077f,.094f);
            m.Box(paint,-.579f,side*.267f,.111f,.258f,.039f,.035f);
            m.Box(Blackened,-.42f,side*.107f,.216f,.072f,.068f,.152f,0,.009f);
            m.Box(Nickel,-.456f,side*.107f,.221f,.052f,.087f,.144f);
            Screw(m,-.229f,side*.213f,.164f,.027f,Nickel);
        }
        m.Box(Brass,-.229f,0,.17f,.289f,.305f,.077f,0,.021f);
        m.Box(Tar,-.229f,0,.183f,.272f,.288f,.044f,0,.016f);
        m.Box(Cream,-.229f,0,.203f,.246f,.259f,.044f,0,.018f);
        Label(m,route==1?"W":route==2?"-":"S",Tar,-.229f,0,.209f,.149f,1,.156f);
        return m;
    }

    private static Mesh Selector()
    {
        var m = new Mesh("Active destination");
        Frame(m,Highlight,.013f,0,.018f,.94f,.672f,.037f,.047f);
        Frame(m,Cream,.013f,0,.022f,.915f,.646f,.014f,.025f);
        foreach (int side in new[] {-1,1})
        {
            m.Box(Highlight,-.56f,.269f*side,.012f,.312f,.075f,.113f);
            m.Box(Cream,-.57f,.269f*side,.023f,.248f,.045f,.021f);
            m.Disc(Highlight,.418f,.271f*side,.033f,.042f,.066f);
            m.Disc(Cream,.418f,.271f*side,.049f,.03f,.03f,.005f);
        }
        return m;
    }

    private static Mesh Freight(int route)
    {
        var m = new Mesh("Express carriage " + (char)('A'+route-1));
        var paint = Paint(route);
        // Steel wheels, hubs, axles, buffers and a sprung underframe.
        var wheel = new Mesh("Steel wheel");
        wheel.Disc(Blackened,0,0,.019f,.072f,.033f,.005f,20);
        wheel.Ring(Nickel,.049f,.069f,.024f,.011f,.003f,20);
        wheel.Disc(Brass,0,0,.029f,.031f,.015f,.005f,12);
        foreach (int k in new[] {-1,1})
        {
            foreach (int s in new[] {-1,1})
                TransformInto(m,wheel,Matrix4x4.CreateRotationX(-s*PI/2) *
                    Matrix4x4.CreateTranslation(k*.159f,s*Track.Rail,.071f));
            m.Box(Blackened,k*.264f,0,.145f,.058f,.082f,.036f);
            m.Box(Nickel,k*.298f,0,.143f,.026f,.113f,.045f);
            m.Box(Brass,0,k*.148f,.131f,.453f,.031f,.043f);
        }
        m.Box(Iron,0,0,.128f,.53f,.284f,.057f);
        m.Box(paint,0,0,.19f,.461f,.31f,.095f,0,.019f);
        m.Box(Tar,0,0,.213f,.477f,.331f,.049f,0,.011f);
        m.Box(paint,0,0,.246f,.455f,.325f,.058f,0,.022f);
        foreach (int k in new[] {-1,1})
        {
            m.Box(Brass,k*.176f,0,.261f,.023f,.329f,.063f,0,.006f);
            m.Box(Iron,k*.176f,0,.266f,.032f,.075f,.015f);
            Screw(m,k*.176f,0,.281f,.016f,Nickel);
        }
        Emblem(m,route,Tar,0,0,.257f,.115f);
        return m;
    }
}
