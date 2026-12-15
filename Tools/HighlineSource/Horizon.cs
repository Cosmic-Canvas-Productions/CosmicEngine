using System.Numerics;
using MeridianSource;
using static MeridianSource.Finish;
using static System.MathF;

namespace HighlineSource;

internal sealed partial class Station
{
    private static Mesh Tower(Finish paint,string name)
    {
        var dome=new Mesh(name);
        dome.Box(Slate,0,-3.15f,.627f,1.48f,6.31f,1.254f,bevel:.128f);
        dome.Box(Petrol,0,-3.15f,.65f,.943f,6.31f,1.3f);
        for (int i=0;i<5;++i)
        {
            float y=-.35f-1.11f*i;
            dome.Box(Iron,0,y,.702f,1.61f,.162f,1.387f);
            dome.Box(Bronze,0,y+.024f,.705f,1.64f,.055f,1.395f);
            for (int j=-1;j<=1;++j)
            {
                float x=j*.411f;
                dome.Box(Lacquer,x,y-.622f,.667f,.26f,.566f,.102f);
                dome.Disc(Lacquer,x,y-.34f,.666f,.13f,.106f,steps:16);
                dome.Box((i+j)%3==0 ? Amber : Lagoon,x,y-.6f,.68f,.137f,.428f,.07f);
                dome.Box(Bronze,x,y-.6f,.686f,.017f,.437f,.03f);
                dome.Box(Bronze,x,y-.6f,.686f,.176f,.026f,.03f);
            }
        }
        dome.Post(Brass,0,-.119f,0,.996f,.219f);
        dome.Post(Blackened,0,.043f,0,.919f,.122f);
        dome.Turn(paint,Vector3.Zero,
            [new(0,.141f),new(.884f,.141f),new(.846f,.385f),new(.733f,.651f),
             new(.54f,.831f),new(.205f,.959f),new(.105f,1.104f),new(0,1.104f)]);
        dome.Post(Gold,0,1.08f,0,.13f,.089f);
        dome.Post(Brass,0,1.115f,0,.026f,.612f,12);
        dome.Oval(Gold,0,1.58f,0,.139f,.139f,.139f,16);
        return dome;
    }

    private void Horizon()
    {
        // A layered observatory, with distant lanterns and a meridian atlas.
        // Leave the central strip dark so that moving signals read against it.
        var night=new Mesh("Midnight sky");
        night.Box(Sky,0,0,0,9.21f,8.6f,.053f,bevel:0);
        for (int i=0;i<6;++i)
            for (int j=-1;j<2;++j)
                Place(night,new(-8f+9.21f*i,.7f+8.6f*j,-10.51f),name:"Sky "+i+" "+(j+1));

        var chart=new Mesh("Transit chart");
        for (int i=0;i<42;++i)
        {
            float x=8.5f*Fract(.312789f*i)-4.25f;
            float y=6.7f*Fract(.676891f*i*i+.38846f)-3;
            float r=.029f+Fract(.7113f*i)*.066f;
            if (i%4==0) chart.Star(Cream,x,y,.006f,r*1.41f,.281f,4);
            else chart.Disc(Moonstone,x,y,0,r*.44f,.018f,steps:12);
        }
        for (int i=0;i<6;++i)
            Place(chart,new(-7.3f+9.113f*i,.72f,-9.6f),name:"Transit "+i);

        var moon=new Mesh("Ringed moon");
        moon.Oval(Moonstone,0,0,0,2.52f,2.52f,2.52f,56);
        moon.Wire(Highlight,1.481f,0,.029f);
        moon.Wire(Brass,1.621f,-.036f,.013f);
        moon.Wire(Steel,1.964f,-.139f,.022f);
        for (int i=0;i<28;++i)
        {
            float a=Tau*i/28;
            moon.Box(i%7==0 ? Highlight : Brass,1.71f*Cos(a),1.71f*Sin(a),-.023f,
                i%7==0 ? .381f : .158f,.031f,.036f,a);
        }
        moon.Disc(Gold,1.206f,.853f,.101f,.166f,.127f);
        moon.Disc(Cream,-1.62f,-.241f,.009f,.115f,.138f);
        Place(moon,new(-4.42f,2.21f,-7.83f));
        Place(moon,new(10.933f,3.319f,-7.83f),name:"Transit clock");
        Place(moon,new(31.541f,2.323f,-7.83f),name:"West clock");

        var east=Tower(Enamel,"Copper observatory");
        var west=Tower(Bronze,"West dome");
        for (int i=0;i<11;++i)
        {
            float x=-3.72f+i*3.94f;
            float y=Sin(i*1.65f)*.61f-.932f+(i is 4 or 5 or 6 ? .67f : 0);
            Place(i%3==0 ? west : east,new(x,y,-4.04f-Fract(.71f*i)*2.34f),name:"Dome "+i);
        }
        var span=new Mesh("North bridge");
        span.Box(Petrol,0,-.092f,.132f,5.25f,.37f,.48f);
        span.Box(Bronze,0,.099f,.166f,5.25f,.103f,.56f);
        for (int i=-2;i<=2;++i)
        {
            span.Ring(Slate,.431f,.569f,.107f,.472f,steps:20,x:i*1.05f,y:-.745f,sweep:PI);
            span.Box(Slate,(i+.5f)*1.05f,-2.62f,.126f,.236f,4.01f,.52f);
        }
        for (int i=0;i<8;++i)
            Place(span,new(-5.4f+5.25f*i,-.583f,-3.24f),name:"Arcade "+i);
    }

    private static float Fract(float value)=>value-MathF.Floor(value);
}
