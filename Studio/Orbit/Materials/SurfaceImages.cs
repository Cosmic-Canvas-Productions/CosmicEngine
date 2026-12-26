using System.Buffers.Binary;
using System.IO.Compression;
using System.Numerics;

namespace Cosmic.Studio;

[Flags]
internal enum SurfaceOutputs { Color=1,Finish=2,Normal=4,All=7 }

// Only edited outputs need pixels. A full-size source PNG, and outputs
// that do not depend on it, do not have to occupy a second working image.
internal sealed class SurfaceImages
{
    internal SurfaceOutputs Requested {get;}
    private readonly int side;
    private readonly SurfaceOutputs wide;
    private readonly SurfaceOutputs floating;
    private const int DdsHeader=148;
    private readonly byte[][] data=new byte[3][];
    internal SurfaceImages(int side,SurfaceOutputs requested,SurfaceOutputs wide,SurfaceOutputs floating=0)
    {
        if (side is <4 or >GraphMap.MaximumSide) throw new ArgumentOutOfRangeException(nameof(side));
        this.side=side;
        this.wide=wide;
        this.floating=floating;
        Requested=requested;
        for (int i=0;i<3;i++)
        {
            var plane=(SurfaceOutputs)(1<<i);
            if ((requested&plane)==0) continue;
            data[i]=IsFloating(i) ? LinearDds(side) : GC.AllocateUninitializedArray<byte>(side*side*((wide&plane)!=0 ? 8 : 4));
        }
    }

    internal bool IsFloating(int index)=>((int)floating&(1<<index))!=0;

    // A computed output can contain negative values and energy above 1.
    // Keep the FP32 graph result in a standard linear DX10 DDS. Unedited
    // sockets retain the original compressed source and painted mip chain.
    private static byte[] LinearDds(int side)
    {
        var file=GC.AllocateUninitializedArray<byte>(checked(DdsHeader+16*side*side));
        file.AsSpan(0,DdsHeader).Clear();
        void Set(int offset,uint value)=>BinaryPrimitives.WriteUInt32LittleEndian(file.AsSpan(offset),value);
        "DDS "u8.CopyTo(file);
        Set(4,124); Set(8,0x100f); Set(12,(uint)side); Set(16,(uint)side); Set(20,(uint)side*16);
        Set(76,32); Set(80,4);
        "DX10"u8.CopyTo(file.AsSpan(84));
        Set(108,0x1000); Set(128,2); Set(132,3); Set(140,1); Set(144,1);
        return file;
    }

    private void Store(int index,int pixel,Vector4 rgba,bool srgb)
    {
        var plane=(SurfaceOutputs)(1<<index);
        if ((Requested&plane)==0) return;
        var target=data[index];
        if (IsFloating(index))
        {
            for (int c=0;c<4;c++)
            {
                if (!float.IsFinite(rgba[c])) throw new InvalidDataException("A material graph output exceeds FP32.");
                BinaryPrimitives.WriteSingleLittleEndian(target.AsSpan(DdsHeader+16*pixel+4*c),rgba[c]);
            }
            return;
        }
        if (srgb) rgba=new(GraphMap.Display(rgba.X),GraphMap.Display(rgba.Y),GraphMap.Display(rgba.Z),rgba.W);
        if ((wide&plane)!=0)
        {
            for (int c=0;c<4;c++)
            {
                ushort component=(ushort)(Math.Clamp(rgba[c],0,1)*65535f+.5f);
                BinaryPrimitives.WriteUInt16BigEndian(target.AsSpan(pixel*8+2*c),component);
            }
        }
        else
        {
            for (int c=0;c<4;c++) target[pixel*4+c]=GraphMap.Unit(rgba[c]);
        }
    }

    internal void Write(int pixel,Vector4 color,Vector4 finish,Vector4 normal,bool paired)
    {
        Store(0,pixel,color,true);
        Store(1,pixel,paired ? finish : new(1,finish.X,finish.Y,1),paired);
        Store(2,pixel,new(normal.X,normal.Y,normal.Z,1),false);
    }

    internal byte[] Encode(int index,CancellationToken cancel)
    {
        if ((uint)index>=3 || data[index]==null) throw new InvalidOperationException("The graph output was not generated.");
        cancel.ThrowIfCancellationRequested();
        if (IsFloating(index)) return data[index];
        return ((int)wide&(1<<index))==0 ? GraphMap.Encode(data[index],side) : Encode16(data[index],side,side,cancel);
    }

    // Skia's 8-bit PNG encoder cannot preserve the low bytes of these
    // channels. The input is straight-alpha RGBA in PNG network order.
    internal static byte[] Encode16(byte[] rgba,int width,int height,CancellationToken cancel)
    {
        if (width is <1 or >GraphMap.MaximumSide || height is <1 or >GraphMap.MaximumSide ||
            rgba.Length!=width*height*8) throw new InvalidDataException("Mismatched 16-bit image dimensions.");
        return EncodeRows16(width,height,y=>rgba.AsMemory(y*width*8,width*8),cancel);
    }

    internal static byte[] EncodeRows16(int width,int height,Func<int,ReadOnlyMemory<byte>> pixels,CancellationToken cancel)
    {
        if (width is <1 or >GraphMap.MaximumInputSide || height is <1 or >GraphMap.MaximumInputSide ||
            (long)width*height>GraphMap.MaximumInputPixels) throw new InvalidDataException("Invalid 16-bit image dimensions.");
        const int streamStart=41;
        using var output=new MemoryStream();
        output.Position=streamStart;
        int stride=8*width;
        var row=new byte[stride+1];
        row[0]=1; // PNG Sub predictor, one 8-byte pixel to the left.
        using (var zlib=new ZLibStream(output,CompressionLevel.Fastest,true))
        {
            for (int y=0;y<height;y++)
            {
                cancel.ThrowIfCancellationRequested();
                var input=pixels(y).Span;
                if (input.Length!=stride) throw new InvalidDataException("Mismatched 16-bit scanline.");
                input[..8].CopyTo(row.AsSpan(1));
                for (int i=8;i<stride;i++) row[i+1]=unchecked((byte)(input[i]-input[i-8]));
                zlib.Write(row);
                if (output.Length>GraphMap.MaximumEncodedBytes-16)
                    throw new InvalidDataException("The generated 16-bit texture exceeds the graph image limit.");
            }
        }
        int count=checked((int)output.Length)-streamStart;
        output.SetLength(count+57);
        var bytes=output.GetBuffer().AsSpan(0,count+57);
        ReadOnlySpan<byte> signature=[137,80,78,71,13,10,26,10];
        signature.CopyTo(bytes);
        BinaryPrimitives.WriteInt32BigEndian(bytes[16..],width);
        BinaryPrimitives.WriteInt32BigEndian(bytes[20..],height);
        bytes[24]=16;
        bytes[25]=6;
        ViewportPng.Chunk(bytes[8..],"IHDR"u8,13);
        ViewportPng.Chunk(bytes[33..],"IDAT"u8,count);
        ViewportPng.Chunk(bytes[(45+count)..],"IEND"u8,0);
        return output.ToArray();
    }
}
