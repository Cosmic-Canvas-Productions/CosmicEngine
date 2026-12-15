using MeridianSource;
using Switchyard;
using System.Numerics;
using static MeridianSource.Finish;
using static System.MathF;

namespace SwitchyardSource;

internal static partial class Yard
{
    private const float ClockX = -.46f, ClockY = .838f;

    private const float SignX = -1.928f, SignY = .832f;
    private const float StatusY = SignY + .092f, ScoreY = SignY - .123f;
    private const float DrumX = SignX + .074f;

    // Turn the four status plates and ten enamel numbers about their
    // horizontal axes. Only one face at a time clears the escutcheon.
    private static void Drums(Model model, Dictionary<string,int> slots)
    {
        var drum = new Mesh("Dispatch indicator");
        string[] labels = ["DISPATCH","EN ROUTE","COMPLETE","PERFECT"];
        Finish[] letters = [Cream, Ivory, Moonstone, Highlight];
        for (int face=0; face<4; ++face)
        {
            var side = new Mesh(labels[face]);
            var paint = face==3 ? Petrol : Lacquer;
            side.Box(paint,0,0,.113f,1.37f,.226f,.017f);
            Label(side,labels[face],letters[face],0,0,.125f,.142f,1.107f,.14f);
            TransformInto(drum,side,Matrix4x4.CreateRotationX(Tau*face/4));
        }
        model.Place(drum,SignX,StatusY,.029f,script:5107);
        slots.Add("Dispatch indicator",0);
        const float span=.115f;
        float radius=span/(2*Tan(PI/10));
        var digit = new Mesh("Score roller");
        for (int i=0; i<10; ++i)
        {
            var side = new Mesh("Number");
            side.Box(Tar,0,0,radius,.089f,span,.012f);
            Label(side,((char)('0'+i)).ToString(),Cream,0,0,radius+.006f,.079f,1,.136f);
            TransformInto(digit,side,Matrix4x4.CreateRotationX(Tau*i/10));
        }
        for (int i=0; i<2; ++i)
        {
            string name = i==0 ? "Points tens" : "Points units";
            model.Place(digit,DrumX+(i-.5f)*.096f,ScoreY,.142f-radius,script:5107,name:name);
            slots.Add(name,1+i);
        }
    }

    private static void Escutcheon(Mesh m)
    {
        m.Box(Blackened,SignX,StatusY,.134f,1.44f,.254f,.041f);
        Frame(m,Brass,SignX,StatusY,.151f,1.403f,.244f,.016f,.033f);
        Label(m,"SCORE",Ivory,SignX-.298f,ScoreY,.138f,.088f,1.08f,.127f);
        Label(m,"/ 12",Ivory,SignX+.427f,ScoreY,.138f,.088f,1.04f,.127f);
        // Hide the two neighboring numbers on each roller, including
        // their raised lettering at the lower edge of the opening.
        foreach (int side in new[] {-1,1})
            m.Box(Blackened,DrumX,ScoreY+side*.074f,.147f,.222f,.036f,.038f,0,.002f);
        Frame(m,Brass,DrumX,ScoreY,.155f,.232f,.153f,.02f,.042f);
        m.Box(Blackened,DrumX,ScoreY,.154f,.009f,.119f,.035f);
        foreach (int k in new[] {-1,1})
            m.Box(Brass,SignX+k*.686f,ScoreY,.134f,.119f,.014f,.018f);
    }

    private static Mesh Depot()
    {
        var m = new Mesh("Departure station");
        // A clock advances toward twelve as the next cart approaches
        // the switch. A red arc marks the final sixth of the interval.
        m.Disc(Iron,ClockX,ClockY,.067f,.418f,.104f,.019f,72);
        m.Ring(Brass,.353f,.407f,.125f,.083f,.017f,72,ClockX,ClockY);
        m.Wire(Highlight,.367f,.119f,.009f,ClockX,ClockY,72);
        m.Disc(Cream,ClockX,ClockY,.098f,.361f,.066f,.008f,72);
        m.Ring(Vermilion,.242f,.315f,.103f,.014f,.002f,36,ClockX,ClockY,PI/2,PI/3);
        m.Wire(Blackened,.315f,.103f,.005f,ClockX,ClockY,64);
        for (int i=0;i<60;++i)
        {
            float a = i*Tau/60;
            bool big = i%5==0;
            float radius = big ? .277f : .294f;
            m.Box(Tar,ClockX+Cos(a)*radius,ClockY+Sin(a)*radius,.113f,
                  big?.064f:.031f,big?.017f:.008f,.019f,a,.002f);
        }
        m.Star(Brass,ClockX,ClockY-.145f,.117f,.062f,.4f,5,PI/2,.031f);
        var top = new Vector2(ClockX,ClockY+.38f);
        m.Plate(Vermilion,top,[top+new Vector2(0,-.045f),top+new Vector2(.041f,.029f),top+new Vector2(-.041f,.029f)],
                .132f,.023f);

        // Raised enamel letter board between brass steam pipes.
        const float cx=SignX, cy=SignY;
        m.Box(Walnut,cx,cy,.071f,1.959f,.68f,.112f,0,.026f);
        m.Box(Blackened,cx,cy,.102f,1.9f,.623f,.055f,0,.022f);
        m.Box(Petrol,cx,cy,.124f,1.818f,.526f,.038f);
        Frame(m,Brass,cx,cy,.132f,1.853f,.565f,.026f,.051f);
        Escutcheon(m);
        foreach (int k in new[] {-1,1})
        {
            float y=cy+k*.367f;
            m.Box(Copper,cx,y,.121f,1.85f,.051f,.069f,0,.023f);
            foreach (int s in new[] {-1,1})
            {
                m.Box(Brass,cx+s*.761f,y,.139f,.065f,.094f,.109f);
                Screw(m,cx+s*.784f,cy+k*.163f,.157f,.031f);
            }
        }
        // Ribbed tunnel mouth and striped steel buffer.
        m.Box(Blackened,-3.018f,Track.Level,.12f,.346f,.771f,.165f);
        for (int i=0;i<5;++i)
            m.Box(i%2==0?Steel:Iron,-3.148f+i*.055f,Track.Level,.197f,.057f,.64f,.114f,0,.013f);
        m.Box(Iron,-2.945f,Track.Level,.232f,.095f,.745f,.234f);
        m.Box(Amber,-2.914f,Track.Level,.237f,.071f,.701f,.084f);
        for (int i=-3;i<=3;++i)
            m.Box(Tar,-2.914f,Track.Level+i*.095f,.24f,.084f,.036f,.009f,-.574f,.001f);
        foreach (int k in new[] {-1,1})
        {
            m.Disc(Brass,-2.997f,Track.Level+k*.303f,.243f,.063f,.093f);
            m.Disc(Vermilion,-2.997f,Track.Level+k*.303f,.261f,.046f,.06f,.024f);
        }
        return m;
    }

    private static Mesh Hand()
    {
        var m = new Mesh("Arrival clock hand");
        m.Plate(Blackened,new(0,0),[new(-.032f,-.102f),new(.032f,-.102f),new(.021f,.211f),
            new(0,.307f),new(-.021f,.211f)],.014f,.026f,.005f,.124f);
        m.Box(Vermilion,0,.137f,.018f,.012f,.167f,.013f);
        m.Disc(Brass,0,0,.035f,.055f,.053f);
        Screw(m,0,0,.043f,.035f,Nickel);
        return m;
    }
}
