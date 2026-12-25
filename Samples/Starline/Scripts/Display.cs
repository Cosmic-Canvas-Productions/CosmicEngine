using Cosmic;
using static System.MathF;
using static Cosmic.UiAnchor;
using static Cosmic.UiFont;

namespace Starline;

public sealed partial class Transit
{
    private static readonly UiColor Pearl=UiColor.Rgb(0xfff9ec);
    private static readonly UiColor Mist=UiColor.Rgb(0xb7d2d7);
    private static readonly UiColor Aqua=UiColor.Rgb(0x71eed8);
    private static readonly UiColor Gold=UiColor.Rgb(0xffce73);
    private static readonly UiColor Rose=UiColor.Rgb(0xff8069);
    private static readonly UiColor Deep=UiColor.Rgb(0x071827);
    private static readonly UiColor Glass=UiColor.Rgb(0x081b2a,238);
    private static readonly UiColor Fine=UiColor.Rgb(0xb9f9ee,56);
    private static readonly UiColor Slate=UiColor.Rgb(0x193446,244);
    private static UiRect T(float x,float y,float w,float h)=>new(x,y+h/2-360,w,h,UiAnchor.Left);
    private static UiRect C(float x,float y,float w,float h)=>new(x,y,w,h,UiAnchor.Center);
    private static UiRect B(float x,float y,float w,float h)=>new(x,y,w,h,Bottom);
    private static UiRect R(float x,float y,float w,float h)=>new(x,y,w,h,TopRight);

    private void Menu(GameUI ui)
    {
        bool held=Phase==Held,end=Phase==End;
        var accent=held?Gold:end && !Won?Rose:Aqua;
        ui.Panel(T(64,104,436,534),UiColor.Black.WithAlpha(45),28);
        ui.Panel(T(62,95,436,534),UiColor.Rgb(0x123142,247),27,1.3f,Fine,Deep.WithAlpha(247));
        ui.Panel(T(98,130,38,38),accent.WithAlpha(27),19);
        ui.Arc(T(105,137,24,24),.785f,2.4f,accent);
        ui.Panel(T(114,146,6,6),Gold,3);
        ui.Panel(T(102,143,6,6),accent,3);
        ui.Label(T(148,130,238,38),"ASTER   /   EXPRESS",15,accent,Bold);
        ui.Button(T(385,131,76,36),6,Muted?"Muted":"Sound",14,Muted?Gold:Mist,Slate,18,Medium,1,Fine);
        ui.Label(T(94,172,378,98),held?"Paused":end?(Won?"Daybreak":"Dusk"):"Starline",75,Pearl,Bold);
        ui.Label(T(99,266,369,46),held?"The train will wait for you.":end?
            (Won?(Stars==crew.Stars.Count?"Every star made it home.":"You lit the way home."):(Hits==3?"Three impacts stopped the run.":missedGoal)):
            "Carry the stars to First Light.",21,Mist,Medium);
        ui.Panel(T(99,332,359,1),Fine);
        if(held || end)
        {
            ui.Label(T(99,350,158,28),"PILOT STARS",14,accent,Bold);
            ui.Counter(T(97,380,165,48),Stars,36,Pearl,UiAlign.Left);
            ui.Counter(T(149,385,98,36),totalText,22,Mist,UiAlign.Left);
            ui.Label(T(282,350,174,28),"SCORE",14,Gold,Bold);
            ui.Counter(T(280,380,174,48),Score,36,Pearl,UiAlign.Left);
            ui.Label(T(99,439,155,30),"Best run",17,Mist,Medium);
            ui.Counter(T(174,436,106,36),Record,20,Gold,UiAlign.Left);
            ui.Label(T(283,439,118,30),"Impacts",17,Mist,Medium);
            ui.Counter(T(362,436,84,36),Hits,20,Pearl,UiAlign.Left);
        }
        else
        {
            for(int i=0;i<3;i++)
            {
                float y=349+42*i;
                ui.Panel(T(100,y+12,9,9),i==0?Gold:i==1?Aqua:Rose,5);
                ui.Label(T(123,y,334,32),i==0?goalHint:
                    i==1?"Use A and D to change lanes.":"Jump red bars with Space.",18,Pearl,Medium);
            }
        }
        ui.Button(T(98,502,362,59),1,held?"Resume":end?"Ride again":"Start run",21,Deep,accent,15,Bold);
        if(held || end)
        {
            ui.Button(T(99,574,166,35),7,"Back to station",15,Mist,Slate,10,Medium);
            ui.Label(T(279,574,180,35),held?"P   /   RESUME":"R   /   RETRY",13,Mist,Bold,UiAlign.Right);
        }
        else ui.Label(T(100,571,356,38),"SPACE   /   START            M   /   SOUND",13,Mist,Bold,UiAlign.Center);
    }

    private void Rail(GameUI ui)
    {
        int section=Math.Min(CourseTick/1920,2);
        ui.Panel(new(26,24,235,77),Glass,19,1,Fine);
        ui.Label(new(47,32,180,24),section==0?"STARLINE   /   01":section==1?"STARLINE   /   02":"STARLINE   /   03",13,Aqua,Bold);
        ui.Label(new(47,54,190,35),section==0?"North Quay":section==1?"Copper Reach":"First Light",22,Pearl,Bold);
        ui.Panel(new(0,24,478,77,Top),Glass,19,1,Fine);
        ui.Label(new(-174,36,80,26,Top),"STARS",14,Gold,Bold);
        ui.Counter(new(-128,33,45,33,Top),Stars,22,Stars>=Target?Aqua:Pearl,UiAlign.Right);
        ui.Counter(new(-85,34,41,31,Top),goalText,17,Mist,UiAlign.Left);
        ui.Label(new(-26,36,64,26,Top),"CHAIN",14,Aqua,Bold);
        ui.Counter(new(23,33,64,33,Top),Chain,22,Pearl,UiAlign.Center);
        ui.Label(new(92,36,62,26,Top),"HULL",14,Mist,Bold);
        for(int i=0;i<3;i++) ui.Panel(new(137+22*i,43,15,12,Top),i<3-Hits?Aqua:Rose,3);
        ui.Panel(new(0,74,427,6,Top),Fine,3);
        float fill=427f*CourseTick/Length;
        if(fill>0) ui.Panel(new(-213.5f+.5f*fill,74,fill,6,Top),Gold,3);
        for(int k=1;k<=2;k++) ui.Panel(new(427f*k/3-213.5f,70,3,14,Top),Pearl,1);
        ui.Panel(R(-26,24,235,77),Glass,19,1,Fine);
        ui.Label(R(-133,32,107,24),"SCORE",13,Gold,Bold);
        ui.Counter(R(-128,55,113,36),Score,24,Pearl,UiAlign.Left);
        ui.Button(R(-39,38,79,49),Phase==Run?4:7,Phase==Run?"Pause":"Cancel",16,Pearl,Slate,12,Medium,1,Fine);

        if(Phase==Boarding)
        {
            int timeLeft=Countdown-Count;
            ui.Panel(C(0,-26,157,157),Glass,79,1,Fine);
            ui.Arc(C(0,-26,136,136),(60-Count%60)/60f,5,Aqua,Gold);
            ui.Counter(C(0,-27,126,109),(timeLeft+59)/60,72,Pearl,UiAlign.Center);
            ui.Panel(B(0,-43,445,75),Glass,16,1,Fine);
            ui.Label(B(0,-81,413,31),"Follow the stars",19,Pearl,Bold,UiAlign.Center);
            ui.Label(B(0,-53,413,28),"Avoid the red X. Jump over the red bars.",16,Mist,Medium,UiAlign.Center);
            return;
        }
        ui.Button(new(26,-29,98,54,BottomLeft),2,"Left",18,Pearl,Glass,15,Medium,1,Fine);
        ui.Button(new(134,-29,98,54,BottomLeft),3,"Right",18,Pearl,Glass,15,Medium,1,Fine);
        ui.Button(new(-26,-29,174,54,BottomRight),1,"Jump",18,Deep,Aqua,15,Bold);
        int previous=Crossed>0 ? crew.Stars[Crossed-1].Tick : -1;
        if(Math.Max(previous,lastImpact)>=0)
        {
            int age=CourseTick-Math.Max(previous,lastImpact);
            if(age<64)
            {
                bool hurt=lastImpact>=previous;
                bool got=!hurt && (Collected&crew.Stars[Crossed-1].Bit)!=0;
                float fly=Ease(age/64f);
                byte opacity=(byte)Math.Clamp(255*(1.45f-fly*1.45f),0,255);
                var tone=got?Gold:hurt?Rose:Mist;
                ui.Panel(R(-28,122-10*fly,158,40),Deep.WithAlpha((byte)(opacity*.82f)),14);
                if(got)
                {
                    ui.Label(R(-133,122-10*fly,22,40),"+",23,tone.WithAlpha(opacity),Bold);
                    ui.Counter(R(-76,122-10*fly,60,40),100+20*Math.Min(10,Chain-1),23,tone.WithAlpha(opacity),UiAlign.Center);
                    ui.Label(R(-35,124-10*fly,44,36),"PTS",13,tone.WithAlpha(opacity),Bold);
                }
                else ui.Label(R(-29,122-10*fly,156,40),hurt?"Impact":"Star missed",16,tone.WithAlpha(opacity),Bold,UiAlign.Center);
            }
        }
        bool pickup=Crossed<crew.Stars.Count;
        bool obstacle=gate<crew.Gates.Count;
        if(!pickup && !obstacle) return;
        var cue=pickup ? crew.Stars[Crossed] : crew.Gates[gate];
        var next=obstacle && crew.Gates[gate].Tick<cue.Tick ? crew.Gates[gate] : cue;
        int left=next.Tick-CourseTick;
        bool leap=left<=124 && (next.Star ? next.Raised : next.Leap);
        int target=next.Star ? next.Lane : next.Leap ? Lane :
            next.Lane!=Lane ? Lane : Lane==0 ? 1 : 0;
        bool steer=target!=Lane;
        var tint=leap?Gold:Aqua;
        ui.Panel(B(0,-28,292,61),Glass,17,1,Fine);
        for(int i=-1;i<=1;i++)
        {
            float x=-91+i*23;
            ui.Panel(B(x,-42,17,33),target==i?tint:Fine,5);
            if(i==Lane) ui.Panel(B(x,-52,7,9),target==i?Deep:Pearl,3);
        }
        string message=steer && (!leap || left>76)?(target<Lane?"Move left":"Move right"):
            !leap?"Stay in lane":air>0?"In flight":left<80?"Jump now":"Get ready";
        ui.Label(B(33,-37,157,43),message,19,leap?tint:Pearl,Bold,UiAlign.Center);
        var dial=B(115,-43,31,31);
        ui.Arc(dial,1,3,Fine);
        ui.Arc(dial,1-Min(1,left/120f),3,tint);
    }

    public void DrawUI(GameUI ui)
    {
        if(Phase is Welcome or Held or End) Menu(ui);
        else Rail(ui);
    }
}
