using System.Buffers;
using System.Buffers.Binary;
using System.IO;
using System.IO.Compression;
using System.Runtime.Intrinsics;

namespace Cosmic.Studio;

// Send only the opaque RGB viewport to MCP. Filtering and channel
// packing share one pass. ZLibStream owns the complete compressed stream.
// https://www.w3.org/TR/png-3/
internal static class ViewportPng
{
    private static readonly uint[] crc=MakeTable();
    private static readonly ZLibCompressionOptions Format=new()
        { CompressionLevel=5,CompressionStrategy=ZLibCompressionStrategy.HuffmanOnly };

    private static uint[] MakeTable()
    {
        uint[] table=new uint[256];
        for (uint i=0;i<256;i++)
        {
            uint x=i;
            for (int bit=0;bit<8;bit++) x=(x>>1)^((x&1)==0 ? 0u : 0xedb88320u);
            table[i]=x;
        }
        return table;
    }

    internal static void Chunk(Span<byte> output,ReadOnlySpan<byte> type,int count)
    {
        BinaryPrimitives.WriteInt32BigEndian(output,count);
        type.CopyTo(output[4..]);
        uint check=uint.MaxValue;
        foreach (byte value in output.Slice(4,count+4)) check=(check>>8)^crc[(byte)(check^value)];
        BinaryPrimitives.WriteUInt32BigEndian(output[(8+count)..],~check);
    }

    private static int Paeth(int left,int above,int corner)
    {
        int a=Math.Abs(above-corner),b=Math.Abs(left-corner),c=Math.Abs(above+left-2*corner);
        return a<=b && a<=c ? left : b<=c ? above : corner;
    }

    // Sample one channel every eight pixels. This decides compression
    // cost only. Each byte below uses the exact PNG predictor for its row.
    private static int Select(ReadOnlySpan<uint> line,ReadOnlySpan<uint> prior)
    {
        if (prior.IsEmpty || line.Length<2) return 1;
        Span<int> score=stackalloc int[5];
        score.Clear();
        for (int i=1;i<line.Length;i+=8)
        {
            int value=(byte)(line[i]>>8);
            int left=(byte)(line[i-1]>>8),above=(byte)(prior[i]>>8),corner=(byte)(prior[i-1]>>8);
            score[0]+=value;
            score[1]+=Math.Abs(value-left);
            score[2]+=Math.Abs(value-above);
            score[3]+=Math.Abs(value-((left+above)>>1));
            score[4]+=Math.Abs(value-Paeth(left,above,corner));
        }
        int best=0;
        for (int i=1;i<score.Length;++i)
            if (score[i]<score[best]) best=i;
        return best;
    }

    private static Vector128<short> Predict(Vector128<short> left,Vector128<short> above,
        Vector128<short> corner,int filter)
    {
        if (filter==3) return (left+above)>>1;
        var a=Vector128.Abs(above-corner);
        var b=Vector128.Abs(left-corner);
        var c=Vector128.Abs(above+left-corner-corner);
        return Vector128.ConditionalSelect(Vector128.LessThanOrEqual(a,Vector128.Min(b,c)),left,
            Vector128.ConditionalSelect(Vector128.LessThanOrEqual(b,c),above,corner));
    }

    private static void Filter(ReadOnlySpan<uint> line,ReadOnlySpan<uint> prior,Span<byte> row,bool vector)
    {
        static void Single(Span<byte> dest,int filter,uint pixel,uint left,uint above,uint corner)
        {
            for (int i=0,shift=16;i<3;i++,shift-=8)
            {
                int a=(byte)(left>>shift),b=(byte)(above>>shift);
                int prediction=filter switch
                {
                    0=>0, 1=>a, 2=>b, 3=>(a+b)>>1,
                    _=>Paeth(a,b,(byte)(corner>>shift))
                };
                dest[i]=unchecked((byte)((pixel>>shift)-prediction));
            }
        }
        int mode=Select(line,prior);
        row[0]=(byte)mode;
        Single(row[1..],mode,line[0],0,prior.IsEmpty ? 0u : prior[0],0);
        int x=1;
        if (vector && Vector128.IsHardwareAccelerated && BitConverter.IsLittleEndian)
        {
            // Four BGRX pixels produce twelve RGB bytes. The next store
            // or scalar tail overwrites the extra four bytes. The caller
            // reserves that padding and never passes it to the compressor.
            var rgb=Vector128.Create((byte)2,1,0,6,5,4,10,9,8,14,13,12,255,255,255,255);
            for (;x<=line.Length-4;x+=4)
            {
                var pixels=Vector128.Create<uint>(line[x..]).AsByte();
                var left=Vector128.Create<uint>(line[(x-1)..]).AsByte();
                var prediction=Vector128<byte>.Zero;
                if (mode==1) prediction=left;
                else if (mode>1)
                {
                    var above=Vector128.Create<uint>(prior[x..]).AsByte();
                    if (mode==2) prediction=above;
                    else
                    {
                        var corner=Vector128.Create<uint>(prior[(x-1)..]).AsByte();
                        var lo=Predict(Vector128.WidenLower(left).AsInt16(),Vector128.WidenLower(above).AsInt16(),
                            Vector128.WidenLower(corner).AsInt16(),mode);
                        var hi=Predict(Vector128.WidenUpper(left).AsInt16(),Vector128.WidenUpper(above).AsInt16(),
                            Vector128.WidenUpper(corner).AsInt16(),mode);
                        prediction=Vector128.Narrow(lo.AsUInt16(),hi.AsUInt16());
                    }
                }
                Vector128.Shuffle(pixels-prediction,rgb).CopyTo(row[(1+x*3)..]);
            }
        }
        for (;x<line.Length;++x)
            Single(row[(1+x*3)..],mode,line[x],line[x-1],
                prior.IsEmpty?0u:prior[x],prior.IsEmpty?0u:prior[x-1]);
    }

    internal static byte[] Encode(ReadOnlySpan<uint> pixels,int width,int height,CancellationToken cancel,bool vector=true)
    {
        if (width is <1 or >1280 || height is <1 or >720 || pixels.Length<width*height)
            throw new ArgumentException("Expected a complete Studio viewport");
        cancel.ThrowIfCancellationRequested();
        const int streamStart=8+25+8;
        int stride=3*width+1;
        Span<byte> row=stackalloc byte[stride+4];
        // Room for even incompressible pixels, stored block headers,
        // the zlib wrapper and all three PNG chunks. No uninitialized
        // bytes or padding from the rented arrays enter the response.
        byte[] buffer=ArrayPool<byte>.Shared.Rent(height*stride+65536);
        try
        {
            var bytes=buffer.AsSpan();
            ReadOnlySpan<byte> magic=[137,80,78,71,13,10,26,10];
            magic.CopyTo(bytes);
            BinaryPrimitives.WriteInt32BigEndian(bytes[16..],width);
            BinaryPrimitives.WriteInt32BigEndian(bytes[20..],height);
            bytes[24]=8;
            bytes[25]=2;
            bytes.Slice(26,3).Clear();
            Chunk(bytes[8..],"IHDR"u8,13);
            using var stream=new MemoryStream(buffer,streamStart,bytes.Length-streamStart-16,true);
            stream.SetLength(0);
            using (var zlib=new ZLibStream(stream,Format,leaveOpen:true))
            {
                for (int y=0;y<height;y++)
                {
                    if ((y&31)==0) cancel.ThrowIfCancellationRequested();
                    Filter(pixels.Slice(y*width,width),y==0 ? [] : pixels.Slice((y-1)*width,width),row,vector);
                    zlib.Write(row[..stride]);
                }
            }
            int size=checked((int)stream.Length);
            Chunk(bytes[33..],"IDAT"u8,size);
            Chunk(bytes[(45+size)..],"IEND"u8,0);
            return bytes[..(57+size)].ToArray();
        }
        finally { ArrayPool<byte>.Shared.Return(buffer); }
    }
}
