#include "PackIO.h"

#include <Platform/PublishFile.hpp>

namespace cosmic::content {
namespace {
using namespace detail;
using namespace pack;
constexpr std::array<uint8_t,8> signature{'C','O','S','P','A','G','E',1};
constexpr std::array<uint8_t,8> gameSignature{'C','O','S','P','A','G','E',2};
constexpr uint32_t maxLevels=StreamBudget::maxLevels;
constexpr uint64_t maxDirectory=4*MiB, maxGameIndex=5*MiB;
constexpr uint64_t maxKeys=maxMeshes+maxMaterials;
static_assert(120+maxKeys*52<=maxDirectory);
static_assert(124+maxKeys*52+maxLevels*((maxKeys+63)/64)*8<=maxGameIndex);

void writeRows(Writer& w, const auto& assets, const std::vector<StreamRange>& ranges) {
    w.u32(uint32_t(assets.size()));
    for (size_t i=0;i<assets.size();++i) {
        const auto [owner,slot]=assets[i].storage;
        w.u32(owner);
        if (owner!=i) continue;
        const auto& page=ranges.at(slot);
        w.u64(page.offset);
        w.u64(page.size);
        w.digest(page.digest);
    }
}

void writeIndex(std::ostream& out, const Library& assets, const PackLayout& layout,
                const std::stop_token& cancel, std::span<const fs::path> files) {
    Writer w{out,cancel};
    const auto& header=files.empty() ? signature : gameSignature;
    w.raw(header.data(),header.size());
    w.u64(layout.bytes);
    w.digest(layout.digest);
    w.digest(layout.prefix);
    writeRows(w,assets.meshes(),layout.shapes);
    writeRows(w,assets.materials(),layout.layers);
    if (!files.empty()) {
        w.u32(uint32_t(files.size()));
        for (const auto& file : files) {
            checkStop(cancel);
            require(regularEntry(file) && fs::is_regular_file(file),"Missing game scene for content index");
            const auto mask=streamMask(scene::Document::load(file),assets.catalog(),cancel);
            w.raw(mask.data(),mask.size()*sizeof(uint64_t));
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
    require(count && count<=(shapes ? maxMeshes : maxMaterials) && first+count<=assets.size(),
            "Invalid indexed asset count");
    pages.reserve(count);
    std::vector<bool> owned(count);
    const auto limit=store.layout.bytes-32;
    for (uint32_t i=0;i<count;++i) {
        const auto& asset=assets[first+i];
        require(asset.kind==expected,"Indexed asset kind differs from catalog");
        const auto owner=index.u32();
        require(owner<=i,"Invalid content page owner");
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
            const uint64_t base=12+sizeof(Vertex)+uint64_t(asset.slots)*(sizeof(MeshRange)+3*sizeof(uint32_t));
            const uint64_t charts=store.density ? 16+uint64_t(asset.slots)*sizeof(SurfaceAtlas::Range)+4 : 0;
            require(asset.slots && asset.slots<=maxSections && page.size>=base+charts &&
                    page.size<=maxCooked+maxCharts+28,"Invalid indexed mesh length");
        } else {
            const uint64_t size=uint64_t(store.textureSize)*store.textureSize*8;
            require(page.size==size+store.layerHeader(),"Invalid indexed material length");
        }
        end=page.offset+page.size;
        pages.push_back(uint32_t(ranges.size()));
        ranges.push_back(page);
    }
}
void save(const Library& library, const fs::path& path, const fs::path& index,
          std::span<const fs::path> files, std::stop_token cancel) {
    checkStop(cancel);
    require(path.extension()==".cpack" && index.extension()==".cindex","Expected a .cpack and .cindex");
    require(!fs::exists(path) && !fs::exists(index),"Content output already exists");
    PackLayout ranges;
    platform::writeNew(path,[&](std::ostream& out) { saveIndexed(library,out,cancel,ranges); });
    platform::writeNew(index,[&](std::ostream& out) { writeIndex(out,library,ranges,cancel,files); });
}

void readLevels(Reader& rows, StreamDirectory& store) {
    const auto count=rows.u32();
    const auto keys=store.assets.entries().size();
    const auto words=(keys+63)/64;
    require(count && count<=maxLevels && rows.left==count*words*sizeof(uint64_t),"Invalid indexed level count");
    store.levels.resize(count);
    store.combined.resize(words);
    for (auto& level : store.levels) {
        level.resize(words);
        rows.raw(level.data(),words*sizeof(uint64_t));
        require(!(keys%64) || !(level.back()>>(keys%64)),"Level refers to an unknown asset slot");
        for (size_t i=0;i<words;++i) store.combined[i]|=level[i];
    }
}
} // namespace

void StreamPack::saveNew(const Library& library, const fs::path& path, const fs::path& index,
                         std::stop_token cancel) {
    save(library,path,index,{},cancel);
}

void StreamPack::saveGame(const Library& library, const fs::path& path, const fs::path& index,
                          std::span<const fs::path> files, std::stop_token cancel) {
    require(!files.empty() && files.size()<=maxLevels,"Expected an entry scene and at most 128 registered levels");
    save(library,path,index,files,cancel);
}

StreamPack StreamPack::open(const fs::path& path, const fs::path& index, uint64_t limit,
                            std::stop_token cancel) {
    checkStop(cancel);
    require(path.extension()==".cpack" && index.extension()==".cindex" && regularEntry(path) &&
            regularEntry(index) && fs::is_regular_file(path) && fs::is_regular_file(index),
            "Expected regular .cpack and .cindex files");
    const auto indexSize=fs::file_size(index);
    require(indexSize>=120 && indexSize<=maxGameIndex,"Invalid content index length");
    Reader rows(index,indexSize,cancel);
    std::array<uint8_t,8> header;
    rows.raw(header.data(),header.size());
    const bool game=header==gameSignature;
    require(game || (header==signature && indexSize<=maxDirectory),"Incompatible content index");
    const uint64_t length=rows.u64();
    const auto digest=rows.digest(), prefix=rows.digest();
    require(length>=52 && length<=maxPack && length==fs::file_size(path),"Content index pack size mismatch");
    Reader source(path,length,cancel);
    require(source.probe()==digest,"Content index pack identity mismatch");
    source.raw(header.data(),header.size());
    const bool profiled=header.back()==surfaceFormat;
    if (profiled || header.back()==sharedFormat) header.back()=magic.back();
    require(header==magic,"Unsupported indexed content pack");
    const uint32_t side=source.u32();
    const float density=source.f32();
    validateOptions(side,density);
    const std::string catalog=source.text(32*MiB);
    require(source.hash.finish()==prefix,"Content catalog checksum mismatch");
    auto result=std::make_shared<StreamDirectory>(fs::absolute(path),scene::AssetCatalog::decode(catalog),limit);
    result->profiled=profiled;
    result->textureSize=side;
    result->density=density;
    result->layout.bytes=length;
    result->layout.digest=digest;
    result->layout.prefix=prefix;
    result->opening=indexSize+length-source.left; // Includes the pack footer.
    uint64_t end=length-32-source.left;
    readRows(rows,*result,true,end);
    readRows(rows,*result,false,end);
    // Alias metadata may follow the final physical payload.
    require(result->meshPages.size()+result->materialPages.size()==result->assets.entries().size(),
            "Incomplete indexed asset table");
    if (game) readLevels(rows,*result);
    rows.verify();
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
