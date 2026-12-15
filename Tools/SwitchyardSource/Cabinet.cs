using MeridianSource;
using Switchyard;
using System.Numerics;
using static MeridianSource.Finish;
using static System.MathF;

namespace SwitchyardSource;

internal static partial class Yard
{
    private const float Row = -1.50f, LeverX = -.16f, LeverY = -.745f;
    private static float Ticket(int i) => (i-5.5f)*.456f;

    private static void Frame(Mesh m, Finish material, float x, float y, float z,
                               float w, float h, float section, float depth)
    {
        foreach (var k in new[] {-1,1})
        {
            m.Box(material,x,y+k*(h-section)/2,z,w,section,depth);
            m.Box(material,x+k*(w-section)/2,y,z,section,h-2*section,depth);
        }
    }

    private static Mesh Cabinet()
    {
        var m = new Mesh("Dispatch console");
        // Felt surface and several stepped mouldings around a walnut case.
        m.Box(Velvet,0,0,-.335f,14,9,.16f);
        m.Box(Blackened,0,0,-.21f,6.99f,3.98f,.122f,0,.053f);
        m.Box(Walnut,0,0,-.033f,6.91f,3.92f,.236f,0,.066f);
        Frame(m,Brass,0,0,-.108f,6.975f,3.97f,.073f,.041f);
        Frame(m,Copper,0,0,-.004f,6.80f,3.82f,.058f,.07f);
        m.Box(Petrol,0,0,-.017f,6.72f,3.74f,.067f,0,.03f);
        Frame(m,Iron,0,0,.033f,6.68f,3.7f,.111f,.072f);
        Frame(m,Highlight,0,0,.043f,6.53f,3.55f,.019f,.027f);
        m.Box(Slate,0,.049f,-.004f,6.41f,2.55f,.025f);
        Frame(m,Blackened,0,.049f,.016f,6.44f,2.56f,.038f,.032f);

        // A riveted raised crest with pinstriping to either side.
        const float y = 1.531f;
        m.Box(Blackened,0,y,.048f,3.20f,.475f,.08f,0,.033f);
        m.Box(Brass,0,y,.072f,3.12f,.432f,.041f,0,.019f);
        m.Box(Lacquer,0,y,.08f,3.05f,.369f,.019f);
        Label(m,"SWITCHYARD",Cream,0,y,.098f,.215f,1.235f,.132f);
        foreach (int k in new[] {-1,1})
        {
            Screw(m,k*1.424f,y,.088f,.037f,Highlight);
            for (int j=-1;j<2;++j)
            {
                float width = j==0 ? 1.047f : .872f;
                m.Box(Brass,k*(1.638f+width/2),y+j*.057f,.009f,width,.02f,.031f);
            }
            m.Disc(Iron,k*2.914f,y,.025f,.161f,.061f,.015f,32);
            m.Ring(Brass,.118f,.143f,.053f,.04f,.008f,40,k*2.914f,y);
            m.Star(Highlight,k*2.914f,y,.057f,.092f,.464f,5,PI*.5f,.037f,.022f);
            m.Box(Brass,k*3.294f,0,.059f,.071f,2.14f,.049f);
            m.Box(Blackened,k*3.294f,0,.075f,.038f,1.978f,.039f);
            for (int r = -1; r<=1; ++r)
                Screw(m,k*3.294f,r*1.533f,.092f,.047f,Nickel);
            foreach (int v in new[] {-1,1})
            {
                m.Box(Brass,k*3.217f,v*1.735f,.071f,.235f,.143f,.104f,0,.019f);
                m.Box(Brass,k*3.255f,v*1.67f,.073f,.16f,.233f,.113f);
                Screw(m,k*3.242f,v*1.697f,.091f,.048f,Nickel);
            }
        }

        // The twelve numbered sockets are covered by green or red
        // mechanical flags, each driven by its own script attachment.
        m.Box(Tar,0,Row,.036f,5.75f,.451f,.063f,0,.02f);
        Frame(m,Brass,0,Row,.092f,5.78f,.465f,.037f,.085f);
        for (int i=0;i<12;++i)
        {
            float x = Ticket(i);
            m.Box(Iron,x,Row,.084f,.381f,.351f,.067f,0,.022f);
            m.Box(Blackened,x,Row,.091f,.316f,.292f,.035f);
            m.Box(Lacquer,x,Row,.095f,.261f,.234f,.028f);
            if (i%3==2 && i<11)
                m.Box(Brass,x+.228f,Row,.069f,.023f,.375f,.055f);
        }
        foreach (int k in new[] {-1,1})
        {
            m.Disc(Brass,3.041f*k,Row,.056f,.092f,.087f);
            Screw(m,3.041f*k,Row,.075f,.061f,Nickel);
        }
        return m;
    }

    // Sharing each numeral also keeps the tiny coplanar details from
    // projecting into a single deep stack at the side of the console.
    private static void Numbers(Model model)
    {
        var digits = new Dictionary<char,Mesh>();
        for (int i=0; i<12; ++i)
        {
            string value = (i+1).ToString("00",System.Globalization.CultureInfo.InvariantCulture);
            for (int j=0;j<2;++j)
            {
                char digit = value[j];
                if (!digits.TryGetValue(digit,out var m))
                {
                    digits.Add(digit,m = new Mesh("Enamel " + digit));
                    Label(m,digit.ToString(),Moonstone,0,0,0,.084f);
                }
                model.Place(m,Ticket(i)+(j-.5f)*.084f,Row,.104f,name:"Socket " + value + (j==0?" left":" right"));
            }
        }
    }

    private static Mesh Flag()
    {
        var m = new Mesh("Delivery flag");
        m.Box(Emerald,0,0,.01f,.298f,.266f,.012f,0,.005f);
        m.Line(Cream,new(-.084f,0),new(-.024f,-.058f),.019f,.033f,.01f);
        m.Line(Cream,new(-.024f,-.058f),new(.084f,.061f),.019f,.033f,.01f);
        var missed = new Mesh("Wrong platform");
        missed.Box(Vermilion,0,0,.01f,.298f,.266f,.012f,0,.005f);
        foreach (int k in new[] {-1,1})
            missed.Box(Cream,0,0,.019f,.181f,.031f,.012f,k*PI/4);
        TransformInto(m,missed,Matrix4x4.CreateScale(1,-1,-1));
        return m;
    }

    // Reuse a rigid subassembly within a mesh. Rotation preserves
    // winding, so the existing indices can be copied without reversal.
    private static void TransformInto(Mesh m, Mesh source, Matrix4x4 rigid)
    {
        foreach (var (material,faces) in source.Parts)
        {
            if (!m.Parts.TryGetValue(material,out var target)) m.Parts.Add(material,target = new());
            var map = new int[faces.Vertices.Count];
            for (int i=0;i<map.Length;++i)
            {
                var v = faces.Vertices[i];
                map[i] = target.Add(Vector3.Transform(v.Position,rigid),Vector3.TransformNormal(v.Normal,rigid));
            }
            foreach (int index in faces.Triangles) target.Triangles.Add(map[index]);
        }
    }

    private static Mesh Keys()
    {
        var m = new Mesh("Dispatch keys");
        const float x=-1.935f, y=-.748f;
        m.Box(Walnut,x,y,.078f,2.284f,.83f,.125f,0,.032f);
        Frame(m,Brass,x,y,.108f,2.242f,.789f,.04f,.068f);
        m.Box(Lacquer,x,y,.103f,2.164f,.711f,.04f);
        for (int i=0; i<2; ++i)
        {
            float cx = x+(i==0 ? -.382f : .665f);
            float width = i==0 ? 1.09f : .397f;
            m.Box(Iron,cx,y+.067f,.144f,width+.104f,.44f,.083f,0,.023f);
            m.Box(Brass,cx,y+.067f,.175f,width+.046f,.385f,.082f,0,.019f);
            m.Box(i==0 ? Amber : Cream,cx,y+.067f,.217f,width,.337f,.09f,0,.028f);
            Label(m,i==0?"SPACE":"R",Tar,cx,y+.062f,.222f,.152f,1.076f,.138f);
            Label(m,i==0?"START":"RESET",Ivory,cx,y-.221f,.113f,.087f,1.12f);
        }
        m.Box(Brass,x+.284f,y,.124f,.023f,.53f,.042f);
        foreach (var k in new[] {-1,1})
            Screw(m,x+.284f,y+k*.232f,.15f,.031f,Nickel);
        return m;
    }

    private static Mesh Dial()
    {
        var m = new Mesh("Switch indicator");
        m.Disc(Iron,0,0,.052f,.463f,.105f,.018f,64);
        m.Ring(Brass,.393f,.456f,.093f,.06f,.014f,72);
        m.Wire(Highlight,.422f,.094f,.008f,steps:64);
        m.Disc(Lacquer,0,0,.076f,.4f,.038f,.009f,64);
        m.Ring(Nickel,.278f,.291f,.086f,.024f,.005f,72);
        m.Disc(Petrol,0,0,.084f,.26f,.018f,.007f,64);
        for (int i=0;i<36;++i)
        {
            float a = Tau*i/36;
            if (Cos(a) < .7f) m.Box(Brass,.34f*Cos(a),.34f*Sin(a),.091f,i%3==0?.058f:.028f,.012f,.02f,a);
        }
        for (int i=1;i<=3;++i)
        {
            float a = (2-i)*.50f;
            Emblem(m,i,Paint(i),.339f*Cos(a),.339f*Sin(a),.082f,.05f);
        }
        return m;
    }

    private static Mesh Lever()
    {
        var m = new Mesh("Switch hand");
        m.Plate(Highlight,new(.032f,0),[new(-.184f,-.062f),new(.185f,-.05f),new(.304f,0),
            new(.185f,.05f),new(-.184f,.062f)],.01f,.041f,.005f,.065f);
        m.Box(Vermilion,.14f,0,.013f,.18f,.032f,.012f);
        m.Disc(Brass,-.148f,0,.059f,.074f,.075f);
        m.Disc(Blackened,-.148f,0,.099f,.061f,.063f,.026f);
        m.Disc(Blackened,0,0,.051f,.092f,.073f);
        Screw(m,0,0,.07f,.065f,Nickel);
        return m;
    }
}
