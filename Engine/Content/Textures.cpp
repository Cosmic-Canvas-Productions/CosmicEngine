#include "Detail.h"
#include "Images.h"
#include "ExpressionColor.h"

#include <Core/Diagnostics.hpp>
#include <cstring>
#include <map>
#include <memory_resource>
#include <tuple>
#include <type_traits>

namespace cosmic::content {
namespace {
const auto linearChannel = [] {
    std::array<float,256> table;
    for (unsigned i = 0; i < table.size(); ++i) {
        const auto v = float(i)/255;
        table[i] = v <= .04045f ? v/12.92f : std::pow((v+.055f)/1.055f,2.4f);
    }
    return table;
}();
}

// Estimate flux for range selection and distant probes. Visible surfaces
// and direct light samples resolve the actual texture at the hit UV.
glm::vec3 SurfaceProfile::radiance(std::span<const uint8_t> srgb) const {
    if (model != SurfaceModel::Emitter) return glm::vec3(0);
    if (srgb.empty() || srgb.size()%4) throw std::invalid_argument("Missing emitter tint");
    glm::dvec3 sum(0);
    for (size_t i = 0; i < srgb.size(); i += 4) {
        sum.x += linearChannel[srgb[i]];
        sum.y += linearChannel[srgb[i+1]];
        sum.z += linearChannel[srgb[i+2]];
    }
    return glm::vec3(sum*(double(weight)/double(srgb.size()/4)));
}
} // namespace cosmic::content

namespace cosmic::content::detail {
// A new revision may retain an entire previous material while another
// worker independently binds one of its images under a different name.
// Seed those identities before starting workers, then charge only the
// images actually selected by this revision.
void Builder::retainImages(const NativeMaterial& native,bool charge) {
    for (const auto& map:native.maps) {
        if (map.encoded.empty()) continue;
        auto [where,added]=images.try_emplace(map.encoded.digest().bytes);
        auto& image=where->second;
        if (added) {
            image.source=map;
            image.decoded=true;
        }
        if (charge && !image.charged) {
            chargeImage(encodedBytes,map.encoded.size());
            image.charged=true;
        }
    }
}

namespace {
constexpr auto crcTable = [] {
    std::array<std::array<uint32_t,256>,8> tables{};
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t v = i;
        for (auto& row : tables) {
            for (int bit = 0; bit < 8; ++bit) v = (v>>1)^((v&1) ? 0xedb88320u : 0u);
            row[i] = v;
        }
    }
    return tables;
}();

uint32_t crc32(Bytes input) {
    uint32_t crc = UINT32_MAX;
    while (input.size() >= 8) {
        uint32_t first;
        std::memcpy(&first,input.data(),4);
        first ^= crc;
        crc = crcTable[7][first&255]^crcTable[6][(first>>8)&255]^crcTable[5][(first>>16)&255]^
              crcTable[4][first>>24]^crcTable[3][input[4]]^crcTable[2][input[5]]^
              crcTable[1][input[6]]^crcTable[0][input[7]];
        input = input.subspan(8);
    }
    for (auto x : input) crc = (crc>>8)^crcTable[0][(crc^x)&255];
    return ~crc;
}

uint32_t bigEndian(Bytes data) {
    uint32_t value{};
    std::memcpy(&value,data.data(),4);
    return std::byteswap(value);
}

void checkImage(Bytes data, std::string_view mime,bool checksum) {
    const auto format=textureFormat(data);
    if (format==TextureFormat::WebP || format==TextureFormat::Ktx2 || format==TextureFormat::Dds) {
        const auto expected=format==TextureFormat::WebP ? "image/webp" :
                            format==TextureFormat::Dds ? "image/vnd-ms.dds" : "image/ktx2";
        require(mime.empty() || mime==expected,"Compressed texture and MIME type disagree");
        return; // The decoder validates the container and every authored level.
    }
    // Some exporters align embedded and standalone image data to a word.
    // Ignore only alignment bytes during validation. Preserve the source
    // span, including its padding, for editing, hashing and publication.
    if (data.size()%4==0)
        for (int n=0;n<3 && !data.empty() && data.back()==0;n++)
            data=data.first(data.size()-1);
    if (format==TextureFormat::Png) {
        require(mime.empty() || mime == "image/png","PNG image and MIME type disagree");
        if (!checksum) return;
        const auto start=data.data();
        data = data.subspan(8);
        // stb_image skips PNG CRCs. Reject a partial save or a corrupt
        // chunk before it can become the renderer's next material.
        while (data.size() >= 12) {
            const auto length = bigEndian(data);
            require(length <= data.size()-12,"Truncated PNG chunk");
            const auto chunk = data.subspan(4,4+length);
            if (crc32(chunk)!=bigEndian(data.subspan(8+length)))
                throw std::invalid_argument("PNG checksum mismatch at byte "+std::to_string(data.data()-start));
            data = data.subspan(12+length);
            if (bigEndian(chunk) == 0x49454e44) {
                require(length == 0 && data.empty(),"Invalid PNG end marker");
                return;
            }
        }
        throw std::invalid_argument("Incomplete PNG image");
    }
    require((mime.empty() || mime == "image/jpeg") && data.size() >= 4 &&
            data[0] == 255 && data[1] == 216 && data[data.size()-2] == 255 && data.back() == 217,
            "Expected a complete PNG, JPEG, WebP, Basis KTX2 or DDS image");
}

// Transport decoding and image identity belong to a single input document.
// A buffer view or embedded URI can supply several material channels.
struct InputPlan {
    struct InlineSource {
        std::mutex gate;
        std::weak_ptr<const Snapshot> bytes;
        Digest digest;
        bool ready{};
    };
    std::map<std::tuple<Image::Storage,uintptr_t,size_t>,InlineSource> embedded;
};

struct Input {
    Blob owner;
    Bytes data;
    Digest digest;
    std::string_view mime;
    Builder& output;
    Files& files;
    const Image& source;
    InputPlan& plan;
    std::mutex& gate;
    Builder::ImageStream* stream{};

    Input(Builder& builder, Files& inputs, const Image& image, InputPlan& batch,
          std::mutex& publish)
        : mime(image.mime), output(builder), files(inputs), source(image),
          plan(batch), gate(publish) {
        read();
        if (owner) {
            // Transfer a freshly loaded file to its unique slot before
            // opening the next one. Different equal files need not all
            // stay resident until the working layers have been filtered.
            native();
            data={};
            owner.reset();
        }
    }

    void read(Files::Need need = Files::Need::Digest) {
        switch (source.storage) {
        case Image::Storage::None: return;
        case Image::Storage::External:
            owner = files.read(source.file,need);
            if (owner) data = bytes(*owner);
            digest = output.sources[source.file].digest;
            return;
        case Image::Storage::Embedded:
        case Image::Storage::Base64: break;
        }
        const bool inlineUri=source.storage==Image::Storage::Base64;
        const auto view=inlineUri ? bytes(source.uri) : source.embedded;
        auto& current=[&]() -> InputPlan::InlineSource& {
            std::lock_guard lock(gate);
            return plan.embedded[{source.storage,reinterpret_cast<uintptr_t>(view.data()),view.size()}];
        }();
        std::lock_guard lock(current.gate);
        if (inlineUri) {
            owner=current.bytes.lock();
            if (!owner && (!current.ready || need==Files::Need::Bytes)) {
                owner=base64(source.uri,true,output.stop);
                current.bytes=owner;
            }
            if (owner) data=bytes(*owner);
        } else data=view;
        if (!current.ready) {
            if (inlineUri) current.digest=owner->digest();
            else {
                Hasher h;
                for (auto rest=data;!rest.empty();) {
                    checkStop(output.stop);
                    const auto count=std::min<size_t>(MiB,rest.size());
                    h.raw(rest.data(),count);
                    rest=rest.subspan(count);
                }
                current.digest=h.finish();
            }
            current.ready=true;
        }
        digest=current.digest;
    }

    Digest key(uint32_t size, std::initializer_list<float> factors, bool padded = false) const {
        Hasher h;
        h.field(padded ? "PBR masked RGB 2" : "PBR layer 1");
        h.scalar(size);
        if (source.storage!=Image::Storage::None) h.field("Native resolution 1");
        h.field(mime);
        h.field(digest);
        for (auto f : factors) h.scalar(f);
        if (source.sampler.bits) {
            h.field("Texture sampling 1");
            h.scalar(source.sampler.bits);
        }
        return h.finish();
    }


    const NativeImage& native() {
        if (!stream) {
            std::lock_guard lock(gate);
            stream=&output.images[digest.bytes];
        }
        auto& original=stream->source;
        std::call_once(stream->ready,[&] {
            const bool fresh=original.encoded.empty();
            if (fresh) {
                if (data.empty()) read(Files::Need::Bytes);
                checkImage(data,mime,true);
                std::tie(original.width,original.height)=textureExtent(data,output.stop);
            }
            {
                std::lock_guard lock(gate);
                if (!stream->charged) {
                    chargeImage(output.encodedBytes,fresh ? data.size() : original.encoded.size());
                    stream->charged=true;
                }
            }
            if (fresh) {
                // External images and slices of large mapped inputs already
                // have a stable owner. Copy small inline views so they never
                // pin a whole unrelated parent allocation in memory.
                if (!owner) owner=source.backing;
                if (!owner) {
                    auto copy=std::make_shared<Snapshot>();
                    const auto* at=data.data();
                    copy->capture(data.size(),[&](char* dst,size_t count) {
                        std::memcpy(dst,at,count);
                        at+=count;
                    },output.stop);
                    require(copy->digest()==digest,"Embedded image changed during copy");
                    owner=std::move(copy);
                    data=bytes(*owner);
                }
                original.encoded={std::shared_ptr<const uint8_t>(owner,data.data()),data.size(),digest};
            }
        });
        checkImage(original.encoded,mime,false);
        return original;
    }

};

// The first five maps retain a small common-size working layer for
// thumbnails, low-detail streaming and older renderers. Additional maps
// are consumed directly from the native directory.
std::array<const Image*,materialMapCount> inputs(const Paint& paint) {
    std::array<const Image*,materialMapCount> result{&paint.base,&paint.surface,&paint.normal,&paint.emissive,
        &paint.occlusion,&paint.coat,&paint.coatRoughness,&paint.coatNormal,&paint.transmission};
    for (size_t i=0;i<scalarMapCount;++i)
        result[size_t(MaterialMap::Roughness)+i]=&paint.scalarMaps[i];
    for (size_t i=0;i<physicalMapCount;++i) result[baseMapCount+i]=&paint.physicalMaps[i];
    return result;
}

void nativeImages(const Paint& paint,std::span<Input> images,Pixels& pixels) {
    auto& native=pixels.native;
    auto& f=native.factors;
    native.expressions=paint.expressions;
    native.maps.resize(images.size());
    f.film=paint.film;
    f.physical=paint.physical;
    f.transforms=paint.transforms;
    f.scalarBindings=paint.scalarBindings;
    f.adjust=paint.adjust;
    f.halo=paint.halo;
    for (size_t k=0;k<images.size();++k) {
        auto& image=images[k];
        if (image.source.storage==Image::Storage::None) continue;
        checkStop(image.output.stop);
        native.maps[k]=image.native();
    }
    f.color=paint.color;
    if (paint.specGloss) {
        const auto& spec=*paint.specGloss;
        f.finish={spec.specular[0],spec.specular[1],spec.specular[2],spec.glossiness};
    } else f.finish={paint.roughness,paint.metallic,1,1};
    f.normalScale=paint.normalScale;
    f.visibility=paint.visibilityStrength;
}

// Working layers are generated after all sources have been registered.
// Every map already owns its immutable encoded data. No document parser,
// source path, mutable URI buffer or import staging file is needed here.
enum class Filter { Linear, Color, Coverage, Normal };
struct SharedImage {
    std::once_flag filtered;
    std::vector<uint8_t> pixels;
    std::vector<float> linear;
    unsigned references{};
    bool cached{};
};
struct FilterPlan {
    using Key=std::tuple<uintptr_t,uint32_t,Filter>;
    std::map<Key,SharedImage> sources;
    std::unordered_map<const uint8_t*,ImageLayout> layouts;
    std::atomic_uint32_t decoded{};
    // Account for simultaneous compressed, inflated and filtered planes
    // including the larger intermediate allocation used by Adam7.
    TrackingResource scratch{2*maxImage+3*maxImagePlane+MiB};
    size_t available;

    explicit FilterPlan(uint32_t side) : available(64*MiB/(size_t(side)*side*4)) {}
    ImageLayout layout(const NativeImage& map) {
        if (textureFormat(map.encoded)!=TextureFormat::Dds) return {};
        auto [entry,first]=layouts.try_emplace(map.encoded.data());
        if (first) entry->second=imageLayout(map.encoded);
        return entry->second;
    }
    SharedImage* use(const NativeImage& map,TextureSampler sampler,Filter filter) {
        if (map.encoded.empty()) return nullptr;
        // Most normal maps and scalar inputs share the same linear filter.
        // Only a red-green pair needs its own reconstructed blue plane.
        const auto info=layout(map);
        if (filter==Filter::Normal && !info.redGreen) filter=Filter::Linear;
        const size_t cost=info.floating!=FloatTexture::None ? sizeof(float) : 1;
        auto& image=sources[{reinterpret_cast<uintptr_t>(map.encoded.data()),sampler.bits,filter}];
        if (++image.references==2 && available>=cost) {
            available-=cost;
            image.cached=true;
        }
        return &image;
    }
};

struct Channel {
    Builder& output;
    FilterPlan& plan;
    const NativeImage& map;
    TextureSampler sampler;
    Filter mode;
    SharedImage* shared;
    bool floating{};

    std::span<const TextureStep> program;
    std::span<const NativeImage> leaves;
    Channel(Builder& builder, FilterPlan& batch, const NativeMaterial& native, uint32_t target,
            TextureSampler sampling, Filter filter)
        : output(builder),plan(batch),map(native.maps[target]),sampler(sampling),mode(filter),
          shared(batch.use(map,sampling,filter)),floating(batch.layout(map).floating!=FloatTexture::None) {
        const auto all=std::span(native.expressions.steps);
        if (all.empty() || target<all.front().target || target>all.back().target) return;
        size_t first{},operand=materialMapCount;
        while (first<all.size() && all[first].target<target) operand+=all[first++].op==TextureStep::sample;
        size_t end=first;
        while (end<all.size() && all[end].target==target) ++end;
        program=all.subspan(first,end-first);
        leaves=std::span(native.maps).subspan(operand,std::ranges::count(program,TextureStep::sample,&TextureStep::op));
        for (const auto& leaf:leaves) floating|=batch.layout(leaf).floating!=FloatTexture::None;
        if (target==uint32_t(MaterialMap::Color) && !program.empty()) mode=Filter::Coverage;
    }
    template<class T,class Alloc> void evaluate(uint32_t side,std::vector<T,Alloc>& out) const;
    bool present() const { return shared!=nullptr; }
    void decode(uint32_t side, std::vector<uint8_t>& out) const {
        if (!program.empty()) {
            evaluate(side,out);
            return;
        }
        if (shared->cached) {
            std::call_once(shared->filtered,[&] { filter(side,shared->pixels); });
            out=shared->pixels;
        } else filter(side,out);
    }
    void filter(uint32_t side, std::vector<uint8_t>& out) const {
        checkStop(output.stop);
        out.resize(size_t(side)*side*4);
        decodeTexture(map.encoded,out,side,mode==Filter::Color || mode==Filter::Coverage,mode==Filter::Coverage,
                      plan.scratch,output.stop,sampler,mode==Filter::Normal);
        output.images.at(map.encoded.digest().bytes).decoded=true;
        ++plan.decoded;
    }
    // Swatches are byte images, but a negative gain or a dark tint can
    // move a signed or HDR sample back into display range. Apply the
    // socket controls in linear space before the first quantization.
    template<class F> void linearPixels(uint32_t side,F consume) const {
        const auto decodeLinear=[&](auto& pixels) {
            pixels.resize(size_t(side)*side*4);
            decodeTextureFloat(map.encoded,pixels,side,side,mode==Filter::Color || mode==Filter::Coverage,
                               mode==Filter::Coverage,plan.scratch,output.stop,sampler,{},mode==Filter::Normal);
            output.images.at(map.encoded.digest().bytes).decoded=true;
            ++plan.decoded;
        };
        std::pmr::vector<float> temporary(&plan.scratch);
        std::span<const float> samples;
        if (program.empty() && shared->cached) {
            std::call_once(shared->filtered,[&] { decodeLinear(shared->linear); });
            samples=shared->linear;
        } else {
            if (program.empty()) decodeLinear(temporary);
            else evaluate(side,temporary);
            samples=temporary;
        }
        for (size_t i=0;i<samples.size();i+=4) {
            if (!(i&65535)) checkStop(output.stop);
            consume(i,samples.data()+i);
        }
    }
};

float adjusted(const Pixels& pixels,MaterialMap map,float x) {
    const auto& control=pixels.native.factors.adjust[size_t(map)];
    return x*control.gain+control.bias;
}

uint8_t unit(float x) { return uint8_t(255*std::clamp(x,0.f,1.f)+.5f); }
uint8_t srgb(float x) {
    return unit(x <= .0031308f ? 12.92f*x : 1.055f*std::pow(x,1/2.4f)-.055f);
}

// Working swatches are separate from the authored native images. A
// canonical unit square stands in for every UV set. Keep the entire
// live stack in linear FP32 and round only the final swatch. On large
// inspection grids process bounded tiles using a single decoded input.
template<class T,class Alloc> void Channel::evaluate(uint32_t side,std::vector<T,Alloc>& out) const {
    static const auto linear=[] {
        std::vector<float> table(65536);
        for (size_t i=0;i<table.size();++i) {
            const auto v=float(i)/65535;
            table[i]=v<=.04045f ? v/12.92f : std::pow((v+.055f)/1.055f,2.4f);
        }
        return table;
    }();
    uint32_t depth{},peak{};
    for (const auto& step:program) {
        if (step.op==TextureStep::sample || step.op==TextureStep::primary) peak=std::max(peak,++depth);
        else if (!(step.op&TextureStep::isolated)) --depth;
    }
    require(depth==1 && peak<=TextureExpressions::maxStack,"Invalid texture program stack");
    const auto pixels=side*side;
    const auto tile=std::min(pixels,uint32_t(192*MiB/(sizeof(glm::vec4)*peak)));
    std::pmr::vector<glm::vec4> values(&plan.scratch);
    constexpr bool extended=std::is_same_v<T,float>;
    std::pmr::vector<std::conditional_t<extended,float,uint16_t>> image(&plan.scratch);
    values.resize(size_t(tile)*peak);
    image.resize(size_t(pixels)*4);
    out.resize(size_t(pixels)*4);
    const bool color=mode==Filter::Color || mode==Filter::Coverage;
    for (uint32_t first=0;first<pixels;first+=tile) {
        const auto count=std::min(tile,pixels-first);
        size_t operand{};
        depth=0;
        uint32_t width{},height{};
        TextureStep sampled;
        for (uint32_t i=0;i<program.size();++i) {
            checkStop(output.stop);
            const auto& step=program[i];
            if (step.op==TextureStep::sample || step.op==TextureStep::primary) {
                const bool primary=step.op==TextureStep::primary;
                const auto& source=primary ? map : leaves[operand++];
                const auto sampling=primary ? sampler : step.sampling();
                sampled.sampler=sampling;
                width=source.width;
                height=source.height;
                const auto rest=step.restAffine();
                // Use the very same rest transform for dissolve and for
                // decoding. Compose keyed placement once per input.
                sampled.affine=rest;
                const auto transform=rest!=TextureStep::identity ? std::span<const float>(rest) : std::span<const float>{};
                if constexpr (extended)
                    decodeTextureFloat(source.encoded,image,side,side,color,mode==Filter::Coverage,
                                       plan.scratch,output.stop,sampling,transform,mode==Filter::Normal);
                else decodeTexture16(source.encoded,image,side,side,color,mode==Filter::Coverage,
                                     plan.scratch,output.stop,sampling,transform,mode==Filter::Normal);
                output.images.at(source.encoded.digest().bytes).decoded=true;
                ++plan.decoded;
                auto* plane=values.data()+tile*depth++;
                for (uint32_t p=0;p<count;++p) {
                    if (!(p&16383)) checkStop(output.stop);
                    const auto* v=image.data()+4*(first+p);
                    if constexpr (extended) plane[p]={v[0],v[1],v[2],v[3]};
                    else {
                        const auto channel=[&](uint16_t raw) { return color ? linear[raw] : float(raw)/65535; };
                        plane[p]={channel(v[0]),channel(v[1]),channel(v[2]),float(v[3])/65535};
                    }
                }
            } else {
                const bool isolated=(step.op&TextureStep::isolated)!=0;
                const auto* over=values.data()+tile*(depth-1);
                if (!isolated) --depth;
                auto* under=values.data()+tile*(depth-1);
                for (uint32_t p=0;p<count;++p) {
                    if (!(p&16383)) checkStop(output.stop);
                    const auto seed=(step.op&31u)==7 ? layerSeed(first+p,side,width,height,i,&sampled) : 0u;
                    under[p]=blendLayer(isolated ? glm::vec4(0) : under[p],over[p],step.op,step.opacity,seed);
                }
            }
        }
        for (uint32_t p=0;p<count;++p) {
            if (!(p&16383)) checkStop(output.stop);
            auto* v=out.data()+4*(first+p);
            if constexpr (extended) {
                for (int c=0;c<4;++c) v[c]=values[p][c];
            } else {
                for (int c=0;c<3;++c) v[c]=color ? srgb(values[p][c]) : unit(values[p][c]);
                v[3]=unit(values[p].a);
            }
        }
    }
}

// The GPU filters straight sRGB independently of the coverage test.
// Extend pigment under zero alpha before building mips. The two
// separable passes minimize Manhattan distance on a repeating texture.
// A cheapest point on a line is a valid seam: no shorter route to a
// pixel can pass through that point from another source.
void padCutout(const Channel& image, std::span<uint8_t> pixels, size_t side) {
    std::pmr::vector<uint16_t> distance(&image.plan.scratch);
    distance.resize(side*side);
    for (size_t i=0;i<distance.size();++i)
        distance[i] = pixels[4*i+3] ? 0 : UINT16_MAX;

    const auto extend = [&](size_t first, size_t stride, TextureSampler::Edge mode) {
        const auto last = first+(side-1)*stride;
        auto seam = first;
        for (auto i=first;i<=last && distance[seam];i+=stride)
            if (distance[i]<distance[seam]) seam = i;
        if (distance[seam]==UINT16_MAX) return;
        for (bool reverse : {false,true}) {
            auto from = mode==TextureSampler::Edge::Repeat ? seam : reverse ? last : first;
            for (size_t k=1;k<side;++k) {
                const auto to = reverse ? (from==first ? last : from-stride) :
                                          (from==last ? first : from+stride);
                if (distance[to]>distance[from]+1) {
                    distance[to] = uint16_t(distance[from]+1);
                    std::memcpy(&pixels[4*to],&pixels[4*from],3);
                }
                from = to;
            }
        }
    };
    for (size_t row=0;row<side;++row) {
        checkStop(image.output.stop);
        extend(row*side,1,image.sampler.s());
    }
    for (size_t column=0;column<side;++column) {
        checkStop(image.output.stop);
        extend(column,side,image.sampler.t());
    }
}

void baseColor(const Channel& image, uint32_t side, Pixels& result) {
    const bool coverage = result.blend || result.cutoff > 0;
    auto& out = result.color;
    if (image.floating) {
        out.resize(size_t(side)*side*4);
        size_t empty{};
        const auto& f=result.native.factors;
        image.linearPixels(side,[&](size_t i,const float* v) {
            for (int c=0;c<3;++c) out[i+c]=srgb(adjusted(result,MaterialMap::Color,v[c])*f.color[c]);
            const auto alpha=(result.native.expressions.baseColorRGBOnly ? 1.f : v[3])*f.color[3]*f.halo;
            out[i+3]=coverage ? unit(alpha) : 255;
            empty+=out[i+3]==0;
        });
        if (coverage && empty && empty<out.size()/4) padCutout(image,out,side);
        return;
    }
    if (!image.present()) out.resize(size_t(side)*side*4,255);
    else image.decode(side,out);
    std::array<std::array<uint8_t,256>,4> lut;
    for (unsigned i = 0; i < 256; ++i) {
        const auto v = float(i)/255;
        const float linear = adjusted(result,MaterialMap::Color,linearChannel[i]);
        for (int c = 0; c < 3; ++c) lut[c][i] = srgb(linear*result.native.factors.color[c]);
        // The working swatch shows a straight-on view. The runtime
        // samples the unmodified source and evaluates the actual angle.
        const float alpha = (result.native.expressions.baseColorRGBOnly ? 1.f : v)*
                            result.native.factors.color[3]*result.native.factors.halo;
        lut[3][i] = coverage ? unit(alpha) : 255;
    }
    size_t empty = 0;
    for (size_t i = 0; i < out.size(); i += 4) {
        for (int c = 0; c < 4; ++c) out[i+c] = lut[c][out[i+c]];
        empty += out[i+3] == 0;
    }
    if (coverage && empty && empty < out.size()/4)
        padCutout(image,out,side);
}

void finish(const Channel& image, uint32_t side, Pixels& result) {
    if (image.floating) {
        const auto& f=result.native.factors;
        image.linearPixels(side,[&](size_t i,const float* v) {
            result.surface[i+2]=unit(f.finish[0]*adjusted(result,MaterialMap::Surface,v[1]));
            result.surface[i+3]=unit(f.finish[1]*adjusted(result,MaterialMap::Surface,v[2]));
        });
        return;
    }
    std::vector<uint8_t> pixels;
    if (image.present()) image.decode(side,pixels);
    for (size_t i = 0; i < result.surface.size(); i += 4) {
        result.surface[i+2] = unit(result.native.factors.finish[0]*adjusted(result,MaterialMap::Surface,pixels.empty() ? 1.f : pixels[i+1]/255.f));
        result.surface[i+3] = unit(result.native.factors.finish[1]*adjusted(result,MaterialMap::Surface,pixels.empty() ? 1.f : pixels[i+2]/255.f));
    }
}

void specGloss(const Channel& diffuse, const Channel& reflection, uint32_t side, Pixels& result) {
    // Preserve the artist's diffuse and colored normal-incidence reflection
    // separately, including when either is a constant. Gloss is linear and
    // independent of diffuse coverage. It never premultiplies reflection.
    baseColor(diffuse,side,result);
    const auto& spec=result.native.factors.finish;
    auto& rgb=result.reflectance;
    if (reflection.floating) {
        rgb.resize(size_t(side)*side*4);
        reflection.linearPixels(side,[&](size_t i,const float* v) {
            for (int c=0;c<3;++c) rgb[i+c]=srgb(spec[c]*adjusted(result,MaterialMap::Surface,v[c]));
            result.surface[i+2]=unit(1-spec[3]*v[3]);
            result.surface[i+3]=0;
            rgb[i+3]=255;
        });
        return;
    }
    if (!reflection.present()) rgb.assign(size_t(side)*side*4,255);
    else reflection.decode(side,rgb);
    for (size_t i=0; i<rgb.size(); i+=4) {
        if (!(i&65535)) checkStop(diffuse.output.stop);
        for (int c=0; c<3; ++c) rgb[i+c]=srgb(spec[c]*adjusted(result,MaterialMap::Surface,linearChannel[rgb[i+c]]));
        result.surface[i+2]=unit(1-spec[3]*(rgb[i+3]/255.f));
        result.surface[i+3]=0; // No metallic factor in this workflow.
        rgb[i+3]=255;
    }
}

void lighting(const Channel& emission, const Channel& occlusion, uint32_t side, Pixels& result) {
    if (!emission.present() && !occlusion.present()) return;
    auto& out=result.lighting;
    if (emission.floating) {
        out.resize(size_t(side)*side*4);
        emission.linearPixels(side,[&](size_t i,const float* v) {
            for (int c=0;c<3;++c) out[i+c]=srgb(adjusted(result,MaterialMap::Emission,v[c]));
        });
    } else if (!emission.present()) out.assign(size_t(side)*side*4,255);
    else emission.decode(side,out);
    if (!emission.floating && result.native.factors.adjust[size_t(MaterialMap::Emission)]!=TextureAdjust{}) {
        for (size_t i=0;i<out.size();i+=4) {
            if (!(i&65535)) checkStop(emission.output.stop);
            for (int c=0;c<3;++c) out[i+c]=srgb(adjusted(result,MaterialMap::Emission,linearChannel[out[i+c]]));
        }
    }
    // glTF defaults to linear red. The interchange source may select
    // a different component without changing the shared image.
    const auto channel=occlusion.sampler.channel();
    if (occlusion.floating) {
        occlusion.linearPixels(side,[&](size_t i,const float* v) {
            const float scalar=channel==5 ? v[0]*.2126f+v[1]*.7152f+v[2]*.0722f : v[channel ? channel-1 : 0];
            const auto occluded=adjusted(result,MaterialMap::Occlusion,scalar);
            out[i+3]=unit(1-result.native.factors.visibility*(1-occluded));
        });
        return;
    }
    std::vector<uint8_t> visibility;
    if (occlusion.present()) occlusion.decode(side,visibility);
    const auto visibilityAt=[&](size_t i) {
        if (channel==5) return (visibility[i]*.2126f+visibility[i+1]*.7152f+visibility[i+2]*.0722f)/255.f;
        return visibility[i+(channel ? channel-1 : 0)]/255.f;
    };
    for (size_t i=0; i<out.size(); i+=4) {
        if (!(i&65535)) checkStop(emission.output.stop);
        const auto occluded=visibility.empty() ? 1.f : adjusted(result,MaterialMap::Occlusion,visibilityAt(i));
        out[i+3]=unit(1-result.native.factors.visibility*(1-occluded));
    }
}

void normals(const Channel& image, uint32_t side, Pixels& result) {
    if (image.floating) {
        image.linearPixels(side,[&](size_t i,const float* v) {
            const auto decode=[&](int c) { return 2*adjusted(result,MaterialMap::Normal,v[c])-1; };
            const auto x=decode(0)*result.native.factors.normalScale;
            const auto y=decode(1)*result.native.factors.normalScale;
            const auto z=std::max(0.f,decode(2));
            const auto scale=.5f/std::sqrt(std::max(1e-20f,x*x+y*y+z*z));
            result.surface[i]=unit(.5f+x*scale);
            result.surface[i+1]=unit(.5f-y*scale);
        });
        return;
    }
    std::vector<uint8_t> pixels;
    if (image.present()) image.decode(side,pixels);
    for (size_t i = 0; i < result.surface.size(); i += 4) {
        if (pixels.empty()) {
            result.surface[i] = result.surface[i+1] = 128;
            continue;
        }
        const auto& map=result.native.factors.adjust[size_t(MaterialMap::Normal)];
        const auto decode=[&](uint8_t value) { return 2.f*(value*map.gain+255.f*map.bias)-255.f; };
        const float x=decode(pixels[i])*result.native.factors.normalScale;
        const float y=decode(pixels[i+1])*result.native.factors.normalScale;
        const float z=std::max(0.f,decode(pixels[i+2]));
        const float scale = .5f/std::sqrt(std::max(1e-20f,x*x+y*y+z*z));
        // The standard shader stores tilt towards decreasing V.
        result.surface[i] = unit(.5f+x*scale);
        result.surface[i+1] = unit(.5f-y*scale);
    }
}
} // namespace

void bake(Builder& output, Files& files, std::span<const Paint> paints, size_t first) {
    if (output.previous && !output.imagesSeeded) {
        for (const auto& layer:output.previous->materials())
            output.retainImages(layer.data->native,false);
        output.imagesSeeded=true;
    }
    InputPlan plan;
    output.specGloss.resize(output.materials.size());
    for (size_t i=0;i<paints.size();++i)
        output.specGloss[first+i]=uint8_t(paints[i].specGloss.has_value());
    std::atomic_uint32_t reused{};
    struct Stream {
        std::once_flag ready;
        std::shared_ptr<const Pixels> pixels;
    };
    std::mutex gate;
    std::map<std::array<uint8_t,32>,Stream> streams;
    auto reserve = [&](const Digest& key) -> Stream& {
        std::lock_guard lock(gate);
        return streams[key.bytes];
    };
    auto material = [&](size_t i) {
        checkStop(output.stop);
        auto& layer = output.materials[first+i];
        if (layer.data) return;
        const auto& paint = paints[i];
        const auto size = output.size;
        std::vector<Input> images;
        images.reserve(materialMapCount+paint.expressionMaps.size());
        for (const auto* image:inputs(paint)) images.emplace_back(output,files,*image,plan,gate);
        for (const auto& image:paint.expressionMaps) images.emplace_back(output,files,image,plan,gate);
        auto& base=images[0];
        auto& mr=images[1];
        auto& normal=images[2];
        auto& emissive=images[3];
        auto& occlusion=images[4];
        layer.channels[0] = base.key(size,{paint.color[0],paint.color[1],paint.color[2],paint.color[3],
                                          paint.blend ? 2.f : 0.f,float(paint.cutoff > 0)},paint.cutoff > 0 || paint.blend);
        if (paint.specGloss) {
            // Both channels identify the workflow and its source pair.
            const auto& spec = *paint.specGloss;
            Hasher key;
            key.field("Native specular-glossiness 1");
            key.field(layer.channels[0]);
            key.field(mr.key(size,{spec.specular[0],spec.specular[1],spec.specular[2],spec.glossiness}));
            layer.channels[0] = key.finish();
            key.field("Roughness and specular reflectance");
            layer.channels[1] = key.finish();
        } else layer.channels[1] = mr.key(size,{paint.roughness,paint.metallic});
        layer.channels[2] = normal.key(size,{paint.normalScale});
        Hasher hash;
        if (!paint.expressions.empty()) {
            const auto& program=paint.expressions;
            require(program.valid() && program.images()==paint.expressionMaps.size() &&
                    (!program.rotated() || (paint.physical.mask&MaterialOptics::anisotropyBit)),
                    "Invalid expression source count or rotation");
            Hasher expression;
            expression.field("Material texture expressions 1");
            if (program.baseColorRGBOnly) expression.field("Independent opacity socket");
            expression.scalar(program.rotationChannel);
            expression.scalar(program.rotationAdjust.bias);
            expression.scalar(program.rotationAdjust.gain);
            expression.scalar(program.rotationScale);
            if (const auto& r=program.refraction;r!=RefractionInputs{}) {
                expression.field("Transmission filter and index of refraction 1");
                expression.scalar(r.mode);
                expression.scalar(r.iorChannel);
                expression.scalar(r.filterChannel);
                expression.scalar(r.iorAdjust.bias);
                expression.scalar(r.iorAdjust.gain);
                expression.scalar(r.filterAdjust.bias);
                expression.scalar(r.filterAdjust.gain);
                for (auto value:r.filter) expression.scalar(value);
            }
            std::array<bool,materialMapCount> used{};
            used[0]=program.baseColorRGBOnly;
            size_t operand=materialMapCount;
            for (const auto& step:program.steps) {
                expression.scalar(step.target);
                expression.scalar(step.encodedOp());
                expression.scalar(step.sampler.bits);
                expression.scalar(step.opacity);
                if (step.transformed()) for (float v:step.affine) expression.scalar(v);
                if (const auto& t=step.animatedPlacement) {
                    for (float v:t->offset) expression.scalar(v);
                    for (float v:t->scale) expression.scalar(v);
                    expression.scalar(t->rotation);
                }
                if (step.op==TextureStep::sample)
                    expression.field(images[operand++].key(size,{}));
                if (step.op==TextureStep::primary) {
                    require(images[step.target].source.storage!=Image::Storage::None,"Missing primary texture");
                    used[step.target]=true;
                }
            }
            const auto digest=expression.finish();
            hash.field(digest);
            for (size_t k=0;k<layer.channels.size();++k) if (used[k]) {
                Hasher change;
                change.field(layer.channels[k]);
                change.field(digest);
                layer.channels[k]=change.finish();
            }
        }
        for (size_t k=0;k<materialMapCount;++k) {
            const auto& adjust=paint.adjust[k];
            const bool modified=adjust!=TextureAdjust{};
            if (!modified && (k!=0 || paint.halo==1)) continue;
            require(!modified || images[k].source.storage!=Image::Storage::None,"Adjusted material input has no image");
            Hasher change;
            change.field("Material map adjustment 1");
            change.scalar(uint32_t(k));
            change.scalar(adjust.bias);
            change.scalar(adjust.gain);
            if (k==0) change.scalar(paint.halo);
            if (k<layer.channels.size()) {
                change.field(layer.channels[k]);
                layer.channels[k]=change.finish();
            } else hash.field(change.finish());
        }
        for (const auto& channel : layer.channels) hash.field(channel);
        hash.scalar(paint.cutoff);
        if (paint.frontOnly) hash.field("Authored front winding 1");
        if (paint.lighting() || paint.emission!=glm::vec3(0)) {
            hash.field("Emission and occlusion 1");
            hash.field(emissive.key(size,{paint.emission.x,paint.emission.y,paint.emission.z}));
            hash.field(occlusion.key(size,{paint.visibilityStrength}));
        }
        if (paint.film!=MaterialFilm{}) {
            const auto& film=paint.film;
            hash.field("Clearcoat, transmission and refraction 1");
            hash.scalar(film.coat);
            hash.scalar(film.roughness);
            hash.scalar(film.normalScale);
            hash.scalar(film.transmission);
            hash.scalar(film.ior);
        }
        if (!paint.transforms.empty()) {
            hash.field("Material-local UV mappings 1");
            hash.scalar(uint32_t(paint.transforms.size()));
            for (const auto& transform:paint.transforms) {
                hash.scalar(transform.source);
                for (auto value:transform.offset) hash.scalar(value);
                for (auto value:transform.scale) hash.scalar(value);
                hash.scalar(transform.rotation);
            }
        }
        if (paint.physical.mask) {
            hash.field("Physical material layers 1");
            hash.scalar(paint.physical.mask);
            if (paint.physical.mask&MaterialOptics::scatterBit) hash.scalar(paint.physical.scatterAnisotropy);
            if (paint.physical.mask&MaterialOptics::retroreflectionBit) hash.scalar(paint.physical.retroreflection);
            for (auto member:opticalFactors)
                for (auto value:paint.physical.*member) hash.scalar(value);
        }
        for (size_t k=0;k<scalarMapCount;++k) if (paint.scalarBindings[k].constant) {
            hash.field("Independent scalar factor 1");
            hash.scalar(uint32_t(k));
            hash.scalar(paint.scalarBindings[k].scale);
        }
        for (size_t k=size_t(MaterialMap::Coat);k<materialMapCount;++k) {
            if (images[k].source.storage==Image::Storage::None) continue;
            hash.field("Independent texture channel 1");
            hash.scalar(uint32_t(k));
            hash.field(images[k].key(size,{}));
            if (k>=size_t(MaterialMap::Roughness) && k<baseMapCount) {
                const auto& map=paint.scalarBindings[k-size_t(MaterialMap::Roughness)];
                hash.scalar(map.channel);
                hash.scalar(uint32_t(map.invert));
                hash.scalar(map.scale);
            }
        }
        // Keep default material keys unchanged. Two otherwise identical
        // layers with different optical properties must never alias.
        if (paint.profile != SurfaceProfile{}) {
            hash.scalar(uint32_t(paint.profile.model));
            hash.scalar(paint.profile.weight);
            hash.scalar(paint.profile.ior);
            hash.scalar(paint.profile.opticalDepth);
        }
        layer.origin.inputs = hash.finish();
        const auto* old = output.previous ? output.previous->material(layer.id) : nullptr;
        const bool unchanged=old && layer.origin.inputs==old->origin.inputs;
        if (output.shared) {
            const auto& known = output.shared->pixels;
            if (auto match = known.find(layer.origin.inputs.bytes); match != known.end()) {
                layer.data = match->second;
                if (unchanged) ++reused;
                return;
            }
        }
        auto& stream=reserve(layer.origin.inputs);
        std::call_once(stream.ready,[&] {
            if (unchanged) {
                {
                    std::lock_guard lock(gate);
                    output.retainImages(old->data->native,true);
                }
                stream.pixels=old->data;
                return;
            }
            auto data = std::make_shared<Pixels>();
            data->cutoff = paint.cutoff;
            data->blend = paint.blend;
            data->frontOnly = paint.frontOnly;
            data->profile = paint.profile;
            data->sampling={paint.base.sampler,paint.surface.sampler,paint.normal.sampler,
                            paint.emissive.sampler,paint.occlusion.sampler};
            data->emission=paint.emission;
            nativeImages(paint,images,*data);
            stream.pixels = std::move(data);
        });
        layer.data=stream.pixels;
        if (unchanged) ++reused;
    };
    output.run(paints.size(),material);
    // Keep this table read-only during a worker batch.
    if (output.shared) {
        for (auto& layer : std::span(output.materials).subspan(first,paints.size())) {
            const auto owner = output.shared->pixels.try_emplace(layer.origin.inputs.bytes,layer.data).first;
            layer.data = owner->second;
        }
    }
    output.stats.materialsReused += reused.load();
}

// The recipe requests a working grid for quick inspection and legacy
// streams. Full-resolution images, their sampling state and material
// factors are independent. Choose the largest requested mip that fits
// after counting geometry and unique material streams across all files.
uint32_t workingSide(uint32_t requested,uint64_t geometry,uint64_t planes) {
    auto side=requested;
    const auto available=maxCooked-std::min(maxCooked,geometry);
    while (side>4 && uint64_t(side)*side*4*planes>available)
        side=std::max(4u,side/2);
    return side;
}

void finishWorking(Builder& output) {
    if (output.specGloss.empty()) return; // A pack already contains its working layers.
    struct Job {
        const Material& layer;
        bool specular;
        std::shared_ptr<const Pixels> result;
    };
    std::vector<Job> jobs;
    std::vector<size_t> aliases;
    std::map<const Pixels*,size_t> owners;
    uint64_t planes{};
    for (const auto& layer:output.materials) {
        const auto [it,first]=owners.try_emplace(layer.data.get(),jobs.size());
        const auto i=aliases.size();
        aliases.push_back(it->second);
        if (!first) continue;
        const auto& maps=layer.data->native.maps;
        const bool specular=output.specGloss[i] || !layer.data->reflectance.empty();
        planes+=2u+unsigned(!maps[3].encoded.empty() || !maps[4].encoded.empty())+unsigned(specular);
        jobs.push_back({layer,specular,{}});
    }
    const auto side=workingSide(output.size,output.used,planes);
    const auto bytesPerLayer=size_t(side)*side*4;
    checkSize(output.used,planes*bytesPerLayer);
    output.size=side;
    FilterPlan plan(side);
    std::vector<std::array<Channel,5>> channels;
    channels.reserve(jobs.size());
    for (auto& job:jobs) {
        const auto& pixels=*job.layer.data;
        if (pixels.color.size()==bytesPerLayer) job.result=job.layer.data;
        else if (!pixels.color.empty()) output.stats.materialsReused=0;
        const auto& s=pixels.sampling;
        channels.push_back({
            Channel(output,plan,pixels.native,0,s.color,(pixels.blend || pixels.cutoff>0) &&
                    !pixels.native.expressions.baseColorRGBOnly ? Filter::Coverage : Filter::Color),
            Channel(output,plan,pixels.native,1,s.surface,job.specular ? Filter::Color : Filter::Linear),
            Channel(output,plan,pixels.native,2,s.normal,Filter::Normal),
            Channel(output,plan,pixels.native,3,s.emission,Filter::Color),
            Channel(output,plan,pixels.native,4,s.occlusion,Filter::Linear)});
    }
    const auto generate=[&](size_t i) {
        auto& job=jobs[i];
        if (job.result) return;
        const auto& layer=job.layer;
        const auto& source=*layer.data;
        const auto* old=output.previous && output.previous->textureSize()==side ?
            output.previous->material(layer.id) : nullptr;
        auto& [base,mr,normal,emissive,occlusion]=channels[i];
        auto data=std::make_shared<Pixels>();
        data->cutoff=source.cutoff;
        data->decal=source.decal;
        data->profile=source.profile;
        data->sampling=source.sampling;
        data->emission=source.emission;
        data->blend=source.blend;
        data->native=source.native;
        data->frontOnly=source.frontOnly;
        try {
            checkStop(output.stop);
            auto same=[&](size_t n) { return old && old->channels[n]==layer.channels[n]; };
            if (same(1) || same(2)) data->surface=old->data->surface;
            else data->surface.resize(bytesPerLayer);
            if (job.specular && (!same(0) || !same(1))) specGloss(base,mr,side,*data);
            else {
                if (same(0)) data->color=old->data->color;
                else baseColor(base,side,*data);
                if (job.specular) data->reflectance=old->data->reflectance;
                checkStop(output.stop);
                if (!same(1)) finish(mr,side,*data);
            }
            checkStop(output.stop);
            if (!same(2)) normals(normal,side,*data);
            lighting(emissive,occlusion,side,*data);
        } catch (const std::invalid_argument& reason) {
            if (layer.origin.files.empty()) throw;
            throw std::invalid_argument(output.sources.at(layer.origin.files.front()).path+": "+reason.what());
        }
        job.result=std::move(data);
    };
    try {
        output.run(jobs.size(),generate);
    } catch (const std::bad_alloc&) {
        if (jobs.size()<2 || !plan.scratch.stats().failures) throw;
        // The batch is quiescent. Completed layers survive a retry when
        // several parallel decodes exhausted the shared scratch budget.
        for (size_t i=0;i<jobs.size();++i) generate(i);
    }
    // Validate every texel even for channels read only by the native shader.
    for (auto& [key,stream]:output.images) if (stream.charged && !stream.decoded) {
        checkStop(output.stop);
        decodeTexture(stream.source.encoded,{},0,false,false,plan.scratch,output.stop);
        stream.decoded=true;
        ++plan.decoded;
    }
    for (size_t i=0;i<aliases.size();++i)
        output.materials[i].data=jobs[aliases[i]].result;
    output.stats.imageScratchPeak=std::max<uint64_t>(output.stats.imageScratchPeak,plan.scratch.stats().peakBytes);
    output.stats.imagesDecoded+=plan.decoded.load();
}

} // namespace cosmic::content::detail
