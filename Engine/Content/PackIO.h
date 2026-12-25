#pragma once

#include "Detail.h"
#include "Images.h"
#include <set>
#include <tuple>
#include "StreamDetail.h"
#include <Core/Utf8.h>

namespace cosmic::content::detail::pack {
// Little endian. The only arrays copied directly are explicitly sized
// scalar streams and the tightly packed vertex, section and chart formats.
inline constexpr std::array<uint8_t,8> magic{'C','O','S','P','A','C','K',2};
inline constexpr uint8_t sharedFormat = 3;
inline constexpr uint8_t surfaceFormat = 4;
inline constexpr uint8_t lightingFormat = 5;
inline constexpr uint8_t vertexColorFormat = 6;
// Version 7 adds one optional length-prefixed specular RGB texture
// after the lighting plane. Earlier revisions keep their byte layout.
inline constexpr uint8_t reflectanceFormat = 7;
// V8 keeps the v7 materials. With charts enabled, each physical mesh
// stores its local f32 density after colors and before pages and texels.
// Aliases inherit their owner's density. The global rate remains in metres.
inline constexpr uint8_t chartScaleFormat = 8;
// V9 keeps the v8 mesh layout. Each physical material appends the
// source sampling factors and one length-prefixed PNG/JPEG per map.
// Resolve dimensions from the image header. Never trust a second size.
inline constexpr uint8_t nativeFormat = 9;
// V10 adds two optional mesh arrays after colors, additional sampler
// coordinate indices and front-face coverage in material flags.
inline constexpr uint8_t attributeFormat = 10;
// V11 preserves V10 meshes and factors. The catalog prefix additionally
// identifies shared encoded pages. Inline native counts become image IDs.
inline constexpr uint8_t imageFormat = 11;
// V12 and V13 append optical layers to all material headers. V12 keeps
// images inline. V13 shares encoded pages in the catalog like V11.
inline constexpr uint8_t opticalFormat=12, opticalImageFormat=13;
// V14 and V15 extend V12 and V13 with a topology array after the
// mesh attributes. An empty array on a page denotes triangles only.
inline constexpr uint8_t topologyFormat=14, topologyImageFormat=15;
// V16 and V17 append material-local UV transforms and per-map value
// adjustments to V14 and V15. The fixed header size lets the pager
// verify byte budgets without reading every material page on open.
inline constexpr uint8_t mappingFormat=16, mappingImageFormat=17;
// V18/19 retain auxiliary vertex streams and morph targets in mesh
// pages. The corresponding physical index rows also price those bytes.
inline constexpr uint8_t channelFormat=18, channelImageFormat=19;
// V20/21 append independently sampled material operands and a checked
// program table in the catalog prefix. Older files keep their layouts.
inline constexpr uint8_t expressionFormat=20, expressionImageFormat=21;
// V22/23 retain the expression directory and add a single phase
// anisotropy factor to every physical material header.
inline constexpr uint8_t scatterFormat=22, scatterImageFormat=23;
// V24/25 add an independent retroreflection map, sampler, coordinate,
// adjustment and scalar. Preserve V12–23 socket numbers on the wire,
// including expression operands that followed the old last image.
inline constexpr uint8_t retroFormat=24, retroImageFormat=25;
// V26/27 add scene-level image lights and their indexed page ranges.
inline constexpr uint8_t lightFormat=26, lightImageFormat=27;
static_assert(sizeof(MeshTopology)==4);
static_assert(sizeof(glm::vec2)==8 && std::is_trivially_copyable_v<glm::vec2>);
static_assert(baseMapCount==14 && scalarMapCount==5 && materialMapCount==25 && opticalFactors.size()==6);
static_assert(sizeof(glm::vec4)==16 && std::is_trivially_copyable_v<glm::vec4>);
inline constexpr uint64_t maxPack = LoadStats::resourceCapacity+maxCharts+128*MiB;
static_assert(std::is_trivially_copyable_v<Vertex> && sizeof(float) == 4 &&
              offsetof(Vertex,normal) == 12 && offsetof(Vertex,uv) == 24 && offsetof(Vertex,uv1) == 32);
static_assert(std::is_trivially_copyable_v<SurfaceAtlas::Range> && sizeof(SurfaceAtlas::Range) == 24 &&
              offsetof(SurfaceAtlas::Range,density) == 8 && offsetof(SurfaceAtlas::Range,projection) == 12 &&
              offsetof(SurfaceAtlas::Range,samples) == 16 && offsetof(SurfaceAtlas::Range,count) == 20);

struct Writer {
    std::ostream& out;
    const std::stop_token& stop;
    Hasher h;
    uint64_t length{};
    // Only indexed exports compute page checksums. Existing cache and
    // shipping pack bytes and their global checksum are unchanged.
    std::optional<Hasher> page;
    uint64_t offset{};
    void beginPage() {
        page.emplace();
        offset=length;
    }
    void endPage(std::vector<StreamRange>& ranges) {
        ranges.push_back({offset,length-offset,page->finish()});
        page.reset();
    }

    void raw(const void* data, size_t count) {
        require(count <= maxPack-length-32,"Content pack exceeds size limit");
        if (!count) return;
        length += count;
        auto* next = static_cast<const char*>(data);
        while (count) {
            checkStop(stop);
            const auto part = std::min<size_t>(MiB,count);
            out.write(next,std::streamsize(part));
            if (!out) throw std::runtime_error("Cannot write content pack");
            h.raw(next,part);
            if (page) page->raw(next,part);
            count -= part;
            next += part;
        }
    }
    void u32(uint32_t n) { raw(&n,4); }
    void u64(uint64_t n) { raw(&n,8); }
    void f32(float value) { raw(&value,4); }
    void digest(const Digest& id) { raw(id.bytes.data(),32); }
    void text(std::string_view value) {
        u32(uint32_t(value.size()));
        raw(value.data(),value.size());
    }
    template<class T> void array(const std::vector<T>& values) {
        u32(uint32_t(values.size()));
        raw(values.data(),values.size()*sizeof(T));
    }
    void origin(const Provenance& value) {
        array(value.files);
        digest(value.inputs);
    }
};

struct Reader {
    std::ifstream in;
    size_t left;
    Hasher hash;
    std::stop_token stop;
    size_t edgesLeft = maxEdges;
    size_t chartBytesLeft = maxCharts;
    uint64_t arrayAllowance=UINT64_MAX;

    Reader(const fs::path& path, size_t length, std::stop_token cancel)
        : in(path,std::ios::binary), left(length-32), stop(cancel) {
        if (!in) throw std::runtime_error("Cannot open content pack");
    }
    void raw(void* destination, size_t count) {
        require(count <= left,"Truncated content pack");
        auto* next = static_cast<char*>(destination);
        while (count) {
            checkStop(stop);
            const auto part = std::min<size_t>(MiB,count);
            if (!in.read(next,std::streamsize(part))) throw std::runtime_error("Incomplete content pack");
            hash.raw(next,part);
            count -= part;
            left -= part;
            next += part;
        }
    }
    uint32_t u32() { uint32_t v{}; raw(&v,4); return v; }
    uint64_t u64() { uint64_t v{}; raw(&v,8); return v; }
    float f32() { float v{}; raw(&v,4); return v; }
    float chartRate() {
        const auto value = f32();
        require(value > 0 && std::isnormal(value),"Invalid mesh-local chart density");
        return value;
    }
    Digest digest() { Digest id{}; raw(id.bytes.data(),32); return id; }
    std::string text(size_t maximum) {
        const auto size = u32();
        require(size && size <= maximum && size <= left,"Invalid content string length");
        std::string value(size,'\0');
        raw(value.data(),size);
        require(validUtf8(value),"Invalid content string");
        return value;
    }
    template<class T> void array(std::vector<T>& values, size_t maximum, uint64_t* budget = nullptr,
                                 bool optional = false) {
        const auto count = u32();
        const auto size = count*sizeof(T);
        require((count || optional) && count <= maximum && size <= left,"Invalid content array size");
        if (budget) checkSize(*budget,size);
        require(size<=arrayAllowance,"Content array exceeds the reserved payload");
        arrayAllowance-=size;
        values.resize(count);
        raw(values.data(),size);
    }
    void origin(Provenance& value, size_t files) {
        require(edgesLeft > 1,"Excessive packed dependencies");
        array(value.files,std::min(files,edgesLeft-1));
        edgesLeft -= value.files.size()+1; // One implicit edge to the recipe.
        value.inputs = digest();
    }
    void charts(SurfaceAtlas& value, size_t sections) {
        value.pages = u32();
        value.texels = u32();
        array(value.ranges,std::min(sections,chartBytesLeft/sizeof(SurfaceAtlas::Range)));
        chartBytesLeft -= value.ranges.size()*sizeof(SurfaceAtlas::Range);
        array(value.words,chartBytesLeft/sizeof(uint32_t));
        chartBytesLeft -= value.words.size()*sizeof(uint32_t);
    }
    // A verified directory has already bounded the interval. Reset the
    // reader's counter to contain malformed array lengths within one page.
    void select(const StreamRange& range,uint64_t payload) {
        checkStop(stop);
        require(bool(in.seekg(std::streamoff(range.offset))),"Cannot seek to content page");
        left=range.size;
        arrayAllowance=payload;
        chartBytesLeft=maxCharts;
        hash=Hasher{};
    }
    void finishPage(const StreamRange& range) {
        require(left==0 && hash.finish()==range.digest,"Content page checksum or length mismatch");
    }
    Digest probe() {
        Digest footer{};
        require(in.seekg(std::streamoff(left)) && in.read(reinterpret_cast<char*>(footer.bytes.data()),32) &&
                in.seekg(0),"Incomplete content pack");
        return footer;
    }
    Digest verify() {
        Digest footer{};
        require(!left && in.read(reinterpret_cast<char*>(footer.bytes.data()),32) &&
                in.peek() == std::char_traits<char>::eof() && !in.bad() && footer == hash.finish(),
                "Content pack checksum or length mismatch");
        return footer;
    }
    void verifyPrevious(const Digest& expected) {
        const auto capacity = std::min<size_t>(left,MiB);
        auto buffer = std::make_unique_for_overwrite<char[]>(capacity);
        while (left) raw(buffer.get(),std::min(left,capacity));
        require(verify() == expected,"Content pack changed while reading");
    }
};

inline void readAttributes(Reader& reader,Geometry& mesh,bool optics,bool mappings,uint64_t* budget=nullptr) {
    reader.array(mesh.tangents,mesh.vertices.size(),budget,true);
    const auto streams=mappings ? maxVertexTextureCoordinates : MaterialLayout{optics}.slots();
    reader.array(mesh.additionalUV,mesh.vertices.size()*(streams-2),budget,true);
}

// Expression metadata belongs to the checksummed catalog prefix. A
// streaming reader can therefore account for each page and its exact
// image-reference count before loading any material payload.
// Earlier directories never used the high count bit. Preserve their bytes
// and frame the optional ten-word optical controls independently of images.
inline constexpr uint32_t refractionRecord=1u<<31;
inline constexpr uint32_t rgbOnlyRecord=1u<<30;
inline void writeExpressions(Writer& writer,std::span<const Material> materials,bool retro) {
    uint32_t rows{};
    for (const auto& layer:materials) if (layer.storage.slot==rows) ++rows;
    writer.u32(rows);
    uint32_t next{};
    for (const auto& layer:materials) {
        if (layer.storage.slot!=next) continue;
        ++next;
        const auto& program=layer.data->native.expressions;
        require(program.valid(),"Invalid material texture expression");
        const auto& r=program.refraction;
        writer.u32(uint32_t(program.steps.size())|(r!=RefractionInputs{} ? refractionRecord : 0u)|
                   (program.baseColorRGBOnly ? rgbOnlyRecord : 0u));
        if (program.empty()) continue;
        writer.u32(program.rotationChannel);
        writer.f32(program.rotationAdjust.bias);
        writer.f32(program.rotationAdjust.gain);
        writer.f32(program.rotationScale);
        if (r!=RefractionInputs{}) {
            writer.u32(r.mode);
            writer.u32(r.iorChannel);
            writer.u32(r.filterChannel);
            writer.f32(r.iorAdjust.bias);
            writer.f32(r.iorAdjust.gain);
            writer.f32(r.filterAdjust.bias);
            writer.f32(r.filterAdjust.gain);
            for (float v:r.filter) writer.f32(v);
        }
        for (const auto& step:program.steps) {
            writer.u32(!retro && step.target>=materialMapCount ? step.target-1 : step.target);
            writer.u32(step.encodedOp());
            writer.u32(step.sampler.bits);
            writer.f32(step.opacity);
            if (step.transformed()) for (float v:step.affine) writer.f32(v);
            if (const auto& t=step.animatedPlacement) {
                for (float v:t->offset) writer.f32(v);
                for (float v:t->scale) writer.f32(v);
                writer.f32(t->rotation);
            }
        }
    }
}

inline std::vector<TextureExpressions> readExpressions(Reader& reader,bool required,bool retro,bool allowEmpty) {
    const auto layers=reader.u32();
    // An environment can be the sole resident asset in V26. Its light
    // table is mandatory, and both readers still require an exact match
    // between expression rows and physical materials after resolving aliases.
    require((layers || allowEmpty) && layers<=maxMaterials && 4ull*layers<=reader.left,
            "Invalid texture expression directory");
    std::vector<TextureExpressions> programs(layers);
    uint64_t total{};
    for (auto& program:programs) {
        const auto entry=reader.u32();
        if (!entry) continue;
        const auto count=entry&~(refractionRecord|rgbOnlyRecord);
        const bool refraction=bool(entry&refractionRecord);
        program.baseColorRGBOnly=bool(entry&rgbOnlyRecord);
        total+=count+uint64_t(refraction)+uint64_t(program.baseColorRGBOnly);
        require(count<=TextureExpressions::maxSteps && total<=maxEdges &&
                16ull*(count+1)+(refraction ? 40 : 0)<=reader.left,
                "Invalid material texture expression size");
        program.rotationChannel=reader.u32();
        program.rotationAdjust={reader.f32(),reader.f32()};
        program.rotationScale=reader.f32();
        if (refraction) {
            auto& r=program.refraction;
            r.mode=reader.u32();
            r.iorChannel=reader.u32();
            r.filterChannel=reader.u32();
            r.iorAdjust={reader.f32(),reader.f32()};
            r.filterAdjust={reader.f32(),reader.f32()};
            for (auto& v:r.filter) v=reader.f32();
            require(r!=RefractionInputs{},"Redundant refraction record");
        }
        program.steps.resize(count);
        for (auto& step:program.steps) {
            step.target=reader.u32();
            if (!retro && step.target>=previousMapCount) {
                require(step.target<previousMapCount+3,"Invalid legacy texture target");
                ++step.target;
            }
            step.op=reader.u32();
            step.sampler.bits=reader.u32();
            step.opacity=reader.f32();
            const bool placement=(step.op&TextureStep::placementFlag)!=0;
            step.op&=~TextureStep::placementFlag;
            if (step.op&TextureStep::affineFlag) {
                step.op^=TextureStep::affineFlag;
                require(step.op==TextureStep::sample,"Unexpected affine on a texture operation");
                for (auto& v:step.affine) v=reader.f32();
                require(step.transformed(),"Redundant texture expression affine");
            }
            if (placement) {
                require(step.op==TextureStep::sample && step.direct(),"Invalid animated texture placement");
                auto& t=step.animatedPlacement.emplace();
                t.source=step.vertexStream();
                for (auto& v:t.offset) v=reader.f32();
                for (auto& v:t.scale) v=reader.f32();
                t.rotation=reader.f32();
            }
        }
        require(program.valid(),"Invalid material texture expression");
    }
    // V20/21 exist only to carry map programs. V22/23 retain the
    // per-page directory even for a material with scalar scattering alone.
    require(!required || total,"Missing material texture expressions");
    return programs;
}

// Assign dense image IDs in physical layer and map order, independent of
// worker completion or pointer order. Unique-only libraries keep their
// original inline layout, including old packs with distinct equal bytes.
struct ImageIndex {
    std::vector<ImageRefs> bindings;
    std::vector<const EncodedImage*> pages;

    explicit ImageIndex(std::span<const Material> materials) {
        std::unordered_map<const uint8_t*,uint32_t> ids;
        bool shared{};
        for (const auto& layer:materials) {
            if (layer.storage.slot!=bindings.size()) continue;
            auto& refs=bindings.emplace_back(layer.data->native.maps.size());
            for (size_t i=0;i<refs.size();++i) {
                const auto& image=layer.data->native.maps[i].encoded;
                if (image.empty()) continue;
                const auto [where,added]=ids.try_emplace(image.data(),uint32_t(pages.size()+1));
                if (added) pages.push_back(&image);
                else shared=true;
                refs[i]=where->second;
            }
        }
        if (!shared) {
            pages.clear();
            bindings.clear();
        }
    }

    void writeDirectory(Writer& writer,MaterialLayout layout) const {
        writer.u32(uint32_t(bindings.size()));
        writer.u32(uint32_t(pages.size()));
        for (const auto* page:pages) {
            writer.u32(uint32_t(page->size()));
            writer.digest(page->digest());
        }
        for (const auto& refs:bindings) {
            for (auto id:std::span(refs).first(layout.slots())) writer.u32(id);
            for (auto id:std::span(refs).subspan(materialMapCount)) writer.u32(id);
        }
    }
};

// Ordered cubemap faces follow the material image pages. Ranges are
// reconstructed from checked lengths, never from untrusted file offsets.
inline void writeLights(Writer& writer,std::span<const ImageLight> entries) {
    writer.u32(uint32_t(entries.size()));
    for (const auto& entry:entries) {
        writer.u64(entry.id);
        writer.raw(&entry.header,sizeof(entry.header));
        writer.digest(entry.digest);
        for (const auto& face:entry.faces) {
            writer.u32(uint32_t(face.encoded.size()));
            writer.digest(face.encoded.digest());
        }
    }
}

using LightPages=std::vector<std::vector<StreamRange>>;
inline LightPages readLights(Reader& reader,std::vector<ImageLight>& lights) {
    const auto count=reader.u32();
    require(count && count<=maxFiles &&
            count*(8+sizeof(Environment::Header)+32+36*6)<=reader.left,"Invalid image light count");
    lights.resize(count);
    LightPages pages(count);
    std::set<scene::AssetId> ids;
    uint64_t payload{};
    for (size_t i=0;i<count;++i) {
        auto& light=lights[i];
        light.id=reader.u64();
        require(light.id && ids.insert(light.id).second,"Invalid image light ID");
        reader.raw(&light.header,sizeof(light.header));
        require(light.header.authored(),"Invalid image light type");
        (void)light.header.radianceWords();
        light.digest=reader.digest();
        pages[i].resize(light.header.mipCount*6);
        for (auto& page:pages[i]) {
            page.size=reader.u32();
            page.digest=reader.digest();
            require(page.size && page.size<=maxImage,"Invalid image light page size");
            chargeImage(payload,page.size);
        }
    }
    require(payload<=reader.left,"Truncated image light data");
    return pages;
}

// These page descriptors belong to the checksummed catalog prefix.
// Payloads follow immediately and have no untrusted absolute offsets.
inline ImageDirectory readDirectory(Reader& reader,uint64_t length,MaterialLayout layout,
                                    std::span<const TextureExpressions> expressions={}) {
    const auto slots=layout.slots();
    const auto layers=reader.u32(),count=reader.u32();
    uint64_t references=uint64_t(layers)*slots;
    for (const auto& program:expressions) references+=program.images();
    require(layers && layers<=maxMaterials && count && count<references &&
            (expressions.empty() || layers==expressions.size()) &&
            count*36ull+4ull*references<=reader.left,"Invalid native image directory size");
    ImageDirectory directory;
    std::set<std::array<uint8_t,32>> unique;
    uint64_t total{};
    directory.pages.resize(count);
    for (auto& page:directory.pages) {
        page.size=reader.u32();
        page.digest=reader.digest();
        require(page.size && page.size<=maxImage && unique.insert(page.digest.bytes).second,
                "Invalid or duplicate native image page");
        chargeImage(total,page.size);
    }
    directory.bindings.resize(layers);
    uint32_t next=1;
    bool shared{};
    for (uint32_t i=0;i<layers;++i) {
        auto& row=directory.bindings[i];
        row.resize(slots+(expressions.empty() ? 0u : expressions[i].images()));
        for (auto& id:row) {
            id=reader.u32();
            require(id<=count && id<=next,"Invalid native image page order");
            if (id==next) ++next;
            else if (id) shared=true;
        }
    }
    require(next==count+1 && shared && total<=reader.left,"Incomplete shared image directory");
    auto offset=length-32-reader.left;
    for (auto& page:directory.pages) {
        page.offset=offset;
        offset+=page.size;
    }
    return directory;
}

inline void writeNative(Writer& writer, const NativeMaterial& native,MaterialLayout layout,const ImageRefs* refs=nullptr) {
    const auto& f=native.factors;
    for (auto v:f.color) writer.f32(v);
    for (auto v:f.finish) writer.f32(v);
    writer.f32(f.normalScale);
    writer.f32(f.visibility);
    const auto& film=f.film;
    writer.f32(film.coat);
    writer.f32(film.roughness);
    writer.f32(film.normalScale);
    writer.f32(film.transmission);
    writer.f32(film.ior);
    writer.u32(film.strengthMap.bits);
    writer.u32(film.roughnessMap.bits);
    writer.u32(film.normalMap.bits);
    writer.u32(film.transmissionMap.bits);
    for (const auto& map:f.scalarBindings) {
        writer.u32(map.channel | (uint32_t(map.invert)<<3) | (uint32_t(map.constant)<<4));
        writer.f32(map.scale);
        writer.u32(map.sampler.bits);
    }
    if (layout.optics) {
        writer.u32(f.physical.mask);
        for (auto sampler:std::span(f.physical.samplers).first(layout.slots()-baseMapCount)) writer.u32(sampler.bits);
        for (auto member:opticalFactors)
            for (float value:f.physical.*member) writer.f32(value);
        if (layout.scatter) writer.f32(f.physical.scatterAnisotropy);
        if (layout.retro) writer.f32(f.physical.retroreflection);
    }
    if (layout.mappings) {
        writer.u32(uint32_t(f.transforms.size()));
        for (size_t i=0;i<layout.slots();++i) {
            const auto t=i<f.transforms.size() ? f.transforms[i] : TextureTransform{};
            writer.u32(t.source);
            for (float v:t.offset) writer.f32(v);
            for (float v:t.scale) writer.f32(v);
            writer.f32(t.rotation);
        }
        for (const auto& map:std::span(f.adjust).first(layout.slots())) {
            writer.f32(map.bias);
            writer.f32(map.gain);
        }
        writer.f32(f.halo);
    }
    const auto slots=layout.slots()+native.expressions.images();
    for (uint32_t wire=0;wire<slots;++wire) {
        const auto i=layout.index(wire);
        if (refs) writer.u32((*refs)[i]);
        else {
            const auto& map=native.maps[i];
            writer.u32(uint32_t(map.encoded.size()));
            writer.raw(map.encoded.data(),map.encoded.size());
        }
    }
}

inline NativeImage describeImage(std::shared_ptr<Snapshot> storage,const Digest& digest,
                                 std::stop_token stop) {
    const auto data=bytes(*storage);
    const auto [width,height]=textureExtent(data,stop);
    return {width,height,{std::shared_ptr<const uint8_t>(storage,data.data()),data.size(),digest}};
}

inline auto allocateImage(uint64_t) { return std::make_shared<Snapshot>(); }

inline NativeImage readImage(Reader& reader,uint64_t size,auto allocate,const Digest* expected=nullptr) {
    require(size && size<=maxImage && size<=reader.left &&
            size<=reader.arrayAllowance,"Invalid native image length");
    reader.arrayAllowance-=size;
    auto storage=allocate(size);
    storage->capture(size,[&](char* part,size_t count){ reader.raw(part,count); },reader.stop);
    const auto digest=storage->digest();
    require(!expected || *expected==digest,"Native image checksum mismatch");
    return describeImage(std::move(storage),digest,reader.stop);
}

template<class Allocate=decltype(&allocateImage)>
inline void readNative(Reader& reader, Pixels& pixels, MaterialLayout layout, uint64_t* budget=nullptr,
                       const ImageRefs* refs=nullptr,std::span<const NativeImage> images={},
                       Allocate allocate=allocateImage) {
    auto& native=pixels.native;
    auto& f=native.factors;
    for (auto& v:f.color) v=reader.f32();
    for (auto& v:f.finish) v=reader.f32();
    f.normalScale=reader.f32();
    f.visibility=reader.f32();
    auto& film=f.film;
    film.coat=reader.f32();
    film.roughness=reader.f32();
    film.normalScale=reader.f32();
    film.transmission=reader.f32();
    film.ior=reader.f32();
    film.strengthMap.bits=reader.u32();
    film.roughnessMap.bits=reader.u32();
    film.normalMap.bits=reader.u32();
    film.transmissionMap.bits=reader.u32();
    for (auto& map:f.scalarBindings) {
        const auto channel=reader.u32();
        require(channel<32,"Invalid material channel flags");
        map.channel=channel&7;
        map.invert=(channel&8)!=0;
        map.constant=(channel&16)!=0;
        map.scale=reader.f32();
        map.sampler.bits=reader.u32();
    }
    if (layout.optics) {
        f.physical.mask=reader.u32();
        require(!f.physical.mask || (!pixels.profile.unlit() && pixels.reflectance.empty()),
                "Invalid physical material workflow");
        for (auto& sampler:std::span(f.physical.samplers).first(layout.slots()-baseMapCount)) sampler.bits=reader.u32();
        for (auto member:opticalFactors)
            for (auto& value:f.physical.*member) value=reader.f32();
        if (layout.scatter) f.physical.scatterAnisotropy=reader.f32();
        else require(!(f.physical.mask&MaterialOptics::scatterBit),"Scattering requires a phase factor field");
        if (layout.retro) f.physical.retroreflection=reader.f32();
        else require(!(f.physical.mask&MaterialOptics::retroreflectionBit),"Missing retroreflection factor");
    }
    if (layout.mappings) {
        const auto count=reader.u32();
        require(count<=layout.slots(),"Invalid material mapping count");
        f.transforms.reserve(count);
        for (uint32_t i=0;i<layout.slots();++i) {
            TextureTransform t;
            t.source=reader.u32();
            for (float& v:t.offset) v=reader.f32();
            for (float& v:t.scale) v=reader.f32();
            t.rotation=reader.f32();
            if (i<count) f.transforms.push_back(t);
            else require(t==TextureTransform{},"Unexpected trailing material mapping");
        }
        for (auto& map:std::span(f.adjust).first(layout.slots())) {
            map.bias=reader.f32();
            map.gain=reader.f32();
        }
        f.halo=reader.f32();
        require(pixels.blend || f.halo==1,"Angle-dependent opacity requires a blended material");
    }
    auto& program=native.expressions;
    require(f.valid() && program.valid() &&
            (!program.rotated() || (f.physical.mask&MaterialOptics::anisotropyBit)),
            "Invalid native material parameters");
    const auto slots=layout.slots()+program.images();
    require(!refs || refs->size()==slots,"Invalid material image count");
    native.maps.resize(materialMapCount+program.images());
    for (uint32_t wire=0;wire<slots;++wire) {
        const auto i=layout.index(wire);
        auto& map=native.maps[i];
        const auto value=reader.u32();
        if (refs) require(value==(*refs)[wire] && value<=images.size(),"Invalid native image reference");
        if (i>=baseMapCount && i<materialMapCount) {
            const auto k=i-baseMapCount;
            require(value ? (f.physical.mask & MaterialOptics::owners[k])!=0 : !f.physical.samplers[k].bits,
                    "Invalid physical material map binding");
        }
        if (!value) {
            require(i<materialMapCount && f.adjust[i]==TextureAdjust{},"Missing native texture source");
            continue;
        }
        if (i>=uint32_t(MaterialMap::Roughness) && i<baseMapCount)
            require(!f.scalarBindings[i-uint32_t(MaterialMap::Roughness)].constant,
                    "Constant channel has a conflicting texture");
        require(!pixels.profile.unlit() || i==uint32_t(MaterialMap::Color) ||
                i==uint32_t(MaterialMap::Opacity) || i>=materialMapCount,"Unexpected unlit texture");
        require((i!=uint32_t(MaterialMap::Emission) && i!=uint32_t(MaterialMap::Occlusion)) ||
                !pixels.lighting.empty(),"Missing native lighting channels");
        if (refs) {
            map=images[value-1];
            require(!map.encoded.empty(),"Missing native image page");
        } else {
            if (budget) chargeImage(*budget,value);
            map=readImage(reader,value,allocate);
        }
    }
    for (const auto& step:program.steps) if (step.op==TextureStep::primary)
        require(!native.maps[step.target].encoded.empty(),"Texture expression has no primary source");
}

// Version 4 retains owner indices and adds the optical profile to each
// physical layer. Both the full reader and the indexed reader validate
// it before loading either texture.
inline void readSurface(Reader& reader, Pixels& image, bool profiled, bool extended, bool attributes) {
    image.cutoff = reader.f32();
    const auto mask = reader.u32();
    image.frontOnly = attributes && (mask&4u)!=0;
    const auto flags = attributes ? mask&~4u : mask;
    require(flags <= (extended ? 2u : 1u),"Unknown packed material mode");
    image.decal = flags == 1;
    image.blend = flags == 2;
    if (profiled) {
        image.profile.model = SurfaceModel(reader.u32());
        image.profile.weight = reader.f32();
        image.profile.ior = reader.f32();
        image.profile.opticalDepth = reader.f32();
    }
    if (extended) {
        for (int i=0; i<3; ++i) image.emission[i]=reader.f32();
        auto& sampling=image.sampling;
        sampling.color.bits=reader.u32();
        sampling.surface.bits=reader.u32();
        sampling.normal.bits=reader.u32();
        sampling.emission.bits=reader.u32();
        sampling.occlusion.bits=reader.u32();
    }
    require(image.valid(),"Invalid packed material parameters");
}
} // namespace cosmic::content::detail::pack
