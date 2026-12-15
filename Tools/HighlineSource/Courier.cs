using System.Numerics;
using MeridianSource;
using static MeridianSource.Finish;
using static System.MathF;

namespace HighlineSource;

internal sealed partial class Station
{
    // All parts use the same metre scale as the upright capsule. Hip and
    // shoulder pivots live on the character, so the boots can swing freely.
    private void Courier()
    {
        var chest=new Mesh("Enamel jacket");
        chest.Oval(Iron,0,-.205f,0,.39f,.154f,.32f);
        chest.Box(Vermilion,0,-.05f,.189f,.404f,.355f,.38f,bevel:.07f);
        chest.Box(Bronze,0,-.066f,-.176f,.382f,.369f,.214f,bevel:.048f);
        chest.Box(Petrol,0,-.074f,-.22f,.342f,.314f,.181f,bevel:.032f);
        for (int i=-1;i<=1;i+=2)
        {
            chest.Box(Highlight,.145f*i,-.063f,.201f,.038f,.245f,.043f,bevel:.006f);
            chest.Disc(Brass,.145f*i,.007f,.212f,.018f,.02f,steps:16);
            chest.Disc(Blackened,.145f*i,-.138f,.209f,.014f,.02f,steps:16);
        }
        chest.Disc(Blackened,0,-.07f,.212f,.109f,.045f);
        chest.Ring(Highlight,.077f,.104f,.225f,.022f,steps:32,y:-.07f);
        chest.Disc(Petrol,0,-.07f,.22f,.078f,.02f);
        chest.Star(Cream,0,-.07f,.236f,.07f,.38f,4);
        chest.Post(Steel,0,.067f,0,.111f,.112f);
        chest.Oval(Aquamarine,0,.078f,.008f,.499f,.137f,.442f);
        chest.Oval(Lagoon,-.21f,.081f,-.088f,.131f,.123f,.109f);
        chest.Box(Aquamarine,-.318f,.105f,-.122f,.242f,.089f,.072f,-.25f,.025f);
        chest.Box(Lagoon,-.412f,.118f,-.123f,.12f,.086f,.073f,.24f,.025f);
        chest.Box(Highlight,-.431f,.111f,-.116f,.023f,.082f,.08f,.24f);
        Part(chest,"Courier",Vector3.Zero,7302);

        var helmet=new Mesh("Signal helmet");
        helmet.Box(Amber,0,0,.225f,.602f,.432f,.45f,bevel:.09f);
        helmet.Oval(Vermilion,0,.13f,.001f,.616f,.238f,.44f);
        helmet.Post(Highlight,0,.219f,0,.085f,.039f);
        helmet.Box(Cream,0,-.015f,.25f,.558f,.344f,.175f,bevel:.07f);
        helmet.Box(Lacquer,0,-.013f,.266f,.511f,.297f,.13f,bevel:.055f);
        helmet.Box(Vermilion,0,.151f,.278f,.603f,.056f,.172f,bevel:.019f);
        helmet.Box(Highlight,0,.145f,.281f,.558f,.012f,.056f,bevel:.004f);
        for (int i=-1;i<=1;i+=2)
        {
            helmet.Oval(Iron,i*.289f,0,0,.144f,.264f,.24f);
            helmet.Oval(Amber,i*.339f,0,0,.096f,.184f,.17f);
            helmet.Disc(Nickel,i*.311f,0,.116f,.04f,.05f,steps:20);
            helmet.Oval(Aquamarine,.104f*i,-.001f,.264f,.087f,.153f,.052f);
            helmet.Oval(Moonstone,.104f*i,.012f,.278f,.046f,.106f,.038f);
            helmet.Line(Cream,new(i*.046f,-.081f),new(0,-.102f),.273f,.016f,.021f);
            helmet.Box(Amber,.185f*i,-.06f,.269f,.043f,.014f,.017f,bevel:.004f);
        }
        helmet.Line(Brass,new(-.193f,.145f),new(-.284f,.356f),-.021f,.031f,.032f);
        helmet.Oval(Highlight,-.284f,.356f,-.037f,.105f,.105f,.105f);
        Part(helmet,chest.Name,new(0,.307f,.005f),7303);

        var glove=new Mesh("Copper sleeve");
        glove.Oval(Iron,0,0,0,.147f,.174f,.157f);
        glove.Post(Amber,0,-.23f,0,.077f,.221f);
        glove.Post(Brass,0,-.245f,0,.09f,.049f);
        glove.Oval(Lacquer,0,-.306f,0,.171f,.168f,.17f);
        glove.Oval(Highlight,0,-.28f,.071f,.098f,.106f,.075f);
        var boot=new Mesh("Courier shoe");
        boot.Post(Iron,0,-.206f,0,.068f,.237f);
        boot.Post(Highlight,0,-.167f,0,.079f,.115f);
        boot.Box(Vermilion,0,-.235f,.206f,.188f,.152f,.332f,bevel:.04f);
        boot.Box(Blackened,0,-.317f,.21f,.196f,.055f,.34f,bevel:.02f);
        boot.Box(Cream,0,-.249f,.211f,.184f,.096f,.137f,bevel:.03f);
        for (int i=-1;i<=1;i+=2)
        {
            string side=i<0 ? "Left" : "Right";
            Part(glove,chest.Name,new(i*.267f,.003f,0),7304,side+" glove",i*.12f);
            Part(boot,chest.Name,new(i*.114f,-.234f,0),7305,side+" boot");
        }
    }
}
