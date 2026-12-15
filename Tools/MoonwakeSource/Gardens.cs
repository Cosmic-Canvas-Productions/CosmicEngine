using MeridianSource;
using HighlineSource;
using System.Numerics;
using static MeridianSource.Finish;
using static System.MathF;

namespace MoonwakeSource;

internal sealed partial class Harbor
{
    private void Gardens()
    {
        var seed=new Random(616);
        foreach (int side in new[]{-1,1})
        {
            var tree=new Mesh(side<0 ? "Apricot grove" : "Cherry grove");
            // Work in local inward coordinates to grow each bank toward
            // the water. Small branches reach under the hanging signs.
            Vector3 P(float x,float y,float z)=>new(side*(5.34f-x),y,z);
            var anchor=P(.51f,-.21f,-.42f);
            var fork=P(.721f,1.08f,-.339f);
            tree.Spar(Walnut,P(.35f,-2.16f,-.43f),anchor,.263f,.172f);
            tree.Spar(Walnut,anchor,fork,.181f,.129f);
            for (int i=0;i<8;++i)
            {
                var joint=P(.32f+.206f*i,.58f+.154f*i,-.41f-.047f*i);
                var tip=P(.56f+.251f*i,.18f+.241f*i,-.39f-.138f*i);
                if (i==1 || i==6) tip.Y+=.307f;
                tree.Spar(Walnut,fork,joint,.061f,.037f,6);
                tree.Spar(Walnut,joint,tip,.037f,.009f,5);
                for (int j=0;j<19;++j)
                {
                    float d=seed.NextSingle();
                    var center=Vector3.Lerp(joint,tip,d)+
                        new Vector3(seed.NextSingle()-.5f,seed.NextSingle()-.55f,seed.NextSingle()-.5f)*.678f;
                    float r=.051f+.147f*seed.NextSingle();
                    Finish tint=(j%6) switch {0 or 1=>Plum,2=>Apricot,_=>Blush};
                    if ((j&3)==0) tree.Blossom(tint,center,r,Tau*seed.NextSingle());
                    else
                    {
                        // Fold a tight, low-poly cluster around the dark twig.
                        Vector3 peak=center+new Vector3(0,0,r*.78f);
                        for (int s=0;s<7;++s)
                        {
                            float t=s*Tau/7,u=(s+1)*Tau/7;
                            var a=center+new Vector3(Cos(t)*r,Sin(t)*r*.81f,0);
                            var b=center+new Vector3(Cos(u)*r,Sin(u)*r*.81f,0);
                            tree.Triangle(s>3 ? Plum : tint,peak,a,b);
                        }
                    }
                }
            }
            Place(tree);
        }

        // Two gate lamps separate the narrow foreground canal from the
        // inn balconies. A carved crest on each side echoes the score dial.
        var pillar=new Mesh("Stone pier");
        pillar.Post(Slate,0,-2.235f,0,.378f,.803f,8);
        pillar.Post(Bronze,0,-1.546f,0,.329f,.226f,8);
        pillar.Post(Wine,0,-1.371f,0,.178f,3.98f,12);
        for (int i=0;i<=4;++i)
        {
            pillar.Post(Brass,0,-1.26f+i*.894f,0,.213f,.087f,12);
            pillar.Post(Lacquer,0,-1.297f+i*.894f,0,.203f,.047f,12);
        }
        pillar.Post(Lacquer,0,.136f,0,.284f,.096f,8);
        pillar.Turn(Amber,default,[new(0,.222f),new(.237f,.227f),new(.329f,.385f),
            new(.331f,.66f),new(.246f,.814f),new(0,.826f)],1,14);
        for (int i=0;i<=5;++i)
            pillar.Post(i%5==0 ? Ruby : Vermilion,0,.266f+i*.094f,0,
                .343f-.071f*Pow((i-2.5f)/2.5f,2),i%5==0 ? .069f : .024f,14);
        pillar.Post(Bronze,0,.781f,0,.284f,.091f,8);
        pillar.Turn(Lacquer,new(0,.842f,0),[new(0,0),new(.451f,-.007f),new(.458f,.044f),
            new(.249f,.105f),new(.171f,.192f)],1,8);
        pillar.Disc(Ruby,0,.529f,.346f,.176f,.08f,.013f,20);
        pillar.Blossom(Ivory,new(0,.531f,.363f),.154f,PI/2);
        foreach (int side in new[]{-1,1})
            Place(pillar,new(4.594f*side,0,.247f),name:side<0 ? "Port" : "Starboard");
    }
}
