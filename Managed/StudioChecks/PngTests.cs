using Cosmic.Studio;
using System.Buffers.Binary;
using System.IO;
using System.Runtime.InteropServices;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static uint[] Rgb(Stream stream,out int w,out int h)
    {
        var decoder=new PngBitmapDecoder(stream,BitmapCreateOptions.PreservePixelFormat,BitmapCacheOption.OnLoad);
        var source=new FormatConvertedBitmap(decoder.Frames.Single(),PixelFormats.Bgr32,null,0);
        w=source.PixelWidth;
        h=source.PixelHeight;
        uint[] pixels=new uint[checked(w*h)];
        source.CopyPixels(pixels,w*4,0);
        for (int i=0;i<pixels.Length;i++) pixels[i]&=0xffffff;
        return pixels;
    }

    private static void CompareViewport(string before,string after)
    {
        int count=0;
        foreach (var file in Directory.EnumerateFiles(before,"*.png",SearchOption.TopDirectoryOnly))
        {
            using var a=File.OpenRead(file);
            using var b=File.OpenRead(Path.Combine(after,Path.GetFileName(file)));
            var left=Rgb(a,out var w,out var h);
            var right=Rgb(b,out var x,out var y);
            Require(x==w && y==h && left.AsSpan().SequenceEqual(right),"Viewport pixels changed in "+file);
            ++count;
        }
        Require(count>0 && count==Directory.EnumerateFiles(after,"*.png",SearchOption.TopDirectoryOnly).Count(),
            "Different viewport count");
        Console.WriteLine($"Matched every RGB sample in {count} viewport images");
    }

    private static void PngTest()
    {
        // Check the CRC independently with the bitwise algorithm. Some
        // readers intentionally ignore it. WIC decodes all color samples.
        static void ValidateChunk(ReadOnlySpan<byte> bytes,ReadOnlySpan<byte> type)
        {
            int length=BinaryPrimitives.ReadInt32BigEndian(bytes);
            Require(bytes.Length==length+12 && bytes.Slice(4,4).SequenceEqual(type),"PNG chunk framing");
            uint crc=0xffffffff;
            foreach (byte value in bytes.Slice(4,length+4))
            {
                crc^=value;
                for (int k=0;k<8;k++) crc=(crc&1)!=0 ? (crc>>1)^0xedb88320u : crc>>1;
            }
            Require(BinaryPrimitives.ReadUInt32BigEndian(bytes[^4..])==~crc,"PNG checksum");
        }

        int cases=0;
        long samples=0;
        var random=new Random(4711);
        void Check(int width,int height,int mode)
        {
            var pixels=new uint[width*height+17];
            random.NextBytes(MemoryMarshal.AsBytes(pixels.AsSpan()));
            if (mode==1) pixels.AsSpan().Fill(0x003366aa);
            if (mode==2)
                for (int i=0;i<pixels.Length;i++)
                    pixels[i]=i%2==0 ? 0xfffa01fd : 0x0001fd01;
            var bytes=ViewportPng.Encode(pixels,width,height,default);
            Require(bytes.AsSpan().SequenceEqual(ViewportPng.Encode(pixels,width,height,default,false)),
                "Scalar and vector encoders produced different PNGs");
            ValidateChunk(bytes.AsSpan(8,25),"IHDR"u8);
            ValidateChunk(bytes.AsSpan(33,bytes.Length-45),"IDAT"u8);
            ValidateChunk(bytes.AsSpan(bytes.Length-12),"IEND"u8);
            using var stream=new MemoryStream(bytes);
            var image=Rgb(stream,out int w,out int h);
            Require(w==width && h==height,"Unexpected PNG dimensions");
            for (int i=0;i<w*h;i++)
                if (image[i]!=(pixels[i]&0xffffff)) throw new InvalidOperationException("Bad PNG pixel "+i);
            ++cases;
            samples+=w*h;
        }
        for (int mode=0;mode<3;mode++)
        {
            Check(1,1,mode);
            Check(1,720,mode);
            Check(1280,1,mode);
            Check(1279,719,mode);
            Check(1280,720,mode);
        }
        for (int i=0;i<32;i++) Check(random.Next(1,305),random.Next(1,129),0);
        Reject(()=>ViewportPng.Encode([],1,1,default),"complete");
        Reject(()=>ViewportPng.Encode([0],1,0,default),"complete");
        Reject(()=>ViewportPng.Encode([],1281,720,default),"complete");
        Reject(()=>ViewportPng.Encode([],1280,721,default),"complete");
        try
        {
            ViewportPng.Encode([0],1,1,new CancellationToken(true));
            throw new InvalidOperationException("Cancelled image was encoded");
        }
        catch (OperationCanceledException) { }
        Console.WriteLine($"Decoded {cases} captures, checked {cases*3} chunk checksums and {samples} pixels");
    }
}
