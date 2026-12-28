#include "PackIO.h"
#include "Character.hpp"

#include <algorithm>
#include <bit>
#include <ranges>
#include <type_traits>
#include <unordered_set>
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

// Destroy arrays before returning their budget. A material light needs
// the triangle list after preload but can release its lighting atlas.
template<class T> struct PayloadPage {
    explicit PayloadPage(Charge charge) noexcept : held(std::move(charge)) {}
    Charge held;
    T data;
};

template<class T> struct Group {
    std::vector<T> assets;
    std::vector<uint32_t> owners;
    // Dense local slots are allocated by the first selected logical asset,
    // even when a page's original owner does not occur in this document.
    uint32_t plan(std::span<const uint8_t> selected, std::span<const scene::Asset> keys,
                  const auto& pages, size_t count) {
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
    dst.chartDensity=source.chartDensity;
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
        auto& bit=wanted[size_t(asset-entries.data())];
        return std::pair{asset,!std::exchange(bit,uint8_t(1))};
    };
    require(scene.objects.size()<=scene::Document::maxObjects,"Too many objects in level");
    size_t visited{};
    for (const auto& object : scene.objects) {
        if (!(visited++&255)) checkStop(cancel);
        if (object.light && object.light->projectionMaterial)
            visit(scene::AssetKind::Material,object.light->projectionMaterial);
        if (const auto& m=object.mesh) {
            const auto [mesh,first]=visit(scene::AssetKind::Mesh,m->asset);
            require(mesh->slots==m->materials.size(),"Incorrect level material count");
            // Switching a finish can restore a previously overridden slot.
            // Include the complete set once per logical mesh, even when
            // several models happen to share the same geometry page.
            if (first) for (const auto& variant:mesh->variants) for (const auto& choice:variant.choices) {
                if (!(visited++&255)) checkStop(cancel);
                visit(scene::AssetKind::Material,choice.original);
                visit(scene::AssetKind::Material,choice.material);
            }
            for (auto id : m->materials) visit(scene::AssetKind::Material,id);
        }
    }
    return wanted;
}

void readShape(pack::Reader& reader, const StreamDirectory& store, uint32_t page, Mesh& target,
               Charge& reservation) {
    const auto& range=store.layout.shapes[page];
    const auto size=store.meshBytes(page);
    auto block=std::make_shared<PayloadPage<Geometry>>(reservation.take(size));
    auto& geo=block->data;
    reader.select(range,size);
    reader.array(geo.vertices,UINT32_MAX);
    reader.array(geo.indices,UINT32_MAX);
    reader.array(geo.sections,maxSections);
    if (store.colored) reader.array(geo.colors,geo.vertices.size(),nullptr,true);
    if (store.attributes) pack::readAttributes(reader,geo,store.materialLayout.optics,store.materialLayout.mappings);
    if (store.typed) reader.array(geo.topologies,geo.sections.size(),nullptr,true);
    if (store.layout.channelRows) reader.array(geo.channels.storage,store.channelBytes(page),nullptr,true);
    require(store.channelBytes(page)==geo.channels.storage.size(),"Indexed vertex channel size differs from geometry");
    require(store.hasTopologies(page)==!geo.topologies.empty(),"Indexed topology table differs from geometry");
    SurfaceAtlas charts;
    target.chartDensity=store.scaled && store.density ? reader.chartRate() : store.density;
    if (store.density) reader.charts(charts,geo.sections.size());
    reader.finishPage(range);
    require(geo.bytes()+charts.bytes()==size,"Incorrect indexed geometry size");
    const auto* asset=store.assets.find(scene::AssetKind::Mesh,target.id);
    require(asset && geo.sections.size()==asset->slots,"Indexed mesh slots differ from the catalog");
    target.chartTests=validateShape(geo,charts.texels ? target.chartDensity : 0.f,target.bounds,reader.stop);
    if (store.density) {
        charts.validate(geo.sections,target.chartDensity,reader.stop,geo.topologies);
        auto atlas=std::make_shared<PayloadPage<SurfaceAtlas>>(block->held.take(charts.bytes()));
        atlas->data=std::move(charts);
        target.charts=std::shared_ptr<const SurfaceAtlas>(atlas,&atlas->data);
    }
    target.data=std::shared_ptr<const Geometry>(block,&geo);
}

std::shared_ptr<Snapshot> imageLease(Charge& reservation,uint64_t size) {
    auto block=std::make_shared<PayloadPage<Snapshot>>(reservation.take(size));
    return std::shared_ptr<Snapshot>(block,&block->data);
}

void readLayer(pack::Reader& reader, const StreamDirectory& store, uint32_t page, Material& target,
               Charge& reservation,std::span<const NativeImage> images) {
    const auto& range=store.layout.layers[page];
    const auto size=store.layerBytes(page);
    auto block=std::make_shared<PayloadPage<Pixels>>(reservation.take(size));
    auto& image=block->data;
    reader.select(range,size);
    pack::readSurface(reader,image,store.profiled,store.extended,store.attributes);
    const auto length=size_t(store.textureSize)*store.textureSize*4;
    reader.array(image.color,length);
    reader.array(image.surface,length);
    if (store.extended) reader.array(image.lighting,length,nullptr,true);
    if (store.independent) reader.array(image.reflectance,length,nullptr,true);
    if (!store.expressions.empty()) image.native.expressions=store.expressions.at(page);
    if (!images.empty()) pack::readNative(reader,image,store.materialLayout,nullptr,&store.images.bindings.at(page),images);
    else if (store.native) {
        // Inline V9/V10 images can also be retained independently of the
        // working pixels. Split their leases as the lengths are validated.
        pack::readNative(reader,image,store.materialLayout,nullptr,nullptr,{},[&](uint64_t bytes) {
            return imageLease(block->held,bytes);
        });
    }
    require(image.valid(),"Invalid indexed material profile or channels");
    require(image.validImages(length),"Invalid indexed image dimensions");
    reader.finishPage(range);
    require((images.empty() ? image.bytes() : image.workingBytes())==size,"Incorrect indexed material size");
    target.data=std::shared_ptr<const Pixels>(block,&image);
}

void readImagePage(pack::Reader& reader, const StreamRange& range, NativeImage& target, Charge& reservation) {
    reader.select(range,range.size);
    auto image=pack::readImage(reader,range.size,[&](uint64_t size) {
        return imageLease(reservation,size);
    },&range.digest);
    reader.finishPage(range);
    target=std::move(image);
}
} // namespace

std::vector<uint64_t> streamMask(const scene::Document& scene,const scene::AssetCatalog& catalog,
                                 std::span<const ImageLight> skies,std::stop_token cancel) {
    auto keys=selectAssets(scene,catalog,cancel);
    const auto assets=keys.size();
    keys.resize(assets+skies.size());
    if (scene.environment && scene.environment->skyModel==scene::SkyModel::ImageBased) {
        const auto light=std::ranges::find(skies,scene.environment->panorama,&ImageLight::id);
        require(light!=skies.end(),"Selected environment is missing from this library");
        keys[assets+size_t(light-skies.begin())]=1;
    }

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

constexpr uint64_t sectionBytes(uint64_t count,bool typed) noexcept {
    return count*(sizeof(MeshRange)+(typed ? sizeof(MeshTopology) : 0));
}

struct PoseCost {
    uint64_t bytes{},rows{},extraWords{},channels{};
    bool tangents{};
    void add(uint64_t payload,const SkinUpload* skin) {
        bytes+=payload;
        if (!skin) return;
        tangents|=skin->tangents;
        rows+=skin->rows;
        extraWords+=skin->extraWords;
    }
    // Every selected skin needs one deformation range per reserved
    // pose, including its mesh sections and charts. Rigid levels in a
    // character game need no animation upload.
    uint64_t upload(StreamCosts base,uint32_t slots) const {
        if (!bytes) return base.upload;
        return base.payload-channels+bytes*(slots-1)+((tangents ? rows*sizeof(glm::vec4) : 0)+extraWords*16)*slots;
    }
};

class Projection final {
    std::vector<uint32_t> pages;
    std::vector<StreamCosts> prices;
    std::vector<uint32_t> channelSizes;
    std::vector<uint8_t> animated;
    std::vector<SkinUpload> skins;
    std::vector<ImageRefs> bindings;
    size_t firstLayer{},firstImage{};
public:
    Projection(const StreamDirectory& store,const CharacterMotion* motion) {
        skins=store.skins;
        const auto shapeCount=uint32_t(store.layout.shapes.size());
        firstLayer=shapeCount;
        firstImage=shapeCount+store.layout.layers.size();
        prices.resize(firstImage);
        channelSizes.resize(firstLayer);
        bindings=store.images.bindings;
        for (const auto& page:store.images.pages) prices.push_back({page.size,page.size});
        pages.reserve(store.assets.entries().size());
        for (auto page : store.meshPages) {
            const auto payload=store.meshBytes(page);
            const auto id=store.assets.entries()[pages.size()].id;
            const bool bound=skins.empty() ? id==Character::legacyMesh : skins[pages.size()].animated();
            const bool active=motion ? motion->part(id)!=nullptr : bound;
            if (motion && !skins.empty())
                require(bound==active && skins[pages.size()].morph==motion->usesPosedVertices(id),
                        "Indexed animation bindings differ from the rig");
            animated.push_back(active);
            const auto slots=store.assets.entries()[pages.size()].slots;
            channelSizes[page]=store.channelBytes(page);
            prices[page]={payload,payload-channelSizes[page]-sectionBytes(slots,store.hasTopologies(page))};
            pages.push_back(page);
        }
        for (auto page : store.materialPages) {
            const auto payload=store.layerBytes(page);
            prices[shapeCount+page]={payload,payload};
            pages.push_back(shapeCount+page);
        }
        for (const auto& sky:store.lightPages) {
            uint64_t bytes{};
            for (const auto& face:sky) bytes+=face.size;
            pages.push_back(uint32_t(prices.size()));
            prices.push_back({bytes,bytes});
        }
    }

    Projection(const Library& library,const CharacterMotion* motion,std::stop_token stop) {
        skins=skinUploads(library,motion,stop);
        const auto shapes=library.stats().geometryStreams;
        firstLayer=shapes;
        firstImage=size_t(shapes)+library.stats().pixelStreams;
        prices.resize(firstImage);
        channelSizes.resize(firstLayer);
        pack::ImageIndex images(library.materials());
        bindings=std::move(images.bindings);
        for (const auto* image:images.pages) prices.push_back({image->size(),image->size()});
        pages.reserve(library.catalog().entries().size());
        for (const auto& mesh : library.meshes()) {
            animated.push_back(motion ? motion->part(mesh.id)!=nullptr : mesh.id==Character::legacyMesh);
            const auto payload=mesh.cookedBytes();
            channelSizes.at(mesh.storage.slot)=uint32_t(mesh.data->channels.storage.size());
            prices.at(mesh.storage.slot)={payload,payload-channelSizes[mesh.storage.slot]-
                sectionBytes(mesh.data->sections.size(),!mesh.data->topologies.empty())};
            pages.push_back(mesh.storage.slot);
        }
        for (const auto& material : library.materials()) {
            const auto payload=bindings.empty() ? material.data->bytes() : material.data->workingBytes();
            const auto page=shapes+material.storage.slot;
            prices.at(page)={payload,payload};
            pages.push_back(page);
        }
        for (const auto& sky:library.imageLights()) {
            uint64_t bytes{};
            for (const auto& face:sky.faces) bytes+=face.encoded.size();
            pages.push_back(uint32_t(prices.size()));
            prices.push_back({bytes,bytes});
        }
    }

    StreamCosts project(const Words& keys, Words& selected,uint32_t characterSlots) const {
        require(characterSlots<=4096,"Invalid character slot count");
        StreamCosts cost;
        PoseCost poses;
        selected.assign((prices.size()+63)/64,0);
        auto select=[&](size_t page) {
            const auto bit=uint64_t(1)<<(page%64);
            auto& word=selected[page/64];
            if (word&bit) return false;
            word|=bit;
            cost.payload+=prices[page].payload;
            cost.upload+=prices[page].upload;
            if (page<channelSizes.size()) poses.channels+=channelSizes[page];
            return true;
        };
        for (size_t i=0;i<keys.size();++i) visitBits(i,keys[i],[&](size_t ordinal) {
            const auto page=pages[ordinal];
            if (characterSlots && ordinal<animated.size() && animated[ordinal])
                poses.add(prices[page].payload-channelSizes[page],skins.empty() ? nullptr : &skins[ordinal]);
            if (select(page) && !bindings.empty() && page>=firstLayer && page<firstImage)
                for (auto id:bindings[page-firstLayer]) if (id) select(firstImage+id-1);
        });
        cost.upload=poses.upload(cost,characterSlots);
        return cost;
    }

    uint64_t extra(const Words& a, const Words& b) const {
        uint64_t bytes{};
        for (size_t i=0;i<a.size();++i)
            visitBits(i,a[i]&~b[i],[&](size_t page) { bytes+=prices[page].payload; });
        return bytes;
    }

    StreamPlan plan(std::span<const Words> levels, const Words& combined, std::stop_token cancel,
                    std::span<const uint8_t> routes,uint32_t characterSlots) const {
        StreamPlan result{uint32_t(levels.size())};
        require(routes.empty() || (routes.size()==levels.size()*levels.size() &&
                std::ranges::all_of(routes,[](uint8_t edge){ return edge<=1; })),"Invalid indexed level routes");
        if (!result.levels) return result;
        std::vector<Words> masks(result.levels);
        std::vector<uint64_t> sizes(result.levels);
        result.together=project(combined,masks.front(),characterSlots);
        for (uint32_t i=0;i<result.levels;++i) {
            checkStop(cancel);
            auto cost=project(levels[i],masks[i],characterSlots);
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
                if (!routes.empty() && !routes[i*result.levels+j] && !routes[j*result.levels+i]) continue;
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
    std::vector<NativeImage> images;
    std::vector<uint8_t> selectedImages;
    std::vector<ImageLight> skies;
    std::vector<std::pair<size_t,size_t>> pendingSkies;
    StreamUsage usage;

    void plan(std::span<const uint8_t> all, const StreamSelection* old) {
        const auto& store=*directory;
        const auto entries=store.assets.entries();
        const auto n=store.meshPages.size();
        usage.geometryStreams=shapes.plan(all.first(n),entries.first(n),store.meshPages,store.layout.shapes.size());
        usage.pixelStreams=layers.plan(all.subspan(n,entries.size()-n),entries.subspan(n),store.materialPages,store.layout.layers.size());
        for (size_t i=0;i<store.imageLights.size();++i) if (all[entries.size()+i]) {
            auto& current=skies.emplace_back(store.imageLights[i]);
            uint64_t size{};
            for (const auto& face:store.lightPages[i]) size+=face.size;
            usage.residentBytes+=size;
            if (old) {
                const auto cached=std::ranges::find(old->skies,current.id,&ImageLight::id);
                if (cached!=old->skies.end()) {
                    current=*cached;
                    usage.reusedBytes+=size;
                    continue;
                }
            }
            pendingSkies.emplace_back(i,skies.size()-1);
        }
        inherit(shapes,old ? &old->shapes : nullptr,[&](uint32_t p) { return store.meshBytes(p); },
                usage,usage.reusedMeshes);
        inherit(layers,old ? &old->layers : nullptr,[&](uint32_t p) { return store.layerBytes(p); },
                usage,usage.reusedLayers);
        const auto& directoryImages=store.images;
        images.resize(directoryImages.pages.size());
        selectedImages.resize(images.size());
        for (size_t p=0;p<directoryImages.bindings.size();++p) if (layers.lookup(p)) {
            for (auto id:directoryImages.bindings[p]) {
                if (!id || selectedImages[id-1]) continue;
                const auto image=id-1;
                selectedImages[image]=1;
                const auto size=directoryImages.pages[image].size;
                usage.residentBytes+=size;
                if (old && !old->images[image].encoded.empty()) {
                    images[image]=old->images[image];
                    usage.reusedBytes+=size;
                }
            }
        }
    }

    void load(std::stop_token stop, WorkBatch* workers) {
        checkStop(stop);
        const auto& store=*directory;
        Charge reservation(store.pool,usage.addedBytes());
        if (!reservation.empty()) {
            require(regularEntry(store.pack) && fs::file_size(store.pack)==store.layout.bytes,
                    "Indexed pack changed size or type");
            if (!pendingSkies.empty()) {
                pack::Reader reader(store.pack,store.layout.bytes,stop);
                require(reader.probe()==store.layout.digest,"Indexed pack changed identity");
                usage.bytesRead+=32;
                for (auto [input,output]:pendingSkies) {
                    auto& light=skies[output];
                    for (const auto& page:store.lightPages[input]) {
                        readImagePage(reader,page,light.faces.emplace_back(),reservation);
                        usage.bytesRead+=page.size;
                    }
                    require(light.digest==light.identity(),"Invalid indexed image light identity");
                    light.validate(stop);
                }
            }
            // Schedule physical streams, never logical aliases. Each task
            // owns a disjoint reservation and writes to a stable slot. Each
            // lane opens its own handle, so no file cursor crosses threads.
            struct Page {
                uint32_t index;
                Mesh* shape;
                Material* material;
                Charge reserved;
                NativeImage* image{};
            };
            std::vector<Page> pages;
            pages.reserve(usage.geometryStreams-usage.reusedMeshes+usage.pixelStreams-usage.reusedLayers+
                          std::ranges::count(selectedImages,uint8_t(1)));
            for (uint32_t p=0;p<images.size();++p) if (selectedImages[p] && images[p].encoded.empty()) {
                const auto size=store.images.pages[p].size;
                pages.push_back({p,nullptr,nullptr,reservation.take(size),&images[p]});
                usage.bytesRead+=size;
            }
            const auto imageCount=pages.size();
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
            if (!reservation.empty() || (pages.empty() && pendingSkies.empty())) throw std::logic_error("Incomplete content reservation");
            // Publish image pages first. A material can then reference any
            // selected image without waiting on a different worker's slot.
            auto loadPages=[&](std::span<Page> tasks) {
                if (tasks.empty()) return;
                const auto count=uint32_t(tasks.size());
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
                            auto& part=tasks[i];
                            if (part.shape) readShape(reader,store,part.index,*part.shape,part.reserved);
                            else if (part.image) readImagePage(reader,store.images.pages[part.index],*part.image,part.reserved);
                            else readLayer(reader,store,part.index,*part.material,part.reserved,images);
                        }
                    } catch (...) {
                        failed.store(true,std::memory_order_relaxed);
                        throw;
                    }
                };
                if (lanes>1) workers->run(lanes,lane);
                else lane(0);
            };
            loadPages(std::span(pages).first(imageCount));
            loadPages(std::span(pages).subspan(imageCount));
        }
        aliases(shapes);
        aliases(layers);
        checkStop(stop);
    }
};
} // namespace cosmic::content::detail

namespace cosmic::content {
SceneAssets::Selection::Selection(LibraryPtr library,const scene::Document& document) : source(std::move(library)) {
    if (!source) throw std::invalid_argument("Scene asset selection requires a library");
    wanted=detail::selectAssets(document,source->catalog(),{});
}

void SceneAssets::Selection::retain(const Selection& previous,const Limits& limits) {
    if (source!=previous.source || wanted.size()!=previous.wanted.size())
        throw std::invalid_argument("Cannot retain scene bindings from another library");
    const auto detail=limits.textures.detailBytes;
    if (limits.uploadBytes!=UINT64_MAX || limits.gpuBytes ||
        (detail && detail!=UINT64_MAX)) return;
    // Every rig has a solver limit, even with no active controller.
    // CharacterMotion::estimateBinding reserves all rig material targets
    // independently of the selected layers. Only retain those layers
    // under a solver cap when the mesh set (skins and morphs) is unchanged.
    const auto meshes=source->meshes().size();
    if (limits.solverBytes!=UINT64_MAX &&
        !std::ranges::equal(std::span(wanted).first(meshes),std::span(previous.wanted).first(meshes))) return;
    // History alone can push an otherwise resident document into the
    // adaptive streaming path. It must be possible to transfer a full row.
    if (!detail && limits.textures.bytesPerFrame<4ull*source->textureSize()) return;
    for (size_t i=0;i<wanted.size();++i) wanted[i]|=previous.wanted[i];
}

SceneAssets::SceneAssets(Selection selected) : active(std::move(selected)) {
    const auto& source=*library();
    const auto entries=source.catalog().entries();
    const std::span<const uint8_t> wanted(active.wanted);
    // As with an indexed level, an alias may be the only selected user
    // of a physical page. Include its own bindings and the owner's data.
    auto gather=[&]<class T>(std::span<const T> items,size_t first,uint32_t streams,
                              std::vector<T>& output) {
        detail::Group<T> group;
        const auto pages=items | std::views::transform([](const T& item){return item.storage.slot;});
        const auto count=group.plan(wanted.subspan(first,items.size()),entries.subspan(first,items.size()),pages,streams);
        size_t local{};
        for (size_t i=0;i<items.size();++i) if (wanted[first+i]) {
            auto& item=group.assets[local++];
            detail::share(item,items[items[i].storage.owner]);
            if constexpr (std::is_same_v<T,Mesh>) item.materials=items[i].materials;
        }
        output=std::move(group.assets);
        return count;
    };
    totals.geometryStreams=gather(source.meshes(),0,source.stats().geometryStreams,shapes);
    totals.pixelStreams=gather(source.materials(),source.meshes().size(),source.stats().pixelStreams,layers);
    for (size_t i=0;i<shapes.size();++i)
        if (shapes[i].storage.owner==i) totals.residentBytes+=shapes[i].cookedBytes();
    std::unordered_set<const uint8_t*> images;
    for (size_t i=0;i<layers.size();++i) if (layers[i].storage.owner==i) {
        const auto& pixels=*layers[i].data;
        totals.residentBytes+=pixels.workingBytes();
        for (const auto& map:pixels.native.maps)
            if (!map.encoded.empty() && images.insert(map.encoded.data()).second)
                totals.residentBytes+=map.encoded.size();
    }
    totals.reusedBytes=totals.residentBytes;
    totals.reusedMeshes=totals.geometryStreams;
    totals.reusedLayers=totals.pixelStreams;
}

bool SceneAssets::sameLayout(const SceneAssets& other) const noexcept {
    return std::ranges::equal(shapes,other.shapes,[](const Mesh& a,const Mesh& b) {
        return a.id==b.id && a.materials==b.materials;
    }) && std::ranges::equal(layers,other.layers,{},&Material::id,&Material::id);
}

PayloadLimitExceeded::PayloadLimitExceeded(uint64_t used, uint64_t extra, uint64_t maximum)
    : std::runtime_error("Content payload limit exceeded. Active "+std::to_string(used)+
                         ", requested "+std::to_string(extra)+", limit "+std::to_string(maximum)+" bytes"),
      active(used), requested(extra), limit(maximum) {}

LevelAssets::LevelAssets(std::shared_ptr<const detail::StreamSelection> selected) : data(std::move(selected)) {}
const StreamUsage& LevelAssets::usage() const noexcept { return data->usage; }

uint64_t LevelAssets::uploadBytes(uint32_t characterSlots,const CharacterMotion* motion) const {
    detail::require(characterSlots<=4096,"Invalid character slot count");
    const auto shapes=meshes();
    const auto& store=*data->directory;
    const auto payload=usage().residentBytes;
    StreamCosts cost{payload,payload};
    detail::PoseCost poses;
    for (size_t i=0;i<shapes.size();++i) {
        const auto& mesh=shapes[i];
        // Rigid uploads retain range and primitive type metadata in
        // the model. The staging arrays contain the renderable streams.
        const auto channelBytes=mesh.data->channels.storage.size();
        if (mesh.storage.owner==i) {
            poses.channels+=channelBytes;
            cost.upload-=detail::sectionBytes(mesh.data->sections.size(),!mesh.data->topologies.empty())+channelBytes;
        }
        if (!characterSlots) continue;
        if (motion) {
            if (motion->part(mesh.id)) return motion->estimate(shapes,payload,characterSlots).uploadBytes;
        } else if (store.skins.empty()) {
            if (mesh.id==Character::legacyMesh) poses.add(mesh.cookedBytes()-channelBytes,nullptr);
        } else {
            const auto* asset=store.assets.find(scene::AssetKind::Mesh,mesh.id);
            detail::require(asset,"Missing selected animation binding");
            const auto& skin=store.skins[size_t(asset-store.assets.entries().data())];
            if (skin.animated()) poses.add(mesh.cookedBytes()-channelBytes,&skin);
        }
    }
    return poses.upload(cost,characterSlots);
}
std::span<const Mesh> LevelAssets::meshes() const noexcept { return data->shapes.assets; }
std::span<const Material> LevelAssets::materials() const noexcept { return data->layers.assets; }
std::span<const ImageLight> LevelAssets::imageLights() const noexcept { return data->skies; }
const scene::AssetCatalog& LevelAssets::catalog() const noexcept { return data->directory->assets; }
const Digest& LevelAssets::packDigest() const noexcept { return data->directory->layout.digest; }
uint32_t LevelAssets::textureSize() const noexcept { return data->directory->textureSize; }
float LevelAssets::chartDensity() const noexcept { return data->directory->density; }
bool LevelAssets::sameSelection(const LevelAssets& other) const noexcept {
    return data==other.data || (data->directory==other.data->directory &&
        std::ranges::equal(imageLights(),other.imageLights(),{},&ImageLight::id,&ImageLight::id) &&
        data->shapes.same(other.data->shapes) && data->layers.same(other.data->layers));
}

bool LevelAssets::contains(const LevelAssets& other) const noexcept {
    return data==other.data || (data->directory==other.data->directory &&
        std::ranges::all_of(other.imageLights(),[&](const auto& sky) {
            return std::ranges::find(imageLights(),sky.id,&ImageLight::id)!=imageLights().end();
        }) &&
        std::ranges::includes(meshes(),other.meshes(),{},&Mesh::id,&Mesh::id) &&
        std::ranges::includes(materials(),other.materials(),{},&Material::id,&Material::id));
}

uint32_t StreamPack::levelCount() const noexcept { return uint32_t(data->levels.size()); }

void StreamPack::verifyLevel(uint32_t ordinal, const scene::Document& scene, std::stop_token cancel) const {
    detail::checkStop(cancel);
    detail::require(ordinal<levelCount() && data->levels[ordinal]==detail::streamMask(scene,catalog(),data->imageLights,cancel),
                    "Indexed level assets differ from authored bindings");
}

StreamUsage StreamPack::preloadedUsage(const scene::Document& scene, std::stop_token cancel) const {
    detail::checkStop(cancel);
    detail::require(levelCount()!=0,"No authored levels in this content index");
    auto mask=detail::streamMask(scene,catalog(),data->imageLights,cancel);
    const auto shapes=data->meshPages.size();
    const auto pages=data->layout.shapes.size();
    detail::Words selected((pages+data->layout.layers.size()+63)/64);
    std::vector<uint8_t> images(data->images.pages.size());
    StreamUsage usage;
    for (size_t i=0;i<mask.size();++i) {
        detail::require((mask[i]&~data->combined[i])==0,"Level binding is outside the preloaded set");
        detail::visitBits(i,mask[i],[&](size_t ordinal) {
            if (ordinal>=data->assets.entries().size()) {
                for (const auto& page:data->lightPages[ordinal-data->assets.entries().size()]) usage.residentBytes+=page.size;
                return;
            }
            const bool geometry=ordinal<shapes;
            const auto page=geometry ? data->meshPages[ordinal] : data->materialPages[ordinal-shapes];
            const auto slot=geometry ? page : pages+page;
            auto& word=selected[slot/64];
            const auto bit=uint64_t(1)<<(slot%64);
            if (word&bit) return;
            word|=bit;
            usage.residentBytes+=geometry ? data->meshBytes(page) : data->layerBytes(page);
            if (!geometry && !images.empty()) for (auto id:data->images.bindings[page]) {
                if (!id || images[id-1]) continue;
                images[id-1]=1;
                usage.residentBytes+=data->images.pages[id-1].size;
            }
            ++(geometry ? usage.geometryStreams : usage.pixelStreams);
        });
    }
    usage.reusedBytes=usage.residentBytes;
    usage.reusedMeshes=usage.geometryStreams;
    usage.reusedLayers=usage.pixelStreams;
    detail::checkStop(cancel);
    return usage;
}

StreamCosts StreamPack::together(std::stop_token cancel,uint32_t characterSlots,
                                       const CharacterMotion* motion) const {
    detail::checkStop(cancel);
    if (!levelCount()) return {};
    detail::Words selected;
    return detail::Projection(*data,motion).project(data->combined,selected,characterSlots);
}

StreamPlan StreamPack::plan(std::stop_token cancel, std::span<const uint8_t> routes,uint32_t characterSlots,
                                       const CharacterMotion* motion) const {
    detail::checkStop(cancel);
    if (!levelCount() && routes.empty()) return {};
    return detail::Projection(*data,motion).plan(data->levels,data->combined,cancel,routes,characterSlots);
}

StreamBudget::StreamBudget(LibraryPtr source) : library(std::move(source)) {
    if (!library) throw std::invalid_argument("A stream estimate requires a library");
    combined.resize((library->catalog().entries().size()+library->imageLights().size()+63)/64);
}

void StreamBudget::add(const scene::Document& scene, std::stop_token cancel) {
    detail::checkStop(cancel);
    detail::require(levels.size()<maxLevels,"Too many scenes for one stream estimate");
    auto mask=detail::streamMask(scene,library->catalog(),library->imageLights(),cancel);
    detail::checkStop(cancel);
    levels.push_back(std::move(mask));
    for (size_t i=0;i<combined.size();++i) combined[i]|=levels.back()[i];
}

StreamPlan StreamBudget::plan(std::stop_token cancel, std::span<const uint8_t> routes,uint32_t characterSlots,
                              const CharacterMotion* motion) const {
    detail::checkStop(cancel);
    if (characterSlots && !motion) motion=library->motion().get();
    return detail::Projection(*library,characterSlots ? motion : nullptr,cancel)
        .plan(levels,combined,cancel,routes,characterSlots);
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
    std::vector<uint8_t> wanted(catalog().entries().size()+data->imageLights.size());
    for (size_t i=0;i<mask.size();++i)
        detail::visitBits(i,mask[i],[&](size_t k) { wanted[k]=1; });
    selection->plan(wanted,previous ? previous->data.get() : nullptr);
    selection->load(cancel,workers);
    return LevelAssetsPtr(new LevelAssets(std::move(selection)));
}

LevelAssetsPtr StreamPack::prepare(const scene::Document& document, const LevelAssetsPtr& previous,
                                  std::stop_token cancel, WorkBatch* workers) const {
    detail::checkStop(cancel);
    return prepareMask(detail::streamMask(document,data->assets,data->imageLights,cancel),previous,cancel,workers);
}
} // namespace cosmic::content
