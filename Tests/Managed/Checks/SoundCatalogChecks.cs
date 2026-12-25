using Cosmic;
using System.Buffers.Binary;
using System.Security.Cryptography;
using static Checks.Program;

namespace Checks;

internal static partial class SoundChecks
{
    private static void Reject(Action operation,string? detail=null)
    {
        try { operation(); }
        catch (Exception e) when (e is ArgumentException or IOException or InvalidOperationException or
                                  InvalidDataException or OperationCanceledException)
        {
            if (detail!=null && !e.ToString().Contains(detail,StringComparison.OrdinalIgnoreCase)) throw;
            return;
        }
        throw new InvalidOperationException("Accepted an invalid sound operation");
    }

    private static string Wave(string dir,string title,int hz,int channels,int frames,int tone)
    {
        string path=Path.Combine(dir,title+".wav");
        using var output=new BinaryWriter(File.Create(path));
        int size=frames*channels*2;
        output.Write("RIFF"u8);
        output.Write(36+size);
        output.Write("WAVEfmt "u8);
        output.Write(16);
        output.Write((short)1);
        output.Write((short)channels);
        output.Write(hz);
        output.Write(hz*channels*2);
        output.Write((short)(channels*2));
        output.Write((short)16);
        output.Write("data"u8);
        output.Write(size);
        for (int i=0;i<frames;++i)
            for (int c=0;c<channels;++c)
                output.Write((short)Math.Round((14000-4000*c)*Math.Sin(2*Math.PI*i*tone*(1+c)/hz)));
        return path;
    }

    internal static void Fixture(string output)
    {
        if (Path.Exists(output)) throw new IOException("Choose a fresh audio input directory");
        string dir=Directory.CreateDirectory(output).FullName;
        Wave(dir,"Lead",44100,1,4410,400);
        Wave(dir,"Chimes",48000,2,2400,880);
    }

    internal static void Catalog(string dir,string? fixture=null)
    {
        string bank=Path.Combine(dir,"Game.caudio");
        string repeat=Path.Combine(dir,"Same.caudio");
        string broken=Path.Combine(dir,"Bad.caudio");
        WaveSource lead=new(2,"Lead Ω",fixture==null ? Wave(dir,"Lead",44100,1,4410,400) : Path.Combine(fixture,"Lead.wav"));
        WaveSource bells=new(ulong.MaxValue,"Chimes",fixture==null ? Wave(dir,"Chimes",48000,2,2400,880) : Path.Combine(fixture,"Chimes.wav"));
        const int bytes=4800*4+2400*8;
        var meta=SoundCatalog.CookNew(bank,[bells,lead],8,bytes);
        var sorted=SoundCatalog.CookNew(repeat,[lead,bells],8);
        SoundCatalog.CookNew(Path.Combine(dir,"Extended.caudio"),[lead,bells,lead with { Id=11,Name="Extra" }],8);
        SoundCatalog.CookNew(Path.Combine(dir,"Smaller.caudio"),[lead,bells],4);
        var reopened=SoundCatalog.Inspect(bank,bytes);
        byte[] source=File.ReadAllBytes(bank);
        Check(source.AsSpan().SequenceEqual(File.ReadAllBytes(repeat)) &&
            reopened.ContentHash==meta.ContentHash && sorted.ContentHash==meta.ContentHash &&
            reopened.DecodedBytes==bytes && reopened.Voices==8 && reopened.Clips.Count==2 &&
            reopened.TryFind(lead.Id,out var a) && a==new SoundClip(2,"Lead Ω",4800,1) && a.Seconds==.1 &&
            reopened.TryFind(bells.Id,out var b) && b==new SoundClip(bells.Id,"Chimes",2400,2) &&
            !reopened.TryFind(0,out _) && !reopened.TryFind(23,out _),"Unexpected cooked sound bank");
        Reject(()=>SoundCatalog.Inspect(bank,bytes-1));
        Reject(()=>SoundCatalog.Inspect(bank,cancel:new CancellationToken(true)));
        Reject(()=>SoundCatalog.CookNew(bank,[bells]));
        Reject(()=>SoundCatalog.CookNew(broken,[lead,bells],8,bytes-1));
        Reject(()=>SoundCatalog.CookNew(broken,[lead,lead]));
        Reject(()=>SoundCatalog.CookNew(broken,[lead with { Id=0 }]));
        Reject(()=>SoundCatalog.CookNew(broken,[lead with { Name="a\nb" }]));
        Reject(()=>SoundCatalog.CookNew(broken,[lead with { Name=new string('Ω',128) }]));
        Reject(()=>SoundCatalog.CookNew(broken,[lead with { File=bank }]));
        Reject(()=>SoundCatalog.CookNew(broken,[lead],voices:0));
        Reject(()=>SoundCatalog.CookNew(broken,[lead],voices:1025));
        Reject(()=>SoundCatalog.CookNew(broken,[lead],cancel:new CancellationToken(true)));
        Check(!File.Exists(broken) && !Directory.EnumerateFiles(dir,"*.tmp").Any() &&
               source.AsSpan().SequenceEqual(File.ReadAllBytes(bank)),"Failed cook published data");

        int refused=0;
        void Corrupt(byte[] file,bool sign=false)
        {
            if (sign) SHA256.HashData(file.AsSpan(0,file.Length-32),file.AsSpan(file.Length-32));
            File.WriteAllBytes(broken,file);
            Reject(()=>SoundCatalog.Inspect(broken));
            ++refused;
        }
        foreach (int i in new[]{0,1,8,39,40,41,63,64,78,100,source.Length/2,source.Length-33,source.Length-1})
            Corrupt(source[..i]);
        Corrupt([..source,0]);
        for (int i=0;i<96;++i)
        {
            var damaged=source.ToArray();
            damaged[i]^=0x40;
            Corrupt(damaged);
        }
        for (int i=1;i<=32;++i)
        {
            var damaged=source.ToArray();
            damaged[^i]^=1;
            Corrupt(damaged);
        }
        foreach (int offset in new[]{0,8,12,16,20,24,32,48,52,56,60,64,71})
        {
            var damaged=source.ToArray();
            BinaryPrimitives.WriteUInt32LittleEndian(damaged.AsSpan(offset),uint.MaxValue);
            Corrupt(damaged,true);
        }
        var zero=source.ToArray();
        zero.AsSpan(40,8).Clear();
        Corrupt(zero,true);
        var duplicate=source.ToArray();
        BinaryPrimitives.WriteUInt64LittleEndian(duplicate.AsSpan(71+4800*4),lead.Id);
        Corrupt(duplicate,true);
        Console.WriteLine($"Audio catalog passed sorted imports, {bytes} decoded bytes, {refused} malformed files and cancellation");
    }

    internal static void Run(string output,string? fixture=null)
    {
        string dir=Directory.CreateDirectory(Path.Combine(output,"Sound-"+Guid.NewGuid().ToString("N"))).FullName;
        Catalog(dir,fixture);
        Session(dir);
        Mapped(dir,fixture);
        Travel(dir);
        Vehicles(dir);
        Occupants(dir);
    }
}
