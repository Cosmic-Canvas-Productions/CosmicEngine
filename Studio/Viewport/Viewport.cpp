#include "Viewport.hpp"
#include <Content/GalleryBindings.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string_view>

namespace {
using namespace cosmic;

void checkSize(OffscreenTarget size) {
    if (size.width < 64 || size.height < 64 || size.width > 4096 || size.height > 4096 ||
        size.width*size.height > 4096*2160) throw std::invalid_argument("Invalid Studio viewport dimensions");
}

CameraPose decode(const CosmicViewCamera& source) {
    return {{source.x,source.y,source.z},{source.targetX,source.targetY,source.targetZ},source.fov,
            {source.upX,source.upY,source.upZ}};
}

CosmicViewCamera encode(const CameraPose& pose) {
    return {pose.eye.x,pose.eye.y,pose.eye.z,pose.target.x,pose.target.y,pose.target.z,
            pose.up.x,pose.up.y,pose.up.z,pose.verticalFovRadians};
}

// Partition each GPU timestamp exactly once. Keep unknown passes visible in
// Other so new frame graph work cannot silently disappear from the total.
double& category(CosmicGpuTimes& t, std::string_view name) {
    if (!name.starts_with("cosmic.")) return t.otherMs;
    name.remove_prefix(7);
    if (name=="surfaceCapture" || name=="voxelize") return t.captureMs;
    if (name=="surfaceTransport" || name=="voxelLighting") return t.bounceMs;
    if (name=="gather") return t.gatherMs;
    if (name=="lighting" || name=="forward" || name=="directLight" || name=="pathTrace") return t.shadingMs;
    if (name.starts_with("lightFilter") || name=="lightHistory" || name.starts_with("gtao") ||
        name.starts_with("temporal") || name=="resolve") return t.filterMs;
    if (name.starts_with("fog") || name=="atmosphere" || name=="mediumTransport") return t.atmosphereMs;
    if (name.starts_with("bloom") || name.starts_with("defocus") || name.starts_with("motion") ||
        name.starts_with("localExposure") || name=="eyeAdaptation" || name=="lens" ||
        name=="meter" || name=="resetMeter") return t.lensMs;
    if (name=="gbuffer" || name=="cull" || name=="visibility" || name=="rayScene" ||
        name=="depthPyramid" || name=="sun" || name=="decalHistory" || name=="uploadPose") return t.geometryMs;
    return t.otherMs;
}
} // namespace

CosmicViewport::CosmicViewport(uint32_t flags, const std::filesystem::path& cache,
                               const std::filesystem::path& application) {
    if (flags & ~(3u | (3u << COSMIC_VIEW_QUALITY_SHIFT) | COSMIC_VIEW_PREFER_VOLUME |
                  (0xffu << COSMIC_VIEW_DIAGNOSTIC_SHIFT) | COSMIC_VIEW_TIMINGS | (0x7fffu << COSMIC_VIEW_SCALE_SHIFT)))
        throw std::invalid_argument("Invalid Studio viewport flags");
    options.debug = DebugView((flags >> COSMIC_VIEW_DIAGNOSTIC_SHIFT) & 255);
    switch (options.debug) {
    case DebugView::Lit: break;
    case DebugView::Base: case DebugView::Normal: case DebugView::Surface: case DebugView::TriangleIds:
    case DebugView::Wireframe: case DebugView::Depth: case DebugView::DirectLight:
        static_assert(uint32_t(DebugView::Wireframe)==50);
        options.rays = RayMode::Off;
        break;
    default: throw std::invalid_argument("Unsupported Studio diagnostic");
    }
    timings((flags & COSMIC_VIEW_TIMINGS) != 0);
    // Reserve stdout for the shared MCP transport, including messages
    // written by the Vulkan implementation inside this dedicated DLL.
    static std::once_flag redirect;
    std::call_once(redirect,[] { std::cout.rdbuf(std::cerr.rdbuf()); });
    options.validate = (flags & COSMIC_VIEW_VALIDATE) != 0;
    if (flags & COSMIC_VIEW_RASTER) options.rays = RayMode::Off;
    if (flags & COSMIC_VIEW_PREFER_VOLUME) options.gi = GlobalIllumination::PreferVolume;
    const uint32_t quality=(flags >> COSMIC_VIEW_QUALITY_SHIFT)&3u;
    cosmic::gallery::configure(options,quality | ((flags >> COSMIC_VIEW_SCALE_SHIFT) << 16));
    options.pipelineCacheDirectory = cache;
    options.applicationDirectory = application;
}

std::unique_ptr<CosmicViewSource> CosmicViewport::sync(const scene::Session& scene,
                                                       content::LibraryPtr library, CosmicStamp current,
                                                       const CosmicViewDrag& gesture,
                                                       content::CharacterPtr character,const CosmicViewMotion* animation,
                                                       uint64_t gameOrigin, bool timeline) {
    available = sampled = false;
    latest.reset();
    picked.reset();
    hiddenLights.fill(false);
    for (auto handle : hidden) targetScene().setVisible(handle,true);
    hidden.clear();
    if (!scene.catalog()) throw std::invalid_argument("Studio requires an asset catalog or library");
    // Lighting edits do not change the component revision. Copy the
    // value before a new catalog can request its initial render setup.
    environment=scene.document().environment.value_or(scene::EnvironmentSettings{});
    seconds=cosmic::gallery::gameSeconds(scene.playing() ? gameOrigin : 0,current.tick);
    std::span<const scene::AssetId> scripts;
    scene::ObjectId audition{};
    if (animation) {
        const auto valid=[](uint32_t value) { return value && value<=65536; };
        if (!character || library!=character->library() || animation->slots>4096 ||
            animation->count>4096 || animation->typeCount>scene::Document::maxObjects ||
            (animation->count && !animation->frames) || (animation->typeCount && !animation->scripts) ||
            !valid(animation->solverMiB) || !valid(animation->uploadMiB) || !valid(animation->gpuMiB))
            throw std::invalid_argument("Invalid Studio animation inputs");
        scripts={animation->scripts,animation->typeCount};
        uint32_t slots=animation->slots;
        if (scripts.empty() && animation->count==1) {
            content::CharacterFrame actor{};
            std::memcpy(&actor,animation->frames,sizeof(actor));
            if (actor.script || !actor.object || gesture.object!=actor.object)
                throw std::invalid_argument("Invalid preview character");
            audition=actor.object;
            if (!cast || cast->slots()<2)
                slots=std::max(slots,content::CharacterScene::previewSlots(scene.document(),audition));
        }
        if (!slots && (!cast || cameraGeneration!=current.generation || cameraRevision!=scene.componentRevision() ||
            animation->count>cast->slots()))
            slots=content::CharacterScene::requiredSlots(scene.document(),scripts);
        if (!cast || catalog.get()!=scene.catalog() || slots>cast->slots()) {
            auto source=std::make_unique<CosmicViewSource>();
            source->catalog=scene.shareCatalog();
            source->library=std::move(library);
            source->character=std::move(character);
            source->slots=slots;
            source->budget={uint64_t(animation->uploadMiB)<<20,uint64_t(animation->solverMiB)<<20};
            source->gpuBytes=uint64_t(animation->gpuMiB)<<20;
            return source;
        }
    } else if (catalog.get()!=scene.catalog() || cast) {
        // Immutable ownership pins this exact catalog. No borrowed session
        // pointers or IDs that could alias a later reload cross the lock.
        auto source=std::make_unique<CosmicViewSource>();
        source->catalog=scene.shareCatalog();
        source->library=std::move(library);
        return source;
    }
    const auto matches=[&](CosmicStamp expected) {
        return expected.generation==current.generation && expected.revision==current.revision &&
               expected.tick==current.tick;
    };
    const auto subject=matches(gesture.expected) ? gesture.object : 0;
    // The timeline pins a target independently of the hierarchy.
    // Validate drags even when reusing an existing preview subtree.
    if (subject && (scene.playing() || (!timeline && scene.selection()!=subject)))
        throw std::invalid_argument("Inspect the selected edit object before dragging");
    if (!animation && subject && subject==previewObject && matches(stamp)) {
        previewLocal=std::bit_cast<glm::mat4>(gesture.local);
        available=true;
        return {};
    }
    previewObject=0;
    const auto components = scene.componentRevision();
    if (cameraGeneration != current.generation || cameraRevision != components) {
        const auto& objects = scene.document().objects;
        const auto it = std::ranges::find_if(objects,[](const auto& o) { return o.camera.has_value(); });
        const auto next = it != objects.end() ? it->transform.id : scene::ObjectId{};
        // A new document or play world must not inherit accumulated
        // lighting from the previous world, even when both use the same
        // mesh IDs and material layers. Keep it across camera-only cuts.
        restartLighting |= cameraGeneration != current.generation;
        cut |= cameraId != next || cameraGeneration != current.generation;
        cameraId = next;
        cameraGeneration = current.generation;
        cameraRevision = components;
    }
    camera.reset();
    if (cameraId) camera = scene::cameraPose(scene,scene.world().find(cameraId));
    if (animation) {
        cast->publishWithControllers(scene,scripts,workers.get(),audition);
        if (animation->count!=cast->controllers()) throw std::logic_error("Incomplete Studio animation sample");
        frames.resize(animation->count);
        if (!frames.empty()) std::memcpy(frames.data(),animation->frames,frames.size()*sizeof(content::CharacterFrame));
    } else model.publication->publish(scene,*model.target);
    if (bindings().lights().size()>64) throw std::length_error("The player supports up to 64 local lights");
    const auto lightSlots=bindings().lightSlots();
    for (size_t i=0;i<lightSlots.size();++i)
        lightIds[i]=scene.document().objects[lightSlots[i]].transform.id;
    if (subject) {
        preview.bind(scene,targetScene(),bindings(),subject);
        previewLocal=std::bit_cast<glm::mat4>(gesture.local);
        previewObject=subject;
    }
    stamp = current;
    available = true;
    return {};
}

void CosmicViewport::build(const CosmicViewSource& input, OffscreenTarget output) {
    checkSize(output);
    // A reimport can publish a new catalog for a texture-only edit.
    // Keep the resident targets, geometry and publication in that case.
    // Validate the entire layout before touching a single shared layer.
    if (renderer && !cast && !input.character && model.assets && input.library) {
        std::vector<TexturePatch> patches;
        const auto change=content::ModelUpload::compare(*model.assets,*input.library,patches);
        if (change==content::ModelUpload::Change::Layers) {
            if (!patches.empty()) renderer->replaceTextureLayers(model.target->geometryKey(),patches);
            model.assets=input.library;
            catalog=input.catalog;
            gpuMs=-1;
            gpuTimes={};
            previewObject=0;
            restartLighting=cut=true;
            available=false;
            return;
        }
    }
    content::ModelUpload next;
    std::unique_ptr<content::CharacterScene> prepared;
    std::unique_ptr<WorkBatch> team;
    if (input.character) {
        prepared=std::make_unique<content::CharacterScene>(*input.character,input.slots,input.budget);
        if (input.slots>=8) team=std::make_unique<WorkBatch>(4);
        frames.reserve(input.slots);
    } else if (input.library) next.build(input.library);
    else {
        next.model = std::make_unique<standard::Model>(cosmic::gallery::createModel());
        const auto slots = cosmic::gallery::meshSlots(*next.model);
        const auto ids = input.catalog->bind(slots,cosmic::gallery::materialSources);
        next.bound.publication = std::make_unique<scene::Publication>(ids.meshes,ids.materials);
        next.bound.target = next.model->createScene();
    }
    const auto geometry=prepared ? prepared->geometry() : next.model->geometry();
    const auto shaders = standard::shaders(geometry);
    if (renderer) renderer->replaceGeometry(geometry,shaders);
    else {
        auto setup=options;
        if (setup.liveEffects) setup.setEffects(cosmic::gallery::effects(environment));
        // Enable the callback once the device has reported timestamp support.
        setup.onTimings = {};
        // This display waits for the final bitmap on each draw. Reuse
        // working images across slots, including the settle sequence.
        setup.shareFrameScratch = true;
        if (prepared) setup.allocationLimit=input.gpuBytes;
        renderer = std::make_unique<Renderer>(output,geometry,shaders,setup);
        size = output;
    }
    const auto info=renderer->info();
    timestamps=info.timestamps;
    if (timestamps && options.onTimings) renderer->setTimingCallback(options.onTimings);
    lightingMode=options.debug!=DebugView::Lit ? COSMIC_LIGHT_DIAGNOSTIC :
                 info.voxelLighting && info.rays!=RayMode::Off ? COSMIC_LIGHT_RAY_VOXELS :
                 info.voxelLighting ? COSMIC_LIGHT_RASTER_VOXELS :
                 info.surfaceCache ? COSMIC_LIGHT_RAY_CACHE :
                 info.rays!=RayMode::Off ? COSMIC_LIGHT_RAY_SKY : COSMIC_LIGHT_RASTER_SKY;
    gpuMs=-1;
    gpuTimes={};
    catalog = input.catalog;
    model = std::move(next.bound);
    if (prepared) prepared->releaseUpload();
    cast=std::move(prepared);
    workers=std::move(team);
    frames.clear();
    previewObject=0;
    restartLighting = true;
    cut = true;
    available = false;
}

void CosmicViewport::previewLighting(CosmicStamp expected,const scene::EnvironmentSettings& settings) {
    if (!available || expected.generation!=stamp.generation || expected.revision!=stamp.revision ||
        expected.tick!=stamp.tick) return;
    settings.validate();
    environment=settings;
}

CosmicViewFrame CosmicViewport::draw(const CosmicViewRequest& request, std::span<uint32_t> pixels,
                                     std::span<const uint32_t>* mapped) {
    picked.reset();
    const OffscreenTarget output{request.width,request.height};
    checkSize(output);
    if (!available) throw std::logic_error("Publish a scene before rendering");
    if ((request.flags & ~(31u | COSMIC_VIEW_REFERENCE | COSMIC_VIEW_LIGHT_MASK | COSMIC_VIEW_ORTHOGRAPHIC)) || request.samples == 0 || request.samples > 32 ||
        (mapped ? !pixels.empty() : pixels.size() != size_t(output.width)*output.height))
        throw std::invalid_argument("Invalid Studio display request");
    const auto group=request.flags&COSMIC_VIEW_LIGHT_MASK;
    if (group && options.debug!=DebugView::Lit)
        throw std::invalid_argument("Lighting isolation requires a lit viewport");
    const bool pick = (request.flags & COSMIC_VIEW_PICK) != 0;
    if (pick && !(request.u >= 0 && request.v >= 0 && request.u < 1 && request.v < 1))
        throw std::invalid_argument("Pick outside viewport");
    const auto pose = request.flags & COSMIC_VIEW_ORBIT ? decode(request.orbit) :
        camera.value_or(CameraPose{{4,4,6},{0,0,0},.8f});
    if (!pose.valid()) throw std::invalid_argument("Invalid Studio camera");
    if (output.width != size.width || output.height != size.height) {
        renderer->resize(output);
        size = output;
        cut = true;
    }

    const bool reference=(request.flags&COSMIC_VIEW_REFERENCE) && renderer->canPathTrace();
    if (reference != bool(displayed && displayed->pathSamples)) {
        // The output history belongs to one camera integrator. Return to
        // the same settled real-time lighting as opening this scene.
        cut=restartLighting=true;
    }
    renderer->setPathTracing(reference);
    View view{};
    view.setCamera(pose);
    if (request.flags & COSMIC_VIEW_ORTHOGRAPHIC) {
        if (!(request.flags & COSMIC_VIEW_ORBIT) || options.debug == DebugView::Lit)
            throw std::invalid_argument("Orthographic inspection needs a free surface camera");
        view.orthographicHeight = 2.f*glm::distance(pose.eye,pose.target)*std::tan(.5f*pose.verticalFovRadians);
    }
    view.time=float(seconds);
    if (options.liveEffects && renderer->setEffects(cosmic::gallery::effects(environment)))
        cut=restartLighting=true;
    // Only the small cursor copy needs the project gate. Run the curve
    // evaluator and deformation jobs on the viewport side after releasing it.
    auto& target=targetScene();
    // Additional samples of a frozen publication must leave the world
    // revision untouched, including skinned actors and isolated objects.
    if (!sampled || !reference) {
        if (cast) cast->sample(frames,120,workers.get());
        if (previewObject) preview.apply(target,previewLocal);
        sampled=true;
    }
    const auto lights=previewObject ? preview.lights() : bindings().lights();
    std::array<PointLight,64> active;
    size_t count=0;
    for (size_t i=0;i<lights.size();++i) if (!hiddenLights[i]) active[count++]=lights[i];
    // A paused step can jump many ticks, including across frames
    // the UI never submitted. Reconstruct the tick independently of
    // that scheduling. Ordinary camera cuts keep shared lighting.
    // A final lighting edit should settle on the same image as opening the
    // saved scene. Scrubs still request one sample and playing worlds keep
    // their natural adaptation. Compare after sync to also cover undo/redo.
    // A drag may reach its final transform before release. Remember that
    // lighting changed during the preview even if the last pose matches.
    const std::span<const PointLight> visible(active.data(),count);
    const bool lampsChanged=!std::ranges::equal(visible,displayedLights);
    const bool settle=(request.flags&COSMIC_VIEW_SETTLE_LIGHTING) && !previewObject &&
                      (displayedLighting!=environment || lampsChanged || previewedLamps);
    // The Studio worker submits short batches and yields to the UI
    // between them. Never turn its first path sample into eight draws.
    const auto samples=settle && !reference ? std::max(request.samples,8u) : request.samples;
    const bool snapshot = settle || group!=displayedGroup || (request.flags & COSMIC_VIEW_SNAPSHOT) != 0;
    if (!snapshot && stamp.tick>lastDrawTick && !cut)
        view.deltaSeconds=float(double(stamp.tick-lastDrawTick)/120.0)/request.samples;
    view.cut = snapshot || cut || (request.flags & COSMIC_VIEW_CUT);
    view.resetTransport = snapshot || restartLighting;
    cosmic::gallery::illuminate(view,visible,environment,seconds,options.debug==DebugView::Lit);
    // Isolate sources before transport so their indirect illumination,
    // reflected highlights and fog follow the same selection as direct light.
    // Keep the published scene and every other viewport untouched.
    if (group) {
        auto& light=view.lighting;
        auto& air=light.daylight.atmosphere;
        if (group!=COSMIC_VIEW_SUN_ONLY) { light.sunLux=0; air.overrideSun=true; }
        if (group!=COSMIC_VIEW_SKY_ONLY) { light.skyLux=0; air.overrideSky=true; }
        if (group!=COSMIC_VIEW_LOCAL_ONLY) { light.points={}; light.emissionScale=0; }
    }
    while (renderer->pollPick()) {} // Discard any result from a failed draw.
    for (uint32_t i = 1; i < samples; ++i) {
        renderer->accumulate(view,target);
        view.cut = false;
        view.resetTransport = false;
    }
    if (pick) view.pick = PickRequest{{request.u,request.v},++token};
    canvasTransfer={};
    if (!(request.flags&COSMIC_VIEW_ORBIT)) overlay.attach(view,options.onTimings ? &canvasTransfer : nullptr);
    DisplayExposure reading;
    if (mapped) *mapped=renderer->renderMappedDisplay(view,target,&reading);
    else renderer->renderDisplay(view,target,pixels,&reading);
    latest.emplace(pose,float(output.width)/output.height,view.orthographicHeight);
    restartLighting = false;
    displayedLighting=environment;
    displayedGroup=group;
    previewedLamps=previewObject && (lampsChanged || previewedLamps);
    if (lampsChanged) displayedLights.assign(visible.begin(),visible.end());
    lastDrawTick=stamp.tick;
    cut = false;
    CosmicViewFrame result{stamp,0,camera ? 1u : 0u,Renderer::validationErrors(),encode(pose)};
    if (pick) {
        // The display readback waited on this frame's fence. Validate
        // geometry and instance generations here. Studio also verifies
        // the scene stamp and original camera before applying selection.
        const auto hit = renderer->pollPick();
        if (!hit || hit->id != token || hit->scene != target.id() || hit->viewport ||
            hit->geometryRevision != renderer->info().geometryRevision)
            throw std::runtime_error("The viewport changed while picking");
        if (const auto key = target.pickedKey(*hit); key && !key->part) {
            result.picked = key->object;
            picked = hit->hit;
        }
    }
    displayed=CosmicViewReadings{{reading.ev100,reading.targetEV,reading.compensation,uint32_t(reading.automatic)},
                                 uint32_t(renderer->canPathTrace()),reference ? renderer->sceneStats().pathSamples : 0u};
    return result;
}

void CosmicViewport::saveReference(const char* filename, uint32_t samples) const {
    if (!renderer || !latest || !displayed || !samples || displayed->pathSamples != samples ||
        renderer->sceneStats().pathSamples != samples)
        throw std::logic_error("The path-traced frame changed before export");
    renderer->saveReferenceEXR(filename);
}

CosmicViewReadings CosmicViewport::readings() const {
    if (!displayed) throw std::logic_error("The viewport has not rendered");
    return *displayed;
}

CosmicCanvasStats CosmicViewport::canvasStats() const {
    const auto* canvas=overlay.current();
    const auto& transfer=canvasTransfer;
    if (!canvas || transfer.prepareMs<0) return {-1,-1};
    const auto stats=canvas->stats();
    // Conservative coverage before rounded corners and glyph alpha.
    double covered=0;
    for (const auto& q:canvas->current().quads()) {
        const auto a=q.bounds,b=q.clip;
        const auto w=std::min(a.x+a.width,b.x+b.width)-std::max(a.x,b.x);
        const auto h=std::min(a.y+a.height,b.y+b.height)-std::max(a.y,b.y);
        covered+=double(std::max(0.f,w))*std::max(0.f,h);
    }
    return {transfer.prepareMs,transfer.previousGpuMs,covered,stats.hits,stats.misses,stats.evictions,
        stats.cachedBytes,stats.entries,transfer.draws,transfer.quadBytes,transfer.uploadedMaskBytes,
        transfer.quadCapacity+transfer.maskCapacity};
}

bool CosmicViewport::quality(uint32_t preset) {
    auto next = options;
    cosmic::gallery::configure(next,preset);
    if (renderer) {
        if (!renderer->trySetQuality(next.quality)) return false;
        renderer->setRenderScale(next.renderScale);
    }
    options.quality=next.quality;
    options.renderScale=next.renderScale;
    cut=restartLighting=true;
    return true;
}

void CosmicViewport::timings(bool enabled) {
    if (bool(options.onTimings) == enabled) return;
    TimingCallback callback;
    if (enabled) callback = [this](std::span<const PassTiming> passes) {
        gpuMs = 0;
        gpuTimes = {};
        for (const auto& pass : passes) {
            gpuMs += pass.milliseconds;
            category(gpuTimes,pass.name) += pass.milliseconds;
        }
    };
    if (renderer && timestamps) renderer->setTimingCallback(callback);
    options.onTimings = std::move(callback);
    gpuMs = -1;
    gpuTimes = {};
    canvasTransfer = {};
}

CosmicViewStats CosmicViewport::statistics() const {
    return profile().stats;
}

CosmicViewProfile CosmicViewport::profile() const {
    if (!renderer) throw std::logic_error("The viewport has not rendered");
    const auto scene = renderer->sceneStats();
    const auto memory = renderer->memoryStats();
    const auto& t = scene.host;
    const auto prepared = t.setup+t.results+t.pose+t.scene+t.surfaces+t.rays+t.indirect+
                          t.acquire+t.record+t.submit+t.commit;
    return {{scene.submissionId,memory.allocatedBytes(),memory.transientBytes,gpuMs,scene.host.wait,
             scene.host.capture,scene.instanceUploads,scene.pickDraws,scene.skinnedVertices,scene.viewPhase},
            memory.rasterWidth,memory.rasterHeight,scene.pathSamples ? uint32_t(COSMIC_LIGHT_REFERENCE) : lightingMode,
            uint32_t(timestamps),gpuTimes,prepared,t.displayCopy};
}

void CosmicViewport::exclude(std::span<const uint64_t> ids) {
    if (!available) throw std::logic_error("Publish before filtering a viewport");
    if (ids.size()>scene::Document::maxObjects || !hidden.empty() || !std::ranges::is_sorted(ids))
        throw std::invalid_argument("Invalid view filter");
    for (size_t i=0;i<bindings().lights().size();++i)
        hiddenLights[i]=std::ranges::binary_search(ids,lightIds[i]);
    auto& target=targetScene();
    hidden.reserve(ids.size());
    for (auto id : ids) {
        const auto handle=target.find({id,0});
        if (handle && target.instance(*handle).visible()) {
            hidden.push_back(*handle);
            target.setVisible(*handle,false);
        }
    }
}

uint32_t CosmicViewport::box(glm::vec4 bounds, std::span<uint64_t> output) {
    if (!latest || !(bounds.x>=0 && bounds.y>=0 && bounds.z<=1 && bounds.w<=1 &&
            bounds.x<=bounds.z && bounds.y<=bounds.w)) throw std::invalid_argument("Invalid box selection");
    const auto& target=targetScene();
    uint32_t count=0;
    for (const auto& data : target.records()) {
        if (!data.visible()) continue;
        const auto center=latest->project(glm::vec3((data.lower+data.upper)*.5f));
        if (!center || center->uv.x<bounds.x || center->uv.x>bounds.z ||
                center->uv.y<bounds.y || center->uv.y>bounds.w) continue;
        const auto key=target.key({target.id(),data.identity.x,data.identity.y});
        if (!key || key->part) continue;
        if (count<output.size()) output[count]=key->object;
        ++count;
    }
    return count;
}

uint64_t CosmicViewport::pickDisplay(float u, float v) {
    if (!available || !latest || !displayed) throw std::logic_error("Draw before inspecting a viewport");
    picked.reset();
    auto& target=targetScene();
    const auto hit=renderer->pickDisplay({{u,v},++token},target);
    if (const auto key=target.pickedKey(hit); key && !key->part) {
        picked=hit.hit;
        return key->object;
    }
    return 0;
}

CosmicViewPoint CosmicViewport::point(bool nearest) {
    if (!picked) return {};
    const auto& hit=*picked;
    const auto& target=targetScene();
    const auto& instance=target.instance(hit.instance);
    const auto slot=target.primitive(hit.primitiveIndex).materialSlot;
    CosmicViewPoint result{hit.world.x,hit.world.y,hit.world.z,hit.depth,0,0,0,0,slot};
    // Use the immutable stream of the picked material section. This scans
    // only on explicit snap and never borrows a mutable project resource.
    if (!nearest || cast || !model.assets) return result;
    const auto meshes=model.assets->meshes();
    const auto shape=std::ranges::find_if(meshes,[&](const auto& m){return m.storage.slot==instance.identity.z;});
    if (shape==meshes.end()) return result;
    const auto& geometry=*shape->data;
    if (!geometry.sections.empty() && slot>=geometry.sections.size()) return result;
    const auto range=geometry.sections.empty() ? MeshRange{0,uint32_t(geometry.indices.size())} : geometry.sections[slot];
    float best=std::numeric_limits<float>::max();
    for (uint32_t i=0;i<range.indexCount;++i) {
        const auto& vertex=geometry.vertices[geometry.indices[range.firstIndex+i]];
        const auto world=glm::vec3(instance.world*glm::vec4(vertex.position,1));
        float distance=glm::dot(world-hit.world,world-hit.world);
        if (distance<best) {
            best=distance;
            result.vertexX=world.x;
            result.vertexY=world.y;
            result.vertexZ=world.z;
            result.hasVertex=1;
        }
    }
    return result;
}
