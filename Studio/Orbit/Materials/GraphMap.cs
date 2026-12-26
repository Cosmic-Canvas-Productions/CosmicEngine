using System.Numerics;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using SkiaSharp;

namespace Cosmic.Studio;
internal sealed class GraphMap : IDisposable
{
    internal string Digest {get;}
    internal int Width {get;}
    internal int Height {get;}
    private readonly GraphImage file;
    internal int EncodedBytes=>file.Length;
    internal T ReadBytes<T>(Func<ReadOnlySpan<byte>,T> action)=>file.Read(action);
    public void Dispose()=>file.Dispose();
    internal bool OriginalPixels {get;}
    private readonly byte[] pixels=[];
    private readonly ushort[] wide=[];
    private readonly float[] samples=[];
    internal bool HighPrecision {get;}
    internal bool RedGreen {get;}
    internal bool Floating {get;}
    internal bool Deferred=>pixels.Length==0 && wide.Length==0 && samples.Length==0;
    internal string Suffix {get;}
    internal string? TextureExtension=>Suffix switch
    {
        ".ktx2"=>"KHR_texture_basisu",".dds"=>"MSFT_texture_dds",".webp"=>"EXT_texture_webp",_=>null
    };
    private static readonly float[] Gamma=Enumerable.Range(0,256).Select(i=>
    {
        float c=i/255f;
        return c<=.04045f ? c/12.92f : MathF.Pow((c+.055f)/1.055f,2.4f);
    }).ToArray();
    internal static float Linear(byte channel)=>Gamma[channel];
    private static readonly float[] Gamma16=Enumerable.Range(0,65536).Select(i=>
    {
        float c=i/65535f;
        return c<=.04045f ? c/12.92f : MathF.Pow((c+.055f)/1.055f,2.4f);
    }).ToArray();
    internal static byte Unit(float n)=>(byte)(Math.Clamp(n,0,1)*255+.5f);
    internal static float Display(float c)=>c<=.0031308f ? c*12.92f : 1.055f*MathF.Pow(c,1/2.4f)-.055f;
    internal static byte Srgb(float c)=>Unit(Display(c));
    private long DecodedBytes=>pixels.LongLength+2*wide.LongLength+4*samples.LongLength;
    internal long Bytes=>DecodedBytes+EncodedBytes;
    internal long ResidentBytes=>DecodedBytes+file.ResidentBytes;
    internal const int MaximumSide=Cosmic.Tools.ModelImport.MaximumTextureSize;
    internal const int MaximumInputSide=16384;
    internal const long MaximumInputPixels=64L<<20;
    // Match Images.h. Include all linear RGBA32F levels and the DX10 header.
    internal const int MaximumEncodedMiB=(int)((16*(MaximumInputPixels*4/3+2*MaximumInputSide)+148+(1<<20)-1)>>20);
    internal const int MaximumEncodedBytes=MaximumEncodedMiB<<20;
    internal GraphMap(byte[] image,bool source=false):this(new GraphImage(image),image,source,long.MaxValue) {}
    internal unsafe GraphMap(GraphImage file,ReadOnlySpan<byte> image,bool source,long allowance)
    {
        if (image.Length is <8 or >MaximumEncodedBytes)
            throw new InvalidDataException($"A material image must fit in {MaximumEncodedMiB} MiB.");
        Digest=Convert.ToHexString(SHA256.HashData(image));
        this.file=file;
        if (image.StartsWith("RIFF"u8) || image.StartsWith("DDS "u8) ||
            (image[0]==171 && image[1..].StartsWith("KTX"u8)) ||
            (image[0]==255 && image[1]==216 && image[2]==255))
        {
            // Use the same decoder, source dimensions and authored mips
            // as the cooker. Original graph links keep the encoded bytes.
            (Width,Height,Suffix,HighPrecision,RedGreen,Floating)=Host.NativeExtent(image);
            return;
        }
        fixed (byte* encoded=image)
        {
            using var buffer=SKData.Create((nint)encoded,image.Length);
            using var decoder=SKCodec.Create(buffer) ?? throw new InvalidDataException("Unreadable material image.");
            if (decoder.EncodedFormat is not (SKEncodedImageFormat.Png or SKEncodedImageFormat.Jpeg))
                throw new InvalidDataException("Select a PNG, JPEG, WebP, Basis KTX2 or DDS image.");
            Suffix=decoder.EncodedFormat==SKEncodedImageFormat.Jpeg ? ".jpg" : ".png";
            HighPrecision=Suffix==".png" && image.Length>24 && image[24]==16;
            Width=decoder.Info.Width;
            Height=decoder.Info.Height;
            if (Width is <1 or >MaximumInputSide || Height is <1 or >MaximumInputSide ||
                (long)Width*Height>MaximumInputPixels)
                throw new InvalidDataException("Maximum material image size is 64 megapixels and 16,384 per axis.");
            if (source || HighPrecision) return;
            // Procedural graphs historically sample SKCodec's exact native
            // pixel grid. Defer that decode without changing its dimensions,
            // filter, transfer function or the moment the graph applies it.
            OriginalPixels=file.ResidentBytes==0 || image.Length+4L*Width*Height>allowance;
            if (!OriginalPixels) pixels=Decode(decoder);
        }
    }
    private static unsafe byte[] Decode(SKCodec decoder)
    {
        var info=new SKImageInfo(decoder.Info.Width,decoder.Info.Height,SKColorType.Rgba8888,SKAlphaType.Unpremul);
        var result=GC.AllocateUninitializedArray<byte>(info.Width*info.Height*4);
        fixed (byte* bytes=result)
            if (decoder.GetPixels(info,(nint)bytes)!=SKCodecResult.Success)
                throw new InvalidDataException("Damaged material image.");
        return result;
    }
    private static unsafe byte[] DecodeOriginal(ReadOnlySpan<byte> image)
    {
        fixed (byte* encoded=image)
        {
            using var buffer=SKData.Create((nint)encoded,image.Length);
            using var decoder=SKCodec.Create(buffer) ?? throw new InvalidDataException("Unreadable material image.");
            return Decode(decoder);
        }
    }
    private GraphMap(GraphMap original,int side,uint sampler,bool linear,bool coverage,bool precise,SourceAffine? affine,bool normal)
    {
        Digest=original.Digest;
        file=original.file;
        Suffix=original.Suffix;
        HighPrecision=original.HighPrecision || affine!=null || precise && !original.OriginalPixels;
        Floating=original.Floating;
        if (original.OriginalPixels && affine==null)
        {
            Width=original.Width;
            Height=original.Height;
            pixels=ReadBytes(DecodeOriginal);
            return;
        }
        Width=Height=side;
        if (Floating) samples=ReadBytes(bytes=>Host.MaterialInputFloat(bytes,side,sampler,linear,coverage,affine,normal));
        else if (HighPrecision) wide=ReadBytes(bytes=>Host.MaterialInput16(bytes,side,sampler,linear,coverage,affine,normal));
        else pixels=ReadBytes(bytes=>Host.MaterialInput(bytes,side,sampler,linear,coverage,normal));
    }
    private int WorkingSide(int side)=>Width==1 && Height==1 ? 1 : side;
    internal long WorkingBytes(int side,bool precise=false)=>OriginalPixels ? 4L*Width*Height :
        (long)WorkingSide(side)*WorkingSide(side)*(Floating ? 16 : HighPrecision || precise ? 8 : 4);
    internal GraphMap Working(int side,uint sampler,bool linear,bool coverage,bool precise=false,SourceAffine? affine=null,bool normal=false)=>
        new(this,WorkingSide(side),sampler,linear,coverage,precise,affine,normal);
    internal static GraphMap Read(string path,long available=long.MaxValue,bool source=false)
    {
        using var inputs=new GraphInputs(available);
        var image=inputs.Read(path,source,default);
        inputs.Take();
        return image;
    }
    internal static unsafe byte[] Encode(byte[] rgba,int side)
    {
        if (side is <1 or >MaximumSide || rgba.LongLength!=4L*side*side) throw new InvalidDataException("Mismatched texture size.");
        var info=new SKImageInfo(side,side,SKColorType.Rgba8888,SKAlphaType.Unpremul);
        fixed (byte* address=rgba)
        {
            using var pixels=new SKPixmap(info,(nint)address,side*4);
            using var file=pixels.Encode(SKPngEncoderOptions.Default);
            return file?.ToArray() ?? throw new IOException("Unable to encode material texture.");
        }
    }
    // The alpha plane contains linear visibility, independent of the RGB emission.
    internal byte[] OcclusionTexture(int side)
    {
        if (Width!=side || Height!=side) throw new InvalidDataException("The graph lighting map changed dimensions.");
        if (OriginalPixels) return Working(side,0,true,false).OcclusionTexture(side);
        var rgba=new byte[pixels.Length];
        for (int i=0;i<rgba.Length;i+=4)
        {
            rgba[i]=rgba[i+1]=rgba[i+2]=pixels[i+3];
            rgba[i+3]=255;
        }
        return Encode(rgba,side);
    }
    internal Vector4 Pixel(int x,int y,bool linear)
    {
        int i=(y*Width+x)*4;
        if (Floating) return new(samples.AsSpan(i,4));
        if (HighPrecision) return linear ?
            new(wide[i]/65535f,wide[i+1]/65535f,wide[i+2]/65535f,wide[i+3]/65535f) :
            new(Gamma16[wide[i]],Gamma16[wide[i+1]],Gamma16[wide[i+2]],wide[i+3]/65535f);
        return linear ? new(pixels[i]/255f,pixels[i+1]/255f,pixels[i+2]/255f,pixels[i+3]/255f) :
            new(Linear(pixels[i]),Linear(pixels[i+1]),Linear(pixels[i+2]),pixels[i+3]/255f);
    }
    internal Vector4 Sample(float u,float v,bool linear,uint sampler,bool minifying)
    {
        // Match native sampling near texel boundaries. Wrap negative
        // coordinates after choosing the two integer neighbors.
        static float Coordinate(float p,uint bits)
        {
            uint edge=bits&3;
            if (!float.IsFinite(p)) return edge==1 && p>0 ? 1 : 0;
            if (edge==1) return Math.Clamp(p,0,1);
            if (edge!=2) return p-MathF.Truncate(p);
            float period=MathF.Abs(p)-2*MathF.Floor(MathF.Abs(p)*.5f);
            return Math.Min(period,2-period);
        }
        static int Index(int i,int length,uint bits)
        {
            if ((bits&3)!=0) return Math.Clamp(i,0,length-1);
            int wrapped=i%length;
            return wrapped<0 ? wrapped+length : wrapped;
        }
        float s=Coordinate(u,sampler),t=Coordinate(v,sampler>>2);
        if (minifying ? ((sampler>>5)&7) is 1 or 3 or 5 : (sampler&16)!=0)
            return Pixel(Index((int)Math.Floor((double)s*Width),Width,sampler),
                         Index((int)Math.Floor((double)t*Height),Height,sampler>>2),linear);
        float fx=s*Width-.5f,fy=t*Height-.5f;
        int x=(int)MathF.Floor(fx),y=(int)MathF.Floor(fy);
        float a=fx-x,b=fy-y;
        int left=Index(x,Width,sampler),right=Index(x+1,Width,sampler);
        int top=Index(y,Height,sampler>>2),bottom=Index(y+1,Height,sampler>>2);
        return Vector4.Lerp(Vector4.Lerp(Pixel(left,top,linear),Pixel(right,top,linear),a),
            Vector4.Lerp(Pixel(left,bottom,linear),Pixel(right,bottom,linear),a),b);
    }
}

internal sealed record BakedSurface(int Side,byte[] Base,byte[] Layers,byte[] Normals,byte[] Packed,float Cutoff)
{
    internal SurfaceProfile Profile {get;init;}=SurfaceProfile.Default;
    internal SurfaceChannels Channels {get;init;}
    internal bool FrontOnly {get;init;}
    internal byte[]? Lighting {get;init;}
    internal SourceMaterial? Source {get;init;}
    internal OpacityPreview? Opacity {get;init;}
    // Independent specular RGB stays in sRGB. Layers carries the publishing
    // texture, whose alpha is glossiness, while the renderer keeps roughness.
    internal byte[]? Reflectance {get;init;}
    internal BakedSurface(int side,float cutoff):this(side,new byte[4*side*side],new byte[4*side*side],
        new byte[4*side*side],new byte[4*side*side],cutoff) {}

    private static (byte X,byte Y) PackNormal(byte r,byte g,byte b,float normalScale=1)
    {
        float x=(2*r-255)*normalScale,y=(2*g-255)*normalScale,z=Math.Max(0,2*b-255);
        float scale=.5f/MathF.Sqrt(Math.Max(1e-20f,x*x+y*y+z*z));
        return (GraphMap.Unit(.5f+x*scale),GraphMap.Unit(.5f-y*scale));
    }

    // At grazing angles a quantized XY can lie just outside the unit disk.
    // Reconstructing Z alone then normalizing again would change that XY.
    // Prefer the usual unit vector, with an exact planar encoding at the rim.
    private static readonly (byte R,byte G,byte B)[] NormalInputs=BuildNormalInputs();
    private static (byte R,byte G,byte B)[] BuildNormalInputs()
    {
        var result=new (byte R,byte G,byte B)[256*256];
        static int Distance(int x,int y)=>Math.Abs((2*x-255)*(2*x-255)+(2*y-255)*(2*y-255)-255*255);
        for (int r=0;r<256;r++)
        for (int g=0;g<256;g++)
        {
            var (x,y)=PackNormal((byte)r,(byte)g,127);
            ref var candidate=ref result[x*256+y];
            if (candidate.B==0 || Distance(r,g)<Distance(candidate.R,candidate.G))
                candidate=((byte)r,(byte)g,127);
        }
        for (int x=0;x<256;x++)
        for (int y=0;y<256;y++)
        {
            float a=x*(2f/255)-1,b=y*(2f/255)-1;
            byte z=GraphMap.Unit(.5f+.5f*MathF.Sqrt(Math.Max(0,1-a*a-b*b)));
            if (PackNormal((byte)x,(byte)(255-y),z)==(x,y)) result[x*256+y]=((byte)x,(byte)(255-y),z);
        }
        return result;
    }
    // Independent scalar constants supersede packed channels after the
    // normal material factors. Leave graph inputs and baked images intact.
    internal static void PreviewOverrides(Span<byte> packed,float? roughness,float? metallic)
    {
        if (roughness is {} r)
        {
            byte value=GraphMap.Unit(r);
            for (int i=2;i<packed.Length;i+=4) packed[i]=value;
        }
        if (metallic is {} m)
        {
            byte value=GraphMap.Unit(m);
            for (int i=3;i<packed.Length;i+=4) packed[i]=value;
        }
    }
    internal void Write(int p,Vector4 rgb,Vector4 surface,Vector4 normal)
    {
        int i=p*4;
        // The glTF factors are applied after filtering. Published images
        // and generated compute planes retain the unscaled inputs.
        if (Source is {} source)
        {
            if (source.Expressions?.BaseColorRGBOnly==true) rgb.W=1;
            source.Adjustments?.Preview(ref rgb,ref surface,ref normal);
            rgb*=source.Color.Vector;
            surface*=source.Finish.Vector;
        }
        Base[i]=GraphMap.Srgb(rgb.X);Base[i+1]=GraphMap.Srgb(rgb.Y);Base[i+2]=GraphMap.Srgb(rgb.Z);
        Base[i+3]=Cutoff>0 || Channels.Blend!=0 ? GraphMap.Unit(rgb.W) : byte.MaxValue;
        if (Reflectance is {} specular)
        {
            specular[i]=Layers[i]=GraphMap.Srgb(surface.X);
            specular[i+1]=Layers[i+1]=GraphMap.Srgb(surface.Y);
            specular[i+2]=Layers[i+2]=GraphMap.Srgb(surface.Z);
            specular[i+3]=255;
            // A raw graph output is encoded as gloss first. At display
            // time the cooker instead rounds roughness after applying the
            // live gloss factor. Half-byte ties differ between those paths.
            if (Source==null)
            {
                Layers[i+3]=GraphMap.Unit(surface.W);
                Packed[i+2]=(byte)(255-Layers[i+3]);
            }
            else
            {
                Packed[i+2]=GraphMap.Unit(1-surface.W);
                Layers[i+3]=(byte)(255-Packed[i+2]);
            }
            Packed[i+3]=0;
        }
        else
        {
            Layers[i]=Layers[i+3]=255;
            Packed[i+2]=Layers[i+1]=GraphMap.Unit(surface.X);
            Packed[i+3]=Layers[i+2]=GraphMap.Unit(surface.Y);
        }
        Normals[i]=GraphMap.Unit(normal.X);
        Normals[i+1]=GraphMap.Unit(normal.Y);
        Normals[i+2]=GraphMap.Unit(normal.Z);
        Normals[i+3]=255;
        (Packed[i],Packed[i+1])=PackNormal(Normals[i],Normals[i+1],Normals[i+2],Source?.NormalScale ?? 1);
    }
    internal static BakedSurface Read(Session s,ulong id)
    {
        int side=(int)s.Project.Library.TextureSize;
        if (side is <4 or >GraphMap.MaximumSide) throw new InvalidDataException("Invalid library texture size.");
        var value=Host.ReadMaterial(s,id,side);
        for (int i=0;i<value.Base.Length;i+=4)
        {
            if (value.Reflectance is {} specular)
            {
                if (value.Packed[i+3]!=0 || specular[i+3]!=255)
                    throw new InvalidDataException("Cannot fork independent specular and metallic inputs into the same material.");
                value.Layers[i]=specular[i];
                value.Layers[i+1]=specular[i+1];
                value.Layers[i+2]=specular[i+2];
                value.Layers[i+3]=(byte)(255-value.Packed[i+2]);
            }
            else
            {
                value.Layers[i]=value.Layers[i+3]=255;
                value.Layers[i+1]=value.Packed[i+2];
                value.Layers[i+2]=value.Packed[i+3];
            }
            value.Normals[i+3]=255;
            var normal=NormalInputs[value.Packed[i]*256+value.Packed[i+1]];
            if (normal.B==0) throw new InvalidDataException("This normal cannot be forked without changing its direction.");
            (value.Normals[i],value.Normals[i+1],value.Normals[i+2])=normal;
        }
        return value;
    }
}

internal static unsafe partial class Host
{
    [StructLayout(LayoutKind.Sequential)]
    private struct MaterialPreview
    {
        internal SurfaceChannels Channels;
        internal uint FrontOnly;
    }
    // Keep CosmicMaterialPreview as the leading structure.
    [StructLayout(LayoutKind.Sequential)]
    private struct OpacityParameters
    {
        internal MaterialPreview Base;
        internal uint StepCount,ImageCount,Side,MappingCount,Channel,Invert,Complement,Components;
        internal float Scale,Bias,Gain;
        internal PreviewStep* Steps;
        internal SourceTransform* Mappings;
        internal ushort* Rgba;
        internal uint Independent;
        internal float BaseAlpha;
        internal float* Linear;
    }
    [LibraryImport(Library)]
    private static partial int cosmic_studio_surface_v2(nint source,ulong mesh,uint side,float yaw,float pitch,byte* target,
        uint count,byte* color,byte* layers,uint bytes,uint textureSide,float cutoff,SurfaceProfile* profile,uint profileBytes);
    [LibraryImport(Library)]
    private static partial int cosmic_studio_surface_specular(nint source,ulong mesh,uint side,float yaw,float pitch,byte* target,
        uint count,byte* color,byte* layers,uint bytes,uint textureSide,float cutoff,SurfaceProfile* profile,uint profileBytes,
        byte* reflectance,SurfaceChannels* channels,uint channelBytes);
    [LibraryImport(Library)]
    private static partial int cosmic_studio_read_surface_v2(nint source,ulong id,byte* color,byte* layers,uint bytes,
        float* cutoff,SurfaceProfile* profile,uint profileBytes);
    [LibraryImport(Library)]
    private static partial int cosmic_studio_material_check(byte* code,uint words,uint side,Vector4* inputs,uint inputCount,
        Vector4* results,uint resultCount,uint validation);
    private static nint Hold(Session s)=>Hold(s.Project);
    private static nint Hold(Project project)=>project.WithSceneHandle(owner=>
    {
        Native.Check(cosmic_studio_assets(owner,out var view));
        return view;
    });
    [LibraryImport(Library)]
    private static partial int cosmic_studio_material_channels(nint view,ulong id,
        SurfaceChannels* channels,uint size,byte* lighting,uint bytes);
    [LibraryImport(Library)]
    private static partial int cosmic_studio_material_reflectance(nint view,ulong id,
        uint* present,byte* reflectance,uint bytes);

    internal static BakedSurface ReadMaterial(Session session,ulong id,int side)
    {
        nint view=Hold(session);
        try
        {
            SurfaceChannels channels;
            Native.Check(cosmic_studio_material_channels(view,id,&channels,(uint)sizeof(SurfaceChannels),null,0));
            MaterialSource metadata;
            Native.Check(cosmic_studio_material_source(view,id,&metadata,(uint)sizeof(MaterialSource)));
            var value=new BakedSurface(side,0);
            float cutoff;
            SurfaceProfile profile;
            fixed (byte* a=value.Base,b=value.Packed)
                Native.Check(cosmic_studio_read_surface_v2(view,id,a,b,(uint)value.Base.Length,
                    &cutoff,&profile,(uint)sizeof(SurfaceProfile)));
            byte[]? lighting=null;
            if (channels.Lighting!=0)
            {
                lighting=new byte[value.Base.Length];
                fixed (byte* pixels=lighting)
                    Native.Check(cosmic_studio_material_channels(view,id,&channels,(uint)sizeof(SurfaceChannels),
                        pixels,(uint)lighting.Length));
            }
            uint present;
            Native.Check(cosmic_studio_material_reflectance(view,id,&present,null,0));
            byte[]? reflectance=null;
            if (present!=0)
            {
                reflectance=new byte[value.Base.Length];
                fixed (byte* pixels=reflectance)
                    Native.Check(cosmic_studio_material_reflectance(view,id,&present,pixels,(uint)reflectance.Length));
            }
            BakedSurface.PreviewOverrides(value.Packed,(metadata.Flags&2)!=0 ? metadata.Scale[0] : null,
                (metadata.Flags&4)!=0 ? metadata.Scale[1] : null);
            return value with {Profile=profile,Cutoff=cutoff,Channels=channels,Lighting=lighting,
                Reflectance=reflectance,FrontOnly=(metadata.Flags&8)!=0 ||
                    profile.Model==SurfaceModel.Solid && metadata.Surface.Z>0};
        }
        finally {cosmic_view_release(view);}
    }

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
        if (size is <32 or >512 || surface.Packed.Length!=surface.Base.Length ||
            surface.Reflectance is {} rgb && rgb.Length!=surface.Base.Length)
            throw new ArgumentOutOfRangeException(nameof(size));
        var bgra=new byte[size*size*4];
        nint view=Hold(s);
        try
        {
            var profile=surface.Profile;
            var alpha=surface.Opacity;
            var preview=new OpacityParameters{Base=new MaterialPreview{Channels=surface.Channels,
                FrontOnly=mesh!=0 && surface.FrontOnly ? 1u : 0u}};
            uint sizeOfChannels=(uint)(preview.Base.FrontOnly!=0 ? sizeof(MaterialPreview) : sizeof(SurfaceChannels));
            fixed (PreviewStep* steps=alpha?.Steps)
            fixed (SourceTransform* transforms=alpha?.Mappings)
            fixed (ushort* pixels=alpha?.Pixels)
            fixed (float* linear=alpha?.Linear)
            fixed (byte* outPixels=bgra,a=surface.Base,b=surface.Packed,specular=surface.Reflectance)
            {
                if (alpha!=null)
                {
                    preview.StepCount=(uint)alpha.Steps.Length;
                    preview.ImageCount=alpha.Count;
                    preview.Side=(uint)alpha.Side;
                    preview.MappingCount=(uint)alpha.Mappings.Length;
                    preview.Channel=alpha.Mask.Channel;
                    preview.Invert=alpha.Mask.Invert ? 1u : 0u;
                    preview.Complement=(alpha.Mask.Sampler&SurfaceChannels.Complement)!=0 ? 1u : 0u;
                    preview.Components=(uint)(alpha.Pixels.Length+alpha.Linear.Length);
                    preview.Scale=alpha.Mask.Scale;
                    preview.Bias=alpha.Bias;
                    preview.Gain=alpha.Gain;
                    preview.Steps=steps;
                    preview.Mappings=transforms;
                    preview.Rgba=pixels;
                    preview.Linear=linear;
                    if (surface.Source is {Expressions.BaseColorRGBOnly:true} source)
                    {
                        preview.Independent=1;
                        preview.BaseAlpha=source.Color.W*(source.Adjustments?.Halo??1f);
                    }
                    sizeOfChannels=(uint)sizeof(OpacityParameters);
                }
                Native.Check(mesh!=0 || specular!=null || preview.Base.Channels!=default || alpha!=null ?
                    cosmic_studio_surface_specular(view,mesh,(uint)size,yaw,pitch,outPixels,(uint)(size*size),
                        a,b,(uint)surface.Base.Length,(uint)surface.Side,surface.Cutoff,&profile,(uint)sizeof(SurfaceProfile),
                        specular,&preview.Base.Channels,sizeOfChannels) :
                    cosmic_studio_surface_v2(view,mesh,(uint)size,yaw,pitch,outPixels,(uint)(size*size),
                        a,b,(uint)surface.Base.Length,(uint)surface.Side,surface.Cutoff,&profile,(uint)sizeof(SurfaceProfile)));
            }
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
