#include "RenderAssets.hpp"

#include "ModelUpload.hpp"
#include "Images.h"
#include "MaterialSampling.h"
#include <map>
#include <tuple>
#include "LevelView.hpp"
#include <Renderer/Emitters.hpp>
#include <Renderer/NativeDecode.hpp>
#include <Renderer/PreparedSurface.hpp>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <unordered_map>

namespace cosmic::content {
namespace {
bool exactCoverage(const Pixels& pixels) {
    return pixels.cutoff>0 || pixels.profile.model==SurfaceModel::Emitter;
}

using detail::mapSampler;

// A constant material may still have its own emission, coverage or
// specular workflow. Empty native maps and unit factors reproduce the
// canonical working swatch. Older packs can also carry real pixels with
// no native maps, so verify all channels before omitting a working layer.
bool nativeSurface(const Pixels& pixels) noexcept {
    if (pixels.native.present()) return true;
    if (!pixels.lighting.empty() || pixels.color.empty() || pixels.color.size()%4 ||
        pixels.surface.size()!=pixels.color.size() ||
        (!pixels.reflectance.empty() && pixels.reflectance.size()!=pixels.color.size())) return false;
    const auto white=[](uint8_t v) { return v==255; };
    if (!std::ranges::all_of(pixels.color,white) || !std::ranges::all_of(pixels.reflectance,white)) return false;
    const auto finish=pixels.reflectance.empty() ? 255 : 0;
    for (size_t i=0;i<pixels.surface.size();i+=4)
        if (pixels.surface[i]!=128 || pixels.surface[i+1]!=128 ||
            pixels.surface[i+2]!=finish || pixels.surface[i+3]!=finish) return false;
    return true;
}

std::shared_ptr<const NativeTextures> nativePlan(std::span<const Material> materials,
                                                  std::span<const NativeTextures::Motion> motion={}) {
    if (motion.empty() && std::ranges::none_of(materials,[](const auto& layer){ return nativeSurface(*layer.data); })) return {};
    auto source=std::make_shared<NativeTextures>();
    // Hash encoded content, never a path. Share a mip chain only where
    // the transfer function, edge/coverage rules and normal encoding match.
    std::map<std::tuple<std::array<uint8_t,32>,uint32_t,bool,bool,bool>,uint32_t> known;
    std::unordered_map<const uint8_t*,detail::ImageLayout> sources;
    for (const auto& material:materials) {
        if (material.storage.slot!=source->layers.size()) continue;
        auto& layer=source->layers.emplace_back();
        const auto& pixels=*material.data;
        const auto& native=pixels.native;
        if (!motion.empty()) layer.motion=motion[material.storage.slot];
        if (!layer.motion.active && !nativeSurface(pixels)) continue;
        layer.active=true;
        layer.alpha=pixels.blend || pixels.cutoff>0 || layer.motion.cutoff;
        layer.specular=!pixels.reflectance.empty();
        layer.factors=native.factors;
        layer.expressions=native.expressions;
        size_t operand{};
        for (size_t i=0;i<native.maps.size();++i) {
            const auto& image=native.maps[i];
            if (image.encoded.empty()) continue;
            const auto* step=static_cast<const TextureStep*>(nullptr);
            if (i>=materialMapCount) {
                while (layer.expressions.steps.at(operand).op!=TextureStep::sample) ++operand;
                step=&layer.expressions.steps.at(operand++);
            }
            const auto map=MaterialMap(step ? step->target : uint32_t(i));
            const auto root=map>=MaterialMap::Count ? TextureSampler{} : mapSampler(pixels,map);
            const auto sampler=step ? step->sampling() : root;
            const bool srgb=map<MaterialMap::Count ? colorMap(map,layer.specular,root.channel()) :
                step->target==TextureStep::filter && !layer.expressions.refraction.filterChannel;
            const bool coverage=map==MaterialMap::Color && ((layer.alpha && !layer.expressions.baseColorRGBOnly) ||
                (!layer.expressions.steps.empty() &&
                layer.expressions.steps.front().target==uint32_t(MaterialMap::Color)));
            auto [file,first]=sources.try_emplace(image.encoded.data());
            if (first) {
                file->second=detail::imageLayout(image.encoded);
                source->sourceBytes+=image.encoded.size();
            }
            const auto& digest=image.encoded.digest();
            const auto layout=file->second;
            const bool normal=layout.redGreen && (map==MaterialMap::Normal || map==MaterialMap::CoatNormal);
            auto [entry,added]=known.try_emplace(std::tuple(digest.bytes,sampler.bits&15u,srgb,coverage,normal),
                                                 uint32_t(source->images.size()+1));
            if (step) layer.expressionImages.push_back(entry->second);
            else layer.images[i]=entry->second;
            if (!added) continue;
            source->images.push_back({image.width,image.height,srgb,IndependentDecode{
                [owner=material.data,i,srgb,coverage,sampler,normal](std::span<uint8_t> chain,
                                                                  std::pmr::memory_resource& scratch) {
                    const auto& original=owner->native.maps[i];
                    detail::nativeMipChain(original.encoded,original.width,original.height,srgb,coverage,sampler,
                                           chain,normal,scratch);
                }},layout.wide,layout.storage(normal)});
        }
    }
    return source;
}

struct MipLayout {
    uint32_t layers{},pinned{},tail{};
    uint64_t pairBytes{},budget{};
    MipLayout(std::span<const Material> materials,uint32_t side,TexturePolicy policy,
              std::span<const NativeTextures::Motion> motion) noexcept {
        if (materials.empty() || !side) return;
        for (const auto& layer:materials)
            if (layer.storage.slot==layers) {
                ++layers;
                if (exactCoverage(*layer.data) ||
                    (layer.storage.slot<motion.size() && motion[layer.storage.slot].cutoff)) ++pinned;
            }
        for (auto extent=side;extent;extent>>=1) pairBytes+=uint64_t(extent)*extent*8;
        budget=policy.detailBytes ? policy.detailBytes :
               std::max<uint64_t>(256ull<<20,pairBytes*(pinned+2));
        if (pairBytes*layers<=budget) return;
        tail=side/2;
        while (tail>policy.residentSide) tail>>=1;
    }
};
}

uint64_t ModelUpload::savedBytes(std::span<const Material> materials,uint32_t side,TexturePolicy policy,
                                 std::span<const NativeTextures::Motion> motion) noexcept {
    const MipLayout plan(materials,side,policy,motion);
    return plan.tail ? uint64_t(plan.layers)*8*(uint64_t(side)*side-uint64_t(plan.tail)*plan.tail) : 0;
}

standard::TexturePlan ModelUpload::texturePlan(std::span<const Material> materials,uint32_t side,TexturePolicy policy,
                                                std::span<const NativeTextures::Motion> motion) {
    const MipLayout plan(materials,side,policy,motion);
    if (!motion.empty() && motion.size()!=plan.layers) throw std::invalid_argument("Wrong material motion count");
    auto native=nativePlan(materials,motion);
    if (!plan.layers || plan.pairBytes*plan.layers<=plan.budget) return {0,{},std::move(native)};
    if (!plan.tail || policy.bytesPerFrame<4ull*side)
        throw std::invalid_argument("Streaming needs a resident mip and an upload budget of at least one texture row");
    auto source=std::make_shared<TextureSource>();
    source->colorSide=source->surfaceSide=side;
    source->budgetBytes=plan.budget;
    source->bytesPerFrame=policy.bytesPerFrame;
    source->pinned.reserve(plan.pinned);
    std::vector<std::shared_ptr<const Pixels>> pages;
    pages.reserve(plan.layers);
    for (const auto& layer:materials) {
        const auto slot=layer.storage.slot;
        if (slot!=pages.size()) continue;
        pages.push_back(layer.data);
        if (exactCoverage(*layer.data) || (!motion.empty() && motion[slot].cutoff)) source->pinned.push_back(slot);
    }
    // The native directory is immutable for a streamed scene. These
    // layers already resolve every sample (including cutout and emission)
    // at native detail. Promoting a second, unused copy also invalidates
    // lighting history for no change in any sampled texel.
    source->compactNative=native && std::ranges::any_of(native->layers,
        [](const auto& layer){ return layer.active; });
    const auto slots=plan.budget/plan.pairBytes;
    if (slots<plan.pinned+2) {
        // A pool that holds every working layer needs no replacement.
        const auto raw=native ? uint32_t(std::ranges::count_if(native->layers,
            [](const auto& layer){ return !layer.active; })) : plan.layers;
        const auto pins=native ? uint32_t(std::ranges::count_if(source->pinned,
            [&](uint32_t slot){ return !native->layers[slot].active; })) : plan.pinned;
        if (!slots || slots<std::min(raw,pins+2))
            throw std::length_error("Texture detail budget needs room for cutout and emission data, a visible layer and a replacement");
    }
    source->read=[pages=std::move(pages)](uint32_t slot,std::span<uint8_t> color,std::span<uint8_t> maps) {
        const auto& pixels=*pages.at(slot);
        if (color.size()!=pixels.color.size() || maps.size()!=pixels.surface.size())
            throw std::invalid_argument("Texture page dimensions changed while streaming");
        std::ranges::copy(pixels.color,color.begin());
        std::ranges::copy(pixels.surface,maps.begin());
    };
    return {plan.tail,std::move(source),std::move(native)};
}

void ModelUpload::appendMaterials(std::span<const Material> materials,uint32_t side,
        std::vector<standard::TextureLayer>& layers,std::vector<SceneMaterial>& table) {
    for (const auto& material:materials) {
        const auto& pixels=*material.data;
        const auto slot=material.storage.slot;
        if (slot==layers.size()) {
            // The authored lighting and specular maps already live in the
            // native directory. Keep the auxiliary image exclusively for
            // older packed materials without an authored representation.
            const bool native=nativeSurface(pixels);
            layers.push_back({{side,pixels.color},{side,pixels.surface},
                              native ? TextureArray{} : TextureArray{side,pixels.lighting},
                              native ? TextureArray{} : TextureArray{side,pixels.reflectance}});
        }
        const auto& profile=pixels.profile;
        if (pixels.decal) table.push_back(standard::decal(slot));
        else if (pixels.native.factors.film.transmission>0)
            table.push_back(standard::transmission(slot,pixels.cutoff,pixels.blend));
        else if (pixels.blend && !profile.unlit()) table.push_back(standard::blend(slot));
        else switch (profile.model) {
        case SurfaceModel::Unlit:
        case SurfaceModel::UnlitFront:
            table.push_back(standard::unlitColor(slot,pixels.cutoff,pixels.blend,
                profile.model==SurfaceModel::UnlitFront ? UnlitTexture::FrontColor : UnlitTexture::BaseColor));
            break;
        case SurfaceModel::Solid:
            table.push_back(standard::opaque(slot,{pixels.cutoff>0 ? 0.f : profile.weight,pixels.cutoff}));
            break;
        case SurfaceModel::Emitter:
            table.push_back(standard::meshEmitter(slot));
            break;
        case SurfaceModel::Glass:
            // ThinPane multiplies these two fields. The recipe already
            // stores their product, independent of geometry scale.
            table.push_back(standard::glass(slot,{profile.ior,1,profile.opticalDepth}));
            break;
        case SurfaceModel::Textile:
            table.push_back(standard::textile(slot,{profile.weight,pixels.cutoff}));
            break;
        case SurfaceModel::Foliage:
            table.push_back(standard::foliage(slot,{profile.weight,pixels.cutoff}));
            break;
        }
        table.back().sampling=pixels.sampling;
        table.back().frontOnly=pixels.renderFrontOnly();
        table.back().emission=pixels.emission;
    }
}

void ModelUpload::attachLights(RenderScene& target,std::span<const Mesh> meshes,
                               std::span<const Material> materials,std::span<const uint32_t> order,
                               std::span<const uint32_t> animated) {
    if (std::ranges::none_of(target.materials(),&SceneMaterial::emissive)) return;
    std::vector<glm::vec3> radiance;
    std::vector<float> scales;
    radiance.reserve(materials.size());
    scales.reserve(materials.size());
    for (const auto& layer:materials) {
        const auto& pixels=*layer.data;
        scales.push_back(pixels.profile.model==SurfaceModel::Emitter ? pixels.profile.weight : 0.f);
        if (layer.storage.owner<radiance.size()) radiance.push_back(radiance[layer.storage.owner]);
        else radiance.push_back(pixels.profile.radiance(pixels.color));
    }
    if (!target.materialPoses().empty() && (animated.empty() || target.materialPoses().size()%animated.size()))
        throw std::invalid_argument("Invalid material pose light count");
    for (size_t i=0;i<target.materialPoses().size();++i) {
        const auto base=animated[i%animated.size()];
        radiance.push_back(radiance.at(base));
        scales.push_back(scales.at(base));
    }
    // Share existing, budgeted geometry. Keep a strong reference to
    // the payload in case a scene outlives its contiguous upload arrays.
    std::vector<std::shared_ptr<const Geometry>> sources;
    if (!order.empty()) {
        sources.reserve(order.size());
        for (auto index:order) sources.push_back(meshes[index].data);
    } else for (const auto& item:meshes)
        if (item.storage.slot==sources.size()) sources.push_back(item.data);
    target.setMaterialLights(std::make_unique<MaterialLights>(std::move(radiance),
        [sources=std::move(sources)](uint32_t mesh,uint32_t section) {
            const auto& data=*sources.at(mesh);
            auto indices=std::span(data.indices);
            if (!data.sections.empty()) {
                const auto part=data.sections.at(section);
                indices=indices.subspan(part.firstIndex,part.indexCount);
            }
            return EmittingSection{data.vertices,indices,data.colors};
        },std::move(scales)));
}

namespace {
template<class Source, class Stats>
void buildModel(ModelUpload& output, const Source& library, const Stats& stats, std::stop_token stop, MotionView::Slots plan,TexturePolicy textures) {
    std::vector<scene::AssetId> meshes, materials;
    std::vector<uint32_t> slots,order;
    std::vector<standard::MeshSource> geometry;
    std::vector<standard::TextureLayer> layers;
    std::vector<SceneMaterial> table;
    meshes.reserve(library.meshes().size());
    slots.reserve(library.meshes().size());
    geometry.reserve(stats.geometryStreams);
    materials.reserve(library.materials().size());
    layers.reserve(stats.pixelStreams);
    table.reserve(library.materials().size());
    const auto side = library.textureSize();
    for (const auto& mesh : library.meshes()) {
        meshes.push_back(mesh.id);
        slots.push_back(mesh.storage.slot);
        if (mesh.storage.slot == geometry.size()) {
            if (!plan.empty()) order.push_back(uint32_t(meshes.size()-1));
            geometry.push_back({mesh.data->vertices,mesh.data->indices,mesh.data->sections,mesh.charts.get(),
                                mesh.data->colors,mesh.chartDensity,mesh.data->tangents,mesh.data->additionalUV,
                                mesh.data->topologies});
        }
    }
    for (const auto& material : library.materials()) materials.push_back(material.id);
    ModelUpload::appendMaterials(library.materials(),side,layers,table);
    auto& motion=output.bound.motion;
    motion=MotionView::append(library.meshes(),plan,geometry,order,stop);
    if (geometry.empty() && layers.empty()) output.model=std::make_unique<standard::Model>(standard::Model::BackgroundOnly{});
    else output.model = std::make_unique<standard::Model>(geometry,layers,table,library.chartDensity(),stop,
        ModelUpload::texturePlan(library.materials(),side,textures));
    std::span<const scene::Publication::MotionSlot> moving;
    if (motion) {
        std::vector<uint32_t> direct;
        motion->finalize(*output.model,direct);
        const auto streams=output.model->geometry();
        output.layout=std::make_shared<const DeformationLayout>(streams.vertices,streams.indices,
            output.model->sections(),direct);
        moving=motion->slots();
    } else output.layout.reset();
    output.bound.target = output.model->createScene(output.layout);
    ModelUpload::attachLights(*output.bound.target,library.meshes(),library.materials(),order);
    output.bound.publication=std::make_unique<scene::Publication>(meshes,materials,slots,
        std::span<const scene::Publication::MeshOverride>{},moving);
}
} // namespace

void ModelUpload::build(LibraryPtr library,std::stop_token stop,MotionView::Slots plan,TexturePolicy textures) {
    buildModel(*this,*library,library->stats(),stop,plan,textures);
    bound.assets = std::move(library);
}

void ModelUpload::build(const SceneAssets& selection,std::stop_token stop,MotionView::Slots plan,TexturePolicy textures) {
    buildModel(*this,selection,selection.usage(),stop,plan,textures);
    bound.assets=selection.library();
}

uint64_t LevelUpload::requiredBytes(const LevelAssets& selection,uint32_t characterSlots,const CharacterMotion* motion,
                                    TexturePolicy textures) {
    return selection.uploadBytes(characterSlots,motion)-
           ModelUpload::savedBytes(selection.materials(),selection.textureSize(),textures);
}

LevelUpload::LevelUpload(LevelAssetsPtr selection, uint64_t uploadLimit, std::stop_token cancel,const IndexedMotion* motion,MotionView::Slots moving,
                         TexturePolicy textures)
    : resources(std::move(selection)) {
    if (!resources) throw std::invalid_argument("Missing level selection");
    if (motion && (!motion->rig || !motion->slots || motion->slots>4096 ||
                   motion->rig->indexedPack()!=resources->packDigest()))
        throw std::invalid_argument("Invalid indexed character binding");
    if (cancel.stop_requested()) throw std::runtime_error("Content load cancelled");
    if (motion && (!motion->rig->nodeTracks().empty() || std::ranges::any_of(resources->meshes(),[&](const Mesh& mesh) {
            return motion->rig->part(mesh.id)!=nullptr;
        }))) {
        actor=std::make_unique<CharacterScene>(*motion->rig,*resources,motion->slots,
            CharacterBudget{uploadLimit,motion->solverBytes,textures},cancel,moving);
        // The character validates the exact selected streams before staging.
        // Reuse its charge to avoid decoding the binding table twice.
        bytes=actor->uploadBytes();
        controllers=motion->controllers;
        return;
    }
    bytes=requiredBytes(*resources,0,nullptr,textures);
    const auto extra=MotionView::uploadBytes(resources->meshes(),moving);
    if (extra>uploadLimit || bytes>uploadLimit-extra) throw std::length_error("Contiguous model upload exceeds the level limit");
    bytes+=extra;
    if (resources->meshes().empty() && resources->materials().empty()) {
        staging.model=std::make_unique<standard::Model>(standard::Model::BackgroundOnly{});
        staging.bound.target=staging.model->createScene();
        staging.bound.publication=std::make_unique<scene::Publication>(
            std::span<const scene::AssetId>{},std::span<const scene::AssetId>{});
    } else buildModel(staging,*resources,resources->usage(),cancel,moving,textures);
    const auto model=geometry();
    const auto built=model.vertices.size_bytes()+model.indices.size_bytes()+model.vertexColors.size_bytes()+
        model.vertexTangents.size_bytes()+model.additionalUV.size_bytes()+
        model.baseColor.rgba.size()+model.surface.rgba.size()+model.lighting.rgba.size()+
        (model.nativeTextures ? model.nativeTextures->sourceBytes : 0)+
        (model.surfaces ? model.surfaces->bytes() : 0);
    if (built!=bytes) throw std::logic_error("Model upload byte count changed");
}

cosmic::Geometry LevelUpload::geometry() const & {
    if (!pending()) throw std::logic_error("No pending level upload");
    auto result=modelGeometry();
    result.preparedSurface=surface;
    return result;
}

uint64_t LevelUpload::prepareSurface(SurfacePlan plan, JobScheduler& jobs, uint64_t limit, std::stop_token cancel) {
    if (surface) throw std::logic_error("Surface analysis already prepared");
    if (geometry().backgroundOnly) return 0;
    surface=cards::PreparedSurface::build(geometry(),plan,jobs,limit,cancel);
    return surface ? surface->bytes() : 0;
}

void LevelUpload::publish(const scene::Session& scene) {
    if (!pending()) throw std::logic_error("Level upload already consumed");
    if (!scene.catalog() || !std::ranges::equal(scene.catalog()->entries(),resources->catalog().entries()))
        throw std::invalid_argument("Cannot publish a level with a different asset catalog");
    if (actor) actor->publishWithControllers(scene,controllers);
    else staging.bound.publish(scene);
}

void LevelView::adopt(LevelUpload& upload, const scene::Session& scene) noexcept {
    static_assert(std::is_nothrow_swappable_v<PublishedModel>);
    std::swap(live,upload.staging.bound);
    actor.swap(upload.actor);
    if (actor) actor->releaseUpload();
    resources.swap(upload.resources);
    catalog=scene.shareCatalog();
    upload.consumed=true;
}

LevelView::LevelView(Renderer& renderer, const scene::Session& scene, LevelUpload& initial) {
    if (!initial.pending() || !renderer.usesGeometry(initial.target().geometryKey()))
        throw std::invalid_argument("Renderer does not own the proposed level geometry");
    initial.publish(scene);
    adopt(initial,scene);
}

GeometryProgress LevelView::prepare(Renderer& renderer, const LevelUpload& incoming, uint64_t budget,
                                    bool analysed) const {
    if (!renderer.usesGeometry(target().geometryKey()) || !incoming.pending())
        throw std::invalid_argument("Invalid prefetch binding");
    const auto data=analysed ? incoming.geometry() : incoming.modelGeometry();
    return renderer.prepareGeometry(data,standard::shaders(data),analysed,budget);
}

void LevelView::cancel(Renderer& renderer) const noexcept {
    if (renderer.usesGeometry(target().geometryKey())) renderer.discardGeometry();
}

void LevelView::replace(Renderer& renderer, const scene::Session& scene, LevelUpload& incoming) {
    if (!renderer.usesGeometry(target().geometryKey()))
        throw std::invalid_argument("Cannot replace another renderer's level");
    incoming.publish(scene);
    const auto data=incoming.geometry();
    renderer.installGeometry(data,standard::shaders(data),true);
    adopt(incoming,scene);
}

ExtractionStats LevelView::publish(const scene::Session& scene, WorkBatch* workers) {
    if (scene.catalog()!=catalog.get()) {
        if (!scene.catalog() || !std::ranges::equal(scene.catalog()->entries(),catalog->entries()))
            throw std::invalid_argument("The active level has a different asset catalog");
        catalog=scene.shareCatalog();
    }
    if (actor) return actor->publish(scene,workers);
    return live.publish(scene,workers);
}

std::span<const ParticleSource> LevelView::particles() const noexcept {
    return actor ? actor->particles() : live.publication->particles();
}

std::optional<NodeHit> LevelView::interact(const NodeRay& query,const scene::Session& scene) const {
    if (!resources) throw std::logic_error("Keep the selected geometry while using node interactions");
    const auto& publication=actor ? actor->bindings() : *live.publication;
    return content::interact(query,scene,publication,target(),resources->meshes());
}

std::span<const PointLight> LevelView::lights() const noexcept {
    return actor ? actor->lights() : live.publication->lights();
}

namespace {
using Clock = std::chrono::steady_clock;

struct Job {
    ReloadResult report;
    std::filesystem::path source;
    scene::Revision version;
    std::stop_token cancel;
    LibraryPtr previous;
    scene::MotionPlan plan;
    TexturePolicy textures;
    std::optional<RenderAssets::Animation> animation;
    unsigned workers{};
    CharacterPtr rig;
    std::unique_ptr<CharacterScene> actor;
    ModelUpload next;
    std::unique_ptr<standard::Model> retiredModel;
    std::vector<TexturePatch> patches;
};

// A native edit owns prefiltered mip chains so no original files are
// reopened or decoded on the rendering thread for an in-place change.
template<class Source>
std::shared_ptr<const NativeTextureEdit> prepareNativeEdit(const Source& before,const Source& after) {
    auto result=std::make_shared<NativeTextureEdit>();
    const auto prior=nativePlan(before.materials());
    result->source=nativePlan(after.materials());
    const auto& next=*result->source;
    if (prior->images.size()!=next.images.size()) result->rebuild=true;
    std::vector<uint8_t> changes(next.images.size());
    uint64_t bytes{};
    for (size_t i=0;i<after.materials().size() && !result->rebuild;++i) {
        const auto slot=after.materials()[i].storage;
        if (slot.owner!=i) continue;
        const auto& ids=next.layers[slot.slot].images;
        const auto& extras=next.layers[slot.slot].expressionImages;
        if (prior->layers[slot.slot].images!=ids || prior->layers[slot.slot].expressionImages!=extras) {
            result->rebuild=true;
            break;
        }
        const auto& a=before.materials()[i].data->native;
        const auto& b=after.materials()[i].data->native;
        if (&a==&b) continue;
        for (size_t k=0;k<ids.size()+extras.size();++k) {
            const auto id=k<ids.size() ? ids[k] : extras[k-ids.size()];
            if (!id || changes[id-1]) continue;
            const auto index=id-1;
            const auto& old=prior->images[index];
            const auto& image=next.images[index];
            if (image.width!=old.width || image.height!=old.height || image.srgb!=old.srgb ||
                image.wide!=old.wide || image.floating!=old.floating) {
                result->rebuild=true;
                break;
            }
            if (a.maps[k].encoded==b.maps[k].encoded) continue;
            changes[index]=1;
            bytes+=image.mipBytes();
        }
    }
    // A very large batch takes the incremental page uploader's bounded
    // staging route instead of requesting one huge atomic upload buffer.
    if (bytes>(256ull<<20)) result->rebuild=true;
    if (!result->rebuild) for (uint32_t i=0;i<changes.size();++i) if (changes[i]) {
        auto& copy=result->images.emplace_back();
        copy.index=i;
        copy.pixels.resize(size_t(next.images[i].mipBytes()));
        next.images[i].decode(copy.pixels);
    }
    return result;
}

template<class T> bool equalStream(const std::vector<T>& a, const std::vector<T>& b) {
    static_assert(std::is_trivially_copyable_v<T>);
    return a.size() == b.size() && (a.empty() || !std::memcmp(a.data(),b.data(),a.size()*sizeof(T)));
}

template<class Source>
ModelUpload::Change compareBindings(const Source& before,const Source& after,
                                    std::vector<TexturePatch>& patches,TexturePolicy textures) {
    using Change=ModelUpload::Change;
    patches.clear();
    if (!before.sameLayout(after)) return Change::Layout;
    if (&before.catalog() == &after.catalog()) return Change::Layers;
    if (before.chartDensity() != after.chartDensity() || before.textureSize() != after.textureSize()) return Change::Geometry;
    // Reused imports take just an identity check. Packs need byte
    // comparisons because their source hashes describe the input art.
    for (size_t i = 0; i < after.meshes().size(); ++i) {
        if (before.meshes()[i].storage != after.meshes()[i].storage) return Change::Geometry;
        if (after.meshes()[i].storage.owner != i) continue;
        const auto& a = *before.meshes()[i].data;
        const auto& b = *after.meshes()[i].data;
        if (&a != &b && (!equalStream(a.vertices,b.vertices) || !equalStream(a.indices,b.indices) ||
                         !equalStream(a.sections,b.sections) || !equalStream(a.topologies,b.topologies) ||
                         !equalStream(a.colors,b.colors) || !equalStream(a.channels.storage,b.channels.storage) ||
                         !equalStream(a.tangents,b.tangents) || !equalStream(a.additionalUV,b.additionalUV))) return Change::Geometry;
        const auto& left = before.meshes()[i].charts;
        const auto& right = after.meshes()[i].charts;
        if (left != right && (!left || !right || !equalStream(left->ranges,right->ranges) ||
                              !equalStream(left->words,right->words))) return Change::Geometry;
    }
    bool nativeChanged{};
    for (size_t i = 0; i < after.materials().size(); ++i) {
        // A shared layer that splits into two different images needs a
        // new model. Patching the old slot would change both materials.
        if (before.materials()[i].storage != after.materials()[i].storage) return Change::Geometry;
        const auto& a = *before.materials()[i].data;
        const auto& b = *after.materials()[i].data;
        if (a.frontOnly != b.frontOnly || a.renderFrontOnly()!=b.renderFrontOnly() || a.cutoff != b.cutoff ||
            a.decal != b.decal || a.blend != b.blend || a.profile != b.profile ||
            a.sampling!=b.sampling || a.emission!=b.emission ||
            (&a!=&b && (!equalStream(a.lighting,b.lighting) || !equalStream(a.reflectance,b.reflectance))))
            return Change::Geometry;
        if (&a!=&b && nativeSurface(a)!=nativeSurface(b)) return Change::Geometry;
        if (&a!=&b && a.native!=b.native) {
            // A pipeline may specialize out whole material features.
            // Retain it only if the existing shader contract still holds.
            if (a.native.present()!=b.native.present() || a.native.factors.film!=b.native.factors.film ||
                a.native.factors.physical.mask!=b.native.factors.physical.mask ||
                a.native.factors.physical.shaderLayers(false)!=b.native.factors.physical.shaderLayers(false) ||
                a.native.expressions!=b.native.expressions ||
                a.native.factors.transforms!=b.native.factors.transforms ||
                a.native.factors.adjust!=b.native.factors.adjust || a.native.factors.halo!=b.native.factors.halo ||
                a.native.factors.film.transmission>0 || b.profile.model==SurfaceModel::Emitter)
                return Change::Geometry;
            for (size_t k=0;k<a.native.maps.size();++k) {
                const auto& left=a.native.maps[k].encoded;
                const auto& right=b.native.maps[k].encoded;
                const auto old=detail::imageLayout(left),next=detail::imageLayout(right);
                if (left.empty()!=right.empty() || old.wide!=next.wide || old.floating!=next.floating ||
                    (k<materialMapCount && mapSampler(a,MaterialMap(k))!=mapSampler(b,MaterialMap(k)))) return Change::Geometry;
            }
            nativeChanged=true;
        }
        // A tint edit changes the radiance as well as the GPU texture.
        // Decide before accepting any patch, even for an unrelated layer.
        if (b.profile.model==SurfaceModel::Emitter && &a!=&b && !equalStream(a.color,b.color)) return Change::Geometry;
    }
    if (nativeChanged && ModelUpload::savedBytes(after.materials(),after.textureSize(),textures)) return Change::Geometry;
    const auto edit=nativeChanged ? prepareNativeEdit(before,after) : nullptr;
    for (uint32_t i = 0; i < after.materials().size(); ++i) {
        const auto stream = after.materials()[i].storage;
        if (stream.owner != i) continue;
        const auto& a = *before.materials()[i].data;
        const auto& b = *after.materials()[i].data;
        if (&a == &b) continue;
        TexturePatch patch{stream.slot};
        if (!equalStream(a.color,b.color)) patch.color = b.color;
        if (!equalStream(a.surface,b.surface)) patch.surface = b.surface;
        if (patch.color.empty() && patch.surface.empty() && a.native==b.native) continue;
        patch.native=edit;
        // A live stream reads immutable pages on a worker. Replace it
        // atomically instead of patching only the resident low mips.
        if (patches.empty() && ModelUpload::savedBytes(after.materials(),after.textureSize(),textures)) return Change::Geometry;
        patches.push_back(patch);
    }
    return Change::Layers;
}
} // namespace

ModelUpload::Change ModelUpload::compare(const Library& before,const Library& after,
                                         std::vector<TexturePatch>& patches,TexturePolicy textures) {
    return compareBindings(before,after,patches,textures);
}

ModelUpload::Change ModelUpload::compare(const SceneAssets& before,const SceneAssets& after,
                                         std::vector<TexturePatch>& patches,TexturePolicy textures) {
    return compareBindings(before,after,patches,textures);
}

namespace {
void prepare(Job& job, Loader& loader) noexcept {
    const auto start = Clock::now();
    try {
        LibraryPtr candidate;
        if (job.animation) {
            const auto& config=*job.animation;
            if (config.motionFile.empty())
                job.rig=Character::openEditable(job.source,config.motionLimitBytes,job.workers,job.cancel,job.previous);
            else {
                auto library=loader.open(job.source,job.previous,job.cancel);
                job.rig=Character::openMotion(std::move(library),config.motionFile,config.motionLimitBytes,job.cancel);
            }
            config.asset->requirePlaybackLayout(*job.rig);
            candidate=job.rig->library();
        } else candidate=loader.open(job.source,job.previous,job.cancel);
        job.report.stats = candidate->stats();
        const auto change = ModelUpload::compare(*job.previous,*candidate,job.patches,job.textures);
        if (change == ModelUpload::Change::Layout)
            throw std::invalid_argument("Live reload requires the same asset IDs, names and material slots");
        if (job.animation) {
            // A reimport can alter skin weights without touching positions or
            // textures. Only retain the resident view after comparing both.
            const auto& prior=*job.animation->asset;
            if (change==ModelUpload::Change::Layers && job.patches.empty() &&
                std::ranges::equal(prior.parts(),job.rig->parts()) &&
                prior.influenceTable().ends==job.rig->influenceTable().ends &&
                prior.influenceTable().extra==job.rig->influenceTable().extra &&
                prior.influenceTable().dual==job.rig->influenceTable().dual &&
                std::ranges::equal(prior.influences(),job.rig->influences(),[](const Influence& a,const Influence& b) {
                    return a.joints==b.joints && a.weights==b.weights;
                })) {
                job.next.bound.assets=std::move(candidate);
                job.report.preparation=Clock::now()-start;
                return;
            }
            job.patches.clear();
            job.actor=std::make_unique<CharacterScene>(*job.rig,job.animation->slots,job.animation->budget,job.cancel,job.plan);
            job.next.bound.assets=std::move(candidate);
        } else if (change == ModelUpload::Change::Layers) {
            for (const auto& patch : job.patches)
                job.report.patchedBytes += patch.color.size()+patch.surface.size();
            job.report.patchedLayers = uint32_t(job.patches.size());
            if (!job.patches.empty()) if (const auto& edit=job.patches.front().native) {
                if (edit->rebuild) {
                    for (const auto& map:edit->source->images) job.report.patchedNativeBytes+=map.mipBytes();
                } else for (const auto& map:edit->images) job.report.patchedNativeBytes+=map.pixels.size();
            }
            job.next.bound.assets = std::move(candidate);
        } else if (!job.cancel.stop_requested()) job.next.build(std::move(candidate),job.cancel,job.plan,job.textures);
    } catch (...) {
        job.report.error = std::current_exception();
    }
    job.report.preparation = Clock::now()-start;
}
} // namespace

struct RenderAssets::State {
    scene::Session& scene;
    std::filesystem::path path; // Owner only. Every job carries its own immutable input path.
    Loader loader;
    std::shared_ptr<const scene::AssetCatalog> catalog;
    ModelUpload live;
    unsigned workers;
    std::optional<Animation> animation;
    std::unique_ptr<CharacterScene> actor;
    scene::MotionPlan plan;
    TexturePolicy textures;
    uint64_t latest{}, consumed{};
    std::stop_source cancellation;
    std::mutex gate;
    std::condition_variable signal;
    std::unique_ptr<Job> waiting, finished, retired;
    std::atomic_bool ready{};
    bool closing{};
    std::jthread thread;

    State(scene::Session& owner, scene::Revision expected, std::filesystem::path file, unsigned count, LibraryPtr initial,
          MotionView::Slots reserved,TexturePolicy policy,std::optional<Animation> config)
        : scene(owner), path(std::filesystem::absolute(file)), loader(count), workers(count), animation(std::move(config)), textures(policy) {
        if (scene.revision() != expected || scene.playing()) throw std::logic_error("Expected current edit revision");
        if (reserved.empty()) plan=scene::planMotion(scene.document());
        else plan.assign(reserved.begin(),reserved.end());
        if (animation) {
            const auto& rig=animation->asset;
            if (!rig || rig->library()!=initial || rig->motionBytes()>animation->motionLimitBytes)
                throw std::invalid_argument("Character motion does not match the game library or memory limit");
            live.bound.assets=std::move(initial);
            actor=std::make_unique<CharacterScene>(*rig,scene,animation->controllers,animation->slots,
                                                   animation->budget,std::stop_token{},plan);
            animation->slots=actor->slots();
            catalog=scene.shareCatalog();
            if (!catalog) throw std::invalid_argument("Bind the character library before starting playback");
            return;
        }
        live.build(initial ? std::move(initial) : loader.open(path),{},plan,textures);
        live.bound.publish(scene);
        // No more throwing work after the existing document and all
        // retained history have accepted this catalog.
        catalog = scene.setCatalog(expected,live.bound.assets->catalog());
    }

    ~State() {
        cancellation.request_stop();
        {
            std::lock_guard lock(gate);
            closing = true;
        }
        signal.notify_one();
        // thread is the last member and joins before any state is freed.
    }

    void checkBinding() const {
        if (scene.catalog() != catalog.get()) throw std::logic_error("The project installed a different catalog");
    }

    void work() {
        std::unique_lock lock(gate);
        for (;;) {
            signal.wait(lock,[&] { return closing || waiting || retired; });
            if (closing) return;
            auto discard = std::move(retired);
            auto job = std::move(waiting);
            // A superseded ready result must never overwrite a later
            // request. Destroy its potentially large buffers off-thread.
            auto obsolete = job ? std::move(finished) : nullptr;
            lock.unlock();
            discard.reset();
            obsolete.reset();
            if (job) prepare(*job,loader);
            lock.lock();
            if (job && !job->cancel.stop_requested()) {
                finished = std::move(job);
                ready.store(true,std::memory_order_release);
                signal.notify_all();
            } else if (job) {
                lock.unlock();
                job.reset();
                lock.lock();
            }
        }
    }
};

RenderAssets::RenderAssets(scene::Session& session, scene::Revision expected,
                           std::filesystem::path file, unsigned workers, LibraryPtr initial, MotionView::Slots motion,
                           TexturePolicy textures,std::optional<Animation> animation)
    : state(std::make_unique<State>(session,expected,std::move(file),workers,std::move(initial),motion,textures,std::move(animation))) {}

RenderAssets::~RenderAssets() = default;
const Library& RenderAssets::library() const noexcept { return *state->live.bound.assets; }
CharacterScene* RenderAssets::character() noexcept { return state->actor.get(); }
RenderScene& RenderAssets::target() noexcept { return state->actor ? state->actor->target() : *state->live.bound.target; }
std::span<const ParticleSource> RenderAssets::particles() const noexcept {
    return state->actor ? state->actor->particles() : state->live.bound.publication->particles();
}

std::optional<NodeHit> RenderAssets::interact(const NodeRay& query,const scene::Session& scene) const {
    const auto& publication=state->actor ? state->actor->bindings() : *state->live.bound.publication;
    const auto& view=state->actor ? state->actor->target() : *state->live.bound.target;
    return content::interact(query,scene,publication,view,library().meshes());
}

std::span<const PointLight> RenderAssets::lights() const noexcept {
    return state->actor ? state->actor->lights() : state->live.bound.publication->lights();
}

cosmic::Geometry RenderAssets::geometry() const & {
    if (state->actor) return state->actor->geometry();
    if (!state->live.model) throw std::logic_error("Initial upload has already been released");
    return state->live.geometry();
}

void RenderAssets::releaseUpload() noexcept {
    if (state->actor) state->actor->releaseUpload();
    state->live.model.reset();
}

ExtractionStats RenderAssets::publish(WorkBatch* workers) {
    return publish(state->scene,workers);
}

ExtractionStats RenderAssets::publish(const scene::Session& current, WorkBatch* workers) {
    state->checkBinding();
    if (current.catalog()!=state->catalog.get())
        throw std::logic_error("The active world uses a different asset catalog");
    return state->actor ? state->actor->publish(current,workers) : state->live.bound.publish(current,workers);
}

uint64_t RenderAssets::requestReload() { return requestLibrary(state->path); }

uint64_t RenderAssets::requestLibrary(std::filesystem::path file) {
    auto& s = *state;
    s.checkBinding();
    if (file.empty()) throw std::invalid_argument("Missing content library path");
    if (s.latest == UINT64_MAX) throw std::overflow_error("Content request IDs exhausted");
    std::stop_source cancel;
    auto job = std::make_unique<Job>();
    job->source = file.is_absolute() ? std::move(file) : std::filesystem::absolute(file);
    job->version = s.scene.revision();
    job->cancel = cancel.get_token();
    job->previous = s.live.bound.assets;
    job->plan=s.plan;
    job->animation=s.animation;
    job->workers=s.workers;
    job->textures=s.textures;
    if (!s.thread.joinable()) s.thread = std::jthread([&s] { s.work(); });
    std::lock_guard lock(s.gate);
    s.cancellation.request_stop();
    s.cancellation = std::move(cancel);
    job->report.request = ++s.latest;
    s.waiting = std::move(job);
    s.ready.store(false,std::memory_order_release);
    s.signal.notify_one();
    return s.latest;
}

bool RenderAssets::pending() const noexcept { return state->latest != state->consumed; }

std::optional<ReloadResult> RenderAssets::poll(Renderer& renderer,const scene::Session* current) {
    if (!state->ready.load(std::memory_order_acquire)) return {};
    return collect(renderer,{},current);
}

std::optional<ReloadResult> RenderAssets::waitForReload(Renderer& renderer,
                                                        std::chrono::milliseconds timeout,const scene::Session* current) {
    if (timeout.count() < 0) throw std::invalid_argument("Negative content wait");
    if (!pending()) return {};
    return collect(renderer,timeout,current);
}

std::optional<ReloadResult> RenderAssets::collect(Renderer& renderer, std::chrono::milliseconds timeout,
                                                  const scene::Session* active) {
    auto& s = *state;
    const auto& current=active ? *active : s.scene;
    if (!renderer.usesGeometry(target().geometryKey()))
        throw std::logic_error("Content reload requires the renderer bound to this project");
    std::unique_ptr<Job> job;
    {
        std::unique_lock lock(s.gate,std::defer_lock);
        // A superseded job can still occupy finished while the worker
        // picks up its replacement. Only the ready flag selects the latest.
        const auto ready = [&] { return s.ready.load(std::memory_order_acquire); };
        if (timeout.count() > 0) {
            lock.lock();
            if (!s.signal.wait_for(lock,timeout,ready)) return {};
        } else if (!lock.try_lock() || !ready()) return {};
        job = std::move(s.finished);
        s.ready.store(false,std::memory_order_release);
    }
    auto& result = job->report;
    s.consumed = result.request;
    // A managed crossing detaches the initiating play world. The job
    // carries only library data and all-level reservations, so a newly
    // active world with the very same catalog can accept the candidate.
    // Edit sessions and ordinary single-world requests stay revision-bound.
    const bool crossing=active && active!=&s.scene && active->playing();
    if ((!crossing && s.scene.revision()!=job->version) ||
        s.scene.catalog()!=s.catalog.get() || current.catalog()!=s.catalog.get()) {
        result.state = ReloadState::Stale;
    } else if (!result.error && !job->actor && !job->next.model && job->patches.empty()) {
        s.live.bound.assets.swap(job->next.bound.assets);
        if (job->rig) s.animation->asset.swap(job->rig);
        result.state = ReloadState::Unchanged;
    } else if (!result.error) {
        const auto start = Clock::now();
        try {
            auto& candidate = job->next.bound;
            if (job->actor) {
                job->actor->publishWithControllers(current,s.animation->controllers);
                const auto data=job->actor->geometry();
                renderer.replaceGeometry(data,standard::shaders(data));
                job->actor->releaseUpload();
                s.actor.swap(job->actor);
                s.animation->asset.swap(job->rig);
                s.live.bound.assets.swap(candidate.assets);
                result.state=ReloadState::Replaced;
            } else if (job->patches.empty()) {
                // Publish the current poses, even if play advanced hundreds
                // of ticks while a worker was building this model.
                candidate.publish(current);
                const auto data = job->next.geometry();
                renderer.replaceGeometry(data,standard::shaders(data));
                static_assert(std::is_nothrow_swappable_v<PublishedModel>);
                std::swap(s.live.bound,candidate);
                result.state = ReloadState::Replaced;
            } else {
                renderer.replaceTextureLayers(target().geometryKey(),job->patches);
                s.live.bound.assets.swap(candidate.assets);
                result.state = ReloadState::Patched;
            }
            job->retiredModel = std::move(s.live.model);
        } catch (const DeviceLost&) {
            throw; // Terminal. A renderer cannot be reused after device loss.
        } catch (...) {
            result.error = std::current_exception();
        }
        result.installation = Clock::now()-start;
    }
    if (result.state == ReloadState::Replaced || result.state == ReloadState::Patched ||
        result.state == ReloadState::Unchanged)
        s.path.swap(job->source);
    auto report = std::move(result);
    {
        std::lock_guard lock(s.gate);
        // The worker consumed any prior retirement before taking this
        // job. The replaced CPU scene and upload die on that worker.
        s.retired = std::move(job);
    }
    s.signal.notify_one();
    return report;
}

} // namespace cosmic::content
