using MeridianSource;
using HighlineSource;
using System.Numerics;
using static MeridianSource.Finish;
using static System.MathF;

namespace MoonwakeSource;

internal sealed partial class Harbor
{
    // Raised corners, curved roof planes and a matching tiled ridge.
    private static void Roof(Mesh m,Vector3 at,float span,float rise,Finish tint)
    {
        const int half=11,layers=4;
        Vector3 Tile(int i,int j)
        {
            float u=i/(float)half;
            float t=j/(float)layers;
            float e=Pow(Abs(u),3.7f);
            return at+new Vector3(u*span*(1-.63f*t),rise*(t*t+.285f*e*(1-.89f*t)),
                -t*span*.603f+e*.07f);
        }
        for (int i=-half;i<half;++i)
        {
            var a=Tile(i,0);
            var b=Tile(i+1,0);
            for (int j=0;j<layers;++j)
            {
                var low=Tile(i,j);
                var high=Tile(i,j+1);
                m.Quad(tint,low,Tile(i+1,j),Tile(i+1,j+1),high);
                if (i%2==0)
                    m.Spar(Glaze,low,high,.022f*span,.017f*span,5);
            }
            Vector3 lip=new(0,span*.061f,0);
            m.Quad(Lacquer,a-lip,b-lip,b,a);
            m.Spar(Brass,a-lip,b-lip,.013f*span,.013f*span,5);
            m.Disc(Cobalt,a.X,a.Y,a.Z+.028f,.036f*span,.089f,.005f,8);
        }
        m.Box(tint,at.X,at.Y+rise,at.Z-.46f*span,.94f*span,.112f*span,.37f*span);
        m.Box(Brass,at.X,at.Y+rise+.061f*span,at.Z-.48f*span,span,.026f*span,.22f*span);
        foreach (int side in new[]{-1,1})
        {
            Vector3 point=Tile(side*half,0);
            m.Spar(Highlight,point,point+new Vector3(.085f*side,.167f,.013f),.044f,.009f,7);
            m.Star(Gold,point.X,point.Y-.137f,point.Z+.027f,.067f,.416f,4);
        }
    }

    private static void Floor(Mesh m,Vector3 at,int count,float spacing,float height)
    {
        float width=count*spacing;
        m.Box(Wine,at.X,at.Y+height*.5f,at.Z-.024f,width,height,width*.66f);
        for (int i=0;i<count;++i)
        {
            float x=at.X+(i+.5f)*spacing-width*.5f;
            m.Box((i+count)%3==0 ? Apricot : Amber,x,at.Y+height*.465f,at.Z+.033f,spacing*.81f,height*.73f,.095f);
            m.Box(Lacquer,x,at.Y+height*.465f,at.Z+.069f,.027f,height*.73f,.058f);
            m.Box(Wine,x-spacing*.5f,at.Y+height*.5f,at.Z+.084f,.05f,height,.143f);
        }
        m.Box(Lacquer,at.X,at.Y+height*.61f,at.Z+.076f,width,.043f,.067f);
        m.Box(Brass,at.X,at.Y+height*.76f,at.Z+.083f,width,.016f,.067f);
        m.Box(Bronze,at.X,at.Y+.086f,at.Z+.138f,width+.207f,.15f,.29f);
        m.Box(Brass,at.X,at.Y+.13f,at.Z+.154f,width+.229f,.033f,.29f);
        Roof(m,at+new Vector3(0,height,.39f),.735f*width,.27f*width,Jade);
    }

    private void Houses()
    {
        var inn=new Mesh("Tea house");
        inn.Box(Slate,0,-.309f,-.027f,2.38f,.76f,1.98f);
        Floor(inn,default,5,.424f,1.075f);
        Floor(inn,new(0,1.42f,-.34f),4,.422f,.793f);
        for (int i=0;i<5;++i)
        {
            float x=(i-2)*.55f;
            inn.Post(Plum,x,-.762f,.26f,.073f,.858f,8);
            inn.Post(Gold,x,-.577f,.26f,.081f,.073f,8);
            inn.Post(Brass,x,.62f,.35f,.012f,.51f,6);
            inn.Turn(Vermilion,new(x,.575f,.36f),[new(0,-.13f),new(.103f,-.106f),new(.137f,-.01f),
                new(.103f,.106f),new(0,.13f)],1,10);
            inn.Post(Amber,x,.548f,.36f,.143f,.053f,10);
        }

        Place(inn,new(-5.3f,-1.23f,-2.62f),name:"Lantern house");
        Place(inn,new(5.1f,-1.23f,-2.91f),name:"River house");
        Place(inn,new(3.21f,-1.05f,-6.76f),name:"Bathhouse");
        var tower=new Mesh("Bell tower");
        Floor(tower,default,6,.47f,1.191f);
        Floor(tower,new(0,1.56f,-.43f),5,.427f,.942f);
        Floor(tower,new(0,2.86f,-.79f),4,.396f,.818f);
        Floor(tower,new(0,3.98f,-1.09f),3,.383f,.702f);
        tower.Post(Gold,0,4.817f,-1.17f,.035f,.784f,12);
        for (int i=0;i<4;++i)
            tower.Post(Highlight,0,4.993f+i*.119f,-1.17f,.151f-i*.026f,.047f,12);
        Place(tower,new(-3.18f,-1.54f,-6.45f));
    }

    private void Mountains()
    {
        var night=new Mesh("The pearl moon");
        night.Box(Sky,0,2.38f,-10.93f,24.49f,11.4f,1.1f);
        const float x=.48f,y=1.265f,z=-9.62f;
        night.Disc(Pearl,x,y,z,1.393f,.165f,.056f,112);
        night.Wire(Mist,1.486f,z-.093f,.028f,x,y,100);
        night.Wire(Brass,1.554f,z-.092f,.014f,x,y,100);
        night.Wire(Mist,1.832f,z-.072f,.013f,x,y,100);
        for (int i=0;i<48;++i)
        {
            float a=Tau*i/48;
            night.Star(i%4==0 ? Cream : Mist,x+1.83f*Cos(a),y+1.83f*Sin(a),z,
                i%4==0 ? .086f : .039f,.41f,4,a,.036f,.013f);
        }
        var random=new Random(471);
        for (int i=0;i<64;++i)
        {
            float u=(random.NextSingle()-.5f)*20,v=random.NextSingle()*4.55f;
            if (Vector2.Distance(new(u,v),new(x,y))<2.6f) continue;
            night.Star(i%4==0 ? Highlight : Mist,u,v,-10.316f,.021f+random.NextSingle()*.056f,.28f,4,0,.026f);
        }
        Place(night);
        var shore=new Mesh("Coast range");
        for (int row=0;row<3;++row)
        {
            float depth=-9.235f+.242f*row;
            float Ridge(int i)
            {
                float e=i*.19f-10;
                return .56f-.287f*row+Abs(e)*.154f+.518f*Sin(e*1.72f+row*2.35f)
                    +.257f*Sin(e*3.1f+row*7)+.085f*Cos(e*8+row)-1.04f*Exp(-e*e*.24f);
            }
            for (int i=0;i<106;++i)
            {
                float u=i*.19f-10;
                var ink=row switch {0=>Periwinkle,1=>Cobalt,_=>DeepBlue};
                shore.Quad(ink,new(u,-3,depth),new(u+.19f,-3,depth),
                    new(u+.19f,Ridge(i+1),depth),new(u,Ridge(i),depth));
            }
        }
        for (int i=0;i<8;++i)
        {
            float cx=random.NextSingle()*11-5.8f,cy=.8f+random.NextSingle()*2.9f;
            float width=.38f+random.NextSingle()*.84f;
            if (Abs(cx-x)<1.76f && Abs(cy-y)<1.1f) continue;
            shore.Box(Mist,cx,cy,-8.262f,width*2,.044f,.087f,0,.019f);
            shore.Box(Mist,cx+.35f,cy+.144f,-8.281f,width*1.45f,.037f,.084f,0,.016f);
            shore.Box(Mist,cx+.56f,cy+.073f,-8.273f,width*1.18f,.035f,.084f,0,.014f);
        }
        Place(shore);
    }
}
