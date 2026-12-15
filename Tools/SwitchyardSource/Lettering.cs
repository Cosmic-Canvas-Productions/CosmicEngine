using MeridianSource;
using Switchyard;
using System.Numerics;
using static MeridianSource.Finish;
using static System.MathF;

namespace SwitchyardSource;

internal static partial class Yard
{
    // Raised strokes on a four by six drafting grid.
    private static string Strokes(char c) => c switch
    {
        'A' => "000416364440 0242",
        'B' => "00063645443303 3342413000",
        'C' => "4536160501103041",
        'D' => "00062645412000",
        'E' => "46060040 0333",
        'F' => "460600 0333",
        'G' => "45361605011030414323",
        'H' => "0006 4640 0343",
        'I' => "0646 2620 0040",
        'J' => "1646 4641301001",
        'K' => "0600 460240",
        'L' => "060040",
        'M' => "0006234640",
        'N' => "00064046",
        'O' => "100105163645413010",
        'P' => "00063645443303",
        'Q' => "100105163645413010 2240",
        'R' => "00063645443303 2340",
        'S' => "4636160504133342413000",
        'T' => "0646 2620",
        'U' => "060110304146",
        'V' => "062046",
        'W' => "0600234046",
        'X' => "0640 0046",
        'Y' => "062346 2320",
        'Z' => "06460040",
        '0' => "100105163645413010",
        '1' => "142620 0040",
        '2' => "0516364544010040",
        '3' => "063645443323 3342413000",
        '4' => "360242 3630",
        '5' => "4606033342413000",
        '6' => "4536160501103041423303",
        '7' => "064610",
        '8' => "13334445361605041302011030414233",
        '9' => "0110304145361605041343",
        '/' => "0046",
        '-' => "0343",
        ' ' => "",
        _ => throw new ArgumentOutOfRangeException(nameof(c))
    };

    private static void Label(Mesh m, string text, Finish metal, float x, float y, float z,
                              float height, float pitch = 1, float weight = .114f)
    {
        float step = height/6;
        float width = height*weight;
        float dx = pitch*height;
        float start = x - dx*(text.Length-1)/2;
        for (int i=0; i<text.Length; ++i)
        {
            foreach (var stroke in Strokes(text[i]).Split(' ',StringSplitOptions.RemoveEmptyEntries))
            {
                if (stroke.Length%2 != 0) throw new InvalidDataException($"Bad stroke in {text[i]}");
                Vector2 Point(int j) => new(start+dx*i+step*(stroke[j]-'2'), y+step*(stroke[j+1]-'3'));
                for (int j=2; j<stroke.Length; j+=2)
                    m.Line(metal,Point(j-2),Point(j),z,width,width*.92f);
            }
        }
    }

    private static Finish Paint(int route) => route switch
    {
        1 => Amber, 2 => Vermilion, 3 => Aquamarine,
        _ => throw new ArgumentOutOfRangeException(nameof(route))
    };

    private static void Emblem(Mesh m, int route, Finish color, float x, float y, float z, float size)
    {
        float depth = size*.125f;
        if (route == 1)
        {
            var c = new Vector2(x,y);
            m.Plate(color,c,[c+new Vector2(0,size),c+new Vector2(-size,-.78f*size),c+new Vector2(size,-.78f*size)],
                    z,depth,depth*.23f,.06f);
        }
        else if (route == 2)
            m.Box(color,x,y,z,size*1.52f,size*1.52f,depth,PI/4,depth*.3f);
        else
            m.Disc(color,x,y,z,.89f*size,depth,depth*.3f,24);
    }

    private static void Screw(Mesh m, float x, float y, float z, float r = .034f, Finish metal = Brass)
    {
        m.Disc(Blackened,x,y,z-r*.18f,r*1.13f,r*.48f,r*.06f,12);
        m.Disc(metal,x,y,z,r,r*.49f,r*.19f,12);
        m.Box(Tar,x,y,z+r*.02f,r*1.59f,r*.24f,r*.1f,Sin(20*x+14*y)*PI,0);
    }
}
