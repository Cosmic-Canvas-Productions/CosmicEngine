using System.Numerics;
using static System.MathF;
using static MeridianSource.Finish;

namespace MeridianSource;

internal static partial class Program
{
    private static Mesh Bezel()
    {
        var m = new Mesh("Engraved bezel");
        // A deep center well leaves room behind the two sliding shutters.
        m.Disc(Lacquer,0,0,-.153f,1.725f,.47f,.063f,176);
        m.Ring(Walnut,1.255f,1.723f,.288f,.69f,.056f,192);
        m.Ring(Bronze,1.57f,1.755f,.314f,.43f,.029f,192);
        m.Wire(Highlight,1.72f,.313f,.018f,steps:172);
        m.Ring(Brass,1.38f,1.682f,.377f,.12f,.023f,192);
        m.Ring(Lacquer,1.403f,1.621f,.382f,.056f,.008f,192);
        m.Ring(Highlight,1.609f,1.635f,.396f,.048f,.006f,176);
        m.Ring(Bronze,1.359f,1.432f,.425f,.184f,.014f,176);
        m.Wire(Highlight,1.386f,.427f,.01f,steps:176);
        m.Ring(Brass,.918f,.973f,.377f,.107f,.01f);
        m.Wire(Highlight,.956f,.374f,.009f);
        m.Ring(Bronze,.477f,.582f,.402f,.194f,.018f,144);
        m.Wire(Highlight,.515f,.408f,.014f);
        m.Ring(Brass,.464f,.493f,.396f,.157f,.008f);
        for (int i = 0; i < 120; ++i)
        {
            float a = Tau*i/120;
            Vector2 v = Axis(a);
            if (i%10 == 0)
            {
                m.Star(Highlight,1.519f*v.X,1.519f*v.Y,.404f,.079f,.34f,4,a,.022f,.008f);
                m.Disc(Gold,1.52f*v.X,1.52f*v.Y,.412f,.022f,.022f,.004f,12);
            }
            else
            {
                bool major = i%5==0;
                float r = major ? 1.523f : 1.551f;
                m.Box(major ? Highlight : Brass,v.X*r,v.Y*r,.398f,major ? .116f : .07f,
                      major ? .023f : .012f,.026f,a,.003f);
            }
            if (i%5==0) Bolt(m,v*1.669f,.388f,.025f,a+PI/5);
            if (i%2==0) m.Disc(Gold,v.X*.552f,v.Y*.552f,.408f,.009f,.018f,.002f,8);
        }

        // North stop, pointing at the center line of both rotating faces.
        Vector2[] tip = [new(-.13f,1.64f),new(0,1.326f),new(.13f,1.64f)];
        m.Plate(Highlight,new(0,1.52f),tip,.512f,.102f,.013f,.18f);
        m.Disc(Bronze,0,1.575f,.53f,.082f,.074f,.008f);
        m.Disc(Ruby,0,1.575f,.551f,.062f,.045f,.017f);
        for (int side = -1; side <= 1; side += 2)
        {
            m.Ring(Brass,1.172f,1.735f,.041f,.335f,.03f,24,0,0,
                   (side < 0 ? PI : 0)-.46f,.92f);
            m.Box(Bronze,side*.95f,-1.513f,.196f,.348f,.393f,.661f,.355f*side,.034f);
        }

        m.Box(Brass,0,-1.559f,.461f,1.57f,.291f,.315f,0,.033f);
        m.Box(Lacquer,0,-1.559f,.47f,1.496f,.229f,.055f,0,.017f);
        const string text = "MERIDIAN";
        for (int i = 0; i < text.Length; ++i)
            Letter(m,Highlight,text[i],(i-3.5f)*.139f,-1.559f,.477f,.128f);
        for (int i = -1; i <= 1; i += 2)
            Bolt(m,new(i*.642f,-1.559f),.475f,.041f,i*PI/6);
        return m;
    }

    private static Mesh Dial(bool day)
    {
        var m = new Mesh(day ? "Solar dial" : "Lunar dial");
        float a = day ? .974f : .583f;
        float b = day ? 1.352f : .91f;
        float r = (a+b)*.5f;
        m.Ring(day ? Enamel : Sky,a,b,.327f,.097f,.015f,184);
        m.Wire(day ? Brass : Steel,a+.034f,.327f,.006f,steps:140);
        m.Wire(day ? Brass : Steel,b-.034f,.327f,.006f,steps:140);
        int n = day ? 48 : 32;
        var random = new Random(day ? 19 : 21);
        var prior = Vector2.Zero;
        for (int i = 2; i < n-1; ++i)
        {
            float angle = PI/2 + Tau*i/n;
            var point = Axis(angle)*(r+(random.NextSingle()-.5f)*.172f);
            if (day && i > 2 && i%5!=1) m.Line(Brass,prior,point,.335f,.006f,.009f);
            if (i%4 == 0)
                m.Star(day ? Highlight : Moonstone,point.X,point.Y,.349f,.05f,.245f,4,0,.017f,.008f);
            else
                m.Disc(Ivory,point.X,point.Y,.343f,random.NextSingle()*.012f+.007f,.019f,.004f,12);
            if (i%2 == 0)
            {
                var v = Axis(angle)*(b-.059f);
                m.Box(Brass,v.X,v.Y,.334f,.023f,.009f,.016f,angle,.003f);
            }
            prior = point;
        }
        m.Disc(Blackened,0,r,.353f,day ? .175f : .154f,.056f,.009f,64);
        m.Ring(day ? Highlight : Steel,day ? .149f : .125f,day ? .178f : .153f,.359f,.038f,.007f,64,0,r);
        if (day) Sun(m,new(0,r),.377f,.144f);
        else
        {
            m.Moon(Moonstone,0,r,.383f,.108f);
            m.Star(Gold,.05f,r,.381f,.037f,.38f,4);
        }
        return m;
    }

    private static Mesh Leaf(bool left)
    {
        var m = new Mesh(left ? "Western leaf" : "Eastern leaf");
        float a = left ? PI/2 : -PI/2;
        float x = left ? -.004f : .004f;
        m.Ring(Enamel,0,.54f,.218f,.047f,.005f,72,x,0,a,PI);
        m.Ring(Brass,.388f,.408f,.231f,.024f,.005f,64,x,0,a,PI);
        m.Ring(Highlight,.303f,.31f,.23f,.016f,.002f,56,x,0,a,PI);
        for (int i = 0; i < 8; ++i)
        {
            float t = a + PI*(i+.5f)/8;
            var center = new Vector2(x,0);
            Vector2[] blade = [center + .074f*Axis(t-.162f), center + Axis(t)*(i%2 == 0 ? .352f : .269f),
                               center + .074f*Axis(t+.162f)];
            m.Plate(i%2==0 ? Highlight : Brass,center + Axis(t)*.146f,blade,.254f,.041f,.017f,.83f);
            var v = center + Axis(t)*.346f;
            if (i%2 != 0) m.Disc(Ivory,v.X,v.Y,.239f,.013f,.028f,.004f,12);
        }
        m.Ring(Brass,0,.094f,.263f,.061f,.005f,31,x,0,a,PI);
        m.Ring(Ruby,0,.057f,.284f,.046f,.013f,30,x,0,a,PI);
        return m;
    }

    private static Mesh Jewel()
    {
        var m = new Mesh("Pole star");
        m.Disc(Lacquer,0,0,-.058f,.422f,.135f,.021f,60);
        m.Ring(Highlight,.376f,.405f,-.044f,.054f,.006f,80);
        m.Star(Brass,0,0,.027f,.375f,.464f,16,0,.097f,.052f);
        m.Star(Highlight,0,0,.068f,.322f,.37f,8,PI/8,.066f,.045f);
        m.Disc(Highlight,0,0,.077f,.148f,.067f,.024f,36);
        m.Disc(Lagoon,0,0,.137f,.132f,.085f,.038f,12);
        m.Star(Ivory,0,0,.15f,.085f,.235f,4,0,.015f,.009f);
        return m;
    }

    private static void Main(string[] args)
    {
        if (args.Length != 2) throw new ArgumentException("Supply CosmicImport and a new asset directory");
        var model = new Model();
        model.Place(Cabinet());
        model.Place(Bezel());
        model.Place(Dial(true), rotation:PI/3, script:4101);
        model.Place(Dial(false), rotation:-2*PI/3, script:4102);
        var large = Gear(.56f,30,Brass,8);
        var small = Gear(.336f,18,Copper,6);
        for (int i = 0; i < 2; ++i)
        {
            int side = 2*i-1;
            string group = i == 0 ? "Solar " : "Lunar ";
            model.Place(large,side*2.238f,.006f,script:4103+2*i,name:group+"drive");
            foreach (int k in new[] {-1,1})
                model.Place(small,side*(2.238f+.896f*Cos(PI/6)),.006f+k*.448f,rotation:PI/18,
                            script:4104+2*i,name:group+(k<0 ? "lower idler" : "upper idler"));
        }
        model.Place(Leaf(true),script:4107);
        model.Place(Leaf(false),script:4108);
        model.Place(Jewel(),script:4109);
        for (int index = 0; index < 4; ++index)
        {
            float x = (index < 2 ? -2.438f : 2.438f) + (index%2 == 0 ? -.285f : .285f);
            model.Place(Key("ADWS"[index]),x,-1.154f,.224f,script:4110+index);
        }
        model.Create(args[0],args[1]);
    }
}

