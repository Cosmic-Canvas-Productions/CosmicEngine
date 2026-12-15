using MeridianSource;
using HighlineSource;
using System.Numerics;
using static MeridianSource.Finish;
using static System.MathF;

namespace MoonwakeSource;

internal sealed partial class Harbor
{
    // All the signs are readable scene geometry. The front faces in Edit
    // are the actual starting state, even before the scripts run.
    private void Signs()
    {
        const float z=.89f,y=2.155f;
        var rail=new Mesh("Eaves");
        rail.Box(Wine,0,2.553f,.794f,8.94f,.121f,.21f,0,.03f);
        rail.Box(Highlight,0,2.544f,.813f,8.9f,.024f,.05f);
        rail.Box(Lacquer,0,2.664f,.861f,9.13f,.161f,.44f);
        rail.Box(Lagoon,0,2.591f,.89f,8.98f,.055f,.06f);
        foreach (float x in new[]{-4.17f,-1.95f,-1.65f,1.65f,1.95f,4.17f})
        {
            rail.Post(Brass,x,2.19f,.652f,.024f,.4f,10);
            rail.Post(Highlight,x,2.409f,.652f,.047f,.05f,10);
        }
        rail.Box(Lacquer,-3.04f,y,z,2.156f,.601f,.31f,0,.054f);
        rail.Box(Brass,-3.04f,y,z+.012f,2.1f,.545f,.063f,0,.042f);
        rail.Box(DeepBlue,-3.04f,y,z+.026f,2.056f,.509f,.056f,0,.051f);
        rail.Inscribe(Cream,"MOONWAKE",-3.04f,y+.095f,z+.066f,.161f);
        rail.Box(Lacquer,0,y,.738f,3.54f,.557f,.147f,0,.046f);
        rail.Box(Brass,0,y+.254f,.918f,3.393f,.062f,.24f);
        rail.Box(Brass,0,y-.254f,.918f,3.393f,.062f,.24f);
        foreach (int side in new[]{-1,1})
        {
            rail.Star(Highlight,-3.04f+side*.752f,y-.124f,z+.06f,.087f,.32f,4,0,.031f);
            rail.Disc(Gold,side*1.692f,y,.826f,.098f,.117f,.009f,12);
            rail.Disc(Ruby,side*1.692f,y,.84f,.069f,.039f,.005f,12);
            rail.Box(Bronze,3.05f+side*1.037f,y,.993f,.096f,.516f,.343f,0,.044f);
            rail.Disc(Highlight,3.05f+side*1.037f,y,1.025f,.054f,.075f,.006f,16);
        }

        // The small central seal shows the qualifying number of catches.
        rail.Disc(Brass,0,1.904f,.886f,.234f,.114f,.02f,32);
        rail.Disc(Wine,0,1.904f,.921f,.21f,.073f,.012f,32);
        rail.Inscribe(Cream,"4",-.065f,1.914f,.949f,.167f);
        rail.Star(Gold,.082f,1.91f,.952f,.091f,.47f,5,PI/2,.045f);
        Place(rail);

        var medallion=new Mesh("Wave");
        medallion.Disc(Brass,0,0,.027f,.112f,.054f,.006f,24);
        medallion.Disc(Slate,0,0,.04f,.092f,.023f,.005f,20);
        medallion.Moon(Nickel,0,0,.048f,.074f);
        var gold=new Mesh("Reward");
        gold.Disc(Amber,0,0,.04f,.098f,.039f,.009f,20);
        gold.Star(Cream,0,0,.054f,.085f,.48f,5,PI/2,.019f);
        medallion.Copy(gold,Matrix4x4.CreateRotationY(PI));
        for (int i=0;i<3;++i)
            Place(medallion,new(-3.04f+(i-1)*.369f,y-.122f,.951f),7407,"Wave "+Id(i+1),i+1);

        var tally=new Mesh("Drop");
        tally.Box(DeepBlue,0,0,.164f,.328f,.332f,.328f,0,.037f);
        tally.Disc(Steel,0,0,.178f,.136f,.046f,.008f,16);
        tally.Disc(Velvet,0,0,.19f,.111f,.041f,.005f,16);
        tally.Star(Nickel,0,0,.207f,.087f,.4f,5,PI/2,.024f);
        var lit=new Mesh("Lit");
        lit.Disc(Emerald,0,0,.18f,.161f,.047f,.008f,24);
        lit.Wire(Gold,.148f,.184f,.014f,steps:24);
        lit.Star(Cream,0,0,.22f,.13f,.47f,5,PI/2,.06f,.018f);
        tally.Copy(lit,Matrix4x4.CreateRotationY(-PI/2));
        var dim=new Mesh("Miss");
        dim.Disc(Wine,0,0,.182f,.15f,.04f,.008f,16);
        dim.Box(Vermilion,0,0,.201f,.22f,.048f,.031f,PI/4);
        dim.Box(Vermilion,0,0,.207f,.22f,.048f,.031f,-PI/4);
        tally.Copy(dim,Matrix4x4.CreateRotationY(PI/2));
        for (int i=0;i<6;++i)
        {
            float x=(i-2.5f)*.471f+(i<3 ? -.122f : .122f);
            Place(tally,new(x,y,.887f),7406,"Drop "+Id(i+1),i+1);
        }

        var drum=new Mesh("Instructions");
        drum.Box(Lacquer,0,0,.253f,1.931f,.506f,.506f,0,.043f);
        void Panel(Finish color,string title,string hint,float angle)
        {
            var face=new Mesh(title);
            face.Box(color,0,0,.262f,1.87f,.458f,.04f,0,.018f);
            if (title=="<AD>")
            {
                face.Inscribe(Cream,"<A",-.242f,.07f,.293f,.172f);
                face.Inscribe(Cream,"D>",.242f,.07f,.293f,.172f);
            }
            else face.Inscribe(Cream,title,0,.07f,.293f,.172f);
            if (hint=="RESET")
            {
                face.Box(DeepBlue,-.355f,-.117f,.286f,.163f,.157f,.026f,0,.017f);
                face.Inscribe(Cream,"R",-.355f,-.116f,.304f,.104f);
                face.Inscribe(Cream,hint,.083f,-.117f,.292f,.104f);
            }
            else face.Inscribe(Silk,hint,0,-.116f,.292f,.107f);
            drum.Copy(face,Matrix4x4.CreateRotationX(angle));
        }
        Panel(Jade,"SPACE","SAIL",0);
        Panel(DeepBlue,"<AD>","MOVE",-PI/2);
        Panel(Wine,"SPACE","RETRY",PI/2);
        Panel(Lagoon,"WON","RESET",PI);
        Place(drum,new(3.043f,y,.763f),7408);
    }
}
