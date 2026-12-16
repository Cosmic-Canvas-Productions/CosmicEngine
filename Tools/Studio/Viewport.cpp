#include "Viewport.hpp"
#include "../../Samples/Common/ManagedScene.hpp"
#include "../../Samples/Lightwell/Gallery.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <iostream>
#include <mutex>
#include <stdexcept>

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
} // namespace

CosmicViewport::CosmicViewport(uint32_t flags, const std::filesystem::path& cache,
                               const std::filesystem::path& application) {
    if (flags & ~3u) throw std::invalid_argument("Invalid Studio viewport flags");
    // Reserve stdout for the shared MCP transport, including messages
    // written by the Vulkan implementation inside this dedicated DLL.
    static std::once_flag redirect;
    std::call_once(redirect,[] { std::cout.rdbuf(std::cerr.rdbuf()); });
    options.validate = (flags & COSMIC_VIEW_VALIDATE) != 0;
    if (flags & COSMIC_VIEW_RASTER) options.rays = RayMode::Off;
    options.pipelineCacheDirectory = cache;
    options.applicationDirectory = application;
}

std::unique_ptr<CosmicViewSource> CosmicViewport::sync(const scene::Session& scene,
                                                       content::LibraryPtr library, CosmicStamp current,
                                                       const CosmicViewDrag& gesture,
                                                       content::CharacterPtr character,const CosmicViewMotion* animation) {
    available = false;
    if (!scene.catalog()) throw std::invalid_argument("Studio requires an asset catalog or library");
    std::span<const scene::AssetId> scripts;
    if (animation) {
        const auto valid=[](uint32_t value) { return value && value<=65536; };
        if (!character || library!=character->library() || animation->slots>4096 ||
            animation->count>4096 || animation->typeCount>scene::Document::maxObjects ||
            (animation->count && !animation->frames) || (animation->typeCount && !animation->scripts) ||
            !valid(animation->solverMiB) || !valid(animation->uploadMiB) || !valid(animation->gpuMiB))
            throw std::invalid_argument("Invalid Studio animation inputs");
        scripts={animation->scripts,animation->typeCount};
        uint32_t slots=animation->slots;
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
    if (subject && subject==previewObject && matches(stamp)) {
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
        cast->publishWithControllers(scene,scripts,workers.get());
        if (animation->count!=cast->controllers()) throw std::logic_error("Incomplete Studio animation sample");
        frames.resize(animation->count);
        if (!frames.empty()) std::memcpy(frames.data(),animation->frames,frames.size()*sizeof(content::CharacterFrame));
    } else model.publication->publish(scene,*model.target);
    if (bindings().lights().size()>64) throw std::length_error("The player supports up to 64 local lights");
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
    content::ModelUpload next;
    std::unique_ptr<content::CharacterScene> prepared;
    std::unique_ptr<WorkBatch> team;
    if (input.character) {
        prepared=std::make_unique<content::CharacterScene>(*input.character,input.slots,input.budget);
        if (input.slots>=8) team=std::make_unique<WorkBatch>(4);
        frames.reserve(input.slots);
    } else if (input.library) next.build(input.library);
    else {
        next.model = std::make_unique<standard::Model>(lightwell::createModel());
        const auto slots = sample::meshSlots(*next.model);
        const auto ids = input.catalog->bind(slots,sample::materialSources);
        next.bound.publication = std::make_unique<scene::Publication>(ids.meshes,ids.materials);
        next.bound.target = next.model->createScene();
    }
    const auto geometry=prepared ? prepared->geometry() : next.model->geometry();
    const auto shaders = standard::shaders(geometry);
    if (renderer) renderer->replaceGeometry(geometry,shaders);
    else {
        auto setup=options;
        if (prepared) setup.allocationLimit=input.gpuBytes;
        renderer = std::make_unique<Renderer>(output,geometry,shaders,setup);
        size = output;
    }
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

CosmicViewFrame CosmicViewport::draw(const CosmicViewRequest& request, std::span<uint32_t> pixels) {
    const OffscreenTarget output{request.width,request.height};
    checkSize(output);
    if (!available) throw std::logic_error("Publish a scene before rendering");
    if ((request.flags & ~15u) || request.samples == 0 || request.samples > 32 ||
        pixels.size() != size_t(output.width)*output.height)
        throw std::invalid_argument("Invalid Studio display request");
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

    View view{};
    view.setCamera(pose);
    view.time = float(double(stamp.tick)/120.0);
    // A paused step can jump many ticks, including across frames
    // the UI never submitted. Reconstruct the tick independently of
    // that scheduling. Ordinary camera cuts keep shared lighting.
    const bool snapshot = (request.flags & COSMIC_VIEW_SNAPSHOT) != 0;
    view.cut = snapshot || cut || (request.flags & COSMIC_VIEW_CUT);
    view.resetTransport = snapshot || restartLighting;
    // Only the small cursor copy needs the project gate. Run the curve
    // evaluator and deformation jobs on the viewport side after releasing it.
    if (cast) cast->sample(frames,120,workers.get());
    auto& target=targetScene();
    if (previewObject) preview.apply(target,previewLocal);
    sample::illuminate(view,previewObject ? preview.lights() : bindings().lights());
    while (renderer->pollPick()) {} // Discard any result from a failed draw.
    for (uint32_t i = 1; i < request.samples; ++i) {
        if (!renderer->render(view,target)) throw std::runtime_error("Offscreen accumulation failed");
        view.cut = false;
        view.resetTransport = false;
    }
    if (pick) view.pick = PickRequest{{request.u,request.v},++token};
    if (!(request.flags&COSMIC_VIEW_ORBIT)) overlay.attach(view);
    renderer->renderDisplay(view,target,pixels);
    restartLighting = false;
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
        if (const auto key = target.pickedKey(*hit); key && !key->part) result.picked = key->object;
    }
    return result;
}
