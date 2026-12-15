using System.Numerics;
using MeridianSource;
using static MeridianSource.Finish;
using static System.MathF;

namespace HighlineSource;

internal sealed partial class Station
{
    private static Mesh Wheel()
    {
        var gear=new Mesh("Winding wheel");
        gear.Ring(Bronze,.875f,1,.021f,.152f,steps:72);
        gear.Wire(Highlight,.956f,.031f,.016f,steps:80);
        gear.Disc(Brass,0,0,.097f,.147f,.246f);
        gear.Disc(Steel,0,0,.103f,.085f,.029f);
        for (int i=0;i<36;++i)
        {
            float a=Tau*i/36;
            var u=new Vector2(Cos(a),Sin(a));
            if (i%6==0)
            {
                gear.Line(Brass,u*.121f,u*.91f,.014f,.093f,.135f);
                gear.Disc(Highlight,u.X*.912f,u.Y*.912f,.059f,.043f,.044f,steps:16);
            }
            gear.Box(Brass,u.X*1.029f,u.Y*1.029f,.014f,.142f,.098f,.13f,a);
        }
        return gear;
    }

    private void Signals()
    {
        var star=new Mesh("Sun token");
        star.Ring(Highlight,.247f,.279f,.037f,.085f,steps:52);
        star.Ring(Lagoon,.22f,.248f,.028f,.067f,steps:52);
        star.Star(Amber,0,0,.071f,.233f,.46f,5,PI*.5f,.14f,.038f);
        star.Star(Highlight,0,0,.113f,.159f,.47f,5,PI*.5f,.047f,.045f);
        star.Disc(Cream,0,0,.155f,.044f,.054f);
        for (int i=0;i<8;i++)
        {
            float a=i*PI/4;
            star.Box(Gold,.324f*Cos(a),.324f*Sin(a),.02f,.071f,.037f,.061f,a);
        }
        var signal=new Mesh("Signal housing");
        signal.Post(Petrol,0,-.769f,-.89f,.068f,1.58f);
        signal.Post(Brass,0,-.769f,-.89f,.122f,.18f);
        signal.Disc(Lacquer,0,.76f,-.82f,.249f,.142f);
        signal.Wire(Brass,.223f,-.808f,.024f,0,.76f,40);
        signal.Box(Brass,0,.46f,-.844f,.125f,.044f,.116f);
        var dial=new Mesh("Signal lens");
        dial.Disc(Vermilion,0,0,.06f,.176f,.06f);
        dial.Disc(Lagoon,0,0,0,.176f,.06f);
        dial.Inscribe(Cream,">",.012f,0,.074f,.174f);
        dial.Star(Moonstone,0,0,.091f,.152f,.45f,5,PI*.5f);
        // Keep the star on the rear of the disc until the switch trips.
        var dialParts=dial.Parts[Moonstone];
        for (int i=0;i<dialParts.Vertices.Count;++i)
        {
            var v=dialParts.Vertices[i];
            var flip=Matrix4x4.CreateRotationY(PI);
            dialParts.Vertices[i]=v with { Position=Vector3.Transform(v.Position,flip), Normal=Vector3.TransformNormal(v.Normal,flip) };
        }

        void Signal(int n,float x,float y,float z)
        {
            string key="Signal "+n;
            Place(signal,new(x,y+.769f,z),7306,name:key);
            Body(key,new {motion="static",collider=new {type="sphere",radius=.419f},sensor=true,layer=2,mask=2});
            SetField(key,7306,1,n);
            Part(star,key,Vector3.Zero,7307,"Star "+n);
            Part(dial,key,new(0,.76f,-.752f),7308,"Lens "+n);
        }

        Signal(1,4.76f,.76f,0);
        Signal(2,14.61f,2,-.12f);
        Signal(3,26.35f,.95f,.06f);

        var arrow=new Mesh("Course arrow");
        arrow.Post(Brass,0,0,-.99f,.046f,.928f);
        arrow.Post(Copper,0,0,-.99f,.103f,.109f);
        arrow.Box(Highlight,0,.685f,-.955f,1.002f,.455f,.174f,bevel:.07f);
        arrow.Box(Enamel,0,.685f,-.937f,.952f,.406f,.092f,bevel:.04f);
        arrow.Inscribe(Cream,"D>>",0,.685f,-.923f,.201f);
        Place(arrow,new(1.34f,0,0));
        var bracket=new Mesh("Elevator guide");
        bracket.Box(Iron,0,-1.23f,-1.32f,.242f,7.88f,.307f);
        bracket.Box(Brass,0,-1.23f,-1.31f,.077f,7.88f,.148f);
        for (int i=0;i<9;++i)
            bracket.Box(Vermilion,0,.144f+i*.259f,-1.296f,.176f,.04f,.05f);
        Place(bracket,new(18.64f,0,0));
        Place(bracket,new(19.51f,0,0),name:"Elevator return");
        var wheel=Wheel();
        Place(wheel,new(19.08f,2.38f,-1.86f),7310);
        Place(wheel,new(.51f,-1.476f,-1.812f),7310,name:"Starter spring");
        Place(wheel,new(5.091f,-.565f,-1.654f),7310,name:"Takeoff spring");
        Place(wheel,new(14.842f,.724f,-1.745f),7310,name:"Summit spring");
        Place(wheel,new(26.35f,2.131f,-1.77f),7310,name:"Clock face");
        var goal=new Mesh("Station clock");
        goal.Ring(Enamel,1.134f,1.429f,0,.363f);
        goal.Wire(Highlight,1.122f,.013f,.04f);
        goal.Wire(Brass,1.429f,0,.043f);
        for (int i=0;i<60;++i)
        {
            float a=Tau*i/60;
            goal.Box(i%5==0 ? Cream : Gold,1.27f*Cos(a),1.27f*Sin(a),.017f,
                i%5==0 ? .164f : .07f,i%5==0 ? .046f : .02f,.038f,a);
        }
        Place(goal,new(26.35f,2.131f,-1.68f));
    }
}
