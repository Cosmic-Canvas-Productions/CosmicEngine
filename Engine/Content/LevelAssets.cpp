#include "PackIO.h"

#include <algorithm>
#include <bit>
#include <utility>

namespace cosmic::content::detail {
namespace {
constexpr uint32_t none=UINT32_MAX;

// Reserve the entire missing set before reading its first byte. Transfer the
// charge to each immutable page as it is created. If construction, cancellation
// or verification fails, the same destructors roll the whole reservation back.
class Charge final {
    std::shared_ptr<StreamPool> pool;
    uint64_t bytes{};
    struct Portion {};
    Charge(const std::shared_ptr<StreamPool>& owner, uint64_t size, Portion) noexcept
        : pool(owner), bytes(size) {}
public:
    Charge(const std::shared_ptr<StreamPool>& owner, uint64_t size) : pool(owner), bytes(size) {
        if (!size) return;
        auto used=pool->active.load(std::memory_order_relaxed);
        for (;;) {
            if (size>pool->limit-used) throw PayloadLimitExceeded(used,size,pool->limit);
            if (pool->active.compare_exchange_weak(used,used+size,std::memory_order_relaxed)) break;
        }
        auto previous=pool->peak.load(std::memory_order_relaxed);
        while (previous<used+size &&
               !pool->peak.compare_exchange_weak(previous,used+size,std::memory_order_relaxed)) {}
    }
    Charge(Charge&& value) noexcept : pool(std::move(value.pool)), bytes(std::exchange(value.bytes,0)) {}
    Charge(const Charge&)=delete;
    ~Charge() {
        if (bytes) pool->active.fetch_sub(bytes,std::memory_order_relaxed);
    }
    Charge take(uint64_t amount) {
        if (amount>bytes) throw std::logic_error("Content reservation accounting mismatch");
        bytes-=amount;
        return Charge(pool,amount,Portion{});
    }
    bool empty() const noexcept { return !bytes; }
};

// Destroy vectors before returning their budget. Both references into a
// shape share one control block, including when retained outside LevelAssets.
struct ShapePage {
    explicit ShapePage(Charge charge) noexcept : held(std::move(charge)) {}
    Charge held;
    Geometry geometry;
    SurfaceAtlas charts;
};
struct PixelPage {
    explicit PixelPage(Charge charge) noexcept : held(std::move(charge)) {}
    Charge held;
    Pixels pixels;
};

template<class T> struct Group {
    std::vector<T> assets;
    std::vector<uint32_t> owners;
    // Dense local slots are allocated by the first selected logical asset,
    // even when a page's original owner does not occur in this document.
    uint32_t plan(std::span<const uint8_t> selected, std::span<const scene::Asset> keys,
                  std::span<const uint32_t> pages, size_t count) {
        owners.assign(count,none);
        assets.reserve(std::ranges::count(selected,uint8_t(1)));
        uint32_t next=0;
        for (size_t i=0;i<pages.size();++i) if (selected[i]) {
            const auto index=uint32_t(assets.size());
            auto& target=assets.emplace_back();
            target.id=keys[i].id;
            auto& owner=owners[pages[i]];
            if (owner==none) {
                owner=index;
                target.storage={owner,next++};
            } else target.storage=assets[owner].storage;
        }
        return next;
    }
    T* lookup(size_t page) noexcept { return owners[page]==none ? nullptr : &assets[owners[page]]; }
    const T* lookup(size_t page) const noexcept { return owners[page]==none ? nullptr : &assets[owners[page]]; }
    bool same(const Group& other) const noexcept {
        return std::ranges::equal(assets,other.assets,{},&T::id,&T::id);
    }
};

void share(Mesh& dst, const Mesh& source) noexcept {
    dst.data=source.data;
    dst.charts=source.charts;
    dst.chartTests=source.chartTests;
    dst.bounds=source.bounds;
}
void share(Material& dst, const Material& source) noexcept { dst.data=source.data; }

template<class T>
void inherit(Group<T>& to, const Group<T>* from, auto bytes, StreamUsage& usage, uint32_t& reused) {
    for (uint32_t page=0;page<to.owners.size();++page) {
        auto* next=to.lookup(page);
        if (!next) continue;
        const auto size=bytes(page);
        usage.residentBytes+=size;
        if (!from) continue;
        if (const auto* old=from->lookup(page)) {
            share(*next,*old);
            usage.reusedBytes+=size;
            ++reused;
        }
    }
}

template<class T> void aliases(Group<T>& group) {
    for (auto& value : group.assets) if (!value.data)
        share(value,group.assets[value.storage.owner]);
}

std::vector<uint8_t> selectAssets(const scene::Document& scene, const scene::AssetCatalog& catalog,
                                  std::stop_token cancel) {
    const auto entries=catalog.entries();
    std::vector<uint8_t> wanted(entries.size());
    const auto visit=[&](scene::AssetKind kind, scene::AssetId id) {
        const auto* asset=catalog.find(kind,id);
        require(asset!=nullptr,"Unregistered asset in level");
        wanted[size_t(asset-entries.data())]=1;
        return asset->slots;
    };
    require(scene.objects.size()<=scene::Document::maxObjects,"Too many objects in level");
    size_t visited{};
    for (const auto& object : scene.objects) {
        if (!(visited++&255)) checkStop(cancel);
        if (const auto& m=object.mesh) {
            require(visit(scene::AssetKind::Mesh,m->asset)==m->materials.size(),"Incorrect level material count");
            for (auto id : m->materials) visit(scene::AssetKind::Material,id);
        }
    }
    return wanted;
}

void readShape(pack::Reader& reader, const StreamDirectory& store, uint32_t page, Mesh& target,
               Charge& reservation) {
    const auto& range=store.layout.shapes[page];
    const auto size=store.meshBytes(page);
    auto block=std::make_shared<ShapePage>(reservation.take(size));
    auto& geo=block->geometry;
    reader.select(range,size);
    reader.array(geo.vertices,UINT32_MAX);
    reader.array(geo.indices,UINT32_MAX);
    reader.array(geo.sections,maxSections);
    if (store.density) reader.charts(block->charts,geo.sections.size());
    reader.finishPage(range);
    require(geo.bytes()+block->charts.bytes()==size,"Incorrect indexed geometry size");
    const auto* asset=store.assets.find(scene::AssetKind::Mesh,target.id);
    require(asset && geo.sections.size()==asset->slots,"Indexed mesh slots differ from the catalog");
    target.chartTests=validateShape(geo,store.density,target.bounds,reader.stop);
    if (store.density) {
        block->charts.validate(geo.sections,store.density,reader.stop);
        target.charts=std::shared_ptr<const SurfaceAtlas>(block,&block->charts);
    }
    target.data=std::shared_ptr<const Geometry>(block,&geo);
}

void readLayer(pack::Reader& reader, const StreamDirectory& store, uint32_t page, Material& target,
               Charge& reservation) {
    const auto& range=store.layout.layers[page];
    const auto size=store.layerBytes(page);
    auto block=std::make_shared<PixelPage>(reservation.take(size));
    auto& image=block->pixels;
    reader.select(range,size);
    image.cutoff=reader.f32();
    const auto mode=reader.u32();
    require(image.cutoff>=0 && image.cutoff<=1 && mode<=1 && (!mode || !image.cutoff),
            "Invalid indexed material mode");
    image.decal=mode!=0;
    reader.array(image.color,size/2);
    reader.array(image.surface,size/2);
    reader.finishPage(range);
    require(image.bytes()==size,"Incorrect indexed material size");
    target.data=std::shared_ptr<const Pixels>(block,&image);
}
} // namespace

std::vector<uint64_t> streamMask(const scene::Document& scene, const scene::AssetCatalog& catalog,
                                 std::stop_token cancel) {
    auto keys=selectAssets(scene,catalog,cancel);
    std::vector<uint64_t> mask((keys.size()+63)/64);
    for (size_t i=0;i<keys.size();++i)
        if (keys[i]) mask[i/64]|=uint64_t(1)<<(i%64);
    return mask;
}

namespace {
// Logical aliases can differ between scenes while the underlying immutable
// page is shared. Only sum the disjoint set of physical pages.
using Words=std::vector<uint64_t>;
template<class F> void visitBits(size_t word, uint64_t bits, F visitor) {
    while (bits) {
        visitor(word*64+std::countr_zero(bits));
        bits&=bits-1;
    }
}

class Projection final {
    std::vector<uint32_t> pages;
    std::vector<StreamCosts> prices;
public:
    explicit Projection(const StreamDirectory& store) {
        const auto shapeCount=uint32_t(store.layout.shapes.size());
        prices.resize(shapeCount+store.layout.layers.size());
        pages.reserve(store.assets.entries().size());
        for (auto page : store.meshPages) {
            const auto payload=store.meshBytes(page);
            const auto slots=store.assets.entries()[pages.size()].slots;
            prices[page]={payload,payload-uint64_t(slots)*sizeof(MeshRange)};
            pages.push_back(page);
        }
        for (auto page : store.materialPages) {
            const auto payload=store.layerBytes(page);
            prices[shapeCount+page]={payload,payload};
            pages.push_back(shapeCount+page);
        }
    }

    explicit Projection(const Library& library) {
        const auto shapes=library.stats().geometryStreams;
        prices.resize(size_t(shapes)+library.stats().pixelStreams);
        pages.reserve(library.catalog().entries().size());
        for (const auto& mesh : library.meshes()) {
            const auto payload=mesh.cookedBytes();
            prices.at(mesh.storage.slot)={payload,payload-mesh.data->sections.size()*sizeof(MeshRange)};
            pages.push_back(mesh.storage.slot);
        }
        for (const auto& material : library.materials()) {
            const auto payload=material.data->bytes();
            const auto page=shapes+material.storage.slot;
            prices.at(page)={payload,payload};
            pages.push_back(page);
        }
    }

    StreamCosts project(const Words& keys, Words& selected) const {
        StreamCosts cost;
        selected.assign((prices.size()+63)/64,0);
        for (size_t i=0;i<keys.size();++i) visitBits(i,keys[i],[&](size_t ordinal) {
            const auto page=pages[ordinal];
            const auto bit=uint64_t(1)<<(page%64);
            auto& word=selected[page/64];
            if (word&bit) return;
            word|=bit;
            cost.payload+=prices[page].payload;
            cost.upload+=prices[page].upload;
        });
        return cost;
    }

    uint64_t extra(const Words& a, const Words& b) const {
        uint64_t bytes{};
        for (size_t i=0;i<a.size();++i)
            visitBits(i,a[i]&~b[i],[&](size_t page) { bytes+=prices[page].payload; });
        return bytes;
    }

    StreamPlan plan(std::span<const Words> levels, const Words& combined, std::stop_token cancel) const {
        StreamPlan result{uint32_t(levels.size())};
        if (!result.levels) return result;
        std::vector<Words> masks(result.levels);
        std::vector<uint64_t> sizes(result.levels);
        result.together=project(combined,masks.front());
        for (uint32_t i=0;i<result.levels;++i) {
            checkStop(cancel);
            auto cost=project(levels[i],masks[i]);
            sizes[i]=cost.payload;
            if (!i) result.entry=cost;
            if (cost.payload>result.largest.payload) {
                result.largest.payload=cost.payload;
                result.first=result.second=i;
            }
            if (cost.upload>result.largest.upload) {
                result.largest.upload=cost.upload;
                result.uploadLevel=i;
            }
        }
        result.overlap=result.largest.payload;
        for (uint32_t i=1;i<result.levels && result.overlap<result.together.payload;++i) {
            checkStop(cancel);
            for (uint32_t j=0;j<i && result.overlap<result.together.payload;++j) {
                if (sizes[i]+sizes[j]<=result.overlap) continue;
                const auto a=sizes[i]<sizes[j] ? i : j;
                const auto b=a==i ? j : i;
                const auto pair=sizes[b]+extra(masks[a],masks[b]);
                if (pair>result.overlap) {
                    result.overlap=pair;
                    result.first=j;
                    result.second=i;
                }
            }
        }
        return result;
    }
};
} // namespace

struct StreamSelection {
    std::shared_ptr<const StreamDirectory> directory;
    Group<Mesh> shapes;
    Group<Material> layers;
    StreamUsage usage;

    void plan(std::span<const uint8_t> all, const StreamSelection* old) {
        const auto& store=*directory;
        const auto entries=store.assets.entries();
        const auto n=store.meshPages.size();
        usage.geometryStreams=shapes.plan(all.first(n),entries.first(n),store.meshPages,store.layout.shapes.size());
        usage.pixelStreams=layers.plan(all.subspan(n),entries.subspan(n),store.materialPages,store.layout.layers.size());
        inherit(shapes,old ? &old->shapes : nullptr,[&](uint32_t p) { return store.meshBytes(p); },
                usage,usage.reusedMeshes);
        inherit(layers,old ? &old->layers : nullptr,[&](uint32_t p) { return store.layerBytes(p); },
                usage,usage.reusedLayers);
    }

    void load(std::stop_token stop, WorkBatch* workers) {
        checkStop(stop);
        const auto& store=*directory;
        Charge reservation(store.pool,usage.addedBytes());
        if (!reservation.empty()) {
            require(regularEntry(store.pack) && fs::file_size(store.pack)==store.layout.bytes,
                    "Indexed pack changed size or type");
            // Schedule physical streams, never logical aliases. Each task
            // owns a disjoint reservation and writes to a stable slot. Each
            // lane opens its own handle, so no file cursor crosses threads.
            struct Page {
                uint32_t index;
                Mesh* shape;
                Material* material;
                Charge reserved;
            };
            std::vector<Page> pages;
            pages.reserve(usage.geometryStreams-usage.reusedMeshes+usage.pixelStreams-usage.reusedLayers);
            for (uint32_t p=0;p<shapes.owners.size();++p) {
                auto* item=shapes.lookup(p);
                if (!item || item->data) continue;
                pages.push_back({p,item,nullptr,reservation.take(store.meshBytes(p))});
                usage.bytesRead+=store.layout.shapes[p].size;
            }
            for (uint32_t p=0;p<layers.owners.size();++p) {
                auto* item=layers.lookup(p);
                if (!item || item->data) continue;
                pages.push_back({p,nullptr,item,reservation.take(store.layerBytes(p))});
                usage.bytesRead+=store.layout.layers[p].size;
            }
            if (!reservation.empty() || pages.empty()) throw std::logic_error("Incomplete content reservation");
            const auto count=uint32_t(pages.size());
            const auto lanes=workers && usage.addedBytes()>=MiB ?
                std::min({workers->concurrency(),count,8u}) : 1u;
            usage.bytesRead+=32*lanes;
            // Keep each lane's first job independent, then let idle lanes
            // take later pages. Sequential loads visit pages in file order.
            std::atomic_uint32_t next{lanes};
            std::atomic_bool failed{};
            auto lane=[&](size_t first) {
                try {
                    pack::Reader reader(store.pack,store.layout.bytes,stop);
                    require(reader.probe()==store.layout.digest,"Indexed pack changed identity");
                    for (size_t i=first;i<count && !failed.load(std::memory_order_relaxed);
                         i=next.fetch_add(1,std::memory_order_relaxed)) {
                        auto& part=pages[i];
                        if (part.shape) readShape(reader,store,part.index,*part.shape,part.reserved);
                        else readLayer(reader,store,part.index,*part.material,part.reserved);
                    }
                } catch (...) {
                    failed.store(true,std::memory_order_relaxed);
                    throw;
                }
            };
            if (lanes>1) workers->run(lanes,lane);
            else lane(0);
        }
        aliases(shapes);
        aliases(layers);
        checkStop(stop);
    }
};
} // namespace cosmic::content::detail

namespace cosmic::content {
PayloadLimitExceeded::PayloadLimitExceeded(uint64_t used, uint64_t extra, uint64_t maximum)
    : std::runtime_error("Content payload limit exceeded. Active "+std::to_string(used)+
                         ", requested "+std::to_string(extra)+", limit "+std::to_string(maximum)+" bytes"),
      active(used), requested(extra), limit(maximum) {}

LevelAssets::LevelAssets(std::shared_ptr<const detail::StreamSelection> selected) : data(std::move(selected)) {}
const StreamUsage& LevelAssets::usage() const noexcept { return data->usage; }
std::span<const Mesh> LevelAssets::meshes() const noexcept { return data->shapes.assets; }
std::span<const Material> LevelAssets::materials() const noexcept { return data->layers.assets; }
const scene::AssetCatalog& LevelAssets::catalog() const noexcept { return data->directory->assets; }
uint32_t LevelAssets::textureSize() const noexcept { return data->directory->textureSize; }
float LevelAssets::chartDensity() const noexcept { return data->directory->density; }
bool LevelAssets::sameSelection(const LevelAssets& other) const noexcept {
    return data==other.data || (data->directory==other.data->directory &&
        data->shapes.same(other.data->shapes) && data->layers.same(other.data->layers));
}

bool LevelAssets::contains(const LevelAssets& other) const noexcept {
    return data==other.data || (data->directory==other.data->directory &&
        std::ranges::includes(meshes(),other.meshes(),{},&Mesh::id,&Mesh::id) &&
        std::ranges::includes(materials(),other.materials(),{},&Material::id,&Material::id));
}

uint32_t StreamPack::levelCount() const noexcept { return uint32_t(data->levels.size()); }

void StreamPack::verifyLevel(uint32_t ordinal, const scene::Document& scene, std::stop_token cancel) const {
    detail::checkStop(cancel);
    detail::require(ordinal<levelCount() && data->levels[ordinal]==detail::streamMask(scene,catalog(),cancel),
                    "Indexed level assets differ from authored bindings");
}

StreamUsage StreamPack::preloadedUsage(const scene::Document& scene, std::stop_token cancel) const {
    detail::checkStop(cancel);
    detail::require(levelCount()!=0,"No authored levels in this content index");
    auto mask=detail::streamMask(scene,catalog(),cancel);
    const auto shapes=data->meshPages.size();
    const auto pages=data->layout.shapes.size();
    detail::Words selected((pages+data->layout.layers.size()+63)/64);
    StreamUsage usage;
    for (size_t i=0;i<mask.size();++i) {
        detail::require((mask[i]&~data->combined[i])==0,"Level binding is outside the preloaded set");
        detail::visitBits(i,mask[i],[&](size_t ordinal) {
            const bool geometry=ordinal<shapes;
            const auto page=geometry ? data->meshPages[ordinal] : data->materialPages[ordinal-shapes];
            const auto slot=geometry ? page : pages+page;
            auto& word=selected[slot/64];
            const auto bit=uint64_t(1)<<(slot%64);
            if (word&bit) return;
            word|=bit;
            usage.residentBytes+=geometry ? data->meshBytes(page) : data->layerBytes(page);
            ++(geometry ? usage.geometryStreams : usage.pixelStreams);
        });
    }
    usage.reusedBytes=usage.residentBytes;
    usage.reusedMeshes=usage.geometryStreams;
    usage.reusedLayers=usage.pixelStreams;
    detail::checkStop(cancel);
    return usage;
}

StreamCosts StreamPack::together(std::stop_token cancel) const {
    detail::checkStop(cancel);
    if (!levelCount()) return {};
    detail::Words selected;
    return detail::Projection(*data).project(data->combined,selected);
}

StreamPlan StreamPack::plan(std::stop_token cancel) const {
    detail::checkStop(cancel);
    if (!levelCount()) return {};
    return detail::Projection(*data).plan(data->levels,data->combined,cancel);
}

StreamBudget::StreamBudget(LibraryPtr source) : library(std::move(source)) {
    if (!library) throw std::invalid_argument("A stream estimate requires a library");
    combined.resize((library->catalog().entries().size()+63)/64);
}

void StreamBudget::add(const scene::Document& scene, std::stop_token cancel) {
    detail::checkStop(cancel);
    detail::require(levels.size()<maxLevels,"Too many scenes for one stream estimate");
    auto mask=detail::streamMask(scene,library->catalog(),cancel);
    detail::checkStop(cancel);
    levels.push_back(std::move(mask));
    for (size_t i=0;i<combined.size();++i) combined[i]|=levels.back()[i];
}

StreamPlan StreamBudget::plan(std::stop_token cancel) const {
    detail::checkStop(cancel);
    return detail::Projection(*library).plan(levels,combined,cancel);
}

LevelAssetsPtr StreamPack::prepareTogether(std::stop_token cancel, WorkBatch* workers) const {
    detail::checkStop(cancel);
    detail::require(levelCount()!=0,"No authored levels in this content index");
    return prepareMask(data->combined,{},cancel,workers);
}

LevelAssetsPtr StreamPack::prepareLevel(uint32_t ordinal, const LevelAssetsPtr& previous,
                                       std::stop_token cancel, WorkBatch* workers) const {
    detail::checkStop(cancel);
    detail::require(ordinal<levelCount(),"Unknown registered level in content index");
    return prepareMask(data->levels[ordinal],previous,cancel,workers);
}

LevelAssetsPtr StreamPack::prepareMask(std::span<const uint64_t> mask, const LevelAssetsPtr& previous,
                                      std::stop_token cancel, WorkBatch* workers) const {
    detail::require(!previous || data==previous->data->directory,"Previous assets belong to another stream");
    auto selection=std::make_shared<detail::StreamSelection>();
    selection->directory=data;
    std::vector<uint8_t> wanted(catalog().entries().size());
    for (size_t i=0;i<mask.size();++i)
        detail::visitBits(i,mask[i],[&](size_t k) { wanted[k]=1; });
    selection->plan(wanted,previous ? previous->data.get() : nullptr);
    selection->load(cancel,workers);
    return LevelAssetsPtr(new LevelAssets(std::move(selection)));
}

LevelAssetsPtr StreamPack::prepare(const scene::Document& document, const LevelAssetsPtr& previous,
                                  std::stop_token cancel, WorkBatch* workers) const {
    detail::checkStop(cancel);
    detail::require(!previous || data==previous->data->directory,"Previous assets belong to another stream");
    auto selection=std::make_shared<detail::StreamSelection>();
    selection->directory=data;
    selection->plan(detail::selectAssets(document,data->assets,cancel),previous ? previous->data.get() : nullptr);
    selection->load(cancel,workers);
    return LevelAssetsPtr(new LevelAssets(std::move(selection)));
}
} // namespace cosmic::content
