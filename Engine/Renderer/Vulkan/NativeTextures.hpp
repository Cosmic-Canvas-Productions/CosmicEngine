#pragma once

#include <Core/Diagnostics.hpp>
#include <Core/JobScheduler.hpp>
#include <Renderer/NativeDecode.hpp>
#include <Renderer/Renderer.hpp>
#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <cmath>
#include <exception>
#include <mutex>
#include <thread>

namespace cosmic::vk {

// Bit 20 of additionalMaterialFeatures enables linear signed and HDR
// unpacking. Ordinary geometry never needs the extra texture reads.
inline constexpr uint32_t floatTextureFeature=1u<<20;
inline uint32_t floatTextureFeatures(const NativeTextures& textures) noexcept {
    return std::ranges::any_of(textures.images,[](const auto& image) {
        return image.floating!=FloatTexture::None;
    }) ? floatTextureFeature : 0u;
}

// Bits 16..19 of additionalMaterialFeatures mirror the four call sites
// in NativeTextures.slang. Constant adjustments and filtering do not
// require a layered expression interpreter in any shader.
inline constexpr uint32_t mapProgramFeature=1u<<16, rotationProgramFeature=1u<<17,
                          iorProgramFeature=1u<<18, filterProgramFeature=1u<<19;
inline uint32_t programFeatures(const TextureExpressions& expressions) noexcept {
    static_assert(textureExpressionTargets.size()==TextureStep::filter+1);
    uint32_t mask{};
    for (const auto& step:expressions.steps) {
        if (step.target<materialMapCount) mask|=mapProgramFeature;
        else if (step.target==TextureStep::rotation) mask|=rotationProgramFeature;
        else if (step.target==TextureStep::ior) mask|=iorProgramFeature;
        else if (step.target==TextureStep::filter) mask|=filterProgramFeature;
    }
    return mask;
}

// Shader option 2708 reserves bits 8..21 for base channels, 22 for
// wide samples, 23..29 for optical layers and 30..31 for transforms
// and map operations. Option 2712 carries the remaining features.
struct NativeMaterialFeatures {
    static constexpr uint32_t transforms=1u<<22, adjustments=1u<<23;
    uint32_t maps{}, additional{};
    bool active{}, clearcoat{};
    bool operator==(const NativeMaterialFeatures&) const = default;

    // Narrowing rebuilds the two material words from a subset of layers.
    // A new directory-wide capability must survive until its scope is known.
    static constexpr bool canNarrow(uint32_t mapBits, uint32_t attributes, uint32_t extra) noexcept {
        constexpr auto knownMaps=((1u<<baseMapCount)-1u) | (MaterialOptics::allBits<<15) | transforms | adjustments;
        constexpr auto knownAttributes=16u|32u|64u|128u|(1u<<22);
        constexpr auto knownExtra=MaterialOptics::retroreflectionBit | mapProgramFeature | rotationProgramFeature |
                                  iorProgramFeature | filterProgramFeature | floatTextureFeature;
        return !(mapBits&~knownMaps) && !(attributes&~knownAttributes) && !(extra&~knownExtra);
    }

    void include(const NativeTextures::Layer& layer) noexcept {
        static_assert(baseMapCount==14 && MaterialOptics::allBits==127);
        if (!layer.active) return;
        active=true;
        clearcoat |= layer.motion.coat || layer.factors.film.coat>0;
        maps |= layer.factors.physical.shaderLayers(layer.motion.active)<<15;
        additional |= layer.factors.physical.mask&MaterialOptics::retroreflectionBit;
        additional |= programFeatures(layer.expressions);
        if (!layer.factors.transforms.empty()) maps |= transforms;
        if (layer.factors.adjusted() || layer.factors.halo!=1 || !layer.expressions.empty()) maps |= adjustments;
        for (uint32_t k=0;k<baseMapCount;++k)
            if (layer.images[k]) maps |= 1u<<k;
    }
};

enum class TransmissionLayer { None, Smooth, Rough };

// Keep smooth sheets on the fixed-function blend path. Metadata gives
// an upper bound on the roughness without decoding or retaining images.
inline TransmissionLayer transmissionLayer(const NativeTextures::Layer& layer) {
    const auto& f=layer.factors;
    if (!layer.active) return TransmissionLayer::None;
    // The film, roughness, thickness or IOR may change after pipeline
    // creation. Keep enough scene data for the roughest possible frame.
    if (layer.motion.transmission || (layer.motion.active && f.film.transmission>0))
        return TransmissionLayer::Rough;
    if (f.film.transmission<=0) return TransmissionLayer::None;
    // IOR 1 has no optical contrast. Zero is glTF's infinite-IOR
    // sentinel, so the dielectric transmits no energy at any angle.
    const bool mapped=layer.expressions.has(TextureStep::ior);
    if (f.physical.surface[2]>0 && (mapped || f.film.ior!=1)) return TransmissionLayer::Rough;
    if ((!mapped && f.film.ior==1) ||
        (!layer.specular && !(f.physical.mask&MaterialOptics::specularBit) && f.film.ior==0))
        return TransmissionLayer::Smooth;
    if (layer.images[uint32_t(MaterialMap::Roughness)] || layer.images[uint32_t(MaterialMap::Shininess)])
        return TransmissionLayer::Rough;
    float rough=f.finish[0];
    if (f.scalarBindings[0].constant) rough=f.scalarBindings[0].scale;
    else if (layer.specular)
        rough=layer.images[uint32_t(MaterialMap::Surface)] ? 1.f : 1-f.finish[3];
    return rough>.08f ? TransmissionLayer::Rough : TransmissionLayer::Smooth;
}

// Independent images and their mip chains occupy consecutive texels in
// one of two typed array textures. A page is a storage unit, never a
// resampling target. Rectangles can start in a row or cross any number
// of pages. See NativeTextures.slang for the matching address calculation.
class NativeTexturePlan {
public:
    static constexpr uint32_t side=1024, pageTexels=side*side;
    static constexpr uint32_t opticalBase=9+scalarMapCount;
    static constexpr uint32_t factorBase=opticalBase+6;
    static constexpr uint32_t mediumRow=factorBase+uint32_t(opticalFactors.size());
    static constexpr uint32_t layerRows=mediumRow+1;
    // The final lanes of row 3 are occupied by the original flags.
    static constexpr size_t mapLane(size_t slot) noexcept {
        return slot<baseMapCount ? slot : opticalBase*4+slot-baseMapCount;
    }

    // Coverage.slang reads animated factors only for the final posed
    // entries of the scene table. Multiple entries may share one layer.
    static constexpr bool unposedMaterial(uint32_t index,size_t count,size_t posed) noexcept {
        return posed<=count && index<count-posed;
    }

    // See transmittedFraction and transmissionOverlay. Without tinted
    // inputs, optical extensions or a volume, all three channels use the
    // same destination factor. Reflection and the sampled backdrop stay
    // RGB. Read the current directory so edits and raw overrides take
    // effect on the very next draw.
    static bool combineTransmission(std::span<const glm::uvec4> directory,uint32_t layer,bool dualSource) noexcept {
        if (layer>=directory.size()/layerRows) return false;
        const auto* row=directory.data()+size_t(layer)*layerRows;
        const auto flags=row[3].z;
        // A second source can carry independent RGB factors. Only slab
        // dispersion can change the shading itself between the three draws.
        if (dualSource) return (flags&1u)!=0 && !(row[mediumRow].z&MaterialOptics::dispersionBit);
        const auto color=row[4];
        return (flags&(1u|4u|8u|16u))==1u && !row[0].x && !(row[3].w>>5) &&
               !row[mediumRow].z && color.x==color.y && color.y==color.z;
    }

    struct Chain { uint32_t index; size_t bytes; };

    // GeometryUpload consumes ranges in order and can request a page
    // repeatedly across split transfers. A span lives until the caller
    // advances to the next page. Keep custom callbacks serial.
    struct Pages {
        std::vector<Chain> chains;
        uint64_t texels{};
        uint32_t count() const { return uint32_t((texels+pageTexels-1)/pageTexels); }
        size_t decodedBytes() const noexcept { return image.capacity(); }
        std::span<const std::byte> read(const NativeTextures& source,uint32_t page) {
            if (failure) std::rethrow_exception(failure);
            if (page>=count() || (page!=current && page!=current+1u))
                throw std::logic_error("Native texture upload is out of order");
            if (page!=current) {
                buffer.resize(pageTexels*4);
                direct=false;
                size_t used{};
                while (used<buffer.size()) {
                    if (offset==image.size()) {
                        if (next==chains.size()) break;
                        try { decode(source); }
                        catch (...) {
                            // This page may already contain the end of
                            // an earlier chain. Never expose a partial page
                            // or repeat an arbitrary callback after failure.
                            failure=std::current_exception();
                            releaseDecode();
                            throw;
                        }
                        offset=0;
                    }
                    // GeometryUpload copies this span to mapped staging
                    // before advancing. Only assemble pages straddling a
                    // decode boundary and the independently held last page.
                    if (!used && page+1<count() && image.size()-offset>=buffer.size()) {
                        direct=true;
                        offset+=buffer.size();
                        break;
                    }
                    const auto n=std::min(buffer.size()-used,image.size()-offset);
                    std::memcpy(buffer.data()+used,image.data()+offset,n);
                    offset+=n;
                    used+=n;
                }
                if (!direct) std::fill(buffer.begin()+used,buffer.end(),uint8_t(0));
                current=page;
                // A split transfer can request the final page again.
                // Only its copy in buffer must survive into the next bank.
                if (current+1==count()) releaseDecode();
            }
            if (direct) return std::as_bytes(std::span(image).subspan(offset-buffer.size(),buffer.size()));
            return std::as_bytes(std::span(buffer));
        }
    private:
        static constexpr size_t window=64u<<20;
        std::vector<uint8_t> image,buffer;
        std::shared_ptr<JobScheduler> team;
        std::exception_ptr failure;
        size_t next{},offset{},serialUntil{};
        uint32_t current=UINT32_MAX;
        bool direct{};

        // Simultaneous uploads share a bounded set of helpers. Do not
        // retain threads after the last active decode bank is consumed.
        static std::shared_ptr<JobScheduler> acquireTeam(unsigned lanes) {
            static std::mutex gate;
            static std::weak_ptr<JobScheduler> active;
            std::lock_guard lock(gate);
            auto result=active.lock();
            if (!result) {
                result=std::make_shared<JobScheduler>(lanes);
                active=result;
            }
            return result;
        }

        void releaseDecode() {
            std::vector<uint8_t>().swap(image);
            offset=0;
            team.reset();
        }

        void resizeImage(size_t bytes) {
            // The previous chain is fully consumed. Avoid overlapping two
            // large allocations during growth or pinning a large plane for
            // subsequent small chains. Equal-sized images reuse storage.
            if (image.capacity()<bytes || (image.capacity()>window && image.capacity()!=bytes))
                std::vector<uint8_t>().swap(image);
            image.resize(bytes);
        }

        void decode(const NativeTextures& source) {
            // Only independent, retryable content codecs may run together.
            // Bound their combined output and codec scratch separately.
            // Larger individual images still use the full serial path.
            constexpr size_t scratchBytes=96u<<20;
            constexpr unsigned maxJobs=8;
            static const unsigned lanes=std::clamp(std::thread::hardware_concurrency(),1u,maxJobs);
            struct Job {
                const IndependentDecode* decoder;
                size_t start,bytes;
            };
            std::array<Job,maxJobs> jobs;
            size_t count{},bytes{};
            if (next>=serialUntil && lanes>1) {
                while (count<lanes && next+count<chains.size()) {
                    const auto chain=chains[next+count];
                    if (chain.bytes>window-bytes) break;
                    const auto* decoder=source.images.at(chain.index).decode.target<IndependentDecode>();
                    if (!decoder) break;
                    jobs[count++]={decoder,bytes,chain.bytes};
                    bytes+=chain.bytes;
                }
            }
            if (count>1 && bytes>=(256u<<10)) {
                try {
                    if (!team) team=acquireTeam(lanes);
                    resizeImage(bytes);
                    TrackingResource scratch(scratchBytes,std::pmr::new_delete_resource());
                    const auto result=team->parallelFor(count,[&](size_t i,const JobContext&) {
                        const auto& job=jobs[i];
                        job.decoder->read(std::span(image).subspan(job.start,job.bytes),scratch);
                    });
                    if (result==JobResult::Complete) {
                        next+=count;
                        return;
                    }
                } catch (const std::bad_alloc&) {
                    // The scheduler joins siblings before rethrowing.
                }
                // Scratch exhaustion or admission pressure. Discard
                // partial output and retry one image at a time.
                serialUntil=next+count;
                std::vector<uint8_t>().swap(image);
            }
            const auto chain=chains[next];
            resizeImage(chain.bytes);
            source.images.at(chain.index).decode(image);
            ++next;
        }
    };

    std::array<std::shared_ptr<Pages>,2> planes{std::make_shared<Pages>(),std::make_shared<Pages>()};
    std::vector<glm::uvec4> directory;
    std::vector<uint32_t> offsets;
    std::vector<uint32_t> poseTransforms;

    NativeTexturePlan(const NativeTextures& source,uint32_t layers,uint32_t maxPages,uint32_t storageRange) {
        static_assert(baseMapCount==14 && physicalMapCount==11 && scalarMapCount==5 && layerRows==27);
        if (!layers || source.layers.size()!=layers || layers>maxMaterialSources)
            throw std::invalid_argument("Invalid native texture layer count");
        poseTransforms.resize(layers);
        uint64_t imageCapacity=uint64_t(layers)*materialMapCount;
        for (const auto& layer:source.layers) {
            if (!layer.expressions.valid() || (!layer.active && !layer.expressions.empty()) ||
                (layer.expressions.rotated() && !(layer.factors.physical.mask&MaterialOptics::anisotropyBit)) ||
                layer.expressionImages.size()!=layer.expressions.images())
                throw std::invalid_argument("Invalid native texture program");
            imageCapacity+=layer.expressionImages.size();
        }
        // Every texture needs at least one mip record. Reject oversized
        // directories before allocating any source-dependent arrays.
        if (source.images.size()>imageCapacity ||
            (size_t(layers)*layerRows+source.images.size())*sizeof(glm::uvec4)>storageRange)
            throw std::invalid_argument("Invalid native image count");
        directory.resize(size_t(layers)*layerRows,glm::uvec4{0});
        offsets.resize(source.images.size()+1);
        // Pack by descending cell count. Two- and four-cell samples
        // stay aligned and never cross a row or a page.
        for (uint32_t stride:{4u,2u,1u}) for (size_t i=0;i<source.images.size();++i) {
            const auto& image=source.images[i];
            if (stride!=image.cells()) continue;
            if (image.floating>FloatTexture::Rgba32 || (image.floating!=FloatTexture::None && !image.wide))
                throw std::invalid_argument("Invalid native floating texture layout");
            const auto flags=(image.wide ? 0x80000000u : 0u)|(uint32_t(image.floating)<<29);
            uint32_t w=image.width,h=image.height;
            if (!w || !h || w>16384 || h>16384 || uint64_t(w)*h>64u*1024u*1024u || !image.decode)
                throw std::invalid_argument("Invalid native texture source");
            auto& plane=*planes[image.srgb && !image.wide ? 1 : 0];
            const auto first=plane.texels;
            const auto levels=uint32_t(std::bit_width(std::max(w,h)));
            if ((directory.size()+levels)*sizeof(glm::uvec4)>storageRange)
                throw std::length_error("Native image directory exceeds device storage range");
            offsets[i+1]=uint32_t(directory.size());
            for (uint32_t m=0;m<levels;++m) {
                if (plane.texels+uint64_t(w)*h*stride>uint64_t(std::min(4096u,maxPages))*pageTexels)
                    throw std::length_error("Native texture pages exceed the device array limit");
                directory.emplace_back(w,h,uint32_t(plane.texels/stride),levels|flags);
                plane.texels+=uint64_t(w)*h*stride;
                w=std::max(1u,w>>1);
                h=std::max(1u,h>>1);
            }
            plane.chains.push_back({uint32_t(i),size_t(plane.texels-first)*4});
        }
        // Slot counts stay fixed for normal materials. Only mapped
        // finishes need rows beyond the shared mip directory.
        size_t rows=directory.size();
        for (const auto& layer:source.layers) if (layer.active) {
            const auto& f=layer.factors;
            if (f.transforms.size()>maxTextureCoordinates)
                throw std::invalid_argument("Invalid native UV count");
            rows+=f.transforms.size()*2;
            if (f.adjusted()) rows+=(materialMapCount+1)/2;
            uint32_t previous=UINT32_MAX;
            for (const auto& step:layer.expressions.steps) {
                rows+=1+(step.target!=previous)+(step.animatedPlacement ? 4u : 2u*step.transformed());
                previous=step.target;
            }
            if (layer.expressions.extended()) rows+=3;
            if (layer.expressions.rotated()) ++rows;
        }
        if (rows*sizeof(glm::uvec4)>storageRange || rows>(1u<<27))
            throw std::length_error("Native material directory exceeds device storage range");
        directory.reserve(rows);
        const auto bits=[](float v){return std::bit_cast<uint32_t>(v);};
        for (size_t i=0;i<layers;++i) {
            const auto& layer=source.layers[i];
            if (!layer.active) continue;
            const auto& f=layer.factors;
            const auto& film=f.film;
            if (!f.valid() || (f.physical.mask && layer.specular))
                throw std::invalid_argument("Invalid native material factors");
            auto* row=directory.data()+layerRows*i;
            for (size_t k=0;k<layer.images.size();++k) {
                const auto id=layer.images[k];
                if (k>=baseMapCount) {
                    const auto channel=k-baseMapCount;
                    if (id ? !(f.physical.mask&MaterialOptics::owners[channel]) : bool(f.physical.samplers[channel].bits))
                        throw std::invalid_argument("Invalid native material extension map");
                }
                if (!id) {
                    if (f.adjust[k]!=TextureAdjust{})
                        throw std::invalid_argument("Texture adjustment has no source image");
                    continue;
                }
                const auto selector=k>=baseMapCount ? f.physical.samplers[k-baseMapCount].channel() : 0u;
                const bool color=colorMap(MaterialMap(k),layer.specular,selector);
                if (id>=offsets.size() || color!=source.images[id-1].srgb)
                    throw std::invalid_argument("Native image reference or transfer function mismatch");
                const auto lane=mapLane(k);
                row[lane/4][int(lane%4)]=offsets[id];
            }
            row[3].z=1u | (uint32_t(layer.alpha)<<1) | (uint32_t(layer.specular)<<2);
            // Bits 8..12 contain the UV binding count.
            if (layer.expressions.baseColorRGBOnly) row[3].z|=1u<<13;
            // The 11 addresses and samplers each leave one lane for the
            // optional UV table and dissolve. Other metadata follows
            // the two material properties in the last row.
            row[mediumRow]={bits(f.physical.scatterAnisotropy),bits(f.physical.retroreflection),f.physical.mask,0u};
            if (!f.transforms.empty()) {
                row[3].z|=32u|(uint32_t(f.transforms.size())<<8);
                row[opticalBase+2].w=uint32_t(directory.size());
                for (const auto& t:f.transforms) {
                    directory.emplace_back(t.source,bits(t.offset[0]),bits(t.offset[1]),0u);
                    directory.emplace_back(bits(std::cos(t.rotation)),bits(std::sin(t.rotation)),
                                           bits(t.scale[0]),bits(t.scale[1]));
                }
            }
            if (f.adjusted()) {
                row[3].z|=64u;
                row[mediumRow].w=uint32_t(directory.size());
                for (size_t j=0;j<materialMapCount;j+=2) {
                    const auto second=j+1<materialMapCount ? f.adjust[j+1] : TextureAdjust{};
                    directory.emplace_back(bits(f.adjust[j].bias),bits(f.adjust[j].gain),
                                           bits(second.bias),bits(second.gain));
                }

            }
            if (f.halo!=1) {
                if (!layer.alpha) throw std::invalid_argument("Dissolve requires transparency");
                row[3].z|=128u;
                row[opticalBase+5].w=bits(f.halo);
            }
            for (size_t k=0;k<physicalMapCount;++k)
                row[opticalBase+3+k/4][int(k%4)]=f.physical.samplers[k].bits;
            for (size_t k=0;k<opticalFactors.size();++k)
                row[factorBase+k]=std::bit_cast<glm::uvec4>(f.physical.*opticalFactors[k]);
            row[4]=std::bit_cast<glm::uvec4>(f.color);
            row[5]=std::bit_cast<glm::uvec4>(f.finish);
            row[6]={bits(f.normalScale),bits(f.visibility),bits(film.coat),bits(film.roughness)};
            row[7]={bits(film.normalScale),bits(film.transmission),bits(film.ior),uint32_t(transmissionLayer(layer))};
            row[8]={film.strengthMap.bits,film.roughnessMap.bits,film.normalMap.bits,film.transmissionMap.bits};
            for (size_t k=0;k<scalarMapCount;++k) {
                const auto& map=f.scalarBindings[k];
                if (map.constant) row[3].w|=uint32_t(1u<<k);
                row[9+k]={map.sampler.bits,map.channel,uint32_t(map.invert),bits(map.scale)};
            }
            // Tag only compound addresses. A primary input inherits the
            // socket sampler, including channel and frame overrides. Every
            // other leaf supplies its own UV, wrap, filter and mip chain.
            const auto& program=layer.expressions;
            // The five lowest bits still identify constant scalar sockets.
            // A nonzero upper address points to three rows shared by the
            // optional rotation, refractive index and transmission filter.
            const auto extensions=uint32_t(directory.size());
            const auto& r=program.refraction;
            if (program.extended()) {
                row[3].w|=extensions<<5;
                directory.emplace_back(0,0,0,r.mode|(r.iorChannel<<8)|(r.filterChannel<<16));
                // A finite gain and bias may add past FP32 range even
                // for unit input. Pre-scale the pair together, keeping
                // the same exponent for normalization after tinting. This
                // also prevents shader optimizers from factoring the
                // common scale out of the multiply and add.
                const auto filterScale=std::max(std::abs(r.filterAdjust.bias),std::abs(r.filterAdjust.gain))>
                                       0x1p64f ? 0x1p-64f : 1.f;
                directory.emplace_back(bits(r.filter[0]),bits(r.filter[1]),bits(r.filter[2]),bits(filterScale));
                directory.emplace_back(bits(r.iorAdjust.bias),bits(r.iorAdjust.gain),
                                       bits(r.filterAdjust.bias*filterScale),bits(r.filterAdjust.gain*filterScale));
            }
            size_t operand{};
            uint32_t nextPlacement=uint32_t(f.transforms.size());
            for (size_t at=0;at<program.steps.size();) {
                const auto first=at;
                const auto target=program.steps[at].target;
                const auto start=uint32_t(directory.size());
                directory.emplace_back(0u);
                const bool rotation=target==TextureStep::rotation;
                const auto selector=target>=baseMapCount && target<materialMapCount
                    ? f.physical.samplers[target-baseMapCount].channel() : 0u;
                const bool color=target<materialMapCount ? colorMap(MaterialMap(target),layer.specular,selector) :
                    target==TextureStep::filter && !r.filterChannel;
                if (target>=materialMapCount) directory[extensions][int(target-materialMapCount)]=start;
                else {
                    const auto lane=mapLane(target);
                    row[lane/4][int(lane%4)]=start|0x80000000u;
                }
                while (at<program.steps.size() && program.steps[at].target==target) {
                    const auto& step=program.steps[at++];
                    if (step.op==TextureStep::sample || step.op==TextureStep::primary) {
                        const bool primary=step.op==TextureStep::primary;
                        const auto id=primary ? layer.images[target] : layer.expressionImages[operand++];
                        if (!id || id>=offsets.size() || color!=source.images[id-1].srgb)
                            throw std::invalid_argument("Invalid texture program image or transfer function");
                        directory.emplace_back(0,offsets[id],primary ? UINT32_MAX : step.sampler.bits,0);
                    } else {
                        if ((step.op&31u)==7) directory[start].y=1; // stochastic dissolve
                        directory.emplace_back(step.op,0,0,bits(step.opacity));
                    }
                }
                directory[start].x=uint32_t(directory.size())-start-1;
                if (rotation) directory.emplace_back(program.rotationChannel,bits(program.rotationAdjust.bias),
                                                    bits(program.rotationAdjust.gain),bits(program.rotationScale));
                // Matrices follow the contiguous operation range and angle
                // controls. Zero keeps a sample on the direct UV path.
                for (auto k=first;k<at;++k) {
                    const auto& leaf=program.steps[k];
                    if (!leaf.transformed() && !leaf.animatedPlacement) continue;
                    directory[start+1+(k-first)].w=uint32_t(directory.size());
                    // A non-animated scene reads the composed rest matrix.
                    // The fourth word identifies the controller row for a
                    // keyed leaf, followed by its independent post-transform.
                    const auto m=leaf.restAffine();
                    const auto pose=leaf.animatedPlacement ? ++nextPlacement : 0u;
                    directory.emplace_back(bits(m[0]),bits(m[1]),bits(m[2]),pose);
                    directory.emplace_back(bits(m[3]),bits(m[4]),bits(m[5]),0);
                    if (pose) {
                        const auto& a=leaf.affine;
                        directory.emplace_back(bits(a[0]),bits(a[1]),bits(a[2]),0);
                        directory.emplace_back(bits(a[3]),bits(a[4]),bits(a[5]),0);
                    }
                }
            }
            poseTransforms[i]=nextPlacement;
        }
        if (directory.size()!=rows) throw std::logic_error("Incorrect native directory length");
    }
};
} // namespace cosmic::vk
