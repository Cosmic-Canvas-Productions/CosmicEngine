#include "PackIO.h"
#include "Character.hpp"

#include <Platform/PublishFile.hpp>
#include <Platform/FilePath.h>
#include <bitset>
#include <type_traits>

namespace cosmic::content {
namespace {
using namespace detail;
using namespace pack;
constexpr std::array<uint8_t,8> signature{'C','O','S','P','A','G','E',1};
constexpr std::array<uint8_t,8> gameSignature{'C','O','S','P','A','G','E',2};
// V3 adds two words per mesh before the level masks. Rows identify
// GPU skins, a separate bit marks CPU morphs. Costs are available even
// before the rig is loaded. Single, ordinary legacy skins stay on V2.
constexpr std::array<uint8_t,8> skinSignature{'C','O','S','P','A','G','E',3};
constexpr uint32_t tangentBit=1u<<31,morphBit=1u<<30;
// In typed packs only the owner of a geometry page may set this
// flag. A triangle-only page can omit the topology table even when
// other pages in the same file carry one. Preserve the directory size
// and allow exact planning without touching the payload.
constexpr uint32_t topologyBit=1u<<31;
static_assert(maxMeshes<=topologyBit);
static_assert(maxCooked/sizeof(Vertex)<morphBit);
constexpr uint32_t maxLevels=StreamBudget::maxLevels;
// Bound allocations by the actual serialized records. A game also
// stores the per-mesh ranges and one bit per asset for each level.
constexpr uint64_t maxKeys=maxMeshes+maxMaterials;
constexpr uint64_t maxDirectory=120+maxKeys*52+maxMeshes*4;
constexpr uint64_t maxGameIndex=124+maxKeys*52+maxMeshes*12+maxLevels*((maxKeys+maxFiles+63)/64)*8;

template<class T>
void writeRows(Writer& w, std::span<const T> assets, const std::vector<StreamRange>& ranges,bool channels=false) {
    w.u32(uint32_t(assets.size()));
    for (size_t i=0;i<assets.size();++i) {
        const auto [owner,slot]=assets[i].storage;
        auto tag=owner;
        if constexpr (std::is_same_v<T,Mesh>)
            if (owner==i && !assets[i].data->topologies.empty()) tag|=topologyBit;
        w.u32(tag);
        if (owner!=i) continue;
        const auto& page=ranges.at(slot);
        w.u64(page.offset);
        w.u64(page.size);
        w.digest(page.digest);
        if constexpr (std::is_same_v<T,Mesh>)
            if (channels) w.u32(uint32_t(assets[i].data->channels.storage.size()));
    }
}

void writeIndex(std::ostream& out, const Library& assets, const PackLayout& layout,
                const std::stop_token& cancel, std::span<const fs::path> files,const CharacterMotion* motion) {
    Writer w{out,cancel};
    const auto skins=skinUploads(assets,motion,cancel);
    const auto& header=files.empty() ? signature : skins.empty() ? gameSignature : skinSignature;
    w.raw(header.data(),header.size());
    w.u64(layout.bytes);
    w.digest(layout.digest);
    w.digest(layout.prefix);
    writeRows(w,assets.meshes(),layout.shapes,layout.channelRows);
    writeRows(w,assets.materials(),layout.layers);
    for (const auto& skin:skins) {
        require(skin.rows<morphBit,"Excessive indexed skin rows");
        w.u32(skin.rows|(skin.tangents ? tangentBit : 0)|(skin.morph ? morphBit : 0));
        w.u32(skin.extraWords);
    }
    if (!files.empty()) {
        w.u32(uint32_t(files.size()));
        for (const auto& sceneFile : files) {
            checkStop(cancel);
            const auto file=platform::fileIoPath(sceneFile);
            require(regularEntry(file) && fs::is_regular_file(file),"Missing game scene for content index");
            const auto mask=streamMask(scene::Document::load(file),assets.catalog(),assets.imageLights(),cancel);
            if (!mask.empty()) w.raw(mask.data(),mask.size()*sizeof(uint64_t));
        }
    }
    require(w.length+32<=(files.empty() ? maxDirectory : maxGameIndex),"Excessive content index");
    auto digest=w.h.finish();
    out.write(reinterpret_cast<const char*>(digest.bytes.data()),32);
    if (!out) throw std::runtime_error("Cannot write content index");
}

void readRows(Reader& index, StreamDirectory& store, bool shapes, uint64_t& end) {
    const auto assets=store.assets.entries();
    const auto first=shapes ? 0u : uint32_t(store.meshPages.size());
    auto& pages=shapes ? store.meshPages : store.materialPages;
    auto& ranges=shapes ? store.layout.shapes : store.layout.layers;
    const auto count=index.u32();
    const auto expected=shapes ? scene::AssetKind::Mesh : scene::AssetKind::Material;
    const bool projectorsOnly=shapes && !assets.empty() && assets.front().kind==scene::AssetKind::Material;
    require((count || assets.empty() || projectorsOnly) && count<=(shapes ? maxMeshes : maxMaterials) &&
            first+count<=assets.size(),
            "Invalid indexed asset count");
    pages.reserve(count);
    if (shapes && store.typed) store.topologyPages.reserve(count);
    if (shapes && store.layout.channelRows) store.channelSizes.reserve(count);
    std::vector<bool> owned(count);
    const auto limit=store.layout.bytes-32;
    for (uint32_t i=0;i<count;++i) {
        const auto& asset=assets[first+i];
        require(asset.kind==expected,"Indexed asset kind differs from catalog");
        const auto tag=index.u32();
        const auto owner=tag&~topologyBit;
        const bool topology=(tag&topologyBit)!=0;
        require(owner<=i && (!topology || (shapes && store.typed && owner==i)),"Invalid content page owner");
        if (owner<i) {
            require(owned[owner] && assets[first+owner].slots==asset.slots,"Invalid content page alias");
            pages.push_back(pages[owner]);
            continue;
        }
        owned[i]=true;
        StreamRange page{index.u64(),index.u64(),index.digest()};
        require(page.offset>=end && page.offset<=limit && page.size<=limit-page.offset,
                "Overlapping or out-of-range content pages");
        if (shapes) {
            // Validate lower bounds before subtracting serialization overhead.
            if (store.typed) store.topologyPages.push_back(uint8_t(topology));
            const auto channelBytes=store.layout.channelRows ? index.u32() : 0u;
            if (store.layout.channelRows) store.channelSizes.push_back(channelBytes);
            const auto minimum=topology ? sizeof(MeshTopology)+sizeof(uint32_t) : 3*sizeof(uint32_t);
            const uint64_t base=uint64_t(channelBytes)+(store.layout.channelRows ? 32u : store.typed ? 28u : store.attributes ? 24u : store.colored ? 16u : 12u)+sizeof(Vertex)+
                                uint64_t(asset.slots)*(sizeof(MeshRange)+minimum);
            const uint64_t charts=store.density ? (store.scaled ? 20u : 16u)+
                                  uint64_t(asset.slots)*sizeof(SurfaceAtlas::Range)+4 : 0;
            require(asset.slots && asset.slots<=maxSections && page.size>=base+charts &&
                    page.size<=maxCooked+maxCharts+(store.layout.channelRows ? 48u : store.typed ? 44u : store.attributes ? 40u : store.colored ? 32u : 28u)+(store.scaled && store.density ? 4u : 0u),
                    "Invalid indexed mesh length");
        } else {
            const uint64_t size=uint64_t(store.textureSize)*store.textureSize*8;
            const auto row=uint32_t(ranges.size());
            require(store.expressions.empty() || row<store.expressions.size(),"Missing indexed texture expressions");
            const auto header=store.layerHeader(row);
            const auto extra=store.expressions.empty() ? 0u : uint32_t(store.expressions[row].images());
            if (store.native && store.images.pages.empty()) {
                require(page.size>=size+header &&
                        page.size<=header+std::min(LoadStats::resourceCapacity,size*2+(store.materialLayout.slots()+extra)*maxImage),
                        "Invalid indexed native material length");
            } else require(page.size==size+header || (store.extended && page.size==size+size/2+header) ||
                           (store.independent && page.size==size*2+header),"Invalid indexed material length");
        }
        end=page.offset+page.size;
        pages.push_back(uint32_t(ranges.size()));
        ranges.push_back(page);
    }
}
Digest save(const Library& library, const fs::path& path, const fs::path& index,
          std::span<const fs::path> files, std::stop_token cancel,const CharacterMotion* motion=nullptr) {
    checkStop(cancel);
    require(path.extension()==".cpack" && index.extension()==".cindex","Expected a .cpack and .cindex");
    require(!fs::exists(platform::fileIoPath(path)) && !fs::exists(platform::fileIoPath(index)),
            "Content output already exists");
    PackLayout ranges;
    platform::writeNew(path,[&](std::ostream& out) { saveIndexed(library,out,cancel,ranges); });
    platform::writeNew(index,[&](std::ostream& out) { writeIndex(out,library,ranges,cancel,files,motion); });
    return ranges.digest;
}

void readSkins(Reader& rows,StreamDirectory& store) {
    require(rows.left>=store.meshPages.size()*8,"Truncated indexed skin costs");
    store.skins.resize(store.meshPages.size());
    std::vector<uint32_t> references(store.layout.shapes.size());
    for (auto page:store.meshPages) ++references[page];
    bool needed{};
    uint64_t words{};
    for (size_t i=0;i<store.skins.size();++i) {
        const auto count=rows.u32();
        auto& skin=store.skins[i];
        skin.rows=count & ~(tangentBit|morphBit);
        skin.tangents=(count & tangentBit)!=0;
        skin.morph=(count & morphBit)!=0;
        skin.extraWords=rows.u32();
        const bool extra=skin.tangents || skin.extraWords!=0;
        words+=skin.extraWords;
        require((skin.rows || !extra) && (!skin.morph || !skin.rows) && words<=UINT32_MAX &&
                (!skin.animated() || references[store.meshPages[i]]==1) &&
                skin.rows<=store.meshBytes(store.meshPages[i])/sizeof(Vertex),
                "Invalid indexed skin costs");
        needed|=extra || (skin.animated() && store.assets.entries()[i].id!=Character::legacyMesh);
    }
    require(needed,"Missing indexed skin costs");
}

void readLevels(Reader& rows, StreamDirectory& store) {
    const auto count=rows.u32();
    const auto keys=store.assets.entries().size()+store.imageLights.size();
    const auto words=(keys+63)/64;
    require(count && count<=maxLevels && rows.left==count*words*sizeof(uint64_t),"Invalid indexed level count");
    store.levels.resize(count);
    store.combined.resize(words);
    for (auto& level : store.levels) {
        level.resize(words);
        if (words) rows.raw(level.data(),words*sizeof(uint64_t));
        require(!(keys%64) || !(level.back()>>(keys%64)),"Level refers to an unknown asset slot");
        for (size_t i=0;i<words;++i) store.combined[i]|=level[i];
    }
}

// A game index can be used before its authored levels are opened. Check
// the dependency closure of each logical mesh independently of physical
// aliases. Transpose the masks once to check all levels per variant.
void verifyVariants(const StreamDirectory& store,std::stop_token cancel) {
    const auto keys=store.assets.entries();
    const auto meshes=keys.first(store.meshPages.size());
    if (std::ranges::none_of(meshes,[](const auto& mesh) { return !mesh.variants.empty(); })) return;
    std::vector<std::bitset<maxLevels>> selected(keys.size());
    for (size_t i=0;i<store.levels.size();++i) {
        checkStop(cancel);
        const auto& mask=store.levels[i];
        for (size_t k=0;k<keys.size();++k) if (mask[k/64]&(uint64_t(1)<<(k%64))) selected[k].set(i);
    }
    const auto material=[&](scene::AssetId id) -> const auto& {
        const auto* key=store.assets.find(scene::AssetKind::Material,id);
        require(key,"Missing indexed variant material");
        return selected[size_t(key-keys.data())];
    };
    size_t visited{};
    for (size_t m=0;m<meshes.size();++m) if (selected[m].any()) {
        for (const auto& variant:meshes[m].variants) for (const auto& choice:variant.choices) {
            if (!(visited++&255)) checkStop(cancel);
            require((selected[m]&material(choice.original)&material(choice.material))==selected[m],
                    "Indexed level omits a material variant dependency");
        }
    }
}
} // namespace

void StreamPack::saveNew(const Library& library, const fs::path& path, const fs::path& index,
                         std::stop_token cancel) {
    save(library,path,index,{},cancel);
}

Digest StreamPack::saveGame(const Library& library, const fs::path& path, const fs::path& index,
                          std::span<const fs::path> files, std::stop_token cancel,const CharacterMotion* motion) {
    require(!files.empty() && files.size()<=maxLevels,"Expected an entry scene and at most 128 registered levels");
    return save(library,path,index,files,cancel,motion ? motion : library.motion().get());
}

StreamPack StreamPack::open(const fs::path& packFile, const fs::path& indexFile, uint64_t limit,
                            std::stop_token cancel) {
    checkStop(cancel);
    const auto path=platform::fileIoPath(packFile);
    const auto index=platform::fileIoPath(indexFile);
    require(path.extension()==".cpack" && index.extension()==".cindex" && regularEntry(path) &&
            regularEntry(index) && fs::is_regular_file(path) && fs::is_regular_file(index),
            "Expected regular .cpack and .cindex files");
    const auto indexSize=fs::file_size(index);
    require(indexSize>=120 && indexSize<=maxGameIndex,"Invalid content index length");
    Reader rows(index,indexSize,cancel);
    std::array<uint8_t,8> header;
    rows.raw(header.data(),header.size());
    const bool skins=header==skinSignature;
    const bool game=skins || header==gameSignature;
    require(game || (header==signature && indexSize<=maxDirectory),"Incompatible content index");
    const uint64_t length=rows.u64();
    const auto digest=rows.digest(), prefix=rows.digest();
    require(length>=52 && length<=maxPack && length==fs::file_size(path),"Content index pack size mismatch");
    Reader source(path,length,cancel);
    require(source.probe()==digest,"Content index pack identity mismatch");
    source.raw(header.data(),header.size());
    const bool lights=header.back()==lightFormat || header.back()==lightImageFormat;
    const bool retro=lights || header.back()==retroImageFormat || header.back()==retroFormat;
    const bool scatter=retro || header.back()==scatterImageFormat || header.back()==scatterFormat;
    const bool compound=scatter || header.back()==expressionImageFormat || header.back()==expressionFormat;
    const bool channels=compound || header.back()==channelImageFormat || header.back()==channelFormat;
    const bool mappings=channels || header.back()==mappingImageFormat || header.back()==mappingFormat;
    const bool typed=mappings || header.back()==topologyImageFormat || header.back()==topologyFormat;
    const bool optics=typed || header.back()==opticalImageFormat || header.back()==opticalFormat;
    const MaterialLayout materialLayout{optics,mappings,scatter,retro};
    const bool separate=header.back()==lightImageFormat || header.back()==retroImageFormat || header.back()==scatterImageFormat || header.back()==expressionImageFormat || header.back()==imageFormat || header.back()==opticalImageFormat ||
                        header.back()==topologyImageFormat || header.back()==mappingImageFormat || header.back()==channelImageFormat;
    const bool attributes=optics || separate || header.back()==attributeFormat;
    const bool native=attributes || header.back()==nativeFormat;
    const bool scaled=native || header.back()==chartScaleFormat;
    const bool independent=scaled || header.back()==reflectanceFormat;
    const bool colored=independent || header.back()==vertexColorFormat;
    const bool extended=colored || header.back()==lightingFormat;
    const bool profiled=extended || header.back()==surfaceFormat;
    if (profiled || header.back()==sharedFormat) header.back()=magic.back();
    require(header==magic,"Unsupported indexed content pack");
    const uint32_t side=source.u32();
    const float density=source.f32();
    validateOptions(side,density);
    const std::string catalog=source.text(32*MiB);
    auto expressions=compound ? readExpressions(source,!scatter,retro,lights && !separate) : std::vector<TextureExpressions>{};
    std::vector<ImageLight> skies;
    auto lightPages=lights ? readLights(source,skies) : LightPages{};
    auto images=separate ? readDirectory(source,length,materialLayout,expressions) : ImageDirectory{};
    require(source.hash.finish()==prefix,"Content catalog checksum mismatch");
    auto result=std::make_shared<StreamDirectory>(fs::absolute(path),scene::AssetCatalog::decode(catalog),limit);
    result->expressions=std::move(expressions);
    result->profiled=profiled;
    result->extended=extended;
    result->colored=colored;
    result->independent=independent;
    result->scaled=scaled;
    result->native=native;
    result->typed=typed;
    result->materialLayout=materialLayout;
    result->layout.channelRows=channels;
    result->attributes=attributes;
    result->textureSize=side;
    result->density=density;
    result->layout.bytes=length;
    result->layout.digest=digest;
    result->layout.prefix=prefix;
    result->opening=indexSize+length-source.left; // Includes the pack footer.
    uint64_t end=length-32-source.left;
    if (separate) {
        end=images.pages.back().offset+images.pages.back().size;
        result->images=std::move(images);
    }
    for (auto& sky:lightPages) for (auto& page:sky) {
        require(end<=length-32 && page.size<=length-32-end,"Image light exceeds indexed pack");
        page.offset=end;
        end+=page.size;
    }
    result->imageLights=std::move(skies);
    result->lightPages=std::move(lightPages);
    readRows(rows,*result,true,end);
    readRows(rows,*result,false,end);
    require(!compound || result->expressions.size()==result->layout.layers.size(),
            "Indexed material and expression tables disagree");
    require(!separate || result->images.bindings.size()==result->layout.layers.size(),
            "Indexed material and image tables disagree");
    // Alias metadata may follow the final physical payload.
    require(result->meshPages.size()+result->materialPages.size()==result->assets.entries().size(),
            "Incomplete indexed asset table");
    if (skins) readSkins(rows,*result);
    if (game) readLevels(rows,*result);
    rows.verify();
    if (game) verifyVariants(*result,cancel);
    return StreamPack(std::move(result));
}

StreamPack::StreamPack(std::shared_ptr<const detail::StreamDirectory> directory) : data(std::move(directory)) {}
const scene::AssetCatalog& StreamPack::catalog() const noexcept { return data->assets; }
const Digest& StreamPack::packDigest() const noexcept { return data->layout.digest; }
uint64_t StreamPack::openBytes() const noexcept { return data->opening; }
uint64_t StreamPack::payloadLimit() const noexcept { return data->pool->limit; }
uint64_t StreamPack::activeBytes() const noexcept { return data->pool->active.load(std::memory_order_relaxed); }
uint64_t StreamPack::peakBytes() const noexcept { return data->pool->peak.load(std::memory_order_relaxed); }
} // namespace cosmic::content
