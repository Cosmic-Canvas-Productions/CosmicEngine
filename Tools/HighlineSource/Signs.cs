using System.Numerics;
using MeridianSource;

namespace HighlineSource;

// A small single-stroke alphabet for the physical signs on both courses.
// Coordinates occupy a 4 x 6 grid. Separate strokes are divided by spaces.
internal static class EnamelSigns
{
    private static string Outline(char c) => c switch
    {
        'A' => "00162640 1333",
        'B' => "00063645443303 3342413000",
        'C' => "4536160503113041",
        'D' => "00062645413000",
        'E' => "46060040 0333",
        'F' => "000646 0333",
        'G' => "45361605011030414323",
        'H' => "0006 0343 4046",
        'I' => "0040 2026 0646",
        'K' => "0006 460340",
        'L' => "060040",
        'M' => "0006234640",
        'N' => "00064046",
        'O' => "100105163645413010",
        'P' => "00063645443303",
        'R' => "00063645443303 2340",
        'S' => "453616050413334241301001",
        'T' => "0646 2620",
        'U' => "060110304146",
        'V' => "062046",
        'W' => "0600234046",
        'Y' => "062346 2320",
        '1' => "052620 0040",
        '2' => "0516364544330040",
        '3' => "063645443343423000 1333",
        '4' => "3036 260242",
        '5' => "4606033342413000",
        '6' => "4536160501103041423303",
        '<' => "450340",
        '>' => "054300",
        _ => throw new ArgumentOutOfRangeException(nameof(c))
    };

    internal static void Inscribe(this Mesh mesh, Finish finish,string text,float x,float y,float z,float height)
    {
        float step=height/6;
        x-=height*(text.Length-1)*.52f+step*2;
        y-=height*.5f;
        foreach (char c in text)
        {
            foreach (string stroke in Outline(c).Split(' '))
            {
                Vector2 Point(int i)=>new(x+(stroke[i]-'0')*step,y+(stroke[i+1]-'0')*step);
                for (int i=2;i<stroke.Length;i+=2)
                    mesh.Line(finish,Point(i-2),Point(i),z,.61f*step,.45f*step);
            }
            x+=height*1.04f;
        }
    }
}
