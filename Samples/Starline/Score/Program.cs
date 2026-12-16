using System.Text;
using System.Text.Json;
using static System.Math;

// Starline, an original score for Mica's express run. The railway advances
// two metres per quarter note. Each note spans exactly 60 simulation ticks.
if (args.Length != 1 || Directory.Exists(args[0]))
    throw new ArgumentException("Supply an unused output folder");
string folder = Directory.CreateDirectory(args[0]).FullName;
var tracks = new List<object>();

void Save(int id,string name,Song song,double maximum=.72,bool stereo=true)
{
    string file=name.Replace(" ","")+".wav";
    song.Write(Path.Combine(folder,file),maximum,stereo);
    tracks.Add(new {id=id.ToString(),name,file});
}

// Each voicing contains a bass root followed by a five-part upper chord.
// Inversions keep common tones in register while the low part travels.
int[][] chords = [
    [38,57,61,64,66,69], [33,56,59,61,64,69], [40,56,59,62,66,71], [35,54,57,61,64,69],
    [38,57,61,64,66,69], [37,56,59,61,64,68], [35,54,57,61,64,69], [40,56,59,62,66,69],
    [30,54,57,61,64,68], [38,57,61,64,66,69], [33,56,59,61,64,69], [40,56,59,62,66,71],
    [35,54,57,61,64,69], [37,56,59,61,64,68], [38,57,61,64,66,69], [40,57,59,62,66,69],
    [38,57,61,64,66,69], [40,56,59,62,66,71], [37,56,59,61,64,68], [30,54,57,61,64,68],
    [35,54,57,61,64,69], [38,57,61,64,66,69], [40,56,59,62,66,71], [33,56,59,61,64,69]
];
int[] order=[1,3,5,4,2,4,3,5];
int[] lead=[78,76,73,71,69,71,73,76, 78,81,80,76,73,71,69,68,
           69,73,76,80,78,76,73,69, 71,73,76,78,76,73,71,68];

Song Music(bool opening)
{
    var part=new Song(opening?8:48,true);
    int bars=opening?4:24;
    for(int bar=0;bar<bars;bar++)
    {
        int[] chord=chords[bar];
        double at=bar*2;
        for(int i=1;i<=5;i++)
        {
            double pan=(i%2==0?1:-1)*(.12+.1*i);
            part.Pad(at,chord[i],.047-(i==5?.013:0),pan);
        }
        for (int i=0;i<8;i++)
        {
            double offset=.25*i+(i%2==1?.013:0);
            int k=order[(i+(bar/4%2)*2)%8];
            int note=chord[k]+(i is 2 or 5 && bar>=8?12:0);
            if(!opening || i%2==0)
                part.Bell(at+offset,note,i%2==0?.104:.066,(i%3-1)*.52,.49);
            if(!opening && (bar>=4 || i%2==1))
                part.Hat(at+offset,.028+(i%2==1?.019:0),i%2==1?.36:-.18,i==7 && bar%2==1);
        }
        if(opening || bar<4 || bar>=12)
        {
            for(int i=0;i<4;i++)
            {
                if(i==2 && (bar%2==0 || opening)) continue;
                part.Bell(at+(i==3?1.625:.5*i),lead[(bar*4+i)%lead.Length],i==0?.15:.102,.13,.86);
            }
        }
        if(opening)
        {
            part.Bass(at,chord[0]+12,1.66,.111);
            continue;
        }
        for(int i=0;i<4;i++)
        {
            var half=at+i*.5;
            if(bar%8!=7 || i!=3) part.Kick(half);
            if(i%2==1) part.Clap(half);
            part.Bass(half+.016,chord[0]+(i==3?12:0),i%2==0?.357:.244,.211);
            if(i%2==1) part.Bass(half+.316,chord[0]+(i==3?7:12),.171,.149);
        }
        if(bar%8==7)
        {
            part.Kick(at+1.75);
            for (int i=0;i<4;i++) part.Hat(at+1.5+i*.125,.039+i*.008,.1*i,false);
        }
    }
    part.Echo(.375,.215);
    part.Echo(.1875,.129);
    return part;
}
Save(1,"Night platform",Music(true),.61);
Save(2,"First light",Music(false),.7);
int[] scale=[69,71,73,76,78,81,83,85];
for (int i=0;i<scale.Length;i++)
{
    var bell=new Song(.76);
    bell.Bell(0,scale[i]+12,.8,0,.68);
    bell.Bell(.009,scale[i],.39,0,.62);
    Save(10+i,"Star "+(i+1),bell,.73,false);
}
var leap=new Song(.41);
leap.Glide(0,.35,265,1180,.5);
Save(3,"Lift",leap,.47,false);
var land=new Song(.16);
land.Tap(0,.124,136,68,.49);
land.Hat(.003,.084,0,false);
Save(4,"Footfall",land,.54,false);
var miss=new Song(.62);
miss.Glide(0,.46,229,50,.6);
miss.Clap(.014);
miss.Tap(0,.32,118,46,.6);
Save(5,"Contact",miss,.76,false);
var signal=new Song(.52);
signal.Bell(0,73,.67,0,.39);
signal.Bell(.02,80,.34,0,.38);
Save(6,"Platform bell",signal,.67,false);
foreach(bool won in new[]{true,false})
{
    var seal=new Song(3.44);
    int[] notes=won?[57,61,64,71,73,76,81,85]:[66,64,61,59,57];
    for(int i=0;i<notes.Length;i++)
        seal.Bell(i*(won?.095:.19),notes[i],.52,(i%2==0?-.3:.3),1.69);
    seal.Pad(.17,won?45:42,.19,-.25);
    seal.Pad(.17,won?52:49,.19,.25);
    seal.Echo(.275,.27);
    Save(won?7:8,won?"Daybreak":"Dusk",seal,.78);
}
File.WriteAllText(Path.Combine(folder,"Bank.json"),
    JsonSerializer.Serialize(new{cosmicAudio=1,voices=16,sounds=tracks},new JsonSerializerOptions{WriteIndented=true}));

sealed class Song(double duration,bool loop=false)
{
    const int Rate=48000;
    private readonly double[] left=new double[(int)Round(Rate*duration)];
    private readonly double[] right=new double[(int)Round(Rate*duration)];
    private uint noise=0x9e3779b9;
    private double Random()
    {
        noise^=noise<<13;
        noise^=noise>>17;
        noise^=noise<<5;
        return noise/2147483648.0-1;
    }
    private static double Hz(int midi)=>440*Pow(2,(midi-69)/12d);
    private void Paint(double at,double length,double level,double pan,Func<double,double> oscillator)
    {
        int first=(int)Round(Rate*at);
        int n=(int)Round(Rate*length);
        double l=level*Sqrt((1-pan)*.5),r=level*Sqrt((1+pan)*.5);
        for(int i=0;i<n;i++)
        {
            int k=first+i;
            if(k>=left.Length)
            {
                if(!loop) break;
                k%=left.Length;
            }
            double v=oscillator((double)i/Rate)*Min(1,i/50d)*Min(1,(n-i-1)/620d);
            left[k]+=l*v;
            right[k]+=r*v;
        }
    }
    public void Bell(double at,int note,double level,double pan,double length)
    {
        double f=Tau*Hz(note);
        Paint(at,length,level,pan,t=>
        {
            double p=f*t;
            return (1-Exp(-420*t))*Exp(-4.4*t/length)
                *(Sin(p+.06*Sin(2.003*p))+.325*Sin(2.001*p)*Exp(-6*t)+.18*Sin(3.991*p)*Exp(-14*t));
        });
    }
    public void Pad(double at,int note,double level,double pan)
    {
        double f=Tau*Hz(note);
        Paint(at,2.77,level,pan,t=>
        {
            double p=t*f,fade=Min(1,Min(t/.44,(2.77-t)/.91));
            return fade*fade*(3-2*fade)*(.72*Sin(p)+.36*Sin(.9974*p)+.31*Sin(1.0021*p)+.135*Sin(2.002*p));
        });
    }
    public void Bass(double at,int note,double length,double level)
    {
        double f=Tau*Hz(note);
        Paint(at,length,level,0,t=>(1-Exp(-178*t))*Exp(-1.6*t/length)
            *(Sin(f*t)+.28*Sin(2*f*t)+.095*Sin(3*f*t)));
    }
    public void Glide(double at,double length,double from,double to,double level)
    {
        Paint(at,length,level,0,t=>Sin(Tau*t*(from+.5*(to-from)*t/length))
            *Sin(PI*t/length)*Exp(-t/length));
    }
    public void Tap(double at,double length,double from,double to,double level)
    {
        Paint(at,length,level,0,t=>Sin(Tau*(t*to+(from-to)*(1-Exp(-45*t))/45))*Exp(-5*t/length));
    }
    public void Kick(double at)=>Tap(at,.393,185,51,.495);
    public void Hat(double at,double level,double pan,bool open)
    {
        double prior=0;
        Paint(at,open?.281:.109,level,pan,t=>
        {
            double n=Random(),high=n-prior;
            prior=n;
            return high*Exp(-(open?19:65)*t);
        });
    }
    public void Clap(double at)
    {
        double fast=0,slow=0;
        Paint(at,.197,.26,-.074,t=>
        {
            double v=Random();
            fast+=(v-fast)*.64;
            slow+=(v-slow)*.16;
            return (fast-slow)*(Exp(-18*t)+(t<.046?.68*Pow(Sin(PI*t/.015),4):0));
        });
        Tap(at,.144,247,168,.066);
    }
    public void Echo(double seconds,double level)
    {
        int n=left.Length,k=(int)Round(seconds*Rate);
        var a=(double[])left.Clone();
        var b=(double[])right.Clone();
        for(int i=loop?0:k;i<n;i++)
        {
            int j=i-k;
            if(j<0) j+=n;
            left[i]+=b[j]*level;
            right[i]+=a[j]*level;
        }
    }
    public void Write(string file,double ceiling,bool stereo)
    {
        double peak=0,power=0;
        for(int i=0;i<left.Length;i++)
        {
            double a=left[i],b=right[i];
            if(!stereo) a=b=(a+b)*.5;
            peak=Max(peak,Max(Abs(a),Abs(b)));
            power+=.5*(a*a+b*b);
        }
        if(!(peak>0) || !double.IsFinite(peak)) throw new InvalidDataException("Invalid score");
        double gain=ceiling/peak;
        int stride=stereo?4:2,bytes=checked(left.Length*stride);
        using var dst=new BinaryWriter(new FileStream(file,FileMode.CreateNew,FileAccess.Write),Encoding.ASCII);
        dst.Write("RIFF"u8); dst.Write(bytes+36); dst.Write("WAVEfmt "u8);
        dst.Write(16); dst.Write((short)1); dst.Write((short)(stride/2));
        dst.Write(Rate); dst.Write(Rate*stride); dst.Write((short)stride); dst.Write((short)16);
        dst.Write("data"u8); dst.Write(bytes);
        short Value(double x)=>checked((short)Round(x*gain*32767));
        for(int i=0;i<left.Length;i++)
        {
            if(stereo) { dst.Write(Value(left[i])); dst.Write(Value(right[i])); }
            else dst.Write(Value((left[i]+right[i])*.5));
        }
        Console.WriteLine($"{Path.GetFileName(file)} frames={left.Length} peak={ceiling:F3} rms={Sqrt(power/left.Length)*gain:F4}");
    }
}
