#include "PlayerStream.hpp"
#include <Content/GalleryBindings.hpp>
#include <Core/Telemetry.hpp>
#include <Interop/GameView.hpp>

#include <algorithm>
#include <chrono>
#include <iostream>

namespace cosmic::managed {
using namespace content;

LevelAssetsPtr PlayerStream::Readers::read(const StreamPack& pack, const scene::Document& scene,
                                          const LevelAssetsPtr& previous, std::stop_token cancel, bool speculative) {
    // Each reader owns its handles and keeps making progress on its caller.
    // Concurrent requests share a bounded set of helpers.
    trace::Span read(trace::Kind::AssetRead);
    return pack.prepare(scene,previous,cancel,speculative ? &background : &workers);
}

PlayerStream::PlayerStream(scene::Session& scene, StreamPack store, uint64_t stagingLimit,
                           uint64_t deviceLimit, uint64_t preloadLimit, unsigned workers, uint32_t resumeOrdinal,
                           std::span<const uint8_t> allowed,std::shared_ptr<const CharacterMotion> sourceRig,
                           uint32_t reserve)
    : pack(std::move(store)), routes(allowed.begin(),allowed.end()), readers(std::make_shared<Readers>(workers)),
      rig(std::move(sourceRig)),characterSlots(rig ? std::max(1u,reserve) : 0),
      uploadLimit(stagingLimit), gpuLimit(deviceLimit),
      textures(TexturePolicy::from(scene.document().environment.value_or(scene::EnvironmentSettings{}))), restoring(resumeOrdinal) {
    scene.setCatalog(scene.revision(),pack.catalog());
    if (pack.levelCount()) pack.verifyLevel(0,scene.document());
    if (restoring && restoring>=pack.levelCount()) throw std::invalid_argument("Save uses an unindexed level");
    const auto combined=pack.together({},characterSlots,rig.get());
    warmed=combined.payload && combined.payload<=preloadLimit && combined.payload<=pack.payloadLimit() &&
           combined.upload<=uploadLimit;
    if (warmed) {
        trace::Span read(trace::Kind::AssetRead,0,"preload");
        active=pack.prepareTogether({},&readers->workers);
    } else active=selectFirst(scene);
    if (LevelUpload::requiredBytes(*active,characterSlots,rig.get(),textures)>uploadLimit)
        throw std::length_error("Initial model upload exceeds the level limit");
}

uint32_t PlayerStream::configureAnimation(const scene::Document& scene,std::span<const scene::AssetId> controllers,
                                           uint32_t capacity,uint64_t solverBytes) {
    if (!rig || animation || device || !solverBytes) throw std::logic_error("Invalid indexed animation configuration");
    const auto minimum=Character::requiredSlots(scene,controllers,capacity,nullptr,rig->parts(),nullptr,0,nullptr,rig->nodeTracks());
    if (!capacity) {
        if (pack.levelCount()>1) throw std::invalid_argument("Reserve poses for a multi-level game");
        characterSlots=minimum;
    } else if (characterSlots!=capacity) {
        // A single level can infer capacity once script pools are bound.
        if (pack.levelCount()>1 || characterSlots!=1) throw std::invalid_argument("Inconsistent indexed animation capacity");
        characterSlots=capacity;
    }
    if (rig->rig().poseBytes()*characterSlots>solverBytes)
        throw std::length_error("Indexed animation solver budget exceeded");
    animation=std::make_shared<const IndexedMotion>(IndexedMotion{rig,{controllers.begin(),controllers.end()},
        solverBytes,characterSlots});
    return characterSlots;
}

void PlayerStream::configureMotion(const scene::Session& scene,MotionView::Slots plan) {
    if (device || !active) throw std::logic_error("Cannot configure motion after graphics startup");
    moving=std::make_shared<const scene::MotionPlan>(plan.begin(),plan.end());
    if (plan.empty()) return;
    const auto fits=[&] {
        const auto extra=MotionView::uploadBytes(active->meshes(),plan);
        return extra<=uploadLimit && LevelUpload::requiredBytes(*active,characterSlots,rig.get(),textures)<=uploadLimit-extra;
    };
    if (!fits() && (!reduce(scene) || !fits())) throw std::length_error("Initial mesh motion upload exceeds the level limit");
}

LevelAssetsPtr PlayerStream::selectFirst(const scene::Session& scene) const {
    if (restoring) {
        trace::Span read(trace::Kind::AssetRead,restoring,"restore");
        return pack.prepareLevel(restoring,active,{},&readers->workers);
    }
    return readers->read(pack,scene.document(),active,{});
}

PlayerStream::Request::Request(const PlayerStream& player, uint64_t limit)
    : pack(player.pack), readers(player.readers), animation(player.animation),moving(player.moving),
      textures(player.textures),motionBytes(player.rig ? player.rig->motionBytes() : 0), slots(player.characterSlots), source(player.active),
      payloadLimit(limit), uploadLimit(player.uploadLimit),
      surfaces(player.device ? player.device->surfacePlan() : SurfacePlan{}),
      restoring(player.restoring), render(bool(player.device)) {
    if (render && source && !restoring) {
        std::lock_guard lock(readers->gate);
        epoch=++readers->epoch;
        readers->pending.reset();
    }
}

uint64_t PlayerStream::Request::prepare(const scene::Document& scene, std::stop_token cancel) {
    if (restoring) pack.verifyLevel(restoring,scene,cancel);
    if (!source) {
        usage=pack.preloadedUsage(scene,cancel);
        const auto retained=pack.activeBytes()+motionBytes;
        if (retained>payloadLimit) throw std::length_error("Retained light geometry exceeds the level budget");
        ready=true;
        return retained;
    }
    next=readers->read(pack,scene,source,cancel,true);
    usage=next->usage();
    const auto overlap=source->usage().residentBytes+usage.addedBytes()+motionBytes;
    if (overlap>payloadLimit) throw std::length_error("Overlapping assets exceed the level budget");
    // Drop unused pages on departure. Retaining a strict superset across a
    // low-cost hub would invalidate a budget computed for direct routes.
    replace=!source->sameSelection(*next);
    if (replace) {
        const auto extra=MotionView::uploadBytes(next->meshes(),*moving);
        if (extra>uploadLimit || LevelUpload::requiredBytes(*next,slots,animation ? animation->rig.get() : nullptr,textures)>uploadLimit-extra)
            throw std::length_error("Contiguous model upload exceeds the level limit");
        if (render) {
            auto input=std::make_shared<Pending>(next,source,uploadLimit,cancel,animation.get(),*moving,textures);
            if (epoch && !cancel.stop_requested()) {
                std::lock_guard lock(readers->gate);
                if (epoch==readers->epoch) readers->pending=input;
            }
            // Derived search data is separate from the contiguous source
            // streams. Never retain more than one upload or 96 MiB of it.
            const auto allowance=std::min<uint64_t>(uploadLimit,96ull<<20);
            input->upload.prepareSurface(surfaces,readers->scheduler,allowance,cancel);
            input->analysed.store(true,std::memory_order_release);
            pending=std::move(input);
        }
    }
    if (cancel.stop_requested()) throw std::runtime_error("Level preparation cancelled");
    ready=true;
    return overlap;
}

void PlayerStream::inspect(const scene::Session& scene, uint32_t ordinal, std::optional<LevelUpload>& staged) {
    if (device) throw std::logic_error("Cannot inspect active graphics");
    pack.verifyLevel(ordinal,scene.document());
    if (ordinal && !warmed) {
        // The verification order is the manifest order, which need not be
        // a real travel route. Validate each scene independently.
        staged.reset();
        active.reset();
        active=readers->read(pack,scene.document(),{},{});
    }
    if (animation) Character::requiredSlots(scene.document(),animation->controllers,characterSlots,nullptr,rig->parts(),nullptr,0,nullptr,rig->nodeTracks());
    if (!staged) staged.emplace(active,uploadLimit,std::stop_token{},animation.get(),*moving,textures);
    staged->checkScene(scene);
}

void PlayerStream::finishInspection(uint32_t count) const {
    if (count!=pack.levelCount()) throw std::invalid_argument("Incomplete inspection of indexed levels");
    const auto plan=pack.plan({},routes,characterSlots,rig.get());
    if (plan.overlap>pack.payloadLimit())
        throw std::length_error("Direct level travel needs "+std::to_string(plan.overlap)+" bytes of CPU payload");
    if (plan.largest.upload>uploadLimit) throw std::length_error("Insufficient level upload budget");
    std::cout << "Verified indexed assets levels=" << count << " largest=" << plan.largest.payload
              << " maxUpload=" << plan.largest.upload << " overlap=" << plan.overlap
              << " together=" << plan.together.payload << " preload=" << warmed << std::endl;
}

bool PlayerStream::reduce(const scene::Session& scene) {
    if (!warmed || device) return false;
    auto first=selectFirst(scene);
    if (first->sameSelection(*active)) return false;
    active=std::move(first);
    warmed=false;
    return true;
}

LevelUpload PlayerStream::initial() const {
    if (device || !active) throw std::logic_error("The player already consumed its initial level");
    if (rig && !animation) throw std::logic_error("Missing indexed animation settings");
    return {active,uploadLimit,{},animation.get(),*moving,textures};
}

void PlayerStream::attach(Renderer& renderer, const scene::Session& scene, LevelUpload& first, bool diagnostics, const char* capture) {
    if (device) throw std::logic_error("A renderer is already attached");
    // The edit session still points to Start. Delay binding the saved
    // level's mesh slots until its verified world reaches publication.
    if (restoring && !warmed) {
        restoredUpload.emplace(std::move(first));
        device=&renderer;
        reporting=diagnostics;
        return;
    }
    view.emplace(renderer,scene,first);
    if (warmed) {
        // Keep the all-level leases until the initial scene has a working
        // set. No script has run and a reduced selection can still reuse
        // these pages, including when restoring directly into another level.
        try {
            View start{};
            start.setCamera(scene::cameraPose(scene,scene.world().find(playerCamera(scene))));
            gallery::illuminate(start,view->lights(),scene.document().environment.value_or(scene::EnvironmentSettings{}),0);
            renderer.reserveFrames(start,view->target(),capture);
        } catch (...) {
            view.reset();
            throw;
        }
    }
    device=&renderer;
    reporting=diagnostics;
    const auto usage=active->usage();
    if (warmed) {
        // The fixed GPU slots need no more reads. Pixel and atlas
        // pages can retire even if lights still need the mesh data.
        // Keep only the selected, charged light pages after the fixed
        // geometry upload. GraphicsAssets installs the cube on first use.
        fixedLights.assign(active->imageLights().begin(),active->imageLights().end());
        view->releasePayload();
        active.reset();
    }
    report(usage,first.uploadBytes(),0);
}

void PlayerStream::detach() noexcept {
    device=nullptr;
    hasCandidate=false;
    view.reset();
    restoredUpload.reset();
}

void PlayerStream::checkDevice() const {
    if (terminal) std::rethrow_exception(terminal);
}

LevelView& PlayerStream::binding() {
    checkDevice();
    if (!view) throw std::logic_error("Missing player graphics");
    return *view;
}

void PlayerStream::pump(uint64_t frame) {
    if (!device || !view || warmed || restoring || lastPump==frame) return;
    lastPump=frame;
    checkDevice();
    std::shared_ptr<Pending> input;
    {
        std::lock_guard lock(readers->gate);
        input=readers->pending.lock();
    }
    if (!input || input->cancel.stop_requested() || input->source.lock()!=active) {
        if (hasCandidate) view->cancel(*device);
        hasCandidate=false;
        return;
    }
    if (input->finished) return;
    trace::Span step(trace::Kind::RenderStage,0,"streamStep");
    try {
        // Model streams are immutable before publication. Derived surfaces
        // are read only after acquiring the worker's completion flag.
        const auto progress=view->prepare(*device,input->upload,32ull<<20,
                                          input->analysed.load(std::memory_order_acquire));
        step.value(progress.bytes);
        hasCandidate=true;
        input->finished=progress.stage==GeometryStage::Ready || progress.stage==GeometryStage::Direct;
        return;
    } catch (const DeviceLost&) {
        step.failure();
        terminal=std::current_exception();
        throw;
    } catch (const std::exception& e) {
        if (reporting) std::cerr << "Level preparation deferred to activation: " << e.what() << '\n';
    }
    // A speculative failure (including a corrupt candidate) must never
    // tear down the current world. The checked activation transaction
    // reports a persistent failure through the normal level request.
    step.failure();
    view->cancel(*device);
    hasCandidate=false;
    input->finished=true;
}

void PlayerStream::commit(const scene::Session& scene, Request& request) {
    checkDevice();
    if (!request.ready || request.readers!=readers || request.source!=active ||
        request.render!=bool(device) || request.restoring!=restoring)
        throw std::invalid_argument("Stale streamed assets");
    const bool replace=request.replace;
    const auto begin=reporting ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    if (restoredUpload) {
        if (replace || !device) throw std::logic_error("The saved level needs a different model");
        view.emplace(*device,scene,*restoredUpload);
        restoring=0;
        report(active->usage(),restoredUpload->uploadBytes(),0);
        restoredUpload.reset();
        return;
    }
    if (device && replace) {
        trace::Span install(trace::Kind::GraphicsInstall);
        if (!request.pending) throw std::invalid_argument("Missing level upload");
        try { binding().replace(*device,scene,request.pending->upload); }
        catch (const DeviceLost&) {
            // Game code may recover from an ordinary failed level. A lost
            // device must still terminate the driver at the same boundary.
            terminal=std::current_exception();
            throw;
        }
    }
    // Publication cannot throw after a successful renderer exchange.
    // Only identical selections reuse the current GPU table.
    restoring=0;
    if (replace) active=request.next;
    if (replace) hasCandidate=false;
    report(request.usage,request.pending ? request.pending->upload.uploadBytes() : 0,
        reporting ? std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count() : 0);
}

void PlayerStream::report(const StreamUsage& usage, uint64_t upload, double milliseconds) const noexcept {
    trace::sample(trace::Kind::AssetBytes,usage.bytesRead);
    trace::sample(trace::Kind::RetainedAssets,payloadBytes());
    trace::sample(trace::Kind::AssetPeak,pack.peakBytes());
    trace::sample(trace::Kind::AssetReuse,usage.reusedBytes);
    trace::sample(trace::Kind::UploadBytes,upload);
    if (!reporting || !device) return;
    try {
        std::cout << "Level assets read=" << usage.bytesRead << " reused=" << usage.reusedBytes
                  << " selected=" << usage.residentBytes << " resident=" << payloadBytes()
                  << " peak=" << pack.peakBytes() << " payloadLimit=" << pack.payloadLimit()
                  << " upload=" << upload << " uploadLimit=" << uploadLimit
                  << " gpu=" << device->memoryStats().allocatedBytes() << " gpuLimit=" << gpuLimit
                  << " installMs=" << milliseconds << " preload=" << warmed << std::endl;
    } catch (...) {} // Logging cannot change the result of a level transition.
}

} // namespace cosmic::managed
