using MeridianSource;
using HighlineSource;
using System.Numerics;
using static MeridianSource.Finish;
using static System.MathF;

namespace MoonwakeSource;

internal sealed partial class Harbor
{
    private void Boat()
    {
        var hull=new Mesh("Koi skiff");
        // Sweep chamfered planks upward to a point at the bow and stern.
        Vector3 Wood(float t,float v,int side)
        {
            float u=Abs(t);
            float rise=Pow(u,4);
            float gap=1-Pow(u,3.8f)*.965f;
            return new(t*(.92f+v*.17f),-.635f+.47f*v+rise*(.42f+.08f*v),
                side*(.267f+.14f*v)*gap);
        }
        void Band(float low,float high,Finish color)
        {
            const int segments=36;
            for (int i=0;i<segments;++i)
            {
                float a=2f*i/segments-1,b=2f*(i+1)/segments-1;
                hull.Quad(color,Wood(a,low,1),Wood(b,low,1),Wood(b,high,1),Wood(a,high,1));
                hull.Quad(color,Wood(a,low,-1),Wood(a,high,-1),Wood(b,high,-1),Wood(b,low,-1));
                if (low==0) hull.Quad(Lacquer,Wood(a,0,-1),Wood(b,0,-1),Wood(b,0,1),Wood(a,0,1));
                if (high==1) hull.Quad(Walnut,Wood(a,1,1),Wood(b,1,1),Wood(b,1,-1),Wood(a,1,-1));
            }
        }
        Band(0,.27f,Lagoon);
        Band(.27f,.32f,Gold);
        Band(.32f,.68f,Ruby);
        Band(.68f,.78f,Vermilion);
        Band(.78f,.86f,Gold);
        Band(.86f,.93f,Lacquer);
        Band(.93f,1,Highlight);
        for (int side=-1;side<=1;side+=2)
        {
            var top=Wood(side,1,1);
            hull.Spar(Gold,Wood(side,0,1),top,.019f,.027f);
            hull.Wire(Highlight,.074f,0,.022f,side*1.024f,top.Y+.017f,18);
            hull.Star(Cream,side*1.024f,top.Y+.017f,.021f,.064f,.35f,4,0,.024f);
            hull.Disc(Highlight,side*.73f,-.154f,.32f,.075f,.058f,.005f,16);
            hull.Disc(Lacquer,side*.73f,-.154f,.326f,.053f,.016f,.003f,16);
            hull.Star(Gold,side*.73f,-.154f,.34f,.045f,.37f,4);
            for (int i=0;i<5;++i)
            {
                var place=Wood(side*(.13f+i*.105f),.51f,1);
                hull.Disc(Gold,place.X,place.Y,place.Z+.024f,.018f,.033f,.003f,8);
            }
        }

        // A shallow woven basket under the contact volume.
        hull.Turn(Lagoon,new(0,0,.044f),[new(0,-.196f),new(.56f,-.159f),new(.716f,-.027f),
            new(.658f,-.016f),new(.522f,-.107f),new(0,-.107f)],.5f,36);
        for (int i=1;i<20;++i)
        {
            float t=PI*i/20;
            hull.Spar(Enamel,new(.536f*Cos(t),-.176f,.044f+.282f*Sin(t)),
                new(.718f*Cos(t),-.026f,.044f+.363f*Sin(t)),.011f,.013f,5);
        }
        hull.Turn(Highlight,new(0,0,.044f),[new(.701f,-.054f),new(.748f,-.022f),
            new(.748f,.011f),new(.719f,.035f),new(.669f,.012f),new(.675f,-.02f)],.50f,40);
        hull.Wire(Highlight,.14f,.415f,.029f,0,-.29f,32);
        hull.Disc(Lacquer,0,-.29f,.435f,.135f,.054f,.006f,26);
        hull.Moon(Gold,0,-.29f,.452f,.103f);
        hull.Star(Cream,.053f,-.235f,.461f,.045f,.33f,4);
        Child(hull,"Ferry",default,7404);
        Skipper();
        var wake=new Mesh("Foam");
        for (int i=0;i<4;++i)
        {
            wake.Turn(i%2==0 ? Aquamarine : Mist,default,
                [new(.95f+i*.17f,-.545f-i*.002f),new(.91f+i*.176f,-.545f-i*.002f)],.6f,40);
        }
        Child(wake,"Ferry",default,7409);
    }

    private void Skipper()
    {
        var cat=new Mesh("Skipper");
        cat.Oval(Cream,0,0,0,.37f,.44f,.284f);
        cat.Oval(Apricot,0,-.067f,.054f,.32f,.31f,.24f);
        cat.Oval(Cream,0,.234f,0,.555f,.41f,.384f,28);
        cat.Oval(Vermilion,0,.054f,0,.403f,.103f,.338f);
        cat.Oval(Highlight,0,.021f,.164f,.105f,.105f,.101f,12);
        cat.Disc(Tar,0,.021f,.216f,.017f,.01f,.001f,8);
        for (int s=-1;s<=1;s+=2)
        {
            Vector2 a=new(.068f*s,.355f),b=new(.261f*s,.515f),c=new(.256f*s,.239f);
            Vector2 e=(a+b+c)/3;
            if (s==1) (a,c)=(c,a);
            cat.Plate(s<0 ? Amber : Cream,e,[a,b,c],.051f,.153f,.022f,.21f);
            cat.Plate(Blush,e,[Vector2.Lerp(a,e,.33f),Vector2.Lerp(b,e,.35f),
                Vector2.Lerp(c,e,.35f)],.073f,.033f,.005f,.06f);
            cat.Oval(Cream,s*.162f,.002f,.151f,.13f,.176f,.123f,12);
            cat.Oval(Tar,s*.104f,.249f,.181f,.074f,.1f,.047f,16);
            cat.Oval(Ivory,s*.104f-.009f,.261f,.203f,.023f,.031f,.013f,10);
            cat.Oval(Blush,s*.169f,.192f,.155f,.068f,.03f,.027f,10);
            cat.Oval(Ivory,s*.035f,.17f,.188f,.105f,.065f,.031f,16);
            cat.Line(Wine,new(0,.173f),new(s*.038f,.151f),.207f,.009f,.013f);
            cat.Line(Wine,new(s*.038f,.151f),new(s*.07f,.174f),.204f,.009f,.012f);
            for (int k=-1;k<=1;++k)
                cat.Line(Cream,new(s*.202f,.18f+k*.025f),new(s*.33f,.175f+k*.061f),.105f,.011f,.015f);
        }
        cat.Oval(Ruby,0,.196f,.209f,.055f,.036f,.022f,12);
        cat.Oval(Amber,-.043f,.382f,.064f,.119f,.112f,.177f,16);
        cat.Oval(Amber,.061f,.398f,.043f,.065f,.074f,.131f,12);
        cat.Spar(Vermilion,new(-.105f,.056f,-.02f),new(-.326f,.035f,-.055f),.056f,.039f);
        cat.Spar(Vermilion,new(-.326f,.035f,-.055f),new(-.528f,.152f,-.077f),.048f,.029f);
        cat.Spar(Cream,new(.144f,-.073f,-.03f),new(.354f,.076f,-.047f),.043f,.05f);
        cat.Spar(Amber,new(.354f,.076f,-.047f),new(.36f,.187f,-.085f),.05f,.046f);
        cat.Oval(Cream,.343f,.207f,-.09f,.118f,.116f,.091f,12);
        Child(cat,"Koi skiff",new(0,.097f,-.106f),7405);
    }

    private void Lantern()
    {
        var silk=new Mesh("Silk lantern");
        silk.Turn(Silk,default,[new(0,-.196f),new(.14f,-.185f),new(.208f,-.117f),
            new(.224f,0),new(.208f,.117f),new(.14f,.185f),new(0,.196f)],1,20,true);
        for (int i=-4;i<=4;++i)
        {
            float y=i*.037f;
            float radius=.231f-.047f*Pow(i/4f,2);
            silk.Turn(i is 4 or -4 or 0 ? Ruby : Amber,default,
                [new(radius-.015f,y-.01f),new(radius,y-.006f),new(radius,y+.006f),
                 new(radius-.015f,y+.01f)],1,20);
        }
        for (int i=0;i<6;++i)
        {
            float angle=(i+.5f)*Tau/6;
            Vector3 Rib(float y)=>new(Cos(angle)*(.232f-.069f*Abs(y/.17f)),y,Sin(angle)*(.232f-.069f*Abs(y/.17f)));
            silk.Spar(Vermilion,Rib(-.179f),Rib(0),.011f,.012f);
            silk.Spar(Vermilion,Rib(0),Rib(.179f),.012f,.011f);
        }
        silk.Post(Ruby,0,-.228f,0,.157f,.06f,20);
        silk.Post(Ruby,0,.168f,0,.157f,.06f,20);
        silk.Post(Highlight,0,.21f,0,.136f,.031f,16);
        silk.Wire(Gold,.063f,0,.012f,0,.284f,16);
        silk.Disc(Vermilion,0,0,.237f,.154f,.06f,.004f,22);
        silk.Wire(Highlight,.155f,.239f,.013f,0,0,20);
        silk.Star(Pearl,0,0,.27f,.14f,.43f,5,PI/2,.037f,.014f);
        silk.Post(Highlight,0,-.298f,0,.042f,.082f,12);
        silk.Turn(Vermilion,default,[new(0,-.415f),new(.056f,-.415f),new(.024f,-.284f),new(0,-.271f)],1,12);
        // Catchable lanterns carry a pair of glints on each side so they
        // stand out from the strings of lamps along the waterfront.
        foreach (int side in new[]{-1,1})
        {
            silk.Star(Pearl,side*.312f,side*.089f,.079f,.086f,.29f,4,0,.034f,.018f);
            silk.Star(Silk,side*.269f,-side*.156f,.04f,.047f,.32f,4,0,.026f,.012f);
        }
        Child(silk,"Lantern",default,7403);

        var sparks=new Mesh("Wishing stars");
        for (int i=-2;i<=2;++i)
        {
            float x=i*.275f;
            float y=.282f-.055f*i*i;
            sparks.Star(Amber,x,y,.105f,.122f-.013f*Abs(i),.43f,5,PI/2-.24f*i,.036f);
            sparks.Star(Pearl,x,y,.134f,.091f-.011f*Abs(i),.39f,5,PI/2-.24f*i,.012f);
            if (i<2) sparks.Star(Silk,x+.135f,y-.147f,.08f,.053f,.26f,4);
        }
        Child(sparks,"Ferry",new(0,.691f,0),7410);
    }
}
