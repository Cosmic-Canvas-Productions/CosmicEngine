#include "CompressedImages.h"
#include "ImageMemory.h"

#include <basisu_transcoder.h>
#include <src/dsp/dsp.h>
#include <src/dsp/lossless.h>
#include <src/webp/decode.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {
// Record each allocation's origin. The Basis lookup tables are initialized
// once outside any decode, while per-image scratch uses the caller's pool.
struct alignas(16) Block {
    std::pmr::memory_resource* pool;
    size_t size;
};
struct Request {
    static thread_local Request* current;
    Request* previous=current;
    std::pmr::memory_resource& pool;
    bool exhausted{};
    explicit Request(std::pmr::memory_resource& p) : pool(p) { current=this; }
    ~Request() { current=previous; }
    Request(const Request&)=delete;
};
thread_local Request* Request::current{};

void* failed() noexcept {
    if (Request::current) Request::current->exhausted=true;
    return nullptr;
}

void check(bool success,const char* message) {
    if (Request::current && Request::current->exhausted) throw std::bad_alloc();
    if (!success) throw std::invalid_argument(message);
}
} // namespace

extern "C" void* cosmic_image_allocate(size_t size) {
    if (size>std::numeric_limits<size_t>::max()-sizeof(Block)) return failed();
    auto* pool=Request::current ? &Request::current->pool : std::pmr::new_delete_resource();
    try {
        auto* p=pool->allocate(sizeof(Block)+size,alignof(Block));
        return new (p) Block{pool,size}+1;
    } catch (...) { return failed(); }
}
extern "C" void* cosmic_image_zeros(size_t count,size_t size) {
    if (size && count>std::numeric_limits<size_t>::max()/size) return failed();
    void* data=cosmic_image_allocate(count*size);
    if (data) std::memset(data,0,count*size);
    return data;
}
extern "C" void cosmic_image_free(void* data) {
    if (!data) return;
    auto* block=static_cast<Block*>(data)-1;
    block->pool->deallocate(block,sizeof(Block)+block->size,alignof(Block));
}
extern "C" void* cosmic_image_resize(void* data,size_t size) {
    void* next=cosmic_image_allocate(size);
    if (next && data) {
        const auto* block=static_cast<Block*>(data)-1;
        std::memcpy(next,data,std::min(block->size,size));
        cosmic_image_free(data);
    }
    return next;
}

namespace cosmic::content::detail {
using ImageBytes=std::span<const uint8_t>;

const float* halfLevels() noexcept {
    // Keep every binary16 pattern distinct, including negative zero and
    // subnormals, when a working image needs floating-point samples.
    static const auto values=[] {
        std::array<float,65536> table;
        for (size_t i=0;i<table.size();++i) table[i]=basist::half_to_float(uint16_t(i));
        return table;
    }();
    return values.data();
}

TextureFormat textureFormat(ImageBytes data) noexcept {
    constexpr std::array<uint8_t,8> png{137,80,78,71,13,10,26,10};
    constexpr std::array<uint8_t,12> ktx2{171,75,84,88,32,50,48,187,13,10,26,10};
    if (data.size()>=3 && data[0]==255 && data[1]==216 && data[2]==255) return TextureFormat::Jpeg;
    if (std::ranges::starts_with(data,png)) return TextureFormat::Png;
    if (std::ranges::starts_with(data,ktx2)) return TextureFormat::Ktx2;
    if (data.size()>=4 && !std::memcmp(data.data(),"DDS ",4)) return TextureFormat::Dds;
    if (data.size()>=12 && !std::memcmp(data.data(),"RIFF",4) && !std::memcmp(data.data()+8,"WEBP",4))
        return TextureFormat::WebP;
    return TextureFormat::Unknown;
}

namespace {
void initialize(TextureFormat format) {
    static std::once_flag webp,basis;
    if (format==TextureFormat::WebP) {
        // Windows normally initializes these private function-pointer
        // tables lazily. Publish the entire decoder before workers race.
        std::call_once(webp,[] {
            VP8DspInit();
            VP8FiltersInit();
            VP8LDspInit();
            WebPInitAlphaProcessing();
            WebPRescalerDspInit();
            WebPInitYUV444Converters();
            WebPInitUpsamplers();
            WebPInitSamplers();
            WebPInitConvertARGBToYUV();
        });
    } else std::call_once(basis,basist::basisu_transcoder_init);
}

template<class T=uint32_t> T word(ImageBytes data,size_t offset) {
    static_assert(std::endian::native==std::endian::little);
    check(offset<=data.size() && sizeof(T)<=data.size()-offset,"Truncated compressed image header");
    T value;
    std::memcpy(&value,data.data()+offset,sizeof(value));
    return value;
}

void dimensions(uint32_t w,uint32_t h) {
    check(w && h && w<=maxTextureSide && h<=maxTextureSide && uint64_t(w)*h<=maxTexturePixels,
          "Invalid or oversized texture dimensions");
}

// A material input is one 2D image. Keep the original DDS in the library
// and read each supplied level, including the small full-block mip tails.
// Color transfer is normally set by the glTF material slot. An explicit
// sRGB format also matters when reversing premultiplied DX10 colors.
struct DdsImage {
    using Decoder=basist::dds_transcoder;
    enum class Alpha : uint32_t { Unknown, Straight, Premultiplied, Opaque, Custom };
    enum class Layout { Standard, R16, L16, RG16, RGBA16, RGB10A2, BGR10A2, BC4, BC5, BC5Signed, RGBA16F, RGBA32F };

    Decoder decoder;
    Alpha mode{};
    Layout layout{};
    uint32_t width{},height{},levels{};
    bool alpha{},srgb{};
    bool wide() const { return layout!=Layout::Standard || mode==Alpha::Premultiplied; }
    FloatTexture floating() const {
        if (layout==Layout::BC5Signed) return FloatTexture::Rg32;
        if (layout==Layout::RGBA32F) return FloatTexture::Rgba32;
        if (layout!=Layout::RGBA16F) return FloatTexture::None;
        // Removing premultiplication can exceed both the range and
        // precision of the original binary16 values.
        return mode==Alpha::Premultiplied ? FloatTexture::Rgba32 : FloatTexture::Rgba16;
    }
    bool redGreen() const {
        return layout==Layout::RG16 || layout==Layout::BC5 || layout==Layout::BC5Signed ||
               decoder.get_dds_format()==basist::dds_format::cR8G8;
    }
    ImageComponent single() const {
        using Format=basist::dds_format;
        if (layout==Layout::R16 || layout==Layout::BC4 || decoder.get_dds_format()==Format::cR8)
            return ImageComponent::Red;
        if (decoder.get_dds_format()==Format::cA8) return ImageComponent::Alpha;
        return ImageComponent::Unspecified;
    }
    struct Plane { const uint8_t* data{}; uint32_t pitch{},row{}; };
    std::array<Plane,std::bit_width(maxTextureSide)> planes{};
    ImageBytes header{};
    std::array<uint8_t,148+4> formatProbe{};

    static void setGeometry(uint8_t* data,uint32_t w,uint32_t h,uint32_t pitch) {
        const auto set=[&](size_t offset,uint32_t value) { std::memcpy(data+offset,&value,4); };
        set(12,h);
        set(16,w);
        set(20,pitch);
        set(28,1);
    }

    // DDS records only the base pitch. A naturally aligned first row does
    // not tell tight files apart from legacy DWORD-aligned ones. Resolve it
    // once using the size of the *entire* mip chain, including the 1x1 tail.
    void scanlines(ImageBytes body,uint32_t stride,uint32_t pitch) {
        const auto first=width*stride;
        check(!pitch || (pitch>=first && pitch<=body.size()),"Invalid DDS row pitch");
        const auto aligned=[](uint32_t row,uint32_t alignment) {
            return (row+alignment-1)&~(alignment-1);
        };
        const auto sizeFor=[&](uint32_t alignment) {
            uint64_t size{};
            for (uint32_t i=0;i<levels;++i)
                size+=uint64_t(aligned(std::max(1u,width>>i)*stride,alignment))*std::max(1u,height>>i);
            return size;
        };
        // A tight chain plus zero fill to a container word can be exactly
        // as long as a pitched chain. The header has no lower-level pitch.
        // Prefer the narrower compatible layout unless *every* new gap is
        // also zero fill. Check only the ambiguous bytes (at most three).
        const auto zeroGaps=[&](uint32_t narrower,uint32_t wider) {
            size_t offset{};
            for (uint32_t i=0;i<levels;++i) {
                const auto row=std::max(1u,width>>i)*stride;
                const auto from=aligned(row,narrower),to=aligned(row,wider);
                const auto rows=std::max(1u,height>>i);
                if (from!=to) {
                    for (uint32_t y=0;y<rows;++y) {
                        const auto gap=body.subspan(offset+size_t(y)*to+from,to-from);
                        if (std::ranges::any_of(gap,[](auto c){return c!=0;})) return false;
                    }
                }
                offset+=size_t(rows)*to;
            }
            return true;
        };
        // Some writers use other power-of-two alignments. Require both the
        // declared base pitch and the complete payload to agree.
        uint32_t alignment{};
        for (uint32_t a=1;a && a<=body.size();a*=2) {
            if (pitch && aligned(first,a)!=pitch) continue;
            const auto used=sizeFor(a);
            if (used>body.size()) break;
            if (body.size()-used>=4 || std::ranges::any_of(body.subspan(size_t(used)),[](auto c){return c!=0;}))
                continue;
            if (!alignment || body.size()%4!=0 || zeroGaps(alignment,a)) alignment=a;
            if (used==body.size()) break;
        }
        if (!alignment) {
            // A single level can have an arbitrary explicit pitch. Never
            // guess a smaller pitch after a damaged or incomplete mip tail.
            check(levels==1,"Truncated or inconsistent DDS mip rows");
            alignment=1;
        }
        for (uint32_t i=0;i<levels;++i) {
            const auto row=std::max(1u,width>>i)*stride;
            const auto bytes=!i && pitch ? pitch : aligned(row,alignment);
            const auto size=size_t(bytes)*std::max(1u,height>>i);
            check(body.size()>=size,"Truncated DDS mip");
            planes[i]={body.data(),bytes,row};
            body=body.subspan(size);
        }
    }

    uint32_t byteStride() const {
        using Format=basist::dds_format;
        switch (decoder.get_dds_format()) {
            case Format::cR8: case Format::cA8: case Format::cL8: return 1;
            case Format::cR8G8: case Format::cA8L8: case Format::cR5G6B5:
            case Format::cA1R5G5B5: case Format::cX1R5G5B5:
            case Format::cA4R4G4B4: case Format::cX4R4G4B4: return 2;
            case Format::cR8G8B8: case Format::cB8G8R8: return 3;
            default: return 4;
        }
    }

    // The pinned transcoder handles LDR BC and byte-channel formats.
    // Read wider, signed and floating layouts without an intermediate
    // RGBA8 conversion. Honor legacy FourCCs and masks explicitly.
    static Layout wideLayout(ImageBytes data,bool extended,uint32_t code) {
        if (extended) {
            switch (word(data,128)) { // DXGI_FORMAT
                case 2: return Layout::RGBA32F;
                case 10: return Layout::RGBA16F;
                case 11: return Layout::RGBA16;
                case 24: return Layout::RGB10A2;
                case 35: return Layout::RG16;
                case 56: return Layout::R16;
                case 84: return Layout::BC5Signed;
                default: return Layout::Standard;
            }
        }
        switch (code) { // D3DFORMAT in dwFourCC
            case 31: return Layout::RGB10A2;
            case 34: return Layout::RG16;
            case 35: return Layout::BGR10A2;
            case 36: return Layout::RGBA16;
            case 81: return Layout::L16;
            case 113: return Layout::RGBA16F; // D3DFMT_A16B16G16R16F
            case 116: return Layout::RGBA32F; // D3DFMT_A32B32G32R32F
            case 0x53354342: return Layout::BC5Signed; // BC5S
        }
        const auto flags=word(data,80),bits=word(data,88),r=word(data,92),g=word(data,96);
        const auto b=word(data,100),a=word(data,104);
        if (!code && (flags&0x20000) && bits==16 && r==65535 && !g && !b && !a) return Layout::L16;
        if (!code && (flags&0x40) && bits==32) {
            if (r==65535 && g==0xffff0000 && !b && !a) return Layout::RG16;
            if (g==0xffc00 && a==0xc0000000) {
                if (r==1023 && b==0x3ff00000) return Layout::RGB10A2;
                if (b==1023 && r==0x3ff00000) return Layout::BGR10A2;
            }
        }
        return Layout::Standard;
    }

    explicit DdsImage(ImageBytes data) {
        check(data.size()>=128 && word(data,4)==124 && word(data,76)==32,"Invalid DDS header");
        width=word(data,16);
        height=word(data,12);
        dimensions(width,height);
        levels=std::max(1u,word(data,28));
        check(levels<=std::bit_width(std::max(width,height)),"Invalid DDS mip count");
        check(word(data,24)<=1 && !(word(data,112)&0x20fe00),"DDS material maps require a single 2D image");
        const auto code=word(data,80)&4 ? word(data,84) : 0u;
        const bool extended=code==0x30315844; // DX10
        if (extended) {
            check(data.size()>=148 && word(data,132)==3 && !(word(data,136)&4) && word(data,140)<=1,
                  "DDS material maps require a single DX10 2D image");
            mode=Alpha(word(data,144)&7u);
            check(mode<=Alpha::Custom,"Invalid DDS alpha mode");
        } else if (code==0x32545844 || code==0x34545844) // DXT2 or DXT4
            mode=Alpha::Premultiplied;

        layout=wideLayout(data,extended,code);
        const auto pitch=(word(data,8)&8) ? word(data,20) : 0u; // DDSD_PITCH
        header=data.first(extended ? 148 : 128);
        auto body=data.subspan(header.size());
        if (layout==Layout::BC5Signed) {
            // DDSD_LINEARSIZE counts compressed bytes, not a row pitch.
            // Every level includes complete 4x4 blocks, even a 1x1 tail.
            for (uint32_t i=0;i<levels;++i) {
                const auto row=((std::max(1u,width>>i)+3)/4)*16;
                const auto size=size_t(row)*((std::max(1u,height>>i)+3)/4);
                check(body.size()>=size,"Truncated signed BC5 mip");
                planes[i]={body.data(),row,row};
                body=body.subspan(size);
            }
            return;
        }
        if (layout==Layout::Standard) {
            // A word-aligned base can also look DWORD-aligned, making Basis
            // reject a complete shorter mip chain. Parse just the format in
            // that case. The real pitches and every row are checked below.
            if (!decoder.init(data.data(),uint32_t(data.size())) && pitch && levels>1) {
                std::memcpy(formatProbe.data(),header.data(),header.size());
                setGeometry(formatProbe.data(),1,1,0);
                check(decoder.init(formatProbe.data(),uint32_t(formatProbe.size())) &&
                      decoder.get_source_kind()==Decoder::source_kind::cUncompressed,
                      "Invalid or unsupported pitched DDS material");
            }
            check(decoder.start_transcoding(),
                  "Invalid or unsupported DDS material. Expected UNORM, RGBA16F, RGBA32F, BC1-BC5 or BC7 with complete mip data");
            check(!decoder.get_layers() && decoder.get_faces()==1 &&
                  (decoder.get_data()==formatProbe.data() || decoder.get_levels()==levels),
                  "Invalid DDS material image layout");
            if (decoder.get_source_kind()==Decoder::source_kind::cUncompressed)
                scanlines(body,byteStride(),pitch);
            else if (decoder.get_dds_format()==basist::dds_format::cBC4) layout=Layout::BC4;
            else if (decoder.get_dds_format()==basist::dds_format::cBC5) layout=Layout::BC5;
            alpha=decoder.get_has_alpha() && mode!=Alpha::Opaque && mode!=Alpha::Custom;
            srgb=extended && decoder.is_srgb();
            return;
        }
        const bool rgba16=layout==Layout::RGBA16 || layout==Layout::RGBA16F;
        alpha=(rgba16 || layout==Layout::RGBA32F || layout==Layout::RGB10A2 || layout==Layout::BGR10A2) &&
              mode!=Alpha::Opaque && mode!=Alpha::Custom;
        const uint32_t stride=layout==Layout::RGBA32F ? 16 : rgba16 ? 8 :
                              layout==Layout::L16 || layout==Layout::R16 ? 2 : 4;
        scanlines(body,stride,pitch);
    }

    void floatingPixels(uint32_t level,uint8_t* out) const {
        const auto& plane=planes[level];
        const auto w=std::max(1u,width>>level),h=std::max(1u,height>>level);
        const auto* values=layout==Layout::RGBA16F && mode==Alpha::Premultiplied ? halfLevels() : nullptr;
        for (uint32_t y=0;y<h;++y) {
            const auto* row=plane.data+size_t(y)*plane.pitch;
            if (floating()==FloatTexture::Rgba16) {
                auto* dst=reinterpret_cast<uint16_t*>(out+size_t(y)*w*8);
                std::memcpy(dst,row,w*8);
                if (mode==Alpha::Opaque) for (uint32_t i=3;i<w*4;i+=4) dst[i]=0x3c00;
                for (uint32_t i=0;i<w*4;++i)
                    check((dst[i]&0x7c00)!=0x7c00,"Non-finite RGBA16F material component");
                continue;
            }
            auto* dst=reinterpret_cast<float*>(out+size_t(y)*w*16);
            if (!values) std::memcpy(dst,row,w*16);
            for (uint32_t x=0;x<w;++x,dst+=4) {
                if (values) {
                    uint16_t src[4];
                    std::memcpy(src,row+x*8,8);
                    for (int k=0;k<4;++k) dst[k]=values[src[k]];
                }
                if (mode==Alpha::Opaque) dst[3]=1;
                for (int k=0;k<4;++k) check(std::isfinite(dst[k]),"Non-finite floating DDS material component");
                if (mode==Alpha::Premultiplied) for (int k=0;k<3;++k) {
                    dst[k]=dst[3]!=0 ? dst[k]/dst[3] : 0;
                    check(std::isfinite(dst[k]),"Unassociated DDS material component exceeds FP32");
                }
            }
        }
    }

    void widePixels(uint32_t level,uint16_t* out) const {
        const auto w=std::max(1u,width>>level),h=std::max(1u,height>>level);
        const auto& plane=planes[level];
        for (uint32_t y=0;y<h;++y) {
            const ImageBytes row{plane.data+size_t(y)*plane.pitch,plane.pitch};
            if (layout==Layout::RGBA16) {
                std::memcpy(out,row.data(),w*8);
                out+=w*4;
                continue;
            }
            for (uint32_t x=0;x<w;++x,out+=4) {
                if (layout==Layout::RGB10A2 || layout==Layout::BGR10A2) {
                    const auto value=word(row,x*4);
                    const auto expand=[](uint32_t c) { return uint16_t(((c&1023)*65535+511)/1023); };
                    out[0]=expand(value);
                    out[1]=expand(value>>10);
                    out[2]=expand(value>>20);
                    out[3]=uint16_t((value>>30)*21845);
                    if (layout==Layout::BGR10A2) std::swap(out[0],out[2]);
                } else {
                    out[0]=word<uint16_t>(row,x*(layout==Layout::RG16 ? 4u : 2u));
                    out[1]=layout==Layout::RG16 ? word<uint16_t>(row,x*4+2) : layout==Layout::L16 ? out[0] : 0;
                    out[2]=layout==Layout::L16 ? out[0] : 0;
                    out[3]=65535;
                }
            }
        }
    }

    // BC4 and BC5 interpolate between byte endpoints. Rounding each
    // interpolant to a byte would erase small differences in masks,
    // heights and normal components. Round once to UNORM16 instead.
    template<class T> static std::array<T,16> bcChannel(const uint8_t* src) {
        std::array<T,8> palette{};
        if constexpr (std::is_same_v<T,float>) {
            // Both -128 and -127 map to -1. Select the interpolation
            // mode using the original signed endpoints, then round the
            // rational interpolants only once to FP32.
            const int first=std::bit_cast<int8_t>(src[0]),second=std::bit_cast<int8_t>(src[1]);
            const int a=std::max(-127,first),b=std::max(-127,second),steps=first>second ? 7 : 5;
            palette={float(a)/127,float(b)/127,0,0,0,0,-1,1};
            for (int j=1;j<steps;++j) palette[j+1]=float((steps-j)*a+j*b)/float(127*steps);
        } else {
            const uint32_t a=257u*src[0], b=257u*src[1], steps=a>b ? 7u : 5u;
            palette={uint16_t(a),uint16_t(b),0,0,0,0,0,65535};
            for (uint32_t j=1;j<steps;++j)
                palette[j+1]=uint16_t(((steps-j)*a+j*b+steps/2)/steps);
        }
        uint64_t bits{};
        std::memcpy(&bits,src+2,6);
        std::array<T,16> values;
        for (auto& sample:values) {
            sample=palette[bits&7];
            bits>>=3;
        }
        return values;
    }

    template<class T> void bc45(uint32_t level,T* out,bool compact=false) const {
        const auto w=std::max(1u,width>>level),h=std::max(1u,height>>level);
        const uint32_t stride=compact ? 2 : 4;
        const auto* src=planes[level].data;
        if (!src) {
            Decoder::slice_desc slice{};
            check(decoder.get_slice_desc(slice,level,0,0),"Missing BC4 or BC5 mip");
            src=decoder.get_data()+slice.m_ofs;
        }
        const bool pair=layout!=Layout::BC4;
        for (uint32_t y=0;y<h;y+=4)
            for (uint32_t x=0;x<w;x+=4,src+=pair ? 16 : 8) {
                const auto red=bcChannel<T>(src);
                const auto green=pair ? bcChannel<T>(src+8) : std::array<T,16>{};
                for (uint32_t j=0;j<std::min(4u,h-y);++j) {
                    auto* dest=out+stride*(w*(y+j)+x);
                    for (uint32_t i=0;i<std::min(4u,w-x);++i,dest+=stride) {
                        dest[0]=red[4*j+i];
                        dest[1]=green[4*j+i];
                        if (!compact) {
                            dest[2]=0;
                            dest[3]=std::is_same_v<T,float> ? 1 : 65535;
                        }
                    }
                }
            }
    }

    // Reserved BC7 mode (all eight mode bits clear) decodes to transparent
    // black on the GPU. Basis's generic DDS path ignores unpack_bc7 failure
    // and may otherwise reuse the previous block's samples.
    void bc7(uint32_t level,uint8_t* out) const {
        Decoder::slice_desc slice{};
        check(decoder.get_slice_desc(slice,level,0,0),"Missing BC7 mip");
        const auto* src=decoder.get_data()+slice.m_ofs;
        for (uint32_t y=0;y<slice.m_height;y+=4)
            for (uint32_t x=0;x<slice.m_width;x+=4,src+=16) {
                basist::color_rgba block[16];
                if (*src) check(basist::bc7u::unpack_bc7(src,block),"Invalid BC7 block");
                for (uint32_t j=0;j<std::min(4u,slice.m_height-y);++j) {
                    auto* dest=out+4*(slice.m_width*(y+j)+x);
                    const auto bytes=4*std::min(4u,slice.m_width-x);
                    if (*src) std::memcpy(dest,block+4*j,bytes);
                    else std::memset(dest,0,bytes);
                }
            }
    }

    uint16_t straight(uint32_t color,uint32_t opacity) const {
        if (!opacity) return 0;
        if (!srgb) return uint16_t((uint64_t(std::min(color,opacity))*65535+opacity/2)/opacity);
        const double encoded=double(color)/255;
        const double linear=encoded<=.04045 ? encoded/12.92 : std::pow((encoded+.055)/1.055,2.4);
        const double value=std::min(1.,linear*255/opacity);
        const double result=value<=.0031308 ? value*12.92 : 1.055*std::pow(value,1./2.4)-.055;
        return uint16_t(result*65535+.5);
    }

    // Unpack tangent-space RG normals before filtering, including any
    // separately painted mip levels. The source bytes stay untouched.
    template<class T> static void restoreZ(T* rgba,uint32_t count) {
        constexpr double max=std::numeric_limits<T>::max();
        for (uint32_t i=0;i<count;++i,rgba+=4) {
            const double x=2*rgba[0]/max-1,y=2*rgba[1]/max-1;
            const double z=std::sqrt(std::max(0.,1-x*x-y*y));
            rgba[2]=T((1+z)*.5*max+.5);
        }
    }

    void bytePixels(uint32_t level,uint8_t* out,uint32_t count,std::pmr::memory_resource& pool) {
        constexpr auto rgba=basist::transcoder_texture_format::cTFRGBA32;
        const auto& plane=planes[level];
        Decoder::slice_desc slice{};
        if (!plane.data || (header.data()==decoder.get_data() && decoder.get_slice_desc(slice,level,0,0) &&
                            plane.data==decoder.get_data()+slice.m_ofs && plane.pitch==slice.m_row_pitch)) {
            check(decoder.transcode_image_level(level,0,0,out,count,rgba),"Cannot decode DDS mip");
            return;
        }

        // Basis infers padding from level zero alone. Feed any differently
        // pitched levels back through the same format converter in tight
        // strips so scratch stays bounded even on very large textures.
        const auto w=std::max(1u,width>>level),h=std::max(1u,height>>level);
        const auto rows=std::min(h,std::max(1u,(1u<<20)/plane.row));
        std::pmr::vector<uint8_t> packed(header.size()+size_t(rows)*plane.row,&pool);
        std::memcpy(packed.data(),header.data(),header.size());
        for (uint32_t y=0;y<h;y+=rows) {
            const auto stripHeight=std::min(rows,h-y);
            setGeometry(packed.data(),w,stripHeight,plane.row);
            for (uint32_t j=0;j<stripHeight;++j)
                std::memcpy(packed.data()+header.size()+size_t(j)*plane.row,
                            plane.data+size_t(y+j)*plane.pitch,plane.row);
            Decoder strip;
            check(strip.init(packed.data(),uint32_t(header.size())+stripHeight*plane.row) && strip.start_transcoding() &&
                  strip.transcode_image_level(0,0,0,out+size_t(y)*w*4,stripHeight*w,rgba),
                  "Cannot decode pitched DDS mip");
        }
    }

    void read(uint32_t level,std::span<uint8_t> pixels,bool normal,bool compact,std::pmr::memory_resource& pool) {
        const auto count=uint32_t(pixels.size()/(wide() ? 8 : 4));
        auto* out=reinterpret_cast<uint16_t*>(pixels.data());
        check(!wide() || !(reinterpret_cast<uintptr_t>(out)%alignof(uint16_t)),"Unaligned DDS image destination");
        if (floating()==FloatTexture::Rgba32 || layout==Layout::BC5Signed)
            check(!(reinterpret_cast<uintptr_t>(out)%alignof(float)),"Unaligned floating DDS destination");
        if (layout==Layout::RGBA16F || layout==Layout::RGBA32F) return floatingPixels(level,pixels.data());
        if (layout==Layout::BC5Signed) {
            auto* values=reinterpret_cast<float*>(pixels.data());
            bc45(level,values,compact);
            // Only a normal socket expects the [0,1] form. Reconstruct
            // tangent Z in signed space before filtering any components.
            if (normal) for (size_t i=0;i<pixels.size()/sizeof(float);i+=4) {
                const double x=values[i],y=values[i+1];
                values[i]=float((1+x)*.5);
                values[i+1]=float((1+y)*.5);
                values[i+2]=float((1+std::sqrt(std::max(0.,1-x*x-y*y)))*.5);
            }
            return;
        }
        if (layout==Layout::BC4 || layout==Layout::BC5) bc45(level,out);
        else if (layout!=Layout::Standard) widePixels(level,out);
        else if (decoder.get_dds_format()==basist::dds_format::cBC7) bc7(level,pixels.data());
        else bytePixels(level,pixels.data(),count,pool);
        if (mode==Alpha::Opaque) {
            if (wide()) for (uint32_t i=3;i<count*4;i+=4) out[i]=65535;
            else for (uint32_t i=3;i<count*4;i+=4) pixels[i]=255;
        } else if (mode==Alpha::Premultiplied) {
            // Expand backwards in the same allocation. Keep all 16 bits of
            // the recovered ratio, including when the source has byte alpha.
            const bool narrow=layout==Layout::Standard;
            for (uint32_t end=count*4;end;end-=4) {
                const auto a=narrow ? uint32_t(pixels[end-1]) : uint32_t(out[end-1]);
                out[end-1]=uint16_t(narrow ? a*257 : a);
                for (uint32_t c=end-1;c>end-4;--c)
                    out[c-1]=straight(narrow ? pixels[c-1] : out[c-1],a);
            }
        }
        if (normal && redGreen()) {
            if (wide()) restoreZ(out,count);
            else restoreZ(pixels.data(),count);
        }
    }
};

// Validate the expansion of every mip against its own block count before
// allowing the transcoder to allocate a Zstandard destination.
void checkBasis(ImageBytes data) {
    check(data.size()>=104 && word(data,12)==0 && word(data,16)==1 &&
          !word(data,28) && !word(data,32) && word(data,36)==1,"Expected a 2D Basis KTX2 texture");
    const auto w=word(data,20),h=word(data,24),levels=word(data,40),scheme=word(data,44);
    dimensions(w,h);
    check(levels && levels<=std::bit_width(std::max(w,h)) && 80+24*levels<=data.size() && scheme<=2,
          "Invalid Basis KTX2 mip count or compression");
    const uint64_t dfd=word(data,48),bytes=word(data,52);
    check(dfd>=80+24*levels && dfd+bytes<=data.size() && (bytes==44 || (scheme==1 && bytes==60)) &&
          data[dfd+12]==(scheme==1 ? 163 : 166),"Expected ETC1S or UASTC in KTX2");
    // Both formats describe 4x4 texel blocks. A mismatched descriptor
    // would otherwise decode as 4x4 regardless of the advertised layout.
    check(word(data,dfd+4)==0 && word<uint16_t>(data,dfd+10)==bytes-4 &&
          word(data,dfd+16)==0x00000303,"Invalid Basis KTX2 block descriptor");
    const uint64_t metadataEnd=dfd+bytes+word(data,60);
    const auto directory=word<uint64_t>(data,64),length=word<uint64_t>(data,72);
    if (scheme==1)
        check(directory>=metadataEnd && directory<=data.size() && length>=20+20*levels &&
              length<=data.size()-directory,"Invalid KTX2 BasisLZ directory");
    else check(!directory && !length,"Unexpected KTX2 supercompression data");
    uint64_t end=data.size();
    for (uint32_t i=0;i<levels;++i) {
        const auto offset=word<uint64_t>(data,80+i*24);
        const auto size=word<uint64_t>(data,88+i*24);
        const auto uncompressed=word<uint64_t>(data,96+i*24);
        check(offset>=metadataEnd && offset>=directory+length && size && offset<=end && size<=end-offset,
              "Invalid KTX2 mip range");
        end=offset;
        const auto expected=uint64_t((std::max(1u,w>>i)+3)/4)*((std::max(1u,h>>i)+3)/4)*16;
        if (scheme==1) {
            const auto group=directory+20+i*20;
            const uint64_t rgbStart=word(data,group+4),rgbLength=word(data,group+8);
            const uint64_t otherStart=word(data,group+12),otherLength=word(data,group+16);
            check(!uncompressed && rgbLength && rgbStart+rgbLength<=size &&
                  (bytes==44 ? !otherLength : otherLength && otherStart+otherLength<=size),
                  "Invalid KTX2 ETC1S image slices");
        } else check(uncompressed==expected && (scheme || size==expected),"Invalid KTX2 UASTC mip size");
    }
}
} // namespace

struct CompressedImage::State {
    std::pmr::memory_resource& pool;
    ImageBytes data;
    uint32_t width{},height{},levels{1},next{};
    bool alpha{},greenInAlpha{},wide{},normal{},compact{};
    std::unique_ptr<basist::ktx2_transcoder> basis;
    std::unique_ptr<DdsImage> dds;

    State(ImageBytes bytes,std::pmr::memory_resource& scratch,TextureFormat format) : pool(scratch),data(bytes) {
        check(data.size()<=INT32_MAX,"Oversized compressed image");
        if (format==TextureFormat::WebP) {
            const auto size=uint64_t(word(data,4))+8;
            check(size>=20 && size<=data.size() && data.size()-size<4 &&
                  std::ranges::all_of(data.subspan(size),[](auto c){return c==0;}),"Invalid WebP container size");
            data=data.first(size);
            WebPBitstreamFeatures features{};
            check(WebPGetFeatures(data.data(),data.size(),&features)==VP8_STATUS_OK,"Invalid WebP image");
            check(!features.has_animation,"Animated WebP is not a static material map");
            width=uint32_t(features.width);
            height=uint32_t(features.height);
            dimensions(width,height);
            // VP8L alpha_is_used is only a hint (RFC 9649). Transparent
            // texels must still participate in FBX/OBJ opacity inference.
            alpha=features.has_alpha!=0 || features.format==2;
            return;
        }

        if (format==TextureFormat::Dds) {
            dds=std::make_unique<DdsImage>(data);
            width=dds->width;
            height=dds->height;
            levels=dds->levels;
            alpha=dds->alpha;
            wide=dds->wide();
            return;
        }

        checkBasis(data);
        basis=std::make_unique<basist::ktx2_transcoder>();
        check(basis->init(data.data(),uint32_t(data.size())) && (basis->is_etc1s() || basis->is_uastc()),
              "Cannot parse Basis KTX2 image");
        const auto metadata=[&](const char* key,std::string_view expected) {
            const auto* entry=basis->find_key(key);
            if (!entry) return true;
            // Basis appends a private sentinel even when the file already
            // has the NUL required for KTXorientation and KTXswizzle.
            if (entry->empty() || entry->back()!=0) return false;
            std::string_view value(reinterpret_cast<const char*>(entry->data()),entry->size()-1);
            if (value.ends_with('\0')) value.remove_suffix(1);
            return value==expected;
        };
        check(metadata("KTXorientation","rd") && metadata("KTXswizzle","rgba") &&
              !(basis->get_dfd_flags()&1),"Invalid KTX2 orientation, channel mapping or premultiplication");
        width=basis->get_width();
        height=basis->get_height();
        levels=basis->get_levels();
        const auto channel=basis->get_dfd_channel_id0();
        if (basis->is_etc1s()) {
            check(channel==basist::KTX2_DF_CHANNEL_ETC1S_RGB || channel==basist::KTX2_DF_CHANNEL_ETC1S_RRR,
                  "Unknown KTX2 ETC1S primary channel");
            if (basis->get_dfd_total_samples()==2) {
                const auto second=basis->get_dfd_channel_id1();
                greenInAlpha=second==basist::KTX2_DF_CHANNEL_ETC1S_GGG;
                check(greenInAlpha || second==basist::KTX2_DF_CHANNEL_ETC1S_AAA,
                      "Unknown KTX2 ETC1S secondary channel");
            }
        } else {
            greenInAlpha=channel==basist::KTX2_DF_CHANNEL_UASTC_RRRG;
            check(greenInAlpha || channel==basist::KTX2_DF_CHANNEL_UASTC_RGB ||
                  channel==basist::KTX2_DF_CHANNEL_UASTC_RGBA || channel==basist::KTX2_DF_CHANNEL_UASTC_RRR ||
                  channel==basist::KTX2_DF_CHANNEL_UASTC_RG,"Unknown KTX2 UASTC channel layout");
        }
        alpha=!greenInAlpha && basis->get_has_alpha()!=0;
    }

    size_t bytes() const noexcept {
        if (next>=levels) return 0;
        const auto format=dds ? dds->floating() : FloatTexture::None;
        const bool full=format==FloatTexture::Rgba32 || (format==FloatTexture::Rg32 && !compact);
        return size_t(std::max(1u,width>>next))*std::max(1u,height>>next)*(full ? 16 : wide ? 8 : 4);
    }

    void read(std::span<uint8_t> pixels) {
        check(bytes() && pixels.size()==bytes(),"Invalid compressed image destination");
        if (dds) dds->read(next,pixels,normal,compact,pool);
        else if (!basis) {
            check(WebPDecodeRGBAInto(data.data(),data.size(),pixels.data(),pixels.size(),int(4*width)),
                  "Cannot decode WebP image");
        } else {
            if (!next) check(basis->start_transcoding(),"Cannot read KTX2 supercompression data");
            check(basis->transcode_image_level(next,0,0,pixels.data(),uint32_t(pixels.size()/4),
                  basist::transcoder_texture_format::cTFRGBA32),"Cannot transcode Basis KTX2 mip");
            // ETC1S R+G stores the second scalar in a separate slice.
            // RGBA32 writes that slice to A. Restore G before sampling.
            if (!alpha) for (size_t i=0;i<pixels.size();i+=4) {
                if (greenInAlpha) pixels[i+1]=pixels[i+3];
                pixels[i+3]=255;
            }
        }
        ++next;
    }
};

CompressedImage::CompressedImage(ImageBytes bytes,std::pmr::memory_resource& scratch,bool normal,bool native) {
    const auto format=textureFormat(bytes);
    if (format==TextureFormat::Ktx2 || format==TextureFormat::WebP || format==TextureFormat::Dds) {
        initialize(format);
        Request guard(scratch);
        state=std::make_unique<State>(bytes,scratch,format);
        state->normal=normal;
        state->compact=native && !normal && state->dds && state->dds->floating()==FloatTexture::Rg32;
    }
}
CompressedImage::~CompressedImage()=default;
uint32_t CompressedImage::width() const noexcept { return state->width; }
uint32_t CompressedImage::height() const noexcept { return state->height; }
int CompressedImage::channels() const noexcept { return state->alpha ? 4 : 3; }
ImageLayout CompressedImage::layout() const noexcept {
    if (!state || !state->dds) return {};
    return {state->wide,state->dds->redGreen(),state->dds->single(),state->dds->floating()};
}
size_t CompressedImage::nextBytes() const noexcept { return state ? state->bytes() : 0; }

void CompressedImage::read(std::span<uint8_t> output,std::stop_token stop) {
    if (stop.stop_requested()) throw std::runtime_error("Image import cancelled");
    Request guard(state->pool);
    state->read(output);
    if (stop.stop_requested()) throw std::runtime_error("Image import cancelled");
}
} // namespace cosmic::content::detail
