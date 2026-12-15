using MeridianSource;
using HighlineSource;
using System.Numerics;
using static MeridianSource.Finish;
using static System.MathF;

namespace MoonwakeSource;

internal sealed partial class Harbor
{
    private const float Level=-1.882f;

    private void Water()
    {
        var water=new Mesh("Tidal basin");
        const int nx=100,nz=74;
        Vector3 Point(int i,int j)
        {
            float x=i*.176f-8.8f,z=j*.18f-9.16f;
            float wave=.021f*Sin(4.7f*x+2.2f*z)+.016f*Sin(6.3f*z-1.42f*x)+.01f*Cos(15*z+3.1f*x);
            return new(x,Level+wave,z);
        }
        for (int j=0;j<nz;++j)
        for (int i=0;i<nx;++i)
            water.Quad(Glaze,Point(i,j),Point(i,j+1),Point(i+1,j+1),Point(i+1,j));
        Place(water);

        // Broken ribbons of warm window light and cool reflected sky.
        // Each set moves as one strip independent of single-frame render history.
        var random=new Random(728);
        for (int layer=0;layer<3;++layer)
        {
            var strip=new Mesh("Reflections "+Id(layer+1));
            for (int j=0;j<93;++j)
            {
                float x=random.NextSingle()*10-5,z=random.NextSingle()*9-6.5f;
                bool moon=Abs(x-1.32f)<.99f;
                bool bank=Abs(x)>3.33f;
                if (!moon && !bank && random.NextSingle()>.43f) continue;
                float r=.065f+random.NextSingle()*(moon ? .38f : .223f);
                float y=Level+.038f+.005f*layer;
                float d=.012f+random.NextSingle()*.046f;
                Finish ink=moon ? (j%3==0 ? Moonstone : Mist) :
                    bank ? (j%2==0 ? Copper : Amber) : (j%2==0 ? Lagoon : Cobalt);
                strip.Quad(ink,new(x-r,y,z),new(x+.35f*r,y,z+d),new(x+r,y,z+.016f),new(x,y,z-d));
            }
            Place(strip,default,7409);
        }

        // Floating leaves fill the near corners without masking the ferry.
        for (int k=0;k<2;++k)
        {
            var pads=new Mesh(k==0 ? "Lotus cove" : "Lotus buds");
            for (int i=0;i<18;++i)
            {
                float x=(k==0 ? -1 : 1)*(2.54f+random.NextSingle()*1.87f);
                float z=1.16f+random.NextSingle()*2.2f;
                float radius=.136f+random.NextSingle()*.28f;
                var at=new Vector3(x,Level+.047f+.005f*i,z);
                int sides=13;
                float phase=Tau*random.NextSingle();
                Vector3 Rim(int index)=>at+new Vector3(Cos(phase+index*Tau/sides)*radius,
                    .018f+.007f*Sin(index*2),Sin(phase+index*Tau/sides)*radius);
                for (int j=1;j<sides;++j)
                    pads.Triangle(i%3==1 ? Lagoon : Jade,at,Rim(j+1),Rim(j));
                if (i%4!=0) continue;
                var hub=at+new Vector3(0,.025f,0);
                for (int j=0;j<9;++j)
                {
                    float t=j*Tau/9;
                    Vector3 r=new(Cos(t),0,Sin(t)),q=new(-Sin(t),0,Cos(t));
                    var middle=hub+r*.088f+Vector3.UnitY*.043f;
                    var tip=hub+r*.158f+Vector3.UnitY*(.113f+.032f*(j%2));
                    pads.Quad(j%2==0 ? Blush : Apricot,hub,middle+q*.067f,tip,middle-q*.067f);
                    pads.Quad(Plum,hub,middle-q*.067f,tip,middle+q*.067f);
                }
                pads.Oval(Gold,x,hub.Y+.037f,z,.112f,.135f,.11f,10);
            }
            Place(pads,default,7409);
        }
    }

    private void Bridge()
    {
        var bridge=new Mesh("Festival crossing");
        const int n=42;
        Vector3 Arch(int i,float raise,float z)
        {
            float t=(2f*i/n-1);
            return new(t*5.61f,-.57f+raise-1.29f*t*t,z);
        }
        for (int i=0;i<n;++i)
        {
            void Band(Finish finish,float y0,float y1,float z)
            {
                bridge.Quad(finish,Arch(i,y0,z),Arch(i+1,y0,z),Arch(i+1,y1,z),Arch(i,y1,z));
                bridge.Quad(finish,Arch(i,y1,z),Arch(i+1,y1,z),Arch(i+1,y1,z-.84f),Arch(i,y1,z-.84f));
                bridge.Quad(finish,Arch(i,y0,z-.84f),Arch(i+1,y0,z-.84f),Arch(i+1,y0,z),Arch(i,y0,z));
            }
            Band(Wine,-.381f,-.175f,-4.41f);
            Band(Brass,-.365f,-.326f,-4.39f);
            Band(Vermilion,-.16f,-.088f,-4.33f);
            Band(Lacquer,-.09f,0,-4.387f);
            Band(Ruby,.092f,.135f,-4.372f);
            Band(Vermilion,.355f,.42f,-4.338f);
            Band(Brass,.42f,.447f,-4.35f);
        }
        for (int i=0;i<=n;i+=2)
        {
            var a=Arch(i,-.233f,-4.36f);
            bridge.Box(Wine,a.X,a.Y+.32f,a.Z+.057f,.083f,.813f,.139f);
            bridge.Post(Brass,a.X,a.Y+.699f,a.Z,.071f,.058f,8);
            bridge.Disc(Highlight,a.X,a.Y,a.Z+.17f,.039f,.117f,.005f,10);
            if ((i+2)%6!=0) continue;
            bridge.Post(Bronze,a.X,a.Y+.74f,a.Z,.036f,.233f,8);
            bridge.Post(Wine,a.X,a.Y+.945f,a.Z,.121f,.044f,8);
            bridge.Post(Amber,a.X,a.Y+.969f,a.Z,.109f,.216f,8);
            bridge.Post(Brass,a.X,a.Y+1.153f,a.Z,.142f,.073f,8);
        }
        foreach (int side in new[]{-1,1})
        {
            bridge.Post(Slate,side*3.976f,Level-.16f,-4.76f,.47f,.871f,10);
            bridge.Post(Bronze,side*3.976f,Level+.67f,-4.76f,.49f,.107f,10);
            for (int k=0;k<7;++k)
            {
                float x=side*(4.39f+.366f*k);
                bridge.Post(Slate,x,Level-.09f,-2.62f-k*.6f,.214f,.493f);
                bridge.Post(Brass,x,Level+.356f,-2.62f-k*.6f,.221f,.042f);
            }
        }
        Place(bridge);
    }
}
