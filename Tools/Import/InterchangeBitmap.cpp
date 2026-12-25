#include "InterchangeBitmap.hpp"
#include <Scene/Json.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <limits>
#include <new>
#include <vector>

#define STBI_ONLY_TGA
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_MAX_DIMENSIONS 16384
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

namespace cosmic::authoring {
namespace {
using Bytes=std::span<const uint8_t>;
using scene::json::require;

uint32_t word(Bytes bytes,size_t at) {
    return bytes[at]|(uint32_t(bytes[at+1])<<8);
}
uint32_t dword(Bytes bytes,size_t at) {
    return word(bytes,at)|(word(bytes,at+2)<<16);
}
void dimensions(uint32_t w,uint32_t h) {
    require(w && h && w<=STBI_MAX_DIMENSIONS && h<=STBI_MAX_DIMENSIONS && uint64_t(w)*h<=64ull*1024*1024,
            "Invalid or oversized interchange image");
}

void decode(InterchangeBitmap& image,Bytes src,uint32_t width,uint32_t height) {
    int w{},h{},channels{};
    image.data={stbi_load_from_memory(src.data(),int(src.size()),&w,&h,&channels,4),stbi_image_free};
    require(image.data && w==int(width) && h==int(height),"Cannot decode interchange image");
    image.width=width;
    image.height=height;
}

// RLE is bottom-up and may leave holes via a delta or early end of
// line. Those pixels use palette entry zero. The output is a tightly
// packed index plane, still in DIB row order.
std::vector<uint8_t> uncompressIndices(Bytes bytes,uint32_t width,uint32_t height,uint32_t depth) {
    std::vector<uint8_t> indices(size_t(width)*height);
    uint32_t x=0,y=0;
    for (;;) {
        require(bytes.size()>=2,"Missing bitmap RLE end marker");
        const auto count=bytes[0],value=bytes[1];
        bytes=bytes.subspan(2);
        if (!count && value==1) return indices;
        require(y<height,"Bitmap RLE row outside image");
        if (!count && !value) {
            x=0;
            ++y;
        } else if (!count && value==2) {
            require(bytes.size()>=2 && x+bytes[0]<=width && y+bytes[1]<height,"Invalid bitmap RLE offset");
            x+=bytes[0];
            y+=bytes[1];
            bytes=bytes.subspan(2);
        } else {
            const uint32_t n=count ? count : value;
            require(n<=width-x,"Bitmap RLE run crosses a row");
            const uint32_t literalBytes=count ? 0u : ((n*depth+15)/16)*2;
            require(literalBytes<=bytes.size(),"Truncated bitmap RLE literal");
            auto* start=indices.data()+size_t(y)*width+x;
            for (uint32_t j=0;j<n;++j) {
                const auto packed=count ? value : bytes[j*depth/8];
                start[j]=depth==8 ? packed : uint8_t((packed>>((1-j%2)*4))&15);
            }
            x+=n;
            bytes=bytes.subspan(literalBytes);
        }
    }
}

struct BitmapChannel {
    uint32_t shift{},maximum{};
    uint32_t unpack(uint32_t pixel,uint32_t scale) const {
        if (!maximum) return scale; // Undeclared alpha is opaque.
        const auto value=(pixel>>shift)&maximum;
        return maximum==scale ? value : (value*scale+maximum/2)/maximum;
    }
};

// Interpret the DIB rows here. The 8-bit decoder assumes the palette
// fills the whole header-to-data gap, accepts undeclared indices, omits
// RLE and cannot represent a 10:10:10:2 or other wide mask layout.
void bitmap(InterchangeBitmap& image,Bytes src) {
    const auto offset=dword(src,10), header=dword(src,14);
    require((header==12 || header==40 || header==52 || header==56 || header==108 || header==124) &&
            offset>=14+header && offset<=src.size(),"Invalid bitmap header or pixel offset");
    const bool core=header==12;
    const auto width=core ? word(src,18) : dword(src,18);
    const auto rows=core ? int32_t(word(src,20)) : std::bit_cast<int32_t>(dword(src,22));
    const auto height=uint32_t(rows<0 ? -int64_t(rows) : rows);
    dimensions(width,height);
    require(word(src,core ? 22 : 26)==1,"Invalid bitmap plane count");
    const auto depth=word(src,core ? 24 : 28);
    const auto encoding=core ? 0u : dword(src,30);
    const bool rle=encoding==1 || encoding==2;
    const bool fields=encoding==3 || encoding==6;
    require((encoding==0 && (depth==1 || depth==4 || depth==8 || depth==16 || depth==24 || depth==32)) ||
            (fields && (depth==16 || depth==32)) ||
            (rle && rows>0 && depth==(encoding==1 ? 8u : 4u)),"Unsupported bitmap encoding");
    const auto declared=dword(src,2);
    if (declared) {
        require(declared>=offset && declared<=src.size(),"Invalid bitmap file length");
        src=src.first(declared);
    }
    const auto stride=((uint64_t(width)*depth+31)/32)*4;
    auto payload=src.subspan(offset);
    const auto bytes=core ? 0u : dword(src,34);
    if (bytes) {
        require(bytes<=payload.size(),"Invalid bitmap image length");
        payload=payload.first(bytes);
    }
    if (!rle) require(stride*height<=payload.size(),"Truncated bitmap pixels");

    const auto paletteStride=core ? 3u : 4u;
    uint32_t colors=0;
    std::vector<uint8_t> indices;
    if (depth<=8) {
        const auto entries=(offset-14-header)/paletteStride;
        const auto used=core ? 0u : dword(src,46);
        colors=used ? used : std::min(entries,1u<<depth);
        require(colors && colors<=(1u<<depth) && colors<=entries,"Invalid bitmap palette");
        if (rle) indices=uncompressIndices(payload,width,height,depth);
    }

    bool wide=false;
    std::array<BitmapChannel,4> channels{};
    if (fields || depth==16) {
        const auto n=fields && (header>=56 || encoding==6) ? 4u : 3u;
        if (fields) require(offset>=54+n*4,"Truncated bitmap masks");
        uint32_t occupied=0;
        for (size_t i=0;i<n;++i) {
            const auto bits=fields ? dword(src,54+i*4) : (31u<<((2-i)*5));
            if (i==3 && !bits && encoding!=6) continue;
            const auto count=std::popcount(bits);
            const auto shift=uint32_t(std::countr_zero(bits));
            require(bits && !(bits&occupied) && unsigned(std::bit_width(bits))<=depth && count<=16 &&
                    std::has_single_bit((bits>>shift)+1u),"Invalid or unsupported bitmap channel mask");
            channels[i]={shift,bits>>shift};
            occupied|=bits;
            wide|=count>8;
        }
    }

    image.width=width;
    image.height=height;
    if (wide) image.wide.resize(size_t(width)*height*4);
    else {
        image.data.reset(static_cast<uint8_t*>(std::malloc(size_t(width)*height*4)));
        if (!image.data) throw std::bad_alloc();
    }

    for (uint32_t y=0;y<height;++y) {
        const auto line=rows<0 ? y : height-1-y;
        const auto row=rle ? Bytes(indices).subspan(line*width,width) : payload.subspan(line*stride,stride);
        for (uint32_t x=0;x<width;++x) {
            const auto dst=(size_t(y)*width+x)*4;
            if (fields || depth==16) {
                const auto packed=depth==16 ? word(row,2*x) : dword(row,4*x);
                for (uint32_t lane=0;lane<4;++lane) {
                    if (wide) image.wide[dst+lane]=uint16_t(channels[lane].unpack(packed,65535));
                    else image.data.get()[dst+lane]=uint8_t(channels[lane].unpack(packed,255));
                }
            } else {
                const uint8_t* color{};
                if (colors) {
                    const auto bit=x*depth;
                    const auto index=rle ? row[x] : (row[bit/8]>>(8-depth-bit%8))&((1u<<depth)-1);
                    require(index<colors,"Missing bitmap palette entry");
                    color=src.data()+14+header+index*paletteStride;
                } else color=row.data()+x*(depth/8);
                // BI_RGB and palette entries reserve their fourth byte.
                auto* pixel=image.data.get()+dst;
                pixel[0]=color[2];
                pixel[1]=color[1];
                pixel[2]=color[0];
                pixel[3]=255;
            }
        }
    }
}

// Validate packet lengths before invoking the memory decoder. Account for
// the optional TGA 2 extension and developer areas separately from pixels.
void targa(InterchangeBitmap& image,Bytes src) {
    const uint32_t type=src[2],layout=type&7u,depth=src[16],flags=src[17];
    const bool indexed=layout==1, rle=(type&8u)!=0, gray=layout==3;
    const auto stride=(depth+7)/8;
    const uint32_t bits=indexed ? src[7] : depth;
    require(type<12 && layout>=1 && layout<=3 && src[1]<=1 && (!indexed || src[1]) && !(flags&192) &&
            (!indexed || depth==8 || depth==16) &&
            (gray ? bits==8 || bits==16 : bits==15 || bits==16 || bits==24 || bits==32 || (indexed && bits==8)),
            "Expected a PNG, JPEG, BMP or TGA texture");
    const auto w=word(src,12),h=word(src,14);
    dimensions(w,h);
    const auto count=w*h;
    auto end=src.size();
    unsigned attributes=flags&15u;
    const unsigned available=bits==32 || (gray && bits==16) ? 8u : bits==16 ? 1u : 0u;
    require(attributes==0 || attributes==available,"Invalid TGA alpha channel depth");
    bool premultiplied=false;
    if (end>=44 && std::memcmp(src.data()+end-18,"TRUEVISION-XFILE.",18)==0) {
        const auto footer=end-26;
        end=footer;
        const auto extension=dword(src,footer),developer=dword(src,footer+4);
        // Tables and developer payloads can be stored before the extension
        // directory. Never consume them as a substitute for truncated pixels.
        auto area=[&](size_t offset,size_t size) {
            require(offset>=18 && offset<=footer && size<=footer-offset,"Invalid TGA auxiliary data range");
            end=std::min(end,offset);
        };
        if (extension) {
            area(extension,495);
            const auto length=word(src,extension);
            require(length>=495 && length<=footer-extension,"Truncated TGA extension");
            const auto alpha=src[extension+494];
            require(alpha<=4 && (alpha<3 || available),"Unsupported TGA attribute type");
            attributes=alpha<2 ? 0u : available;
            premultiplied=alpha==4;
            if (const auto table=dword(src,extension+482)) area(table,2048);
            if (const auto stamp=dword(src,extension+486)) {
                area(stamp,2);
                area(stamp,2+src[stamp]*src[stamp+1]*stride);
            }
            if (const auto scan=dword(src,extension+490)) area(scan,h*4);
        }
        if (developer) {
            area(developer,2);
            const auto entries=word(src,developer);
            area(developer,2+entries*10);
            for (size_t i=0;i<entries;++i) {
                const auto at=developer+2+i*10;
                if (const auto size=dword(src,at+6)) area(dword(src,at+2),size);
            }
        }
    }
    const auto start=18u+src[0];
    const auto first=indexed ? word(src,3) : 0u;
    const auto colors=src[1] ? word(src,5) : 0u;
    if (src[1]) require(colors && src[7],"Invalid TGA palette");
    if (indexed) require(first+colors<=(1u<<depth),"Invalid TGA palette range");
    size_t off=start+colors*((src[7]+7)/8);
    require(off<=end,"Truncated TGA palette or identifier");
    // TGA palettes can begin at a nonzero index. Rebase the indices in a
    // private copy since stb_image expects a zero-based table. Direct color
    // images can also carry a supplementary map unrelated to their pixels.
    std::vector<uint8_t> rebased;
    if (first) {
        rebased.assign(src.begin(),src.begin()+end);
        rebased[3]=rebased[4]=0;
    } else if (colors && !indexed) {
        rebased.reserve(start+end-off);
        rebased.insert(rebased.end(),src.begin(),src.begin()+start);
        rebased[1]=0;
        std::fill(rebased.begin()+3,rebased.begin()+8,0);
        rebased.insert(rebased.end(),src.begin()+off,src.begin()+end);
    }
    // Preserve the one-bit mask in a declared 5:5:5:1 image. The library
    // decodes the color lanes of these textures as RGB.
    std::vector<uint8_t> mask;
    if (attributes==1) mask.resize(count);
    if (!rle && !indexed && mask.empty()) {
        require(uint64_t(count)*stride<=end-off,"Truncated TGA pixels");
    } else for (uint32_t i=0;i<count;) {
        require(off<end,"Truncated TGA packet");
        const auto packet=rle ? src[off++] : 0u;
        const auto run=rle ? (packet&127u)+1 : count;
        const bool repeat=packet>=128;
        const auto read=repeat ? 1u : run;
        require(run<=count-i && uint64_t(read)*stride<=end-off,"Invalid TGA packet length");
        if (indexed || !mask.empty()) for (uint32_t j=0;j<read;++j) {
            const size_t at=off+j*stride;
            auto color=at;
            if (indexed) {
                auto index=stride==1 ? uint32_t(src[at]) : word(src,at);
                require(index>=first && index<first+colors,"Missing TGA palette entry");
                index-=first;
                if (first) {
                    rebased[at]=uint8_t(index);
                    if (stride==2) rebased[at+1]=uint8_t(index>>8);
                }
                color=start+index*((bits+7)/8);
            }
            if (!mask.empty()) std::fill_n(mask.begin()+i+j,repeat ? run : 1,
                                             (src[color+1]&128) ? uint8_t(255) : uint8_t(0));
        }
        off+=read*stride;
        i+=run;
    }
    decode(image,rebased.empty() ? src.first(end) : Bytes(rebased),w,h);
    if (attributes==8 && !premultiplied) return;
    for (uint32_t i=0;i<count;++i) {
        auto* pixel=image.data.get()+4*i;
        if (!attributes) pixel[3]=255;
        else if (!mask.empty()) {
            const auto x=flags&16 ? w-1-i%w : i%w;
            const auto y=flags&32 ? i/w : h-1-i/w;
            pixel[3]=mask[y*w+x];
        }
        if (premultiplied && pixel[3]) for (unsigned j=0;j<3;++j) {
            require(pixel[j]<=pixel[3],"Invalid premultiplied TGA sample");
            pixel[j]=uint8_t((uint32_t(pixel[j])*255+pixel[3]/2)/pixel[3]);
        }
    }
}
} // namespace

InterchangeBitmap readBitmap(std::span<const uint8_t> source) {
    require(source.size()>=18 && source.size()<=std::numeric_limits<int>::max(),
            "Invalid interchange image length");
    InterchangeBitmap image;
    if (source[0]=='B' && source[1]=='M') bitmap(image,source);
    else targa(image,source);
    auto transparent=[](const auto& pixels,unsigned opaque) {
        for (size_t i=3;i<pixels.size();i+=4) if (pixels[i]!=opaque) return true;
        return false;
    };
    image.transparent=image.wide.empty() ? transparent(image.rgba(),255) : transparent(image.wide,65535);
    return image;
}

} // namespace cosmic::authoring
