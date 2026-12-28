#include "Images.h"
#include "TextureAddress.h"
#include "CompressedImages.h"
#include "TextureJpeg.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <new>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace {
// All codecs are synchronous. The image allocation hooks take no
// context, so install one for just this decode on the current thread.
// The arena owns all scratch still outstanding on an early error,
// including a failed realloc.
struct ImageArena {
    struct alignas(16) Block {
        Block *previous, *next;
        size_t bytes;
    };
    static thread_local ImageArena* current;
    ImageArena* saved = current;
    std::pmr::memory_resource& resource;
    Block* head{};
    bool exhausted{};
    size_t maxExpansion{};

    explicit ImageArena(std::pmr::memory_resource& scratch) : resource(scratch) { current = this; }
    ImageArena(const ImageArena&) = delete;
    ~ImageArena() {
        while (head) release(head+1);
        current = saved;
    }

    // The pinned PNG decoder grows only the compressed IDAT stream and
    // the inflater output. A valid Adam7 texture has more scanlines than
    // the initial height estimate. Budget its doubling using this image's
    // dimensions and encoded bytes, even at the full RGBA16 pixel limit.
    void expectImage(size_t encoded,uint32_t width,uint32_t height) noexcept {
        maxExpansion=2*std::max({size_t(4096),encoded,size_t(height)*(8*width+1)});
    }

    void* allocate(size_t size,size_t limit=cosmic::content::detail::maxImagePlane) noexcept {
        if (size > limit) {
            exhausted = true;
            return nullptr;
        }
        try {
            const size_t bytes = sizeof(Block)+size;
            auto* next = new (resource.allocate(bytes,alignof(Block))) Block{nullptr,head,bytes};
            if (head) head->previous = next;
            head = next;
            return next+1;
        } catch (...) {
            exhausted = true;
            return nullptr;
        }
    }

    // The resizer's separate-allocation path can traverse unfinished
    // sampler tables when a later allocation returns null. Compile it
    // with internal C++ linkage and unwind directly to this arena.
    // stb_image's C API above keeps its usual null-on-failure contract.
    void* allocateSampler(size_t size) {
        if (auto* ptr = allocate(size)) return ptr;
        throw std::bad_alloc();
    }

    // Signed channel pairs expanded for CPU sampling and unassociated
    // FP16 maps can require an RGBA32F plane. The larger limit applies
    // only to already validated image dimensions, never codec scratch.
    void* allocatePixels(size_t size) {
        if (auto* ptr=allocate(size,16*cosmic::content::detail::maxTexturePixels)) return ptr;
        throw std::bad_alloc();
    }

    void release(void* ptr) noexcept {
        if (!ptr) return;
        auto* block = static_cast<Block*>(ptr)-1;
        if (block->previous) block->previous->next = block->next;
        else head = block->next;
        if (block->next) block->next->previous = block->previous;
        resource.deallocate(block,block->bytes,alignof(Block));
    }

    void* resize(void* data, size_t size) noexcept {
        auto* result = allocate(size,maxExpansion);
        if (data && result) {
            const auto used = (static_cast<Block*>(data)-1)->bytes-sizeof(Block);
            std::memcpy(result,data,std::min(used,size));
            release(data);
        }
        return result;
    }

    void check(bool valid, const char* message, const std::stop_token& stop) const {
        if (stop.stop_requested()) throw std::runtime_error("Image import cancelled");
        if (exhausted) throw std::bad_alloc();
        if (!valid) throw std::invalid_argument(message);
    }
};
thread_local ImageArena* ImageArena::current{};
} // namespace

extern "C" void* cosmic_jpeg_allocate(size_t size) {
    return ImageArena::current->allocate(size);
}
extern "C" void cosmic_jpeg_release(void* memory) {
    ImageArena::current->release(memory);
}
extern "C" int cosmic_jpeg_stopped(const void* token) {
    return token && static_cast<const std::stop_token*>(token)->stop_requested();
}

#define STBI_MALLOC(n) ImageArena::current->allocate(n)
#define STBI_REALLOC(p,n) ImageArena::current->resize(p,n)
#define STBI_FREE(p) ImageArena::current->release(p)
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_MAX_DIMENSIONS 16384
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define STBIR_MALLOC(n,context) ImageArena::current->allocateSampler(n)
#define STBIR_FREE(p,context) ImageArena::current->release(p)
#define STB_IMAGE_RESIZE_STATIC
#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include <stb_image_resize2.h>

namespace cosmic::content::detail {
static_assert(STBI_MAX_DIMENSIONS==maxTextureSide);
namespace {
struct ImageInfo {
    uint32_t width,height;
    int channels;
    uint32_t jpegPrecision{};
};

CosmicJpegInfo jpegInfo(ImageArena& arena,std::span<const uint8_t> source,std::stop_token stop) {
    CosmicJpegInfo info{};
    arena.check(cosmic_jpeg_read(source.data(),source.size(),&info,nullptr,0,&stop) &&
                info.width<=maxTextureSide && info.height<=maxTextureSide &&
                uint64_t(info.width)*info.height<=maxTexturePixels,
                "Invalid or oversized JPEG texture",stop);
    return info;
}

ImageInfo inspect(ImageArena& arena,std::span<const uint8_t> source,std::stop_token stop,
                  const CompressedImage& encoded) {
    if (encoded) {
        arena.check(true,"",stop);
        return {encoded.width(),encoded.height(),encoded.channels()};
    }
    if (textureFormat(source)==TextureFormat::Jpeg) {
        const auto info=jpegInfo(arena,source,stop);
        return {info.width,info.height,3,info.precision};
    }
    int width{}, height{}, channels{};
    arena.check(!source.empty() && source.size()<=INT32_MAX &&
                stbi_info_from_memory(source.data(),int(source.size()),&width,&height,&channels) &&
                width>0 && height>0 && width<=STBI_MAX_DIMENSIONS && height<=STBI_MAX_DIMENSIONS &&
                uint64_t(width)*height<=maxTexturePixels,
                "Invalid or oversized texture dimensions",stop);
    return {uint32_t(width),uint32_t(height),channels};
}
} // namespace

std::pair<uint32_t,uint32_t> textureExtent(std::span<const uint8_t> source, std::stop_token stop) {
    ImageArena arena(*std::pmr::new_delete_resource());
    const CompressedImage encoded(source,arena.resource);
    const auto info=inspect(arena,source,stop,encoded);
    return {info.width,info.height};
}

bool hasTransparentPixels(std::span<const uint8_t> source) {
    // Looking only at the PNG color type would classify an opaque RGBA
    // albedo as blended and remove its opaque shadows.
    ImageArena arena(*std::pmr::new_delete_resource());
    CompressedImage encoded(source,arena.resource);
    const auto [width,height,components,jpegPrecision]=inspect(arena,source,{},encoded);
    if (components!=2 && components!=4) return false;
    const auto transparent=[](const auto* pixels,size_t count,auto opaque) {
        for (size_t i=3;i<count;i+=4)
            if (pixels[i]<opaque) return true;
        return false;
    };
    if (encoded) {
        // A texture author can paint different coverage into the reduced
        // levels. Inspect them in order, holding only one level at a time.
        while (const size_t bytes=encoded.nextBytes()) {
            auto* pixels=static_cast<uint8_t*>(arena.allocatePixels(bytes));
            encoded.read({pixels,bytes},{});
            const auto layout=encoded.layout();
            bool found=false;
            if (layout.floating==FloatTexture::Rgba32) {
                found=transparent(reinterpret_cast<const float*>(pixels),bytes/4,1.f);
            } else if (layout.floating==FloatTexture::Rgba16) {
                const auto* half=halfLevels();
                const auto* input=reinterpret_cast<const uint16_t*>(pixels);
                for (size_t i=3;i<bytes/2;i+=4) if (half[input[i]]<1.f) {
                    found=true;
                    break;
                }
            } else if (layout.wide) {
                found=transparent(reinterpret_cast<const uint16_t*>(pixels),bytes/2,UINT16_MAX);
            } else found=transparent(pixels,bytes,UINT8_MAX);
            arena.release(pixels);
            if (found) return true;
        }
        return false;
    }
    int w{},h{},channels{};
    arena.expectImage(source.size(),width,height);
    const auto inspectAlpha=[&](auto* pixels,auto opaque) {
        arena.check(pixels && width==uint32_t(w) && height==uint32_t(h),"Cannot read texture opacity",{});
        const bool found=transparent(pixels,size_t(width)*height*4,opaque);
        stbi_image_free(pixels);
        return found;
    };
    // Loading a 16-bit PNG as bytes would discard the low alpha byte.
    if (stbi_is_16_bit_from_memory(source.data(),int(source.size())))
        return inspectAlpha(stbi_load_16_from_memory(source.data(),int(source.size()),&w,&h,&channels,4),UINT16_MAX);
    return inspectAlpha(stbi_load_from_memory(source.data(),int(source.size()),&w,&h,&channels,4),UINT8_MAX);
}

ImageLayout imageLayout(std::span<const uint8_t> source) {
    ImageArena arena(*std::pmr::new_delete_resource());
    const auto format=textureFormat(source);
    if (format==TextureFormat::Dds) return CompressedImage(source,arena.resource).layout();
    if (format==TextureFormat::Jpeg)
        return {jpegInfo(arena,source,{}).precision!=8};
    return {!source.empty() && source.size()<=INT32_MAX &&
            stbi_is_16_bit_from_memory(source.data(),int(source.size()))!=0};
}

bool wideImage(std::span<const uint8_t> source) {
    return imageLayout(source).wide;
}

namespace {
template<class T> const float* linearLevels() {
    static const auto values=[] {
        std::array<float,size_t(std::numeric_limits<T>::max())+1> table;
        for (size_t i=0;i<table.size();++i) {
            const float c=float(i)/float(table.size()-1);
            table[i]=c<=.04045f ? c/12.92f : std::pow((c+.055f)/1.055f,2.4f);
        }
        return table;
    }();
    return values.data();
}

// The smallest spacing between consecutive sRGB byte thresholds is
// 1/(255*12.92). Each 1/4096-wide linear interval can cross at most
// one threshold. Use its exact boundary when rounding the working layer.
uint8_t srgb8(float c) {
    struct Table {
        std::array<float,257> boundary{};
        std::array<uint8_t,4096> lower;
        Table() {
            for (size_t i=1;i<=255;++i) {
                const float v=(float(i)-.5f)/255.f;
                boundary[i]=v<=.04045f ? v/12.92f : std::pow((v+.055f)/1.055f,2.4f);
            }
            boundary[256]=2;
            uint8_t level{};
            for (size_t i=0;i<lower.size();++i) {
                if (float(i)/4096>=boundary[level+1]) ++level;
                lower[i]=level;
            }
        }
    };
    static const Table codes;
    const auto index=std::min(uint32_t(c*4096),4095u);
    const auto base=codes.lower[index];
    return uint8_t(base+(c>=codes.boundary[base+1]));
}

template<class T> T encode(float c,bool srgb) {
    if constexpr (std::is_same_v<T,float>) return c;
    else {
        c=std::clamp(c,0.f,1.f);
        if constexpr (sizeof(T)==1) if (srgb) return srgb8(c);
        if (srgb) c=c<=.0031308f ? c*12.92f : 1.055f*std::pow(c,1.f/2.4f)-.055f;
        return T(c*float(std::numeric_limits<T>::max())+.5f);
    }
}

// Generate the same mip levels for working layers, graph operations and
// native uploads. Each step filters a rectangle in linear light.
void mip(ImageArena& arena,const void* input,uint32_t w,uint32_t h,void* output,bool wide,
         FloatTexture floating,bool color,bool coverage,TextureSampler sampler,std::stop_token stop) {
    const auto edge=[](TextureSampler::Edge mode) {
        if (mode==TextureSampler::Edge::Clamp) return STBIR_EDGE_CLAMP;
        if (mode==TextureSampler::Edge::Mirror) return STBIR_EDGE_REFLECT;
        return STBIR_EDGE_WRAP;
    };
    const auto width=std::max(1u,w>>1),height=std::max(1u,h>>1);
    const auto format=floating==FloatTexture::Rgba16 ? STBIR_TYPE_HALF_FLOAT :
                      floating!=FloatTexture::None ? STBIR_TYPE_FLOAT :
                      wide ? (color ? STBIR_TYPE_FLOAT : STBIR_TYPE_UINT16) :
                             (color ? STBIR_TYPE_UINT8_SRGB : STBIR_TYPE_UINT8);
    const int stride=floating==FloatTexture::Rgba32 ? 16 : wide ? 8 : 4;
    const auto channels=floating==FloatTexture::Rg32 ? STBIR_2CHANNEL : coverage ? STBIR_RGBA : STBIR_RGBA_NO_AW;
    STBIR_RESIZE resize;
    stbir_resize_init(&resize,input,int(w),int(h),int(w)*stride,output,int(width),int(height),int(width)*stride,
                      channels,format);
    if (wide && color && floating==FloatTexture::None) {
        // stb has no 16-bit sRGB type. Convert scanlines in the
        // resizer's scratch space, never allocating a float image.
        stbir_set_user_data(&resize,output);
        stbir_set_pixel_callbacks(&resize,
            [](void* buffer,const void* row,int count,int first,int,void*) -> const void* {
                const auto* linear=linearLevels<uint16_t>();
                const auto* src=static_cast<const uint16_t*>(row)+first*4;
                auto* dest=static_cast<float*>(buffer);
                for (int i=0;i<count*4;i+=4) {
                    for (int k=0;k<3;++k) dest[i+k]=linear[src[i+k]];
                    dest[i+3]=float(src[i+3])/65535.f;
                }
                return buffer;
            },
            [](const void* row,int count,int line,void* context) {
                const auto* src=static_cast<const float*>(row);
                auto* dest=static_cast<uint16_t*>(context)+size_t(line)*count*4;
                for (int i=0;i<count*4;++i)
                    dest[i]=encode<uint16_t>(src[i],(i&3)!=3);
            });
    }
    arena.check(stbir_set_edgemodes(&resize,edge(sampler.s()),edge(sampler.t())) &&
                stbir_set_filters(&resize,STBIR_FILTER_BOX,STBIR_FILTER_BOX) &&
                stbir_resize_extended(&resize),"Cannot filter native mip",stop);
}

struct Level {
    void* data{};
    uint32_t width{},height{};
    bool wide{};
    FloatTexture floating{};
    size_t bytes() const { return size_t(width)*height*(floating==FloatTexture::Rgba32 ? 16u : wide ? 8u : 4u); }
};

Level decode(ImageArena& arena,CompressedImage& encoded,std::span<const uint8_t> source,std::stop_token stop,
             uint32_t expectedWidth=0,uint32_t expectedHeight=0) {
    const auto [width,height,components,jpegPrecision]=inspect(arena,source,stop,encoded);
    arena.check(!expectedWidth || (expectedWidth==width && expectedHeight==height),
                "Native image dimensions changed after import",stop);
    arena.expectImage(source.size(),width,height);
    if (encoded) {
        auto* pixels=static_cast<uint8_t*>(arena.allocatePixels(encoded.nextBytes()));
        encoded.read({pixels,encoded.nextBytes()},stop);
        const auto layout=encoded.layout();
        // CPU sampling needs the implicit B and A channels as well.
        return {pixels,width,height,layout.wide,
                layout.floating==FloatTexture::Rg32 ? FloatTexture::Rgba32 : layout.floating};
    }
    if (jpegPrecision) {
        CosmicJpegInfo info{width,height,jpegPrecision};
        Level level{nullptr,width,height,jpegPrecision!=8};
        level.data=arena.allocateSampler(level.bytes());
        arena.check(cosmic_jpeg_read(source.data(),source.size(),&info,level.data,level.bytes(),&stop)!=0,
                    "Cannot decode JPEG texture",stop);
        return level;
    }
    const bool wide=stbi_is_16_bit_from_memory(source.data(),int(source.size()))!=0;
    int w{},h{},channels{};
    void* pixels;
    if (wide) pixels=stbi_load_16_from_memory(source.data(),int(source.size()),&w,&h,&channels,4);
    else pixels=stbi_load_from_memory(source.data(),int(source.size()),&w,&h,&channels,4);
    arena.check(pixels && width==uint32_t(w) && height==uint32_t(h),"Cannot decode texture",stop);
    return {pixels,width,height,wide};
}

// One derivative footprint selects both axes. Match nativeSample in
// NativeTextures.slang, including nearest within a selected mip. A
// resizing library's point filter can still average pixels on reduction.
struct Footprint {
    uint32_t xTaps=1,yTaps=1,level{};
    float blend{};
    bool point{};
    Footprint(const Level& input,uint32_t width,uint32_t height,TextureSampler sampler,
              std::span<const float> affine) {
        float dx=float(input.width)/float(width),dy=float(input.height)/float(height);
        float area=dx*dy;
        if (!affine.empty()) {
            const float xx=affine[0]*dx,xy=affine[3]*float(input.height)/float(width);
            const float yx=affine[1]*float(input.width)/float(height),yy=affine[4]*dy;
            dx=std::sqrt(xx*xx+xy*xy);
            dy=std::sqrt(yx*yx+yy*yy);
            area=std::abs(xx*yy-xy*yx);
            if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(area))
                throw std::invalid_argument("Texture transform exceeds floating point sampling range");
        }
        const float major=std::max(dx,dy);
        point=major<=1 ? sampler.nearestMag() : sampler.nearestMin();
        using Min=TextureSampler::Min;
        const auto min=sampler.min();
        if (major<=1 || min==Min::Nearest || min==Min::Linear) return;
        if ((sampler.bits&255u)==0) {
            const float minor=std::max(1.f,affine.empty() ? std::min(dx,dy) : area/major);
            (dx>dy ? xTaps : yTaps)=uint32_t(std::min(8.f,std::ceil(major/minor)));
        }
        const float last=float(std::bit_width(std::max(input.width,input.height))-1);
        const float lod=std::clamp(std::log2(major/float(xTaps*yTaps)),0.f,last);
        if (min==Min::NearestMipNearest || min==Min::LinearMipNearest) level=uint32_t(lod+.5f);
        else {
            level=uint32_t(lod);
            blend=lod-float(level);
        }
    }
};

struct Axis {
    uint32_t first,second;
    float weight;
};
using AxisTable=std::pmr::vector<Axis>;

AxisTable coordinates(uint32_t size,uint32_t count,TextureSampler::Edge edge,bool point,
                      std::pmr::memory_resource& scratch) {
    AxisTable result(&scratch);
    result.reserve(count);
    const bool wrap=edge==TextureSampler::Edge::Repeat;
    for (uint32_t i=0;i<count;++i) {
        // Centers are in (0,1). Only linear filtering can cross an edge
        // and mirror repeats the boundary pixel there, like clamp.
        const uint64_t center=uint64_t(2*i+1)*size;
        const uint32_t denominator=2*count;
        if (point) {
            const auto nearest=uint32_t(center/denominator);
            result.push_back({nearest,nearest,0});
        } else {
            const auto right=uint32_t((center+count)/denominator);
            const auto fraction=uint32_t((center+count)%denominator);
            result.push_back({right ? right-1 : wrap ? size-1 : 0,
                              right<size ? right : wrap ? 0 : size-1,float(fraction)/float(denominator)});
        }
    }
    return result;
}

using Sample=std::array<float,4>;
template<class T> struct SampleReader {
    const float* gamma{};
    const float* half{};
    SampleReader(bool color,FloatTexture floating) {
        if constexpr (!std::is_same_v<T,float>) {
            if (floating==FloatTexture::Rgba16) half=halfLevels();
            else if (color) gamma=linearLevels<T>();
        }
    }
    Sample operator()(const T* p) const {
        if constexpr (std::is_same_v<T,float>) return {p[0],p[1],p[2],p[3]};
        else {
            if (half) return {half[p[0]],half[p[1]],half[p[2]],half[p[3]]};
            constexpr float scale=1.f/float(std::numeric_limits<T>::max());
            if (gamma) return {gamma[p[0]],gamma[p[1]],gamma[p[2]],float(p[3])*scale};
            return {float(p[0])*scale,float(p[1])*scale,float(p[2])*scale,float(p[3])*scale};
        }
    }
};

Sample mix(const Sample& low,const Sample& high,float f) {
    Sample result;
    for (size_t i=0;i<4;++i) result[i]=low[i]+(high[i]-low[i])*f;
    return result;
}

// A transformed sample can cross either boundary even at the center
// of the preview. Match the mirror and repeat intervals in nativeAxis.
Axis sampleAxis(float value,uint32_t extent,TextureSampler::Edge edge,bool point) {
    value=wrapTextureAxis(value,edge);
    const bool repeat=edge==TextureSampler::Edge::Repeat;
    if (point) {
        const auto index=nearestWrappedTexel(value,extent,edge);
        return {index,index,0};
    }
    const auto position=value*float(extent)-.5f;
    const auto cell=std::floor(position);
    auto low=int(cell);
    if (repeat && low<0) low+=int(extent);
    const auto start=low<0 ? (repeat ? extent-1 : 0u) : uint32_t(low);
    const auto end=low+1>=int(extent) ? (repeat ? 0u : extent-1) : uint32_t(low+1);
    return {start,end,position-cell};
}

template<class T> struct Grid {
    const T* pixels;
    uint32_t stride,rows;
    SampleReader<T> unpack;
    bool coverage;
    AxisTable xs,ys;
    // Cache only the horizontal samples needed by the two rows of
    // this bilinear footprint. Reuse shared rows across scanlines.
    struct Row {
        uint32_t line=UINT32_MAX;
        std::pmr::vector<Sample> values;
        explicit Row(std::pmr::memory_resource& scratch) : values(&scratch) {}
    };
    Row lower,upper;
    float weight{};
    Grid(const Level& image,uint32_t width,uint32_t height,bool color,bool alpha,TextureSampler sampler,
         const Footprint& filter,std::pmr::memory_resource& scratch) :
        pixels(static_cast<const T*>(image.data)),stride(image.width),rows(image.height),
        unpack(color,image.floating),coverage(alpha),
        xs(coordinates(image.width,width*filter.xTaps,sampler.s(),filter.point,scratch)),
        ys(coordinates(image.height,height*filter.yTaps,sampler.t(),filter.point,scratch)),
        lower(scratch),upper(scratch) {}

    const T* pixel(uint32_t x,uint32_t y) const { return pixels+4*(y*stride+x); }
    Sample read(uint32_t x,uint32_t y) const {
        auto value=unpack(pixel(x,y));
        if (coverage) for (int i=0;i<3;++i) value[i]*=value[3];
        return value;
    }
    Sample at(float u,float v,TextureSampler sampler,bool point) const {
        const auto x=sampleAxis(u,stride,sampler.s(),point),y=sampleAxis(v,rows,sampler.t(),point);
        if (point) return read(x.first,y.first);
        return mix(mix(read(x.first,y.first),read(x.second,y.first),x.weight),
                   mix(read(x.first,y.second),read(x.second,y.second),x.weight),y.weight);
    }
    void fill(Row& row,uint32_t y) {
        if (row.line==y) return;
        row.values.resize(xs.size());
        for (size_t i=0;i<xs.size();++i) {
            const auto u=xs[i];
            const auto first=read(u.first,y);
            row.values[i]=u.weight==0 ? first : mix(first,read(u.second,y),u.weight);
        }
        row.line=y;
    }
    void prepare(uint32_t y) {
        const auto v=ys[y];
        if (upper.line==v.first) std::swap(upper,lower);
        fill(lower,v.first);
        weight=v.weight;
        if (weight!=0) fill(upper,v.second);
    }
    Sample sample(uint32_t x) const {
        auto value=lower.values[x];
        if (weight!=0) value=mix(value,upper.values[x],weight);
        return value;
    }
};

template<class T,class U> void convert(const T* in,U* out,size_t count,bool color,FloatTexture floating) {
    if constexpr (!std::is_same_v<U,float> && !std::is_same_v<T,float>) {
        if (floating==FloatTexture::None) {
            if constexpr (std::is_same_v<T,U>) std::memcpy(out,in,count*sizeof(T));
            else for (size_t i=0;i<count;++i) {
                if constexpr (sizeof(T)==1) out[i]=U(in[i]*257u);
                else out[i]=U((in[i]+128u)/257u);
            }
            return;
        }
    }
    const SampleReader<T> unpack(color,floating);
    for (size_t i=0;i<count;i+=4) {
        const auto value=unpack(in+i);
        for (size_t c=0;c<4;++c) out[i+c]=encode<U>(value[c],color && c<3);
    }
}

template<class T,class U> void sampleImage(ImageArena& arena,CompressedImage& encoded,Level image,std::span<U> rgba,uint32_t width,
                                          uint32_t height,bool color,bool coverage,TextureSampler sampler,
                                          std::stop_token stop,std::span<const float> affine) {
    const Footprint filter(image,width,height,sampler,affine);
    const auto down=[&] {
        Level next{nullptr,std::max(1u,image.width>>1),std::max(1u,image.height>>1),image.wide,image.floating};
        next.data=arena.allocatePixels(next.bytes());
        if (encoded.nextBytes()) encoded.read({static_cast<uint8_t*>(next.data),next.bytes()},stop);
        else mip(arena,image.data,image.width,image.height,next.data,image.wide,image.floating,color,coverage,sampler,stop);
        return next;
    };
    for (uint32_t i=0;i<filter.level;++i) {
        auto next=down();
        arena.release(image.data);
        image=next;
    }
    const auto taps=filter.xTaps*filter.yTaps;
    if (image.width==1 && image.height==1) {
        convert(static_cast<const T*>(image.data),rgba.data(),4,color,image.floating);
        for (size_t i=4;i<rgba.size();i+=4) std::memcpy(&rgba[i],rgba.data(),4*sizeof(U));
        return;
    }
    if (affine.empty() && taps==1 && filter.blend==0 && image.width==width && image.height==height) {
        convert(static_cast<const T*>(image.data),rgba.data(),rgba.size(),color,image.floating);
        return;
    }
    // The usual axis-aligned path caches rows. A sheared or rotated
    // operation samples directly from the selected mip planes.
    const auto w=affine.empty() ? width : 0u,h=affine.empty() ? height : 0u;
    const bool single=filter.point && taps==1 && filter.blend==0;
    Grid<T> base(image,w,h,color,coverage && !single,sampler,filter,arena.resource);
    std::optional<Grid<T>> next;
    if (filter.blend>0) next.emplace(down(),w,h,color,coverage,sampler,filter,arena.resource);
    std::pmr::vector<Sample> row(single && affine.empty() ? 0u : width,&arena.resource);
    for (uint32_t y=0;y<height;++y) {
        if (stop.stop_requested()) throw std::runtime_error("Image import cancelled");
        U* dest=rgba.data()+4*y*width;
        if (single && affine.empty()) {
            // A lone point sample preserves even RGB under zero alpha.
            for (uint32_t x=0;x<width;++x)
                convert(base.pixel(base.xs[x].first,base.ys[y].first),dest+x*4,4,color,image.floating);
            continue;
        }
        std::fill(row.begin(),row.end(),Sample{});
        for (uint32_t j=0;j<filter.yTaps;++j) {
            const auto v=y*filter.yTaps+j;
            if (affine.empty()) {
                base.prepare(v);
                if (next) next->prepare(v);
            }
            for (uint32_t x=0;x<width;++x) for (uint32_t i=0;i<filter.xTaps;++i) {
                const auto u=x*filter.xTaps+i;
                Sample value;
                if (affine.empty()) {
                    value=base.sample(u);
                    if (next) value=mix(value,next->sample(u),filter.blend);
                } else {
                    const float s=(float(u)+.5f)/float(width*filter.xTaps);
                    const float t=(float(v)+.5f)/float(height*filter.yTaps);
                    const float a=affine[0]*s+affine[1]*t+affine[2];
                    const float b=affine[3]*s+affine[4]*t+affine[5];
                    value=base.at(a,b,sampler,filter.point);
                    if (next) value=mix(value,next->at(a,b,sampler,filter.point),filter.blend);
                }
                for (size_t c=0;c<4;++c) row[x][c]+=value[c];
            }
        }
        for (size_t x=0;x<width;++x) {
            // Unassociate only after mixing every mip and anisotropic
            // tap, like nativeSample. A transparent tap must not darken
            // or tint its nearest visible neighbors.
            const auto& sum=row[x];
            const float divisor=coverage && !single && sum[3]>0 ? sum[3] : float(taps);
            dest[4*x+0]=encode<U>(sum[0]/divisor,color);
            dest[4*x+1]=encode<U>(sum[1]/divisor,color);
            dest[4*x+2]=encode<U>(sum[2]/divisor,color);
            dest[4*x+3]=encode<U>(sum[3]/float(taps),false);
        }
    }
}

template<class T> void workingImage(std::span<const uint8_t> source,std::span<T> rgba,
                                    uint32_t width,uint32_t height,bool color,bool coverage,
                                    std::pmr::memory_resource& scratch,std::stop_token stop,TextureSampler sampler,
                                    std::span<const float> affine,bool normal) {
    ImageArena arena(scratch);
    arena.check(width<=STBI_MAX_DIMENSIONS && height<=STBI_MAX_DIMENSIONS &&
                uint64_t(width)*height<=maxTexturePixels && rgba.size()==size_t(width)*height*4 &&
                sampler.valid(),"Invalid working image dimensions or sampler",stop);
    // The arena owns the decoder output and at most two successive levels.
    CompressedImage encoded(source,scratch,normal);
    auto image=decode(arena,encoded,source,stop);
    if (!rgba.empty()) {
        if (image.floating==FloatTexture::Rgba32)
            sampleImage<float>(arena,encoded,image,rgba,width,height,color,coverage,sampler,stop,affine);
        else if (image.wide) sampleImage<uint16_t>(arena,encoded,image,rgba,width,height,color,coverage,sampler,stop,affine);
        else sampleImage<uint8_t>(arena,encoded,image,rgba,width,height,color,coverage,sampler,stop,affine);
    }
    // Validate all authored levels during import, even without a working
    // layer or when minification did not touch the entire pyramid.
    while (const size_t bytes=encoded.nextBytes()) {
        auto* data=static_cast<uint8_t*>(arena.allocatePixels(bytes));
        encoded.read({data,bytes},stop);
        arena.release(data);
    }
}
} // namespace

void decodeSkyFace(std::span<const uint8_t> source,uint32_t side,std::span<float> rgb,std::stop_token stop) {
    ImageArena arena(*std::pmr::new_delete_resource());
    const auto format=textureFormat(source);
    arena.check((format==TextureFormat::Jpeg || format==TextureFormat::Png) &&
                side && uint64_t(side)*side<=maxTexturePixels && rgb.size()==size_t(side)*side*3,
                "Invalid image-based light face",stop);
    CompressedImage encoded(source,arena.resource);
    const auto image=decode(arena,encoded,source,stop,side,side);
    // Only an authored RGBA PNG has an RGBD divisor. The decoder
    // expands RGB color keys (tRNS) to alpha too, but these three-channel
    // faces remain LDR. Read the original type from the validated IHDR.
    constexpr size_t colorType=8+8+4+4+1; // signature, chunk, width, height, depth
    constexpr uint8_t rgba=6;
    const bool rgbd=format==TextureFormat::Png && source.size()>colorType && source[colorType]==rgba;
    const auto copy=[&]<typename T>(const T* pixels) {
        const auto* linear=linearLevels<T>();
        for (size_t y=0;y<side;++y) {
            if (stop.stop_requested()) throw std::runtime_error("Light import cancelled");
            auto* out=rgb.data()+(side-1-y)*side*3;
            for (size_t x=0;x<side;++x,pixels+=4) {
                const auto divisor=rgbd ? pixels[3] : std::numeric_limits<T>::max();
                if (!divisor && (pixels[0] || pixels[1] || pixels[2]))
                    throw std::invalid_argument("Zero RGBD divisor for a nonzero light sample");
                const float scale=divisor ? float(std::numeric_limits<T>::max())/divisor : 0;
                for (int c=0;c<3;++c) *out++=linear[pixels[c]]*scale;
            }
        }
    };
    if (image.wide) copy(static_cast<const uint16_t*>(image.data));
    else copy(static_cast<const uint8_t*>(image.data));
}

void nativeMipChain(std::span<const uint8_t> source, uint32_t width, uint32_t height,
                    bool color, bool coverage, TextureSampler sampler, std::span<uint8_t> chain,bool normal,
                    std::pmr::memory_resource& scratch) {
    ImageArena arena(scratch);
    arena.check(width && height && sampler.valid(),"Invalid native texture dimensions or sampler",{});
    CompressedImage encoded(source,arena.resource,normal,true);
    Level image;
    if (encoded) {
        arena.check(encoded.width()==width && encoded.height()==height,
                    "Native image dimensions changed after import",{});
        const auto layout=encoded.layout();
        image={nullptr,width,height,layout.wide,layout.storage(normal)};
    } else image=decode(arena,encoded,source,{},width,height);
    arena.check(!image.wide || (reinterpret_cast<uintptr_t>(chain.data())%alignof(uint16_t))==0,
                "Unaligned native 16-bit texture storage",{});
    const size_t stride=image.floating==FloatTexture::Rgba32 ? 16 : image.wide ? 8 : 4;
    arena.check(chain.size()>=image.bytes(),"Missing native texture storage",{});
    // Let compressed sources write directly to the upload chain. A full
    // 8K RGBA32F working plane alone would otherwise consume another GiB.
    if (encoded) encoded.read(chain.first(image.bytes()),{});
    else {
        std::memcpy(chain.data(),image.data,image.bytes());
        arena.release(image.data);
    }
    // Mips are independent rectangles. The base level is an exact copy,
    // never reconstructed by enlarging a preview or a resident tail.
    while (width>1 || height>1) {
        const auto nextW=std::max(1u,width>>1), nextH=std::max(1u,height>>1);
        auto next=chain.subspan(size_t(width)*height*stride);
        arena.check(next.size()>=size_t(nextW)*nextH*stride,"Incomplete native texture mip chain",{});
        if (encoded.nextBytes()) encoded.read(next.first(size_t(nextW)*nextH*stride),{});
        else mip(arena,chain.data(),width,height,next.data(),image.wide,image.floating,color,coverage,sampler,{});
        width=nextW;
        height=nextH;
        chain=next;
    }
    arena.check(chain.size()==stride,"Invalid native texture mip count",{});
}

void decodeTexture(std::span<const uint8_t> source, std::span<uint8_t> rgba, uint32_t side,
                   bool color, bool coverage, std::pmr::memory_resource& scratch, std::stop_token stop,
                   TextureSampler sampler,bool normal) {
    workingImage(source,rgba,side,side,color,coverage,scratch,stop,sampler,{},normal);
}

void decodeTexture16(std::span<const uint8_t> source, std::span<uint16_t> rgba, uint32_t width, uint32_t height,
                     bool color, bool coverage, std::pmr::memory_resource& scratch, std::stop_token stop,
                     TextureSampler sampler,std::span<const float> affine,bool normal) {
    if (!width || !height) throw std::invalid_argument("Invalid 16-bit texture size");
    if (!affine.empty() && (affine.size()!=6 || !std::ranges::all_of(affine,[](float x){return std::isfinite(x);})))
        throw std::invalid_argument("Invalid texture input transform");
    workingImage(source,rgba,width,height,color,coverage,scratch,stop,sampler,affine,normal);
}

void decodeTextureFloat(std::span<const uint8_t> source, std::span<float> rgba, uint32_t width, uint32_t height,
                        bool color, bool coverage, std::pmr::memory_resource& scratch, std::stop_token stop,
                        TextureSampler sampler,std::span<const float> affine,bool normal) {
    if (!width || !height) throw std::invalid_argument("Invalid floating texture size");
    if (!affine.empty() && (affine.size()!=6 || !std::ranges::all_of(affine,[](float x){return std::isfinite(x);})))
        throw std::invalid_argument("Invalid texture input transform");
    workingImage(source,rgba,width,height,color,coverage,scratch,stop,sampler,affine,normal);
}
} // namespace cosmic::content::detail

