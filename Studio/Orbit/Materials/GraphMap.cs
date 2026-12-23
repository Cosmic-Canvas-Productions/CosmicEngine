using System.Numerics;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using SkiaSharp;

namespace Cosmic.Studio;
internal sealed class GraphMap
{
    internal string Digest {get;}
    internal int Width {get;}
    internal int Height {get;}
    internal byte[] FileBytes {get;}
    private readonly byte[] pixels;
    private static readonly float[] Gamma=Enumerable.Range(0,256).Select(i=>
    {
        float c=i/255f;
        return c<=.04045f ? c/12.92f : MathF.Pow((c+.055f)/1.055f,2.4f);
    }).ToArray();
    internal static float Linear(byte channel)=>Gamma[channel];
    internal static byte Unit(float n)=>(byte)(Math.Clamp(n,0,1)*255+.5f);
    internal static byte Srgb(float c)=>Unit(c<=.0031308f ? c*12.92f : 1.055f*MathF.Pow(c,1/2.4f)-.055f);
    internal long Bytes=>pixels.LongLength+FileBytes.LongLength;
    internal GraphMap(byte[] image)
    {
        if (image.Length is <8 or >33554432) throw new InvalidDataException("A material image must fit in 32 MiB.");
        Digest=Convert.ToHexString(SHA256.HashData(image));
        FileBytes=image;
        using var buffer=SKData.CreateCopy(image);
        using var decoder=SKCodec.Create(buffer) ?? throw new InvalidDataException("Unreadable material image.");
        if (decoder.EncodedFormat is not (SKEncodedImageFormat.Png or SKEncodedImageFormat.Jpeg))
            throw new InvalidDataException("Select a PNG or JPEG.");
        Width=decoder.Info.Width;
        Height=decoder.Info.Height;
        if (Width is <1 or >8192 || Height is <1 or >8192 || (long)Width*Height>16777216)
            throw new InvalidDataException("Maximum material image size is 16 megapixels and 8,192 per axis.");
        pixels=new byte[Width*Height*4];
        var info=new SKImageInfo(Width,Height,SKColorType.Rgba8888,SKAlphaType.Unpremul);
        unsafe
        {
            fixed (byte* bytes=pixels)
                if (decoder.GetPixels(info,(nint)bytes)!=SKCodecResult.Success)
                    throw new InvalidDataException("Damaged material image.");
        }
    }
    internal static GraphMap Read(string path)
    {
        using var input=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.Read);
        if (input.Length is <8 or >33554432) throw new InvalidDataException("Use an image of at most 32 MiB.");
        var file=new byte[(int)input.Length];
        input.ReadExactly(file);
        return new(file);
    }
    internal static unsafe byte[] Encode(byte[] rgba,int side)
    {
        if (side is <1 or >4096 || rgba.LongLength!=4L*side*side) throw new InvalidDataException("Mismatched texture size.");
        var info=new SKImageInfo(side,side,SKColorType.Rgba8888,SKAlphaType.Unpremul);
        fixed (byte* address=rgba)
        {
            using var pixels=new SKPixmap(info,(nint)address,side*4);
            using var file=pixels.Encode(SKPngEncoderOptions.Default);
            return file?.ToArray() ?? throw new IOException("Unable to encode material texture.");
        }
    }
    private Vector4 Pixel(int x,int y,bool linear)
    {
        int i=(y*Width+x)*4;
        return linear ? new Vector4(pixels[i],pixels[i+1],pixels[i+2],pixels[i+3])*(1/255f) :
            new(Linear(pixels[i]),Linear(pixels[i+1]),Linear(pixels[i+2]),pixels[i+3]/255f);
    }
    internal Vector4 Sample(float u,float v,bool linear)
    {
        float fx=(u-MathF.Floor(u))*Width-.5f,fy=(v-MathF.Floor(v))*Height-.5f;
        int x=(int)MathF.Floor(fx),y=(int)MathF.Floor(fy);
        float a=fx-x,b=fy-y;
        int left=(x+Width)%Width,right=(left+1)%Width,top=(y+Height)%Height,bottom=(top+1)%Height;
        return Vector4.Lerp(Vector4.Lerp(Pixel(left,top,linear),Pixel(right,top,linear),a),
            Vector4.Lerp(Pixel(left,bottom,linear),Pixel(right,bottom,linear),a),b);
    }
}

internal sealed record BakedSurface(int Side,byte[] Base,byte[] Layers,byte[] Normals,byte[] Packed,float Cutoff)
{
    internal SurfaceProfile Profile {get;init;}=SurfaceProfile.Default;
    internal BakedSurface(int side,float cutoff):this(side,new byte[4*side*side],new byte[4*side*side],
        new byte[4*side*side],new byte[4*side*side],cutoff) {}
    internal void Write(int p,Vector4 rgb,Vector4 surface,Vector4 normal)
    {
        int i=p*4;
        Base[i]=GraphMap.Srgb(rgb.X);Base[i+1]=GraphMap.Srgb(rgb.Y);Base[i+2]=GraphMap.Srgb(rgb.Z);
        Base[i+3]=Cutoff>0 ? GraphMap.Unit(rgb.W) : byte.MaxValue;
        Layers[i]=Layers[i+3]=255;
        Packed[i+2]=Layers[i+1]=GraphMap.Unit(surface.X);
        Packed[i+3]=Layers[i+2]=GraphMap.Unit(surface.Y);
        Normals[i]=GraphMap.Unit(normal.X);
        Normals[i+1]=GraphMap.Unit(normal.Y);
        Normals[i+2]=GraphMap.Unit(normal.Z);
        Normals[i+3]=255;
        float x=2*Normals[i]-255,y=2*Normals[i+1]-255,z=Math.Max(0,2*Normals[i+2]-255);
        float scale=.5f/MathF.Sqrt(Math.Max(1e-20f,x*x+y*y+z*z));
        Packed[i]=GraphMap.Unit(.5f+x*scale);
        Packed[i+1]=GraphMap.Unit(.5f-y*scale);
    }
    internal static BakedSurface Read(Session s,ulong id)
    {
        int side=(int)s.Project.Library.TextureSize;
        if (side>2048) throw new InvalidDataException("Forking a library texture is supported up to 2,048 px.");
        var value=new BakedSurface(side,0);
        var (cutoff,profile)=Host.MaterialPixels(s,id,value.Base,value.Packed);
        for (int i=0;i<value.Base.Length;i+=4)
        {
            value.Layers[i]=value.Layers[i+3]=value.Normals[i+3]=255;
            value.Layers[i+1]=value.Packed[i+2];
            value.Layers[i+2]=value.Packed[i+3];
            value.Normals[i]=value.Packed[i];
            value.Normals[i+1]=(byte)(255-value.Packed[i+1]);
            float x=value.Packed[i]*(2f/255)-1,y=value.Packed[i+1]*(2f/255)-1;
            value.Normals[i+2]=GraphMap.Unit(.5f+.5f*MathF.Sqrt(Math.Max(0,1-x*x-y*y)));
        }
        return value with {Cutoff=cutoff,Profile=profile};
    }
}

internal static unsafe partial class Host
{
    [LibraryImport(Library)]
    private static partial int cosmic_studio_surface_v2(nint source,ulong mesh,uint side,float yaw,float pitch,byte* target,
        uint count,byte* color,byte* layers,uint bytes,uint textureSide,float cutoff,SurfaceProfile* profile,uint profileBytes);
    [LibraryImport(Library)]
    private static partial int cosmic_studio_read_surface_v2(nint source,ulong id,byte* color,byte* layers,uint bytes,
        float* cutoff,SurfaceProfile* profile,uint profileBytes);
    [LibraryImport(Library)]
    private static partial int cosmic_studio_material_check(byte* code,uint words,uint side,Vector4* inputs,uint inputCount,
        Vector4* results,uint resultCount,uint validation);
    private static nint Hold(Session s)=>s.Project.WithSceneHandle(owner=>
    {
        Native.Check(cosmic_studio_assets(owner,out var view));
        return view;
    });
    internal static (float Cutoff,SurfaceProfile Profile) MaterialPixels(Session s,ulong id,byte[]? color=null,byte[]? packed=null)
    {
        if (packed?.Length!=color?.Length) throw new ArgumentException("Surface dimensions differ.");
        nint view=Hold(s);
        try
        {
            float cutoff;
            SurfaceProfile profile;
            fixed (byte* a=color,b=packed)
                Native.Check(cosmic_studio_read_surface_v2(view,id,a,b,(uint)(color?.Length ?? 0),
                    &cutoff,&profile,(uint)sizeof(SurfaceProfile)));
            return (cutoff,profile);
        }
        finally {cosmic_view_release(view);}
    }
    internal static byte[] DrawGraph(Session s,ulong mesh,BakedSurface surface,int size,float yaw,float pitch)
    {
        if (size is <32 or >512 || surface.Packed.Length!=surface.Base.Length)
            throw new ArgumentOutOfRangeException(nameof(size));
        var bgra=new byte[size*size*4];
        nint view=Hold(s);
        try
        {
            var profile=surface.Profile;
            fixed (byte* outPixels=bgra,a=surface.Base,b=surface.Packed)
                Native.Check(cosmic_studio_surface_v2(view,mesh,(uint)size,yaw,pitch,outPixels,(uint)(size*size),
                    a,b,(uint)surface.Base.Length,(uint)surface.Side,surface.Cutoff,&profile,(uint)sizeof(SurfaceProfile)));
            return bgra;
        }
        finally {cosmic_view_release(view);}
    }
    internal static Vector4[] GraphDispatch(byte[] module,int side,Vector4[] maps,bool validation)
    {
        if (side is <8 or >256) throw new ArgumentOutOfRangeException(nameof(side));
        var values=new Vector4[3*side*side];
        fixed (byte* code=module)
        fixed (Vector4* input=maps,result=values)
            Native.Check(cosmic_studio_material_check(code,(uint)module.Length/4,(uint)side,input,(uint)maps.Length*4,result,
                (uint)values.Length*4,validation ? 1u : 0));
        return values;
    }
}
