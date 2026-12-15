using System.Numerics;
using MeridianSource;
using static MeridianSource.Finish;
using static System.MathF;

namespace HighlineSource;

internal sealed partial class Station
{
    private const float DeckDepth=2.44f;
    private static Mesh Platform(string name,float length,Finish paint,string? label=null)
    {
        var deck=new Mesh(name);
        float front=DeckDepth/2;
        deck.Box(Slate,0,-.015f,front-.05f,length-.022f,.527f,DeckDepth-.1f,bevel:.025f);
        deck.Box(paint,0,-.023f,front,length-.018f,.332f,DeckDepth,bevel:.025f);
        deck.Box(Brass,0,.160f,front+.011f,length-.013f,.058f,DeckDepth+.022f,bevel:.012f);
        deck.Box(Bronze,0,-.213f,front,length-.048f,.04f,DeckDepth,bevel:.008f);
        deck.Box(Ivory,0,.236f,front-.011f,length-.02f,.109f,DeckDepth-.022f,bevel:.02f);
        int slabs=Math.Max(1,(int)Round(length/.57f));
        float width=length/slabs;
        for (int i=0;i<slabs;++i)
        {
            float x=(i+.5f)*width-length/2;
            deck.Box(Cream,x,.288f,front-.052f,width-.012f,.026f,DeckDepth-.104f,bevel:.011f);
            for (int j=-1;j<=1;j+=2)
            {
                deck.Box(Lagoon,x,.293f,j*(front-.195f)+.041f,width-.02f,.019f,.082f);
                deck.Box(Brass,x,.290f,j*(front-.28f)+.014f,width-.02f,.017f,.028f);
            }
            deck.Box(Blackened,x,-.027f,front+.012f,width-.138f,.216f,.032f,bevel:.012f);
            deck.Box(Petrol,x,-.024f,front+.023f,width-.158f,.189f,.028f);
            deck.Disc(Bronze,x,-.024f,front+.047f,.077f,.036f,steps:16);
            deck.Disc(Highlight,x,-.024f,front+.051f,.042f,.014f,steps:16);
            deck.Box(Blackened,x,-.024f,front+.053f,.061f,.009f,.01f,.43f);
        }
        if (label!=null)
        {
            float span=label.Length*.211f+.48f;
            deck.Box(Highlight,0,-.021f,front+.091f,span,.377f,.112f,bevel:.042f);
            deck.Box(Lacquer,0,-.021f,front+.103f,span-.04f,.331f,.044f,bevel:.019f);
            deck.Inscribe(Ivory,label,0,-.017f,front+.117f,.193f);
            for (int i=-1;i<=1;i+=2)
                deck.Disc(Brass,(span/2-.111f)*i,-.017f,front+.13f,.043f,.035f,steps:16);
        }
        return deck;
    }

    private static Mesh Viaduct()
    {
        var pier=new Mesh("Lattice pier");
        for (int side=-1;side<=1;side+=2)
        {
            float offset=side*.47f;
            pier.Box(Slate,offset,-2.83f,.951f,.174f,5.63f,1.9f);
            pier.Box(Bronze,offset,-2.83f,1,.088f,5.63f,.172f);
            pier.Line(Brass,new(offset,-.79f),new(2.17f*offset,-.06f),.94f,.088f,.296f);
            pier.Line(Blackened,new(offset,-.81f),new(2.36f*offset,-.03f),.88f,.206f,1.84f);
        }
        for (int row=0;row<5;++row)
        {
            float y=-.52f-row;
            pier.Line(Petrol,new(-.44f,y),new(.44f,y-1),.872f,.124f,.19f);
            pier.Line(Petrol,new(.44f,y),new(-.44f,y-1),.841f,.124f,.19f);
            pier.Box(Iron,0,y,.914f,.97f,.082f,1.77f);
            for (int i=-1;i<=1;i+=2) pier.Disc(Brass,i*.47f,y,1.01f,.062f,.042f,steps:16);
        }
        pier.Box(Iron,0,-.06f,1.033f,2.52f,.232f,2.066f,bevel:.034f);
        pier.Box(Brass,0,-.173f,1.035f,1.97f,.062f,2.07f);
        return pier;
    }

    // The destination board turns over when the last signal goes on.
    // Model both faces so it can also be inspected from behind in Studio.
    private void DepartureBoard()
    {
        var board=new Mesh("Flip board");
        void Face(Finish field)
        {
            board.Box(Highlight,0,0,.048f,2.1f,.357f,.049f,bevel:.018f);
            board.Box(field,0,0,.056f,2.047f,.303f,.03f,bevel:.014f);
        }
        Face(Enamel);
        board.Inscribe(Cream,"R",-.54f,0,.071f,.174f);
        board.Box(Brass,-.54f,0,.063f,.266f,.254f,.01f,bevel:.004f);
        board.Inscribe(Cream,"RESET",.193f,0,.071f,.174f);
        for (int i=-1;i<=1;i+=2)
            board.Star(Amber,i*.864f,0,.082f,.11f,.48f,5,PI*.5f,.035f,.023f);
        var flip=Matrix4x4.CreateRotationX(PI);
        foreach (var part in board.Parts.Values)
            for (int i=0;i<part.Vertices.Count;++i)
            {
                var point=part.Vertices[i];
                part.Vertices[i]=point with { Position=Vector3.Transform(point.Position,flip),
                    Normal=Vector3.TransformNormal(point.Normal,flip) };
            }
        Face(Lacquer);
        board.Inscribe(Ivory,"FINISH",0,0,.071f,.201f);
        for (int i=-1;i<=1;i+=2)
        {
            board.Disc(Brass,i*.853f,0,.078f,.044f,.038f,steps:16);
            board.Box(Bronze,i*1.078f,0,.064f,.061f,.147f,.368f,bevel:.018f);
        }
        Part(board,"Terminus",new(0,-.015f,DeckDepth/2+.24f),7312);
    }

    private void Crossing()
    {
        var pier=Viaduct();
        void Span(string name,float start,float end,float y,float rise=0,string? sign=null,bool lift=false)
        {
            float length=Vector2.Distance(new(start,0),new(end,rise));
            float angle=Atan2(rise,end-start);
            var center=new Vector3((start+end)/2+.30f*Sin(angle),y+rise/2-.30f*Cos(angle),0);
            Place(Platform(name,length,lift ? Vermilion : Enamel,sign),center,lift ? 7309 : 0,angle);
            Floor(name,length,lift);
            if (!lift) Place(pier,new(center.X,y+rise/2-.582f,0),angle:angle,name:name+" truss");
        }
        void Stairs(string name,float start,float y,int count,int sign)
        {
            var step=Platform(name,.50f,Lagoon);
            for (int i=0;i<count;++i)
            {
                string key=name+" "+(i+1);
                Place(step,new(start+.25f+.5f*i,y+sign*.19f*(i+1)-.30f,0),name:key);
                Floor(key,.5f,false);
            }
        }
        Span("Departure",-2.7f,2.1f,0,sign:"HIGHLINE");
        Stairs("Brass stair",2.1f,0,4,1);
        Span("Launch",4.1f,6.3f,.76f,sign:"SPACE");
        Span("Landing",7.85f,10.6f,.76f);
        Span("Incline",10.6f,13.8f,.76f,1.24f);
        Span("Summit",13.8f,16,2,sign:"SPACE");
        Span("Carriage",17.55f,20.60f,1.55f,sign:"SPACE",lift:true);
        Span("West dock",20.60f,22.60f,1.52f);
        Stairs("Descent",22.6f,1.52f,3,-1);
        Span("Terminus",24.1f,28.7f,.95f);
        DepartureBoard();
    }
}
