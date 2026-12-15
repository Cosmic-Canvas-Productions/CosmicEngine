using System.Numerics;
using static System.MathF;
using static MeridianSource.Finish;

namespace MeridianSource;

internal static partial class Program
{
    private static Vector2 Axis(float angle) => new(Cos(angle),Sin(angle));

    private static void Bolt(Mesh m, Vector2 center, float z, float size, float angle)
    {
        m.Disc(Blackened,center.X,center.Y,z,size,.02f,.003f,16);
        m.Disc(Brass,center.X,center.Y,z+.007f,size*.78f,.011f,.003f,16);
        m.Box(Blackened,center.X,center.Y,z+.008f,size*1.04f,size*.175f,.004f,angle,.0006f);
    }

    private static void Letter(Mesh m, Finish material, char ch, float x, float y, float z, float size)
    {
        string strokes = ch switch
        {
            'M' => "0008448880",
            'E' => "88080080 0464",
            'R' => "00086887756404 4480",
            'I' => "2060 4048 2868",
            'D' => "000858778682715000",
            'A' => "004880 2363",
            'N' => "00088088",
            'W' => "0820446088",
            'S' => "876818070514648381701001",
            _ => throw new ArgumentOutOfRangeException(nameof(ch))
        };
        Vector2 At(string pen, int i) => new(x + (pen[i]-'4')*size*.089f, y + (pen[i+1]-'4')*size*.125f);
        foreach (var pen in strokes.Split(' '))
            for (int i = 0; i+3 < pen.Length; i += 2)
                m.Line(material,At(pen,i),At(pen,i+2),z,size*.096f,.008f);
    }

    private static void Sun(Mesh m, Vector2 center, float z, float radius)
    {
        m.Star(Gold,center.X,center.Y,z,radius,.58f,12,0,.014f,.004f);
        m.Disc(Highlight,center.X,center.Y,z+.006f,radius*.53f,.012f,.004f);
        m.Disc(Gold,center.X,center.Y,z+.014f,radius*.43f,.013f,.0045f);
        m.Disc(Ivory,center.X,center.Y,z+.017f,radius*.285f,.006f,.002f);
    }

    private static Mesh Cabinet()
    {
        var m = new Mesh("Walnut instrument case");
        m.Box(Velvet,0,0,-1.62f,13,9,.3f);
        m.Box(Walnut,0,-1.942f,1.9f,12,.17f,5.7f,0,.026f);
        for (int i = -4; i <= 4; ++i)
        {
            m.Box(Walnut,i*1.13f,.64f,-1.06f,1.121f,5.2f,.25f,0,.032f);
            m.Box(Bronze,i*1.13f+.54f,.64f,-1.033f,.025f,5.2f,.044f);
        }
        m.Box(Blackened,0,-1.63f,.20f,6.91f,.38f,1.07f,0,.035f);
        m.Box(Walnut,0,-1.596f,.233f,6.82f,.24f,1.03f,0,.024f);
        foreach (int side in new[] {-1,1})
        {
            m.Box(Brass,0,-1.604f+side*.132f,.245f,6.86f,.026f,1.04f);
            m.Box(Bronze,2.50f*side,-1.776f,.327f,1.08f,.142f,1.1f,0,.026f);
            m.Box(Highlight,2.50f*side,-1.724f,.331f,1.114f,.026f,1.125f);
            float x = side*2.35f;
            m.Box(Bronze,x,-.13f,-.35f,2.05f,2.67f,.42f,0,.068f);
            m.Box(Walnut,x,-.12f,-.328f,1.97f,2.60f,.18f,0,.05f);
            m.Disc(Bronze,x,1.055f,-.341f,1.021f,.422f,.034f,84);
            m.Disc(Walnut,x,1.052f,-.308f,.957f,.18f,.035f,84);
            m.Ring(Brass,.848f,.887f,-.283f,.06f,.009f,64,x,1.052f,0,PI);
            m.Disc(Sky,x,1.052f,-.277f,.838f,.053f,.007f,80);
            // Radial fan of twelve fluted brass ribs above the wheel train.
            for (int i = 1; i < 12; ++i)
            {
                float a = i*PI/12;
                float r = .572f;
                m.Box(Brass,x+r*Cos(a),1.052f+r*Sin(a),-.258f,.516f,.024f,.025f,a,.004f);
                m.Disc(Highlight,x+.714f*Cos(a),1.052f+.714f*Sin(a),-.245f,.024f,.028f,.007f,12);
            }
            m.Disc(Bronze,x,1.026f,-.184f,.388f,.14f,.014f,56);
            m.Disc(Lacquer,x,1.026f,-.161f,.349f,.061f,.016f,56);
            m.Wire(Highlight,.323f,-.157f,.008f,x,1.026f,48);
            if (side < 0) Sun(m,new(x,1.03f),-.139f,.256f);
            else
            {
                m.Moon(Moonstone,x,1.04f,-.137f,.214f);
                m.Star(Highlight,x+.112f,1.055f,-.128f,.067f,.28f,4);
            }
            float pillar = side*3.302f;
            m.Box(Brass,pillar,-.10f,-.042f,.107f,2.53f,.38f,0,.026f);
            m.Box(Bronze,pillar,-.10f,-.026f,.049f,2.46f,.15f);
            for (int i = -1; i <= 1; i += 2)
            {
                m.Box(Brass,pillar,-.10f+1.228f*i,.014f,.212f,.167f,.38f,0,.023f);
                m.Box(Highlight,pillar,-.10f+1.201f*i,.018f,.239f,.023f,.39f);
            }
            m.Disc(Blackened,side*2.238f,.006f,-.217f,.702f,.137f,.023f,64);
            m.Ring(Bronze,.623f,.670f,-.186f,.06f,.009f,80,side*2.238f,.006f);
            m.Ring(Brass,.574f,.591f,-.194f,.04f,.005f,72,side*2.238f,.006f);
            for (int i = 0; i < 24; ++i)
            {
                float a = Tau*i/24;
                m.Disc(Highlight,side*2.238f+.646f*Cos(a),.006f+.646f*Sin(a),-.179f,.011f,.024f,.002f,8);
            }
            for (int i = -1; i <= 1; i += 2)
            {
                float bx = side*(2.238f+.896f*Cos(PI/6));
                float by = .006f+i*.448f;
                m.Disc(Blackened,bx,by,-.205f,.412f,.16f,.011f,42);
                m.Ring(Brass,.382f,.394f,-.187f,.042f,.004f,42,bx,by);
            }

            // Enamel keys sit in a recessed plaque beneath the drive.
            float cx = side*2.438f;
            m.Box(Brass,cx,-1.154f,.145f,1.416f,.551f,.52f,0,.034f);
            m.Box(Lacquer,cx,-1.154f,.158f,1.351f,.483f,.081f,0,.022f);
            foreach (int k in new[] {-1,1})
            {
                float key = cx+k*.285f;
                m.Disc(Blackened,key,-1.154f,.164f,.215f,.032f,.009f,40);
                m.Ring(Bronze,.193f,.218f,.19f,.06f,.007f,40,key,-1.154f);
                Bolt(m,new(cx+k*.563f,-1.145f),.164f,.042f,-.4f);
            }
        }
        for (int i = 0; i < 2; ++i)
            m.Box(Brass,0,-1.643f+.092f*i,.247f,6.55f,.009f,.02f,0,.002f);
        return m;
    }

    private static Mesh Key(char letter)
    {
        var m = new Mesh("Key " + letter);
        m.Disc(Highlight,0,0,-.018f,.185f,.048f,.01f,40);
        m.Disc(Ivory,0,0,0,.159f,.044f,.009f,40);
        Letter(m,Lacquer,letter,0,0,.006f,.161f);
        return m;
    }

    private static Mesh Gear(float pitch, int teeth, Finish rim, int spokes)
    {
        var m = new Mesh(teeth + " tooth wheel");
        const float top = .122f;
        m.Ring(rim,pitch-.086f,pitch-.039f,top,.104f,.008f,teeth*3);
        m.Ring(Highlight,pitch-.072f,pitch-.064f,top+.005f,.016f,.003f,teeth*3);
        for (int i = 0; i < teeth; ++i)
        {
            float a = Tau*i/teeth;
            float p = PI/teeth;
            Vector2[] outline = [Axis(a-.6f*p)*(pitch-.051f),Axis(a-.31f*p)*(pitch+.032f),
                                 Axis(a+.31f*p)*(pitch+.032f),Axis(a+.6f*p)*(pitch-.051f)];
            m.Plate(rim,Axis(a)*pitch,outline,top-.004f,.092f,.006f,.18f);
        }
        for (int i = 0; i < spokes; ++i)
        {
            float a = Tau*i/spokes;
            float x = (pitch-.086f)*.5f;
            m.Box(rim,Cos(a)*x,Sin(a)*x,top-.014f,pitch-.067f,.066f,.068f,a,.01f);
            m.Box(Highlight,Cos(a)*x,Sin(a)*x,top-.011f,pitch-.081f,.012f,.012f,a,.003f);
            Bolt(m,Axis(a)*(pitch-.049f),top+.006f,.022f,a);
        }
        m.Disc(rim,0,0,top+.019f,.118f,.26f,.012f,36);
        m.Ring(Highlight,.093f,.104f,top+.023f,.031f,.004f,36);
        Bolt(m,default,top+.025f,.075f,.57f);
        return m;
    }
}

