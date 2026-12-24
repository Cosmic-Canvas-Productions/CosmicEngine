#include "RenderAssets.hpp"

#include "ModelUpload.hpp"
#include "LevelView.hpp"
#include <Renderer/Emitters.hpp>
#include <Renderer/PreparedSurface.hpp>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace cosmic::content {
void ModelUpload::appendMaterials(std::span<const Material> materials,uint32_t side,
        std::vector<standard::TextureLayer>& layers,std::vector<SceneMaterial>& table) {
    for (const auto& material:materials) {
        const auto& pixels=*material.data;
        const auto slot=material.storage.slot;
        if (slot==layers.size()) layers.push_back({{side,pixels.color},{side,pixels.surface}});
        const auto& profile=pixels.profile;
        if (pixels.decal) table.push_back(standard::decal(slot));
        else switch (profile.model) {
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
    }
}

void ModelUpload::attachLights(RenderScene& target,std::span<const Mesh> meshes,
                               std::span<const Material> materials,uint32_t skinSlots) {
    if (std::ranges::none_of(target.materials(),&SceneMaterial::emissive)) return;
    std::vector<glm::vec3> radiance;
    radiance.reserve(materials.size());
    for (const auto& layer:materials) {
        const auto& pixels=*layer.data;
        if (layer.storage.owner<radiance.size()) radiance.push_back(radiance[layer.storage.owner]);
        else radiance.push_back(pixels.profile.radiance(pixels.color));
    }
    // Share existing, budgeted geometry. Keep a strong reference to
    // the payload in case a scene outlives its contiguous upload arrays.
    std::vector<std::shared_ptr<const Geometry>> sources;
    for (const auto& item:meshes.subspan(skinSlots ? 1 : 0)) {
        const auto index=item.storage.slot-(skinSlots ? 1u : 0u);
        if (index==sources.size()) sources.push_back(item.data);
    }
    if (skinSlots) sources.insert(sources.end(),skinSlots,meshes.front().data);
    target.setMaterialLights(std::make_unique<MaterialLights>(std::move(radiance),
        [sources=std::move(sources)](uint32_t mesh,uint32_t section) {
            const auto& data=*sources.at(mesh);
            auto indices=std::span(data.indices);
            if (!data.sections.empty()) {
                const auto part=data.sections.at(section);
                indices=indices.subspan(part.firstIndex,part.indexCount);
            }
            return EmittingSection{data.vertices,indices};
        }));
}

namespace {
template<class Source, class Stats>
void buildModel(ModelUpload& output, const Source& library, const Stats& stats, std::stop_token stop) {
    std::vector<scene::AssetId> meshes, materials;
    std::vector<uint32_t> slots;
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
        if (mesh.storage.slot == geometry.size())
            geometry.push_back({mesh.data->vertices,mesh.data->indices,mesh.data->sections,mesh.charts.get()});
    }
    for (const auto& material : library.materials()) materials.push_back(material.id);
    ModelUpload::appendMaterials(library.materials(),side,layers,table);
    output.model = std::make_unique<standard::Model>(geometry,layers,table,library.chartDensity(),stop);
    output.bound.target = output.model->createScene();
    ModelUpload::attachLights(*output.bound.target,library.meshes(),library.materials());
    output.bound.publication = std::make_unique<scene::Publication>(meshes,materials,slots);
}
} // namespace

void ModelUpload::build(LibraryPtr library, std::stop_token stop) {
    buildModel(*this,*library,library->stats(),stop);
    bound.assets = std::move(library);
}

uint64_t LevelUpload::requiredBytes(const LevelAssets& selection) noexcept {
    uint64_t bytes=selection.usage().residentBytes;
    // The upload retains sections as model metadata, not raw MeshRange arrays.
    const auto shapes=selection.meshes();
    for (size_t i=0;i<shapes.size();++i)
        if (shapes[i].storage.owner==i) bytes-=shapes[i].data->sections.size()*sizeof(MeshRange);
    return bytes;
}

LevelUpload::LevelUpload(LevelAssetsPtr selection, uint64_t uploadLimit, std::stop_token cancel)
    : resources(std::move(selection)) {
    if (!resources || resources->meshes().empty())
        throw std::invalid_argument("Make an upload from a nonempty level selection");
    bytes=requiredBytes(*resources);
    if (bytes>uploadLimit) throw std::length_error("Contiguous model upload exceeds the level limit");
    if (cancel.stop_requested()) throw std::runtime_error("Content load cancelled");
    buildModel(staging,*resources,resources->usage(),cancel);
    const auto model=geometry();
    const auto built=model.vertices.size_bytes()+model.indices.size_bytes()+
        model.baseColor.rgba.size()+model.surface.rgba.size()+(model.surfaces ? model.surfaces->bytes() : 0);
    if (built!=bytes) throw std::logic_error("Model upload byte count changed");
}

cosmic::Geometry LevelUpload::geometry() const & {
    if (!pending()) throw std::logic_error("No pending level upload");
    auto result=staging.model->geometry();
    result.preparedSurface=surface;
    return result;
}

uint64_t LevelUpload::prepareSurface(SurfacePlan plan, JobScheduler& jobs, uint64_t limit, std::stop_token cancel) {
    if (surface) throw std::logic_error("Surface analysis already prepared");
    surface=cards::PreparedSurface::build(geometry(),plan,jobs,limit,cancel);
    return surface ? surface->bytes() : 0;
}

void LevelUpload::publish(const scene::Session& scene) {
    if (!pending()) throw std::logic_error("Level upload already consumed");
    if (!scene.catalog() || !std::ranges::equal(scene.catalog()->entries(),resources->catalog().entries()))
        throw std::invalid_argument("Cannot publish a level with a different asset catalog");
    staging.bound.publication->publish(scene,*staging.bound.target);
}

void LevelView::adopt(LevelUpload& upload, const scene::Session& scene) noexcept {
    static_assert(std::is_nothrow_swappable_v<PublishedModel>);
    std::swap(live,upload.staging.bound);
    resources.swap(upload.resources);
    catalog=scene.shareCatalog();
    upload.consumed=true;
}

LevelView::LevelView(Renderer& renderer, const scene::Session& scene, LevelUpload& initial) {
    if (!initial.pending() || !renderer.usesGeometry(initial.staging.bound.target->geometryKey()))
        throw std::invalid_argument("Renderer does not own the proposed level geometry");
    initial.publish(scene);
    adopt(initial,scene);
}

GeometryProgress LevelView::prepare(Renderer& renderer, const LevelUpload& incoming, uint64_t budget,
                                    bool analysed) const {
    if (!renderer.usesGeometry(target().geometryKey()) || !incoming.pending())
        throw std::invalid_argument("Invalid prefetch binding");
    const auto data=analysed ? incoming.geometry() : incoming.staging.model->geometry();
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
    return live.publication->publish(scene,target(),workers);
}

std::span<const PointLight> LevelView::lights() const noexcept { return live.publication->lights(); }

namespace {
using Clock = std::chrono::steady_clock;

struct Job {
    ReloadResult report;
    std::filesystem::path source;
    scene::Revision version;
    std::stop_token cancel;
    LibraryPtr previous;
    ModelUpload next;
    std::unique_ptr<standard::Model> retiredModel;
    std::vector<TexturePatch> patches;
};

template<class T> bool equalStream(const std::vector<T>& a, const std::vector<T>& b) {
    static_assert(std::is_trivially_copyable_v<T>);
    return a.size() == b.size() && (a.empty() || !std::memcmp(a.data(),b.data(),a.size()*sizeof(T)));
}

} // namespace

ModelUpload::Change ModelUpload::compare(const Library& before, const Library& after,
                                         std::vector<TexturePatch>& patches) {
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
                         !equalStream(a.sections,b.sections))) return Change::Geometry;
        const auto& left = before.meshes()[i].charts;
        const auto& right = after.meshes()[i].charts;
        if (left != right && (!left || !right || !equalStream(left->ranges,right->ranges) ||
                              !equalStream(left->words,right->words))) return Change::Geometry;
    }
    for (size_t i = 0; i < after.materials().size(); ++i) {
        // A shared layer that splits into two different images needs a
        // new model. Patching the old slot would change both materials.
        if (before.materials()[i].storage != after.materials()[i].storage) return Change::Geometry;
        const auto& a = *before.materials()[i].data;
        const auto& b = *after.materials()[i].data;
        if (a.cutoff != b.cutoff || a.decal != b.decal || a.profile != b.profile) return Change::Geometry;
        // A tint edit changes the radiance as well as the GPU texture.
        // Decide before accepting any patch, even for an unrelated layer.
        if (b.profile.model==SurfaceModel::Emitter && &a!=&b && !equalStream(a.color,b.color)) return Change::Geometry;
    }
    for (uint32_t i = 0; i < after.materials().size(); ++i) {
        const auto stream = after.materials()[i].storage;
        if (stream.owner != i) continue;
        const auto& a = *before.materials()[i].data;
        const auto& b = *after.materials()[i].data;
        if (&a == &b) continue;
        TexturePatch patch{stream.slot};
        if (!equalStream(a.color,b.color)) patch.color = b.color;
        if (!equalStream(a.surface,b.surface)) patch.surface = b.surface;
        if (patch.color.empty() && patch.surface.empty()) continue;
        patches.push_back(patch);
    }
    return Change::Layers;
}

namespace {
void prepare(Job& job, Loader& loader) noexcept {
    const auto start = Clock::now();
    try {
        auto candidate = loader.open(job.source,job.previous,job.cancel);
        job.report.stats = candidate->stats();
        const auto change = ModelUpload::compare(*job.previous,*candidate,job.patches);
        if (change == ModelUpload::Change::Layout)
            throw std::invalid_argument("Live reload requires the same asset IDs, names and material slots");
        if (change == ModelUpload::Change::Layers) {
            for (const auto& patch : job.patches)
                job.report.patchedBytes += patch.color.size()+patch.surface.size();
            job.report.patchedLayers = uint32_t(job.patches.size());
            job.next.bound.assets = std::move(candidate);
        } else if (!job.cancel.stop_requested()) job.next.build(std::move(candidate),job.cancel);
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
    uint64_t latest{}, consumed{};
    std::stop_source cancellation;
    std::mutex gate;
    std::condition_variable signal;
    std::unique_ptr<Job> waiting, finished, retired;
    std::atomic_bool ready{};
    bool closing{};
    std::jthread thread;

    State(scene::Session& owner, scene::Revision expected, std::filesystem::path file, unsigned count, LibraryPtr initial)
        : scene(owner), path(std::filesystem::absolute(file)), loader(count) {
        if (scene.revision() != expected || scene.playing()) throw std::logic_error("Expected current edit revision");
        live.build(initial ? std::move(initial) : loader.open(path));
        live.bound.publication->publish(scene,*live.bound.target);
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
                           std::filesystem::path file, unsigned workers, LibraryPtr initial)
    : state(std::make_unique<State>(session,expected,std::move(file),workers,std::move(initial))) {}

RenderAssets::~RenderAssets() = default;
const Library& RenderAssets::library() const noexcept { return *state->live.bound.assets; }
RenderScene& RenderAssets::target() noexcept { return *state->live.bound.target; }
std::span<const PointLight> RenderAssets::lights() const noexcept { return state->live.bound.publication->lights(); }

cosmic::Geometry RenderAssets::geometry() const & {
    if (!state->live.model) throw std::logic_error("Initial upload has already been released");
    return state->live.model->geometry();
}

void RenderAssets::releaseUpload() noexcept { state->live.model.reset(); }

ExtractionStats RenderAssets::publish(WorkBatch* workers) {
    return publish(state->scene,workers);
}

ExtractionStats RenderAssets::publish(const scene::Session& current, WorkBatch* workers) {
    state->checkBinding();
    if (current.catalog()!=state->catalog.get())
        throw std::logic_error("The active world uses a different asset catalog");
    return state->live.bound.publication->publish(current,target(),workers);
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

std::optional<ReloadResult> RenderAssets::poll(Renderer& renderer) {
    if (!state->ready.load(std::memory_order_acquire)) return {};
    return collect(renderer,{});
}

std::optional<ReloadResult> RenderAssets::waitForReload(Renderer& renderer,
                                                        std::chrono::milliseconds timeout) {
    if (timeout.count() < 0) throw std::invalid_argument("Negative content wait");
    if (!pending()) return {};
    return collect(renderer,timeout);
}

std::optional<ReloadResult> RenderAssets::collect(Renderer& renderer, std::chrono::milliseconds timeout) {
    auto& s = *state;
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
    if (s.scene.revision() != job->version || s.scene.catalog() != s.catalog.get()) {
        result.state = ReloadState::Stale;
    } else if (!result.error && !job->next.model && job->patches.empty()) {
        s.live.bound.assets.swap(job->next.bound.assets);
        result.state = ReloadState::Unchanged;
    } else if (!result.error) {
        const auto start = Clock::now();
        try {
            auto& candidate = job->next.bound;
            if (job->patches.empty()) {
                // Publish the current poses, even if play advanced hundreds
                // of ticks while a worker was building this model.
                candidate.publication->publish(s.scene,*candidate.target);
                const auto data = job->next.model->geometry();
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
