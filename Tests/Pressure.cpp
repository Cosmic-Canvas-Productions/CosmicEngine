#include <Renderer/StandardModel.hpp>
#include <Renderer/Vulkan/PipelineProbe.hpp>
#include <Assets/Environment.hpp>
#include <Core/Telemetry.hpp>
#include "LinearCapture.hpp"
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <glm/ext/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <string_view>

namespace {
using namespace cosmic;
using namespace cosmic::standard;
namespace fs = std::filesystem;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

// Exercise the live HUD query both immediately after target changes and
// again with its cached footprint. Inspect the underlying allocations last.
MemoryStats checkedMemory(const Renderer& renderer) {
    const auto first=renderer.memorySummary();
    const auto repeat=renderer.memorySummary();
    auto full=renderer.memoryStats();
    for (const auto& summary : {first,repeat})
        require(summary.rasterWidth==full.rasterWidth && summary.rasterHeight==full.rasterHeight &&
                summary.allocatedBytes==full.allocatedBytes() && summary.transientBytes==full.transientBytes,
                "Viewport memory counters disagree with the live allocation breakdown");
    return full;
}

Model panels(bool cache, uint32_t count=2, std::span<const SceneMaterial> materials={}, float density=4.f) {
    const std::array<Vertex,4> vertices{{
        {{-1,-1,0},{0,0,1},{0,0}},{{1,-1,0},{0,0,1},{1,0}},
        {{1,1,0},{0,0,1},{1,1}},{{-1,1,0},{0,0,1},{0,1}}}};
    const std::array<uint32_t,6> indices{0,1,2,0,2,3};
    const std::vector sources(count,MeshSource{vertices,indices});
    const std::array<uint8_t,4> paint{58,185,238,255}, surface{128,128,165,0};
    const std::array layers{TextureLayer{{1,paint},{1,surface}}};
    const std::array table{opaque(0)};
    if (materials.empty()) materials=table;
    return {sources,layers,materials,cache ? density : 0.f};
}

struct File {
    std::string name = (fs::temp_directory_path() / ("cosmic-pressure-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".png")).string();
    ~File() { std::error_code ec; fs::remove(name,ec); }
    std::vector<char> read() const {
        std::ifstream input(name,std::ios::binary);
        std::vector<char> bytes(std::istreambuf_iterator<char>{input},{});
        require(bytes.size() > 200,"Missing pressure comparison image");
        return bytes;
    }
};

void exercise(SDL_Window& window, RayMode mode, bool cache, unsigned workers, bool persist) {
    const auto model = panels(cache);
    const auto geometry = model.geometry();
    const auto programs = shaders(geometry);
    RendererOptions opts;
    opts.validate = true;
    opts.optics = false;
    opts.ambient = AmbientMode::Off;
    opts.path = RenderPath::Visibility;
    opts.rays = mode;
    opts.gi = cache ? GlobalIllumination::SurfaceCache : GlobalIllumination::Environment;
    // Fit the 145-panel atlas but not a supplementary pair of trace
    // rows. A hard allocation limit skips those optional rows. Freeing
    // them from the warm-up atlas would pay for the entire ray scene
    // before the limit walk could reach acceleration storage.
    opts.surfaceBudgetMiB = 2;
    opts.present = PresentMode::Immediate;
    opts.pipelineWorkers = workers;
    if (persist) opts.pipelineCacheDirectory = "PressurePipelines";
    if (mode == RayMode::Off) {
        opts.allocationLimit = 1;
        try {
            Renderer impossible(window,geometry,programs,opts);
            throw std::runtime_error("Missed the initial allocation limit");
        } catch (const AllocationLimitExceeded& e) {
            require(!e.active && e.requested > 1 && e.limit == 1,"Missing startup allocation details");
        }
        opts.allocationLimit = 0;
    }
    Renderer renderer(window,geometry,programs,opts);
    auto bytes = [&] { return checkedMemory(renderer).allocatedBytes(); };
    const auto initial = bytes();
    auto small = model.createScene(), large = model.createScene();
    const auto center = small->add(0,glm::mat4(1),std::array{0u});
    for (unsigned i = 0; i < (cache ? 145u : 1033u); ++i) {
        const auto m = glm::translate(glm::mat4(1),glm::vec3(6.f+float(i%32),float(i/32),1));
        large->add(1,m,std::array{0u});
    }
    View view{{0,0,3},{0,0,0},glm::radians(61.f),0};
    auto submit = [&](RenderScene& world, const char* name = nullptr) {
        for (int i = 0; i < 10; ++i) {
            SDL_PumpEvents();
            if (renderer.render(view,world,name)) return;
        }
        throw std::runtime_error("Pressure test lost the surface");
    };
    for (int i = 0; i < 6; ++i) submit(*small);
    File image;
    auto capture = [&] {
        view.cut = view.resetTransport = true;
        submit(*small,image.name.c_str());
        view.cut = view.resetTransport = false;
        return image.read();
    };
    const auto baseline = capture();
    submit(*small);
    const auto resident = bytes();
    require(resident > initial,"No frame allocations");
    unsigned refused = 0, acceleration = 0;
    auto refuse = [&](uint64_t limit, auto attempt, bool allowSuccess = false) {
        const auto frame = renderer.sceneStats();
        const auto revision = renderer.info().geometryRevision;
        const auto scene = small->revision();
        renderer.setAllocationLimit(limit);
        require(renderer.memoryStats().allocationLimit == limit,"Limit not published");
        try {
            attempt();
        } catch (const AllocationLimitExceeded& e) {
            ++refused;
            if (std::string_view(e.what()).contains("acceleration structure")) ++acceleration;
            std::cout << "Refused: " << e.what() << '\n';
            require(e.active+e.requested > limit && e.limit == limit && e.requested,
                    "Invalid refusal details");
            require(renderer.sceneStats().submissionId == frame.submissionId &&
                    renderer.sceneStats().viewPhase == frame.viewPhase &&
                    renderer.info().geometryRevision == revision && small->revision() == scene,
                    "A failed allocation advanced state");
            renderer.setAllocationLimit(0);
            return e.active+e.requested;
        }
        if (allowSuccess) {
            require(bytes() <= limit,"Active bytes exceeded application limit");
            renderer.setAllocationLimit(0);
            return uint64_t{};
        }
        throw std::runtime_error("Exceeded the application allocation limit");
    };

    auto resize = [&](int width, int height) {
        if (!SDL_SetWindowSize(&window,width,height) || !SDL_SyncWindow(&window))
            throw std::runtime_error(SDL_GetError());
        renderer.resize();
    };

    // Exercise replacement while both libraries are alive, including a
    // partially staged viewport. The old session must remain byte-stable.
    if (!cache && mode == RayMode::Off) {
        const auto candidate = panels(false);
        // An explicitly owned environment forces the complete storage and
        // upload cost, even when its pixels match the built-in sky. Keep
        // all five independent refusal points and the wide viewport test.
        const auto environment = Environment::uniform();
        const auto independent = candidate.geometry(&environment);
        for (uint64_t allowance : std::array<uint64_t,5>{1,16384,initial/2,initial-1,initial+1}) {
            const auto prior = renderer.sceneStats();
            const auto live = bytes();
            refuse(live+allowance,[&] { renderer.replaceGeometry(independent,programs); });
            require(live == bytes(),"Rejected library leaked active bytes");
            submit(*small);
            require(renderer.sceneStats().viewPhase == prior.viewPhase+1,"Failed library reset the view");
            require(capture() == baseline,"Rejected replacement changed presentation");
        }

        // The default environment is shared. Measure the actual overlap
        // while both libraries are alive, then require a clean refusal
        // one byte below the measured publication size on this adapter.
        {
            const auto live = bytes();
            const auto prior = renderer.info().geometryRevision;
            trace::Recorder recorder(512);
            recorder.configure(0,true);
            trace::Binding binding(recorder);
            renderer.setAllocationLimit(live+resident-1);
            renderer.replaceGeometry(geometry,programs);
            renderer.setAllocationLimit(0);
            std::array<trace::Event,512> events;
            const auto page=recorder.read(0,events);
            uint64_t overlap{};
            for (const auto& event : std::span(events).first(page.count))
                if (event.kind==trace::Kind::Allocation && std::string_view(event.label.data())=="geometryOverlap")
                    overlap=event.value;
            require(!page.missed && overlap>live && overlap<live+resident &&
                    renderer.info().geometryRevision==prior+1,"Missing or oversized shared sky overlap");
            std::cout << "Shared sky overlap " << overlap << " bytes, cold library threshold "
                      << live+initial-1 << " bytes, two full views " << live+resident << " bytes\n";
            submit(*small);
            require(capture()==baseline,"Shared sky changed the image");
            const auto current=bytes();
            const auto boundary=current+(overlap-live);
            const auto access=refuse(boundary-1,[&] { renderer.replaceGeometry(geometry,programs); });
            require(access==boundary && current==bytes() && capture()==baseline,
                    "Shared sky refusal missed the allocation boundary or changed the old view");
        }

        // Staging the entire library has a transient peak during texture
        // upload. A larger window places the second frame slot above it.
        resize(1024,576);
        submit(*small);
        const auto wide = capture();
        const auto live = bytes();
        const auto prior = renderer.info();
        const auto ceiling = live+initial+(live-initial)*2/3;
        const auto access = refuse(ceiling,[&] { renderer.replaceGeometry(independent,programs); });
        require(access > ceiling && bytes() == live &&
                renderer.info().surfaceRevision == prior.surfaceRevision &&
                renderer.info().targetRevision == prior.targetRevision,
                "Failed viewport staging changed active presentation");
        require(capture() == wide,"Partially staged library spoiled the original viewport");
        resize(320,192);
        require(capture() == baseline,"Library pressure failed to restore the viewport");
    }

    // The limit walks real allocation boundaries. Inputs, top-level
    // trees, scratch space and typed indirect buffers have different
    // sizes on different hardware. Always return to the same fenced slot.
    auto cap = bytes();
    const auto start = refused;
    for (unsigned i = 0; i < 48 && cap; ++i) {
        const auto prior = renderer.sceneStats();
        const auto next = refuse(cap,[&] { submit(*large); },true);
        if (!next) {
            cap = 0;
            break;
        }
        require(next > cap,"Allocation probe did not advance");
        cap = next;
        submit(*small);
        require(renderer.sceneStats().viewPhase == prior.viewPhase+1,"Failed scene switch reset the view");
        const auto recovered = capture();
        require(recovered == baseline,"Returning to the small scene changed its image");
        require(!Renderer::validationErrors(),"Invalid Vulkan state after failed growth");
    }
    require(!cap && refused >= start+2,"Missing growth failure coverage");
    if (renderer.info().rays == RayMode::Hardware)
        require(acceleration,"The hardware test did not reach acceleration structure storage");
    submit(*large);
    submit(*small);
    require(capture() == baseline,"Large scene round trip changed image");

    // Selection owns an optional readback buffer and two dedicated
    // images. A failed initialization cannot publish a ghost result.
    if (renderer.info().pickingAvailable) {
        view.pick = PickRequest{{.5f,.5f},17};
        const auto live = bytes();
        const auto next = refuse(live,[&] { submit(*small); });
        require(bytes() == live,"Failed picking allocation retained storage");
        refuse(next,[&] { submit(*small); });
        require(bytes() == live && !renderer.pollPick(),"Failed picking retained resources");
        submit(*small);
        view.pick.reset();
        renderer.waitIdle();
        const auto hit = renderer.pollPick();
        require(hit && hit->id == 17 && hit->hit && hit->hit->instance == center && !renderer.pollPick(),
                "Picking failed after memory recovery");
    }

    resize(419,237);
    const auto oldBytes = bytes();
    refuse(1,[&] { submit(*small); });
    const auto fixed = bytes();
    const auto surface = renderer.info().surfaceRevision;
    require(oldBytes > fixed && !renderer.memoryStats().width,"Failed resize retained stale targets");
    // Run out of space part way through the larger target set.
    refuse(fixed+(oldBytes-fixed)*3/4,[&] { submit(*small); });
    require(fixed == bytes() && !renderer.memoryStats().width,"Partial target set leaked active bytes");
    submit(*small);
    require(renderer.info().surfaceRevision == surface && !renderer.sceneStats().viewPhase,
            "Target retry recreated presentation or sampled stale history");
    resize(320,192);
    require(capture() == baseline,"Resize recovery changed the original image");
    renderer.waitIdle();
    std::cout << "Memory pressure: " << refused << " refusals, " << acceleration
              << " acceleration storage, cache " << cache << ", all captures matched\n";
}

struct WeatherPipelines final : vk::pipeline_jobs::Probe {
    // Keep --inspect-pipelines able to observe the entire pressure test.
    Probe* previous=vk::pipeline_jobs::Observe::active();
    std::atomic_uint film{}, coat{}, medium{};
    void batch(size_t jobs,unsigned workers,uint32_t vendor,uint32_t device,uint32_t driver,
               std::span<const uint8_t> cache) override {
        if (previous) previous->batch(jobs,workers,vendor,device,driver,cache);
    }
    void begin(size_t id,std::string_view label,bool compute,uint64_t first,uint64_t second) override {
        if (label=="groupedGatherFilm" || label=="gatherFilm") ++film;
        if (label=="groupedGatherCoat") ++coat;
        if (label=="mediumUpdate") ++medium;
        if (previous) previous->begin(id,label,compute,first,second);
    }
    void end(size_t id,bool success) noexcept override {
        if (previous) previous->end(id,success);
    }
};

// Compare switching a live editor renderer with creating Player directly in
// the same weather. Include a second camera and an in-flight submission.
void switchEffects(RayMode mode, unsigned workers, bool persist) {
    const bool cache=mode!=RayMode::Off;
    const auto model=panels(cache);
    const auto geometry=model.geometry();
    const auto programs=shaders(geometry);
    auto world=model.createScene();
    world->add(0,glm::mat4(1),std::array{0u});
    world->add(1,glm::scale(glm::translate(glm::mat4(1),glm::vec3(.22f,.13f,.5f)),glm::vec3(.3f)),std::array{0u});
    RendererOptions opts;
    opts.validate=true;
    opts.liveEffects=true;
    opts.shareFrameScratch=true;
    opts.path=RenderPath::Visibility;
    opts.rays=mode;
    opts.gi=cache ? GlobalIllumination::SurfaceCache : GlobalIllumination::Automatic;
    opts.surfaceBudgetMiB=16;
    opts.viewportCapacity=1;
    opts.pipelineWorkers=workers;
    if (persist) opts.pipelineCacheDirectory="PressurePipelines";
    constexpr OffscreenTarget target{233,137};
    WeatherPipelines pipelines;
    vk::pipeline_jobs::Observe observe(pipelines);
    Renderer renderer(target,geometry,programs,opts);
    const auto original=renderer.info().geometryRevision;
    const auto second=renderer.createViewport(112,91);
    const auto bytes=[&]{ return checkedMemory(renderer).allocatedBytes(); };

    const View dry{{0,0,3},{0,0,0},glm::radians(61.f),0};
    View rain=dry;
    rain.lighting.daylight.direction={-.51f,.42f,.37f};
    auto& air=rain.lighting.daylight.atmosphere;
    air.enabled=true;
    air.clouds.coverage=.64f;
    rain.fog.extinction=.019f;
    rain.lighting.film.coverage=.71f;
    rain.lighting.film.pooling=.52f;
    rain.apertureRadius=.008f;
    rain.focusDistance=2.5f;
    rain.shutter.fraction=.48f;
    rain.lens.localExposure=.4f;
    rain.lighting.ev100=11.5f;
    rain.lighting.compensation=.75f;
    const RenderEffects wet{.atmosphere=true,.clouds=true,.volumetrics=true,.metering=true,
                            .localExposure=true,.depthOfField=true,.motionBlur=true};
    DisplayExposure reading;
    const auto capture=[&](Renderer& subject,View view,bool intermediate=false) {
        std::vector<uint32_t> result(target.width*target.height);
        for (int i=0;i<8;++i) {
            view.cut=view.resetTransport=i==0;
            if (i==7) subject.renderDisplay(view,*world,result,&reading);
            else if (intermediate) subject.accumulate(view,*world);
            else require(subject.render(view,*world),"Missed a weather frame");
        }
        return result;
    };
    const auto auxiliary=[&](View view) {
        // Fill both slots before taking a baseline. Each has a separate
        // scene upload, light buffer and indirect draw list.
        for (int i=0;i<2;++i)
            require(renderer.renderViewport(second,view,*world),"Weather destroyed the auxiliary camera");
        renderer.waitIdle();
    };
    const auto baseline=capture(renderer,dry);
    const DisplayExposure manual{dry.lighting.ev100,dry.lighting.ev100,dry.lighting.compensation,false};
    require(reading==manual,"Manual exposure readback disagrees with the camera");
    auxiliary(dry);
    const auto before=renderer.info();
    require(!pipelines.film && !pipelines.coat && !pipelines.medium,
            "Dry cameras compiled wet or volumetric lighting shaders");
    const auto resident=bytes();
    try {
        renderer.setEffects({.clouds=true});
        throw std::runtime_error("Clouds accepted without a physical sky");
    } catch (const std::invalid_argument&) {}
    renderer.setAllocationLimit(resident);
    try {
        renderer.setEffects(wet);
        throw std::runtime_error("Live weather bypassed the device budget");
    } catch (const AllocationLimitExceeded&) {}
    renderer.setAllocationLimit(0);
    require(!renderer.setEffects({}) && bytes()==resident && renderer.info().targetRevision==before.targetRevision,
            "Rejected weather invalidated existing resources");
    require(capture(renderer,dry)==baseline,"A rejected weather change altered the dry image");

    opts.setEffects(wet);
    opts.liveEffects=false;
    opts.shareFrameScratch=false;
    using Clock=std::chrono::steady_clock;
    auto start=Clock::now();
    const auto milliseconds=[&]{ return std::chrono::duration<double,std::milli>(Clock::now()-start).count(); };
    double launch{};
    // Compare the embedded view with a fresh renderer whose two slots
    // have independent scratch, including seven queued settle draws.
    MemoryStats separate;
    const auto reference=[&] {
        Renderer fresh(target,geometry,programs,opts);
        launch=milliseconds();
        auto image=capture(fresh,rain);
        separate=checkedMemory(fresh);
        return image;
    }();
    require(reference!=baseline,"Weather had no visible effect");
    const auto automatic=reading;
    require(automatic.automatic && automatic.compensation==rain.lighting.compensation &&
            automatic.ev100>=rain.meter.minEV && automatic.ev100<=rain.meter.maxEV &&
            automatic.targetEV>=rain.meter.minEV && automatic.targetEV<=rain.meter.maxEV,
            "Missing target or adapted automatic exposure");
    // At 120 Hz the editor's After rain wind moves just over 4 m in
    // 60 ticks. One jump requires a full sky. Two smaller steps permit
    // reprojection, but an explicit lighting restart must match the jump.
    const auto restartSky=[&](bool orbit) {
        auto weather=[&](float t) {
            View view=rain;
            view.target={0,2.4f,0};
            auto& sun=view.lighting.daylight;
            sun.moving=orbit;
            if (orbit) sun.direction.x+=.001f*t;
            sun.atmosphere.clouds.moving=true;
            sun.atmosphere.clouds.offset=glm::vec2(-3.75f,1.5f)*t;
            return view;
        };
        const auto goal=weather(1);
        const auto exact=capture(renderer,goal);
        auto advance=[&](float t) {
            require(renderer.render(weather(t),*world),"Missed a live cloud frame");
        };
        auto compare=[&] {
            auto result=capture(renderer,goal,true);
            size_t changed=0;
            for (size_t i=0;i<exact.size();++i) changed+=exact[i]!=result[i];
            return changed;
        };
        advance(0);
        advance(.5f);
        const auto step=compare();
        // Stop on a reprojected frame after a complete phase cycle.
        // Its phase and parameters alone cannot tell it from a fresh sky.
        advance(0);
        for (int i=1;i<=16;++i) advance(i/16.f);
        const auto held=compare();
        const auto repeat=compare();
        std::cout << "Restarted clouds, orbit " << orbit << ", changed pixels at step "
                  << step << ", held " << held << ", repeat " << repeat << '\n';
        return step+held+repeat;
    };
    uint64_t peak=0;
    for (unsigned round=0;round<2;++round) {
        require(renderer.render(dry,*world),"Failed to submit before switching");
        start=Clock::now();
        require(renderer.setEffects(wet) && !renderer.setEffects(wet),"Repeated weather change reallocated passes");
        const auto switchMs=milliseconds();
        // Exercise both the complete display and Studio's unpublished
        // samples against an independent renderer with a full lens pass.
        require(capture(renderer,rain,round!=0)==reference && reading==automatic,"Live and fresh weather frames disagree");
        const auto paired=checkedMemory(renderer);
        require(paired.transientBytes<=separate.transientBytes,"Shared scratch grew the working set");
        for (const auto& attachment:separate.attachments) {
            if (!attachment.history) continue;
            const auto match=std::ranges::find(paired.attachments,attachment.name,&AttachmentMemory::name);
            require(match!=paired.attachments.end() && match->bytes==attachment.bytes &&
                    match->images==attachment.images && match->history && !match->shared,
                    "A published image or history shared transient storage");
        }
        std::cout << "Offscreen transient bytes separate=" << separate.transientBytes
                  << " paired=" << paired.transientBytes << '\n';
        auxiliary(rain);
        if (!round) peak=bytes();
        else require(bytes()==peak,"Repeated weather switch leaked allocations");
        if (round && mode==RayMode::Automatic) {
            const auto wind=restartSky(false);
            const auto orbit=restartSky(true);
            require(wind+orbit==0,"Restarted sky depends on the route to a paused tick");
        }
        start=Clock::now();
        require(renderer.trySetQuality(RayQuality::Balanced),"Cannot change fog resolution on an active scene");
        const auto qualityMs=milliseconds();
        require(renderer.render(rain,*world),"No frame after live quality change");
        auto clear=wet;
        clear.clouds=false;
        start=Clock::now();
        require(renderer.setEffects(clear),"Cloud pass did not switch off");
        const auto cloudMs=milliseconds();
        auto view=rain;
        view.lighting.daylight.atmosphere.clouds.coverage=0;
        auxiliary(view);
        start=Clock::now();
        require(renderer.setEffects({}) && renderer.trySetQuality(RayQuality::High),"Could not restore dry effects");
        const auto dryMs=milliseconds();
        require(capture(renderer,dry)==baseline && reading==manual,"Restoring the panorama changed dry lighting");
        auxiliary(dry);
        std::cout << "Weather round " << round << " dry=" << resident << " wet=" << peak
                  << " restored=" << bytes() << " geometry=" << original << "/" << renderer.info().geometryRevision
                  << " bound=" << renderer.usesGeometry(geometry.library)
                  << " launchMs=" << launch << " switchMs=" << switchMs << " qualityMs=" << qualityMs
                  << " cloudMs=" << cloudMs << " dryMs=" << dryMs << '\n';
        require(renderer.info().geometryRevision==original && renderer.usesGeometry(geometry.library),
                "Weather switch replaced the geometry");
        require(bytes()==resident,"Weather switch retained storage");
        // One independent pipeline per renderer, shared across both cameras
        // and both weather cycles. A rejected allocation can keep a pipeline.
        require(pipelines.medium==(cache ? 2u : 0u) && pipelines.film==(before.gather ? 2u : 0u) &&
                pipelines.coat==(before.gather==GatherMode::Grouped ? 2u : 0u),
                "Weather omitted a shader or rebuilt it after a camera or effect change");
    }
    std::cout << "Live weather dryBytes=" << resident << " wetBytes=" << peak << " exact=1\n";
}

// Two skinned meshes bracket one rigid gap and one CPU-driven mesh.
// Compare the velocity field before and after reversing both kinds of
// motion. A missing history write can otherwise pass a final-color check.
void poseHistory(unsigned workers, bool persist) {
    const auto model = panels(false,4);
    auto geometry = model.geometry();
    const std::vector<MeshPrimitive> parts{model.primitive(0),model.primitive(1),model.primitive(2),model.primitive(3)};
    const std::array weights{SkinWeights::rigid(0),SkinWeights::rigid(0),SkinWeights::rigid(0),SkinWeights::rigid(0)};
    // Section order differs from binding order. Only four of the nine
    // authored joints contribute, in a different order from the palette.
    const auto mix = SkinWeights::blend({6,2,3,7},{1,2,3,4});
    const std::array sparse{mix,mix,mix,mix};
    const std::array skins{SkinBinding{3,9,sparse},SkinBinding{0,1,weights}};
    const auto animate = [](RenderScene& scene, uint32_t part, float distance) {
        const auto move = [](float dx) { return SkinTransform(glm::translate(glm::mat4(1),{dx,0,0})); };
        if (part==0) scene.setSkin(part,std::array{move(distance)});
        else {
            std::array<SkinTransform,9> pose;
            pose.fill(move(-.5f));
            pose[6]=move(distance*.25f);
            pose[2]=move(distance*.5f);
            pose[3]=move(distance*.75f);
            pose[7]=move(distance*1.5f);
            scene.setSkin(part,pose);
        }
    };
    geometry.deformation = std::make_shared<DeformationLayout>(
        geometry.vertices,geometry.indices,parts,std::array{3u,2u,0u},skins);
    auto capture = [&](RenderPath path, bool compute, bool packed, bool planar=false) {
        RenderScene world({model.mesh(0),model.mesh(1),model.mesh(2),model.mesh(3)},parts,
                          {opaque(0)},geometry.deformation,geometry.library);
        InstanceHandle last{};
        for (uint32_t i=0;i<4;++i)
            last=world.add(i,glm::translate(glm::mat4(1),{(float(i)-1.5f)*2.4f,0,0}),std::array{0u});
        RendererOptions opts;
        opts.validate=true;
        opts.rays=RayMode::Off;
        opts.debug=DebugView::Velocity;
        opts.path=path;
        opts.gpuSkinning=compute;
        opts.optics=false;
        opts.pipelineWorkers=workers;
        if (persist) opts.pipelineCacheDirectory="PressurePipelines";
        auto programs=shaders(geometry);
        programs.packedPoseHistory=packed;
        programs.planarPoseHistory=planar;
        Renderer renderer(OffscreenTarget{384,128},geometry,programs,opts);
        View view{{0,0,6},{0,0,0},.6f};
        require(renderer.render(view,world),"Missing bind pose");
        std::array<SkinTransform,9> unused{};
        unused[0]=SkinTransform(glm::translate(glm::mat4(1),{0,5,0}));
        world.setSkin(3,unused);
        require(renderer.render(view,world),"Missing unused-joint frame");
        require(!renderer.sceneStats().poseUploadBytes && !renderer.sceneStats().poseVertices &&
                !renderer.sceneStats().skinnedVertices,"Unweighted joint uploaded geometry");
        std::vector<glm::vec3> result;
        File file;
        file.name+=".exr";
        // The first pose dispatch must preserve the bind data of a
        // skin with no visible instances. Catch it up on first reveal.
        world.setVisible(last,false);
        animate(world,0,.125f);
        animate(world,3,-.25f);
        require(renderer.render(view,world),"Missing first partial dispatch");
        require(renderer.sceneStats().poseVertices==4,"First update evaluated an invisible skin");
        world.setVisible(last,true);
        require(renderer.render(view,world,file.name.c_str()),"Missing first exposed pose");
        const auto exposed=LinearCapture(file.name,384,128);
        result.insert(result.end(),exposed.rgb.begin(),exposed.rgb.end());
        animate(world,0,0);
        animate(world,3,0);
        require(renderer.render(view,world,file.name.c_str()),"Missing return from first exposed pose");
        const auto returned=LinearCapture(file.name,384,128);
        require(std::abs(returned.rgb[64*384+318].r-.5f)>.03f,"First exposure lost its bind vertices");
        result.insert(result.end(),returned.rgb.begin(),returned.rgb.end());

        for (float dx : {.125f,-.125f,0.f}) {
            std::array<DeformedVertex,4> direct{};
            for (size_t i=0;i<direct.size();++i)
                direct[i]={geometry.vertices[8+i].position+glm::vec3(-dx,0,0),{0,0,1}};
            animate(world,0,dx);
            animate(world,3,dx);
            world.setDeformation(2,direct);
            require(renderer.render(view,world,file.name.c_str()),"Missing pose field");
            require(renderer.sceneStats().skinnedVertices==(compute ? 8u : 0u),"Wrong skinning backend");
            if (compute) require(renderer.sceneStats().poseUploadBytes==5*sizeof(SkinTransform)+4*sizeof(Vertex),
                                 "Unused joints were uploaded for a full pose");
            const auto frame=LinearCapture(file.name,384,128);
            const auto motion=[&](size_t x) { return frame.rgb[64*384+x].r-.5f; };
            require(std::abs(motion(150))<.001f && std::abs(motion(66))>.03f &&
                    motion(66)*motion(234)<0 && motion(66)*motion(318)>0,"Stale or missing vertex motion");
            result.insert(result.end(),frame.rgb.begin(),frame.rgb.end());
        }
        // Alternate independent sections across both frame slots. A held
        // frame does not consume previous-position data on the GPU. The
        // next partial update must retire the old velocity exactly once.
        auto step = [&](int part, float distance, uint32_t skinned, uint32_t direct) {
            if (part==0 || part==3) {
                animate(world,uint32_t(part),distance);
            } else if (part==2) {
                std::array<DeformedVertex,4> points{};
                for (size_t i=0;i<points.size();++i)
                    points[i]={geometry.vertices[8+i].position+glm::vec3(distance,0,0),{0,0,1}};
                world.setDeformation(2,points);
            }
            require(renderer.render(view,world,file.name.c_str()),"Missing partial pose field");
            const auto stats = renderer.sceneStats();
            require(stats.skinnedVertices==(compute ? skinned : 0u) && stats.poseVertices==skinned+direct,
                    "Unchanged section was processed as a new pose");
            const auto used = part==3 ? 4u : part==0 ? 1u : 0u;
            const auto bytes = compute ? used*sizeof(SkinTransform) + direct*sizeof(Vertex)
                                       : (skinned+direct)*sizeof(Vertex);
            require(stats.poseUploadBytes==bytes,"Unchanged palette or vertex data was uploaded");
            const auto frame=LinearCapture(file.name,384,128);
            for (int i=0;i<4;++i) {
                float dx = std::abs(frame.rgb[64*384+66+84*i].r-.5f);
                require(i==part ? dx>.03f : dx<.001f,"Velocity leaked across independent poses");
            }
            result.insert(result.end(),frame.rgb.begin(),frame.rgb.end());
        };
        step(0,.125f,4,0);
        step(-1,0,0,0);
        step(3,-.125f,4,0);
        step(2,.125f,0,4);
        step(2,0,0,4);
        step(0,0,4,0);
        step(3,0,4,0);
        // Reusing the geometry with a different scene leaves
        // all previous positions in the other scene, including parts
        // with revision zero in this one. Clear them on the next change.
        RenderScene other({model.mesh(0),model.mesh(1),model.mesh(2),model.mesh(3)},parts,
                          {opaque(0)},geometry.deformation,geometry.library);
        for (uint32_t i=0;i<4;++i)
            other.add(i,glm::translate(glm::mat4(1),{(float(i)-1.5f)*2.4f,0,0}),std::array{0u});
        step(0,.125f,4,0);
        require(renderer.render(view,other),"Scene switch failed");
        animate(other,3,-.125f);
        require(renderer.render(view,other,file.name.c_str()),"Missing post-switch velocity");
        const auto swapped=LinearCapture(file.name,384,128);
        require(std::abs(swapped.rgb[64*384+66].r-.5f)<.001f &&
                std::abs(swapped.rgb[64*384+318].r-.5f)>.03f,"Motion crossed scene identities");
        result.insert(result.end(),swapped.rgb.begin(),swapped.rgb.end());
        // A newly visible sibling shares the moving mesh, but did not
        // occupy its previous pose. Preserve motion on the visible copy.
        const auto place = [](float x) {
            return glm::scale(glm::translate(glm::mat4(1),{x,0,0}),glm::vec3(.85f));
        };
        RenderScene actors({model.mesh(0),model.mesh(1),model.mesh(2),model.mesh(3)},parts,
                           {opaque(0)},geometry.deformation,geometry.library);
        auto actor = actors.add(0,place(-3.6f),std::array{0u});
        auto parked = actors.duplicate(actor,place(-1.2f));
        auto direct = actors.add(2,place(1.2f),std::array{0u});
        auto hidden = actors.duplicate(direct,place(3.6f));
        actors.setVisible(parked,false);
        actors.setVisible(hidden,false);
        require(renderer.render(view,actors),"Missing parked pose");
        const auto pose = [&](float dx) {
            animate(actors,0,dx);
            std::array<DeformedVertex,4> points{};
            for (size_t i=0;i<points.size();++i)
                points[i]={geometry.vertices[8+i].position+glm::vec3(dx,0,0),{0,0,1}};
            actors.setDeformation(2,points);
        };
        float reversal{};
        const auto verify = [&](bool first) {
            require(renderer.render(view,actors,file.name.c_str()),"Missing shared pose field");
            const auto frame=LinearCapture(file.name,384,128);
            for (int i=0;i<4;++i) {
                const auto pixel=frame.rgb[64*384+66+84*i];
                const float speed=std::abs(pixel.r-.5f);
                if (!first && i==0 && !reversal) reversal=speed;
                std::cout << "Sibling " << i << " speed " << speed << " first " << first << '\n';
                require((first && i%2) ? speed<.001f : speed>.03f,"Shared pose leaked motion to a new instance");
            }
            result.insert(result.end(),frame.rgb.begin(),frame.rgb.end());
        };
        actors.setVisible(parked,true);
        pose(.125f);
        actors.setVisible(hidden,true);
        verify(true);
        pose(-.125f);
        verify(false);
        actors.remove(parked);
        actors.remove(hidden);
        pose(.125f);
        parked=actors.duplicate(actor,place(-1.2f));
        hidden=actors.duplicate(direct,place(3.6f));
        verify(true);
        pose(0);
        verify(false);
        // Park every copy of the skinned mesh while the direct mesh
        // stays visible. Defer multiple palettes, then reveal without
        // sending another pose. Only the new transform should move.
        actors.setVisible(actor,false);
        actors.setVisible(parked,false);
        require(renderer.render(view,actors),"Missing parked actors");
        for (auto dx : {.11f,.25f}) {
            animate(actors,0,dx);
            require(renderer.render(view,actors),"Missing hidden update");
            const auto stats=renderer.sceneStats();
            require(!stats.poseUploadBytes && !stats.poseVertices && !stats.skinnedVertices,
                    "Parked skin reached the GPU");
        }
        actors.setVisible(actor,true);
        require(renderer.render(view,actors,file.name.c_str()),"Missing pose catch-up");
        require(renderer.sceneStats().poseUploadBytes>0,"Reveal did not upload the latest skin");
        const auto revealed=LinearCapture(file.name,384,128);
        require(std::abs(revealed.rgb[64*384+66].r-.5f)<.001f,"Parked animation produced velocity");
        actors.setTransform(actor,place(-3.45f));
        require(renderer.render(view,actors,file.name.c_str()),"Missing rigid step after reveal");
        const auto shifted=LinearCapture(file.name,384,128);
        require(std::abs(shifted.rgb[64*384+66].r-.5f)>.03f,"Reveal suppressed rigid motion");
        result.insert(result.end(),revealed.rgb.begin(),revealed.rgb.end());
        result.insert(result.end(),shifted.rgb.begin(),shifted.rgb.end());
        // Returning from +.25 to bind must have the same velocity as
        // the earlier reversal between +.125 and -.125. This detects a
        // stream that copied the first parked pose or stale bind data.
        animate(actors,0,0);
        require(renderer.render(view,actors,file.name.c_str()),"Missing post-reveal pose");
        const auto reset=LinearCapture(file.name,384,128);
        require(std::abs(std::abs(reset.rgb[64*384+66].r-.5f)-reversal)<.001f,
                "Reveal missed the last parked pose");
        result.insert(result.end(),reset.rgb.begin(),reset.rgb.end());
        actors.setVisible(actor,false);
        // Keep the direct section moving while all copies of the skin
        // are parked. Reveal without another pose edit. The latest hidden
        // palette must survive a different section's successful submission.
        for (auto dx : {.15f,.25f}) {
            pose(dx);
            require(renderer.render(view,actors,file.name.c_str()),"Missing mixed visible and hidden pose");
            const auto stats=renderer.sceneStats();
            std::cout << "Parked skin with moving neighbor, vertices " << stats.poseVertices
                      << ", skinned " << stats.skinnedVertices << ", bytes " << stats.poseUploadBytes << '\n';
            require(!stats.skinnedVertices && stats.poseVertices==4 && stats.poseUploadBytes==4*sizeof(Vertex),
                    "Visible direct motion uploaded an unrelated parked skin");
        }
        actors.setVisible(actor,true);
        require(renderer.render(view,actors,file.name.c_str()),"Missing mixed pose catch-up");
        const auto caught = renderer.sceneStats();
        require(caught.poseVertices==4 && caught.skinnedVertices==(compute ? 4u : 0u) &&
                caught.poseUploadBytes==(compute ? sizeof(SkinTransform) : 4*sizeof(Vertex)),
                "A different pose update retired the hidden skin");
        const auto mixed=LinearCapture(file.name,384,128);
        require(std::abs(mixed.rgb[64*384+66].r-.5f)<.001f,"Mixed pose reveal inherited velocity");
        result.insert(result.end(),mixed.rgb.begin(),mixed.rgb.end());
        pose(0);
        require(renderer.render(view,actors,file.name.c_str()),"Missing mixed pose release");
        const auto release=LinearCapture(file.name,384,128);
        require(std::abs(std::abs(release.rgb[64*384+66].r-.5f)-reversal)<.001f,
                "Mixed motion did not restore the last parked palette");
        result.insert(result.end(),release.rgb.begin(),release.rgb.end());
        if (renderer.info().pickingAvailable) {
            // Inspect the last submitted pose without publishing another
            // sample. This must not consume or overwrite a queued pick.
            const glm::vec2 uv{66.5f/384,.5f};
            const auto reject = [&](RenderScene& scene,glm::vec2 pixel) {
                try { renderer.pickDisplay({pixel,99},scene); }
                catch (const std::invalid_argument&) { return; }
                throw std::runtime_error("Stale or invalid display inspection succeeded");
            };
            reject(world,uv);
            reject(actors,{1,.5f});
            renderer.setAllocationLimit(renderer.memoryStats().allocatedBytes());
            try {
                renderer.pickDisplay({uv,40},actors);
                throw std::runtime_error("Inspection ignored the allocation cap");
            } catch (const AllocationLimitExceeded&) {}
            renderer.setAllocationLimit(0);
            const auto first=renderer.pickDisplay({uv,41},actors);
            require(first.hit && first.hit->instance==actor && first.id==41 && !renderer.pollPick(),
                    "Inspection failed to recover from memory pressure");
            view.pick=PickRequest{uv,42};
            require(renderer.render(view,actors),"Missing selection frame");
            view.pick.reset();
            const auto id=renderer.sceneStats().submissionId;
            const auto live=renderer.pickDisplay({{234.5f/384,.5f},43},actors);
            const auto pending=renderer.pollPick();
            require(live.hit && live.id==43 && live.hit->instance==direct && live.submissionId==id &&
                    pending && pending->id==42 && pending->hit && pending->hit->instance==actor &&
                    pending->submissionId==id && !renderer.pollPick() && renderer.sceneStats().submissionId==id,
                    "Inspection advanced the display or lost a queued pick");
            actors.setVisible(actor,false);
            reject(actors,uv);
        }

        return result;
    };
    for (auto path : {RenderPath::Visibility,RenderPath::GBuffer}) {
        const auto expected=capture(path,false,false);
        require(capture(path,true,false)==expected,"Separate GPU pose history changed motion");
        require(capture(path,true,true)==expected,"Packed GPU pose history changed motion");
        require(capture(path,true,true,true)==expected,"Planar GPU pose history changed motion");
    }
}

// A failed reveal must not pin the subset of meshes that happened
// to fit. Keep the instance capacity fixed and warm both frame slots.
void refusedReveal(unsigned workers, bool persist) {
    constexpr uint32_t count=12;
    const auto model=panels(false,count);
    const auto geometry=model.geometry();
    RendererOptions opts;
    opts.validate=true;
    opts.optics=false;
    opts.ambient=AmbientMode::Off;
    opts.antialiasing=AntiAliasing::Off;
    opts.path=RenderPath::Visibility;
    opts.rays=RayMode::Automatic;
    opts.gi=GlobalIllumination::Environment;
    opts.debug=DebugView::RayIdentity;
    opts.pipelineWorkers=workers;
    if (persist) opts.pipelineCacheDirectory="PressurePipelines";
    Renderer renderer(OffscreenTarget{128,96},geometry,shaders(geometry),opts);
    if (renderer.info().rays!=RayMode::Hardware) return;

    auto scene=model.createScene();
    const auto center=scene->add(0,glm::mat4(1),std::array{0u});
    std::vector<InstanceHandle> extra;
    for (unsigned i=1;i<count;++i) {
        const auto m=glm::translate(glm::mat4(1),{float(i)*.08f,0,.4f});
        extra.push_back(scene->add(i,m,std::array{0u}));
        scene->setVisible(extra.back(),false);
    }
    File file;
    file.name+=".exr";
    View view{{0,0,4},{0,0,0},.8f};
    view.cut=true;
    auto capture=[&] {
        require(renderer.render(view,*scene,file.name.c_str()),"Missing recovery frame");
        return LinearCapture(file.name,128,96).rgb;
    };
    require(renderer.reserveFrames(view,*scene,file.name.c_str()),"Missing preflight");
    for (int i=0;i<4;++i) {
        scene->setTransform(center,glm::translate(glm::mat4(1),{i%2 ? 0.f : .1f,0,0}));
        capture();
        require(renderer.sceneStats().geometryBuilds==(i==0 ? 1u : 0u),"Unexpected preflight builds");
    }
    const auto before=capture();
    const auto resident=renderer.memoryStats().allocatedBytes();
    uint64_t cap=resident;
    for (auto handle:extra) scene->setVisible(handle,true);
    const auto serial=renderer.sceneStats().submissionId;
    for (unsigned i=0;i<count-1;++i) {
        renderer.setAllocationLimit(cap);
        try {
            renderer.render(view,*scene,file.name.c_str());
            throw std::runtime_error("Missed the ray mesh allocation limit");
        } catch (const AllocationLimitExceeded& e) {
            require(e.active+e.requested>cap && renderer.sceneStats().submissionId==serial,
                    "Refused ray scene advanced a frame");
            cap=e.active+e.requested;
        }
        renderer.setAllocationLimit(0);
        const auto remaining=renderer.memoryStats().allocatedBytes();
        std::cout << "Refused mesh batch " << i << ", resident " << resident
                  << ", remaining " << remaining << std::endl;
        require(remaining==resident,"Refused reveal kept unsubmitted ray meshes");
    }
    for (auto handle:extra) scene->setVisible(handle,false);
    require(capture()==before && !renderer.sceneStats().geometryBuilds,"Reverting changed ray hits");
    for (auto handle:extra) scene->setVisible(handle,true);
    const auto after=capture();
    require(after!=before && renderer.sceneStats().geometryBuilds==count-1,"Retry lost ray meshes");
    require(capture()==after && !renderer.sceneStats().geometryBuilds,"Retry did not retain the new ray scene");
}

// More than 32 disjoint pose intervals. Alternate full, sparse and
// history-only work across both frame slots, comparing every pixel.
void scatteredPoses(unsigned workers, bool persist) {
    constexpr uint32_t count = 72;
    const auto model = panels(false,count);
    auto geometry = model.geometry();
    const auto weight = SkinWeights::rigid(0);
    const std::array weights{weight,weight,weight,weight};
    std::vector<uint32_t> ids;
    std::vector<SkinBinding> bindings;
    std::vector<MeshAsset> meshes;
    std::vector<MeshPrimitive> parts;
    for (uint32_t i = 0; i < count; ++i) {
        ids.push_back(i);
        bindings.push_back({i,1,weights});
        meshes.push_back(model.mesh(i));
        parts.push_back(model.primitive(i));
    }
    geometry.deformation = std::make_shared<DeformationLayout>(geometry.vertices,geometry.indices,parts,ids,bindings);
    auto capture = [&](bool compute, bool packed, bool capped=false) {
        RendererOptions opts;
        opts.validate=true;
        opts.rays=RayMode::Off;
        opts.debug=DebugView::Velocity;
        opts.gpuSkinning=compute;
        opts.optics=false;
        opts.pipelineWorkers=workers;
        if (persist) opts.pipelineCacheDirectory="PressurePipelines";
        auto programs=shaders(geometry);
        programs.packedPoseHistory=packed;
        Renderer renderer(OffscreenTarget{256,256},geometry,programs,opts);
        RenderScene scene(meshes,parts,{opaque(0)},geometry.deformation,geometry.library);
        for (auto i : ids)
            scene.add(i,glm::translate(glm::mat4(1),{(float(i%9)-4)*2.5f,(float(i/9)-3.5f)*2.5f,0}),
                      std::array{0u});
        File file;
        file.name+=".exr";
        View eye{{0,0,32},{0,0,0},.7f};
        std::vector<glm::vec3> result;
        // Warm both frame slots, then prohibit optional allocations.
        for (int i=0;i<2;++i)
            require(renderer.render(eye,scene,file.name.c_str()),"Missing crowd bind pose");
        if (capped) renderer.setAllocationLimit(renderer.memoryStats().allocatedBytes());
        auto move = [&](uint32_t first, uint32_t step, float dx, uint32_t tasks) {
            for (auto i = first; i < count; i += step)
                scene.setSkin(i,std::array{SkinTransform(glm::translate(glm::mat4(1),{dx,0,0}))});
            require(renderer.render(eye,scene,file.name.c_str()),"Missing crowd motion");
            const auto stats = renderer.sceneStats();
            const auto edited = capped ? count : count/step;
            if (capped) tasks = 0;
            if (compute)
                std::cout << "Scattered edits " << edited << ", skinned " << stats.skinnedVertices
                          << ", bytes " << stats.poseUploadBytes << '\n';
            require(stats.poseVertices==edited*4 && stats.skinnedVertices==(compute ? edited*4 : 0u) &&
                    stats.poseUploadBytes==(compute ? edited*sizeof(SkinTransform)+tasks*sizeof(glm::uvec4)
                                                    : edited*4*sizeof(Vertex)),
                    "Partial crowd update evaluated unrelated actors");
            const auto frame=LinearCapture(file.name,256,256);
            result.insert(result.end(),frame.rgb.begin(),frame.rgb.end());
        };
        move(0,2,.15f,count);
        move(1,2,-.12f,count);
        if (capped) {
            renderer.setAllocationLimit(0);
            capped=false;
        }
        move(0,2,-.20f,count);
        move(0,1,.20f,0);
        move(0,1,0,0);
        move(0,2,-.17f,count);
        move(0,2,0,count/2);
        return result;
    };
    const auto expected = capture(false,false);
    require(capture(true,false)==expected,"Separate history lost scattered poses");
    require(capture(true,true)==expected,"Packed history lost scattered poses");
    require(capture(true,true,true)==expected,"Capped fallback lost scattered poses");
}
} // namespace

// Compare the optional lookup stage with the original full integrator.
// The front of the textile sees open sky followed by an uncharted wall.
// The back sees a partial glass pane and a lit wall. A ray crossing the
// pane must replay both sides, even in the last partial workgroup.
void checkSurfaceBounces() {
    constexpr uint32_t width=112, height=56;
    static constexpr std::array captures{0u,1u,12u,23u,24u,26u,43u,45u,46u,47u,48u,49u,50u,62u,65u};
    const std::array finishes{opaque(0),textile(0,{.85f,0}),glass(0,{.absorption=75})};
    // More than two dispatch rows force a wrap of the bounded path
    // storage. Each panel also ends with a partial workgroup.
    const auto model=panels(false,4,finishes);
    auto geometry=model.geometry();
    // Keep an off-camera opaque wall in the ray scene without a chart.
    // Its terminal intersections must survive lookup and both forms
    // of completion, including nonzero draw and triangle indices.
    std::array<SurfaceAtlas::Request,4> charts;
    for (uint32_t i=0;i<charts.size();++i) charts[i]={model.primitive(i).range,43.f,i!=3};
    const auto atlas=SurfaceAtlas::bake(geometry.vertices,geometry.indices,charts);
    geometry.surfaces=&atlas;
    File file;
    file.name+=".exr";
    const auto capture=[&](RayMode rays,uint32_t budget) {
        auto programs=shaders(geometry);
        if (!budget) {
            programs.rays.surfaceLookup={};
            programs.software.surfaceLookup={};
        } else if (budget==6) {
            // Exercise opt-out and compare the general terminal shader
            // against both the single-pass and compact array variants.
            programs.rays.surfaceResidentResolve={};
            programs.software.surfaceResidentResolve={};
        }
        RendererOptions opts;
        opts.validate=true;
        opts.optics=false;
        opts.ambient=AmbientMode::Off;
        opts.antialiasing=AntiAliasing::Off;
        opts.path=RenderPath::Visibility;
        opts.gi=GlobalIllumination::SurfaceCache;
        opts.rays=rays;
        if (budget) opts.surfaceBudgetMiB=budget;
        opts.quality=RayQuality::Balanced;
        opts.debug=DebugView::CacheIndirect;
        opts.pipelineCacheDirectory="BouncePipelines";
        Renderer renderer(OffscreenTarget{width,height},geometry,programs,opts);
        require(renderer.usesSurfaceCache(),"Skipped the surface bounce comparison");
        auto scene=model.createScene();
        const auto place=[](float x,float z,float scale) {
            return glm::scale(glm::translate(glm::mat4(1),{x,0,z}),glm::vec3(scale));
        };
        scene->add(0,place(-1,0,1),std::array{1u});
        const auto receiver=scene->add(1,place(1,0,1),std::array{0u});
        scene->add(1,place(0,-1,3),std::array{0u});
        const auto pane=scene->add(2,place(-1,-.38f,.76f),std::array{2u});
        const auto wall=scene->add(3,glm::rotate(place(0,3,7),glm::pi<float>(),glm::vec3(0,1,0)),std::array{0u});
        // Keep the uncharted wall out of the glass control. Compare the
        // lit rear panel with and without the pane, then vary only the wall.
        scene->setVisible(wall,false);
        View view{{0,0,2},{0,0,0},2.f*std::atan(.5f),0};
        // Light the rear panel above the two foreground receivers. From
        // z=-1 to z=0 the sunlight ray rises three units in y.
        view.lighting.daylight.direction=glm::normalize(glm::vec3{.2f,.9f,.3f});
        view.lighting.sunLux=8000;
        view.lighting.skyLux=5000;
        std::vector<glm::vec3> images;
        uint32_t originalCount=0;
        size_t nextCapture=0;
        for (unsigned frame=0;frame<=captures.back();++frame) {
            // Balanced warms up for 12 steps, then cycles through eight
            // groups of receivers. Exercise both history slots across a
            // complete cycle before restarting, moving and relighting.
            if (frame==24) scene->setVisible(pane,false);
            if (frame==26) scene->setVisible(wall,true);
            if (frame==46) scene->setVisible(receiver,false);
            if (frame==47) {
                scene->setTransform(receiver,place(1,.1f,1));
                scene->setVisible(receiver,true);
            }
            if (frame==50) {
                view.lighting.skyLux=1200;
                view.lighting.daylight.direction=glm::normalize(glm::vec3{-.8f,.3f,.6f});
            }
            view.resetTransport=frame==0 || frame==24 || frame==26;
            const bool read=nextCapture<captures.size() && frame==captures[nextCapture];
            require(renderer.render(view,*scene,read ? file.name.c_str() : nullptr),"Missing a bounce frame");
            const auto stats=renderer.sceneStats();
            if (frame==0) {
                originalCount=stats.surfaceTexels;
                require(stats.surfaceTexels>32768 && stats.surfaceDemand==stats.surfaceTexels,
                        "Bounce comparison needs multiple batches of fully resident receivers");
            }
            if (frame==23 || frame==45 || frame==65)
                require(stats.surfaceIteration>12,"Bounce control did not reach staggered updates");
            if (frame==46) require(stats.surfaceTexels<originalCount,"Hidden receivers still had bounce tasks");
            if (frame==47) require(stats.surfaceTexels==originalCount,"Missing revealed bounce tasks");
            if (read) {
                const LinearCapture image(file.name,width,height);
                images.insert(images.end(),image.rgb.begin(),image.rgb.end());
                ++nextCapture;
            }
        }
        return images;
    };
    for (auto mode : {RayMode::Automatic,RayMode::Software}) {
        const auto full=capture(mode,0);
        const auto pixels=width*height;
        require(full.size()==captures.size()*pixels,"Missing transport reference images");
        unsigned affected=0, uncharted=0;
        float error=0;
        for (size_t i=0;i<pixels;++i) {
            if (i%width<width/2 && full[i]!=full[4*pixels+i]) ++affected;
            if (i%width>=width/2 && full[4*pixels+i]!=full[5*pixels+i]) ++uncharted;
        }
        // The same receivers fit at all three budgets. The spare bytes
        // allow a combined resolve, a one-row batch, then two rows.
        for (uint32_t budget : {3u,6u,8u}) {
            const auto split=capture(mode,budget);
            require(split.size()==full.size(),"Missing transport comparison images");
            for (size_t i=0;i<full.size();++i) {
                for (int c=0;c<3;++c) {
                    const float delta=std::abs(full[i][c]-split[i][c]);
                    require(std::isfinite(delta),"Invalid bounce radiance");
                    error=std::max(error,delta);
                }
            }
        }
        std::cout << "Surface bounce " << (mode==RayMode::Software ? "software" : "automatic")
                  << ", " << full.size() << " pixels at 3 budgets, pane changed " << affected
                  << ", uncharted wall changed " << uncharted << ", max error " << error << '\n';
        require(affected>pixels/100,"Glass control did not exercise the second transport pass");
        require(uncharted>pixels/100,"Opaque control did not exercise uncharted hit completion");
        require(error<=.001f,"Split surface transport changed indirect lighting");
    }
    require(!Renderer::validationErrors(),"Invalid Vulkan state during surface transport");
}

void checkPressure(unsigned workers, bool persist) {
    refusedReveal(workers,persist);
    poseHistory(workers,persist);
    scatteredPoses(workers,persist);
    switchEffects(RayMode::Off,workers,persist);
    switchEffects(RayMode::Automatic,workers,persist);
    SDL_SetMainReady();
    if (!SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
    for (auto mode : {RayMode::Off,RayMode::Automatic,RayMode::Software}) {
        const auto flags = SDL_WINDOW_HIDDEN | SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE;
        std::unique_ptr<SDL_Window,decltype(&SDL_DestroyWindow)> window(
            SDL_CreateWindow("Memory recovery",320,192,flags),SDL_DestroyWindow);
        if (!window) throw std::runtime_error(SDL_GetError());
        exercise(*window,mode,false,workers,persist);
        if (mode == RayMode::Automatic) exercise(*window,mode,true,workers,persist);
    }
    SDL_Quit();
    if (Renderer::validationErrors()) throw std::runtime_error("Memory recovery validation errors");
}

namespace {
// A flat Lambertian panel sees a finite portion of the source even
// when its center is below the horizon. Normalize to a fully lit angle
// to remove albedo, exposure and the surface cache's fixed response.
void grazingSun(RayMode mode) {
    constexpr uint32_t side = 64;
    const std::array<Vertex,4> vertices{{
        {{-1,-1,0},{0,0,1},{}},{{1,-1,0},{0,0,1},{}},
        {{1,1,0},{0,0,1},{}},{{-1,1,0},{0,0,1},{}}}};
    const std::array<uint32_t,6> indices{0,1,2,0,2,3};
    auto tilted=vertices;
    for (auto& vertex : tilted) vertex.normal={-.6f,0,.8f};
    const std::array sources{MeshSource{vertices,indices},MeshSource{tilted,indices}};
    const std::array<uint8_t,4> paint{250,250,250,255}, surface{128,128,255,0};
    const std::array layers{TextureLayer{{1,paint},{1,surface}}};
    const std::array materials{opaque(0)};
    const Model model(sources,layers,materials,32);
    const auto geometry=model.geometry();
    const auto programs=shaders(geometry);
    auto scene=model.createScene();
    scene->add(0,glm::mat4(1),std::array{0u});
    File file;
    file.name+=".exr";
    RendererOptions opts;
    opts.validate=true;
    opts.optics=false;
    opts.ambient=AmbientMode::Off;
    opts.antialiasing=AntiAliasing::Off;
    opts.path=RenderPath::Visibility;
    opts.gi=GlobalIllumination::SurfaceCache;
    opts.pipelineCacheDirectory="SunMapPipelines";
    for (auto debug : {DebugView::CacheDirect,DebugView::Lit,DebugView::FilteredSun}) {
        opts.rays=mode;
        opts.debug=debug;
        Renderer renderer(OffscreenTarget{side,side},geometry,programs,opts);
        View view{{0,0,2},{0,0,0},.8f};
        view.lighting.skyLux=0;
        view.lighting.sunLux=4000;
        view.lighting.ev100=10;
        view.cut=view.resetTransport=true;
        if (debug==DebugView::FilteredSun) {
            // The camera filter shares shadow visibility across normal
            // maps. A shading normal pointed away from the sun must not
            // report a blocker when the entire disk is above the face.
            auto away=model.createScene();
            away->add(1,glm::mat4(1),std::array{0u});
            view.lighting.daylight.direction={.96f,0,.28f};
            view.lighting.daylight.angularRadius=.2f;
            require(renderer.render(view,*away,file.name.c_str()),"Missing tilted panel");
            const LinearCapture image(file.name,side,side);
            for (const auto& rgb : image.rgb)
                require(rgb.g>.99f,"The shading normal occluded geometric visibility");
            continue;
        }
        const auto measure=[&](double t) {
            const float tangent=float(std::sqrt(.5*(1-t*t)));
            view.lighting.daylight.direction={tangent,-tangent,float(t)};
            require(renderer.render(view,*scene,file.name.c_str()),"Missing low-angle sun");
            const LinearCapture image(file.name,side,side);
            double result=0;
            for (const auto& rgb : image.rgb) {
                const double c=rgb.g;
                result+=debug==DebugView::CacheDirect ? .18*c/(1-c) : c;
            }
            return result/image.rgb.size();
        };
        for (double angle : {.2,.00465}) {
            view.lighting.daylight.angularRadius=float(angle);
            const double r=std::sin(angle), c=std::cos(angle);
            const double full=measure(1.05*r);
            require(full>0,"Missing daylight above the horizon");
            for (double u : {-1.05,-.5,0.,.5}) {
                const double t=u*r, l=std::sqrt(std::max(0.,r*r-t*t));
                const double alpha=std::acos(std::clamp(-u*c/std::sqrt(1-t*t),-1.,1.));
                const double expected=(t*r*r*alpha + std::atan2(l,c)-c*l)/(glm::pi<double>()*r*r);
                const double actual=measure(t)*1.05*r/full;
                std::cout << "Sun limb angle " << angle << " step " << u << " cosine "
                          << actual << " vs " << expected << " cache " << (debug==DebugView::CacheDirect) << '\n';
                require(std::abs(expected-actual)<.025*r,"Incorrect projected daylight at the horizon");
            }
        }
    }
}

// A roof tangent to the top of the sun hides the entire disk. Jitter
// can see the sky above the roof in some samples of that same pixel.
void roofline() {
    constexpr unsigned side=257;
    const auto model=panels(false);
    const auto geometry=model.geometry();
    RendererOptions opts;
    opts.validate=true;
    opts.optics=false;
    opts.rays=RayMode::Off;
    opts.ambient=AmbientMode::Off;
    opts.antialiasing=AntiAliasing::Temporal;
    opts.path=RenderPath::Visibility;
    opts.pipelineCacheDirectory="SunMapPipelines";
    Renderer renderer(OffscreenTarget{side,side},geometry,shaders(geometry),opts);
    auto scene=model.createScene();
    const auto block=scene->add(0,glm::mat4(1),std::array{0u});
    File file;
    file.name+=".exr";
    const auto angle=glm::radians(.265f);
    const auto radius=std::tan(angle);
    // Keep the angular size of the sun. Zoom until the radius projects
    // to five pixels, placing both limbs on pixel centers.
    View view{{0,0,1},{0,0,0},2*std::atan(side*.5f*radius/5),0};
    view.lighting.daylight.direction={0,0,-1};
    view.lighting.daylight.angularRadius=angle;
    view.lighting.sunLux=300;
    view.lighting.skyLux=0;
    view.lighting.ev100=11;
    const auto flux=[&](float height) {
        scene->setTransform(block,glm::translate(glm::mat4(1),{0,height*radius-1,0}));
        for (int i=0;i<17;++i) {
            view.cut=i==0;
            require(renderer.render(view,*scene,i==16 ? file.name.c_str() : nullptr),"Missing roofline frame");
        }
        const LinearCapture image(file.name,side,side);
        double total=0;
        for (auto color : image.rgb) total+=color.g;
        return total;
    };
    const auto open=flux(-3);
    require(open>0,"Missing solar disk over the roof");
    for (float height : {0.f,.5f,.95f,1.01f,1.2f}) {
        const double y=std::min(1.f,height);
        const double expected=(std::acos(y)-y*std::sqrt(1-y*y))/glm::pi<double>();
        const double actual=flux(height)/open;
        std::cout << "Roofline " << height << " visible " << actual << " vs " << expected << std::endl;
        require(std::abs(actual-expected)<(height>=1 ? .0001 : .012),
                "A roof leaked sunlight or lost the visible rim");
    }
}

// A square entirely inside the old single-sample ring and then its
// complement. The center of the image sees the same area ratio at two
// distances. Rotating a ray without changing its radius cannot measure it.
void solarArea() {
    constexpr unsigned side = 64;
    constexpr float angle = .2f;
    const auto model = panels(true);
    const auto geometry = model.geometry();
    const auto programs = shaders(geometry);
    File file;
    file.name += ".exr";
    RendererOptions opts;
    opts.validate = true;
    opts.optics = false;
    opts.ambient = AmbientMode::Off;
    opts.antialiasing = AntiAliasing::Off;
    opts.path = RenderPath::Visibility;
    opts.gi = GlobalIllumination::SurfaceCache;
    opts.quality = RayQuality::Balanced;
    opts.pipelineCacheDirectory = "SunMapPipelines";
    for (auto mode : {RayMode::Automatic, RayMode::Software}) {
        opts.rays = mode;
        for (auto debug : {DebugView::SunReference, DebugView::FilteredSun}) {
            opts.debug = debug;
            Renderer renderer(OffscreenTarget{side,side},geometry,programs,opts);
            // The smaller mask fits inside the first single-ray ring.
            // A second mask reaches the rim, where using sin(angle)
            // as a tangent instead changes the covered area measurably.
            const float halfSide = debug == DebugView::FilteredSun ? .43f : .66f;
            for (float distance : {4.f,7.f}) for (bool opening : {false,true}) {
                auto scene = model.createScene();
                scene->add(0,glm::mat4(1),std::array{0u});
                const float radius = distance*std::sin(angle);
                const auto block = [&](float x, float y, float w, float h) {
                    const auto m = glm::translate(glm::mat4(1),glm::vec3(x*radius,y*radius,distance));
                    scene->add(1,glm::scale(m,glm::vec3(w*radius,h*radius,1)),std::array{0u});
                };
                if (opening) {
                    for (float sign : {-1.f,1.f}) {
                        block(sign*(halfSide+1),0,1,2);
                        block(0,sign*(halfSide+1),halfSide,1);
                    }
                } else block(0,0,halfSide,halfSide);
                View view{{0,0,.4f},{0,0,0},.2f,0};
                view.lighting.daylight.direction = {0,0,1};
                view.lighting.daylight.angularRadius = angle;
                const int frames = debug == DebugView::FilteredSun ? 40 : 1;
                for (int i = 0; i < frames; ++i) {
                    view.cut = i==0;
                    require(renderer.render(view,*scene,i+1==frames ? file.name.c_str() : nullptr),
                            "Missing solar disk image");
                }
                const LinearCapture image(file.name,side,side);
                double visible = 0;
                for (unsigned y = 24; y < 40; ++y) for (unsigned x = 24; x < 40; ++x)
                    visible += image.rgb[y*side+x].r/256;
                // Project the four square edges onto the unit sphere.
                // Integrating (x dy - y dx)/2 along them gives the
                // cosine-weighted area seen by a parallel receiver.
                const float r = std::sin(angle), a = halfSide*r;
                const float t = a/std::sqrt(1+a*a);
                const float fraction = 4*t*std::atan(t)/(glm::pi<float>()*r*r);
                const float expected = opening ? fraction : 1-fraction;
                std::cout << "Solar disk area " << visible << ", expected " << expected
                          << ", distance " << distance << ", frames " << frames << '\n';
                require(std::abs(visible-expected)<(frames==1 ? .005 : .04),
                        "Visibility did not match the projected solar disk");
            }
        }
    }
}

// A 6 mm gap is well resolved in local Z even after a 4 km translation
// parallel to the receiver. The screen lies outside the camera, between
// the central pixels and a grazing sun. Repeat for tilted and mirrored walls.
void offsetShadows() {
    constexpr unsigned side = 64;
    const auto model = panels(true);
    const auto geometry = model.geometry();
    const auto programs = shaders(geometry);
    File file;
    file.name += ".exr";
    RendererOptions opts;
    opts.validate = true;
    opts.optics = false;
    opts.ambient = AmbientMode::Off;
    opts.antialiasing = AntiAliasing::Off;
    opts.path = RenderPath::Visibility;
    opts.gi = GlobalIllumination::SurfaceCache;
    opts.pipelineCacheDirectory = "SunMapPipelines";
    for (auto mode : {RayMode::Automatic, RayMode::Software}) {
        opts.rays = mode;
        for (auto debug : {DebugView::SunReference, DebugView::CacheDirect}) {
            opts.debug = debug;
            Renderer renderer(OffscreenTarget{side,side},geometry,programs,opts);
            // Hold the orientation of the mapped normal fixed for each control.
            for (float angle : {0.f,.38f}) for (float scale : {.12f,-.12f}) {
                double reference = 0;
                for (glm::vec3 at : {glm::vec3(0),glm::vec3(0,4096,0),glm::vec3(0,-4096,0),
                                     glm::vec3(0,0,4096),glm::vec3(0,0,-4096)}) {
                    auto scene = model.createScene();
                    const auto wall = glm::rotate(glm::translate(glm::mat4(1),at),angle,glm::vec3(0,1,0));
                    scene->add(0,glm::scale(wall,glm::vec3(scale,.4f,1)),std::array{0u});
                    const auto pose = glm::translate(wall,glm::vec3(.078f,0,.006f));
                    const auto screen = scene->add(1,glm::scale(pose,glm::vec3(.052f,.5f,1)),std::array{0u});
                    View view{at+glm::mat3(wall)*glm::vec3(0,0,.4f),at,.08f,0};
                    view.lighting.daylight.direction = glm::normalize(glm::mat3(wall)*glm::vec3(16,0,1));
                    view.lighting.skyLux = 0;
                    view.lighting.sunLux = 80000;
                    view.lighting.ev100 = 10;
                    view.cut = true;
                    const auto sample = [&] {
                        require(renderer.render(view,*scene,file.name.c_str()),"Missing near-shadow image");
                        const LinearCapture image(file.name,side,side);
                        double sum = 0;
                        for (unsigned y = 24; y < 40; ++y) for (unsigned x = 24; x < 40; ++x)
                            sum += image.rgb[y*side+x].g;
                        return sum/256;
                    };
                    const auto blocked = sample();
                    scene->setVisible(screen,false);
                    const auto clear = sample();
                    if (at == glm::vec3(0)) reference = clear;
                    std::cout << "Near shadow scale " << scale << " angle " << angle << " at Y " << at.y
                              << " Z " << at.z << " blocked " << blocked
                              << " clear " << clear << '\n';
                    require(clear>.01 && std::abs(clear-reference)<.01*reference,"Translated wall shadowed itself");
                    require(blocked<.01*clear,"World translation skipped a nearby caster");
                }
            }
        }
    }
}

// A small moving receiver between fixed world-space bounds. Only
// continuous motion can carry light across a submission boundary.
// A bind chart outlives its triangles. The lighting after reopening
// must be independent of where the zero-area pose spent a frame.
void collapsedReceivers() {
    const auto model = panels(true);
    auto geometry = model.geometry();
    const std::vector<MeshPrimitive> parts{model.primitive(0),model.primitive(1)};
    const std::array weights{SkinWeights::rigid(0),SkinWeights::rigid(0),
                             SkinWeights::rigid(1),SkinWeights::rigid(1)};
    geometry.deformation = std::make_shared<DeformationLayout>(
        geometry.vertices,geometry.indices,parts,std::array{0u,1u},std::array{SkinBinding{1,2,weights}});
    const std::array lamps{
        PointLight{{-.3f,0,1},2,{2800,0,0},.005f},
        PointLight{{ .3f,0,1},2,{0,1500,0},.005f},
        PointLight{{0,.3f,1},2,{0,0,8000},.005f}};
    RendererOptions opts;
    opts.validate=true;
    opts.optics=false;
    opts.ambient=AmbientMode::Off;
    opts.path=RenderPath::Visibility;
    opts.gi=GlobalIllumination::SurfaceCache;
    opts.debug=DebugView::CacheDirect;
    opts.pipelineCacheDirectory="SunMapPipelines";
    File image;
    image.name+=".exr";
    for (bool compute : {false,true}) {
        opts.rays=compute ? RayMode::Automatic : RayMode::Software;
        opts.gpuSkinning=compute;
        Renderer renderer(OffscreenTarget{128,64},geometry,shaders(geometry),opts);
        const auto run=[&](float offset) {
            RenderScene world({model.mesh(0),model.mesh(1)},parts,{opaque(0)},geometry.deformation,geometry.library);
            for (unsigned i=0;i<2;++i)
                world.add(i,glm::scale(glm::translate(glm::mat4(1),{i ? .016f : -.016f,0,0}),
                                       glm::vec3(.014f)),std::array{0u});
            View view{{0,0,.1f},{0,0,0},.32f};
            view.lighting.points=lamps;
            view.lighting.skyLux=view.lighting.sunLux=0;
            view.lighting.ev100=6;
            view.cut=view.resetTransport=true;
            require(renderer.render(view,world),"Missing open receiver");
            const bool hardware = renderer.info().rays==RayMode::Hardware;
            if (hardware) require(renderer.sceneStats().rayInstanceUploads==2,
                                  "A switched scene borrowed another world's ray instances");
            view.cut=view.resetTransport=false;
            std::array<DeformedVertex,4> direct{};
            for (size_t i=0;i<direct.size();++i) {
                auto p=geometry.vertices[i].position;
                p.x+=offset;
                p.y*=0x1p-26f;
                direct[i]={p,{0,0,1}};
            }
            world.setDeformation(0,direct);
            auto move=[&](float y) { return SkinTransform(glm::translate(glm::mat4(1),{offset,y,0})); };
            world.setSkin(1,std::array{move(1),move(-1)});
            require(renderer.render(view,world,image.name.c_str()),"Missing folded receiver");
            require(renderer.sceneStats().skinnedVertices==(compute ? 4u : 0u),"Wrong folded pose backend");
            const LinearCapture folded(image.name,128,64);
            world.resetDeformation(0);
            world.resetDeformation(1);
            require(renderer.render(view,world,image.name.c_str()) && renderer.sceneStats().lampRays,
                    "Missing animated lamp history");
            if (hardware) require(!renderer.sceneStats().rayInstanceUploads && renderer.sceneStats().geometryRefits==2,
                                  "Reopening a folded rig lost a refit or rewrote instance records");
            const LinearCapture open(image.name,128,64);
            require(open.rgb!=folded.rgb,"Reopening the receiver had no effect");
            return open.rgb;
        };
        require(run(0)==run(48),"Collapsed triangles retained lamp energy");
    }
}

// A changing transform warms both slots' pose and ray uploads without
// a deformation-only replay. Freeze the transform, then animate with
// no room for any new shadow, projection or motion table.
void constrainedShadows() {
    const auto model = panels(true);
    auto geometry = model.geometry();
    const std::vector<MeshPrimitive> parts{model.primitive(0),model.primitive(1)};
    geometry.deformation = std::make_shared<DeformationLayout>(
        geometry.vertices,geometry.indices,parts,std::array{0u});
    RenderScene world({model.mesh(0),model.mesh(1)},parts,{opaque(0)},geometry.deformation,geometry.library);
    const auto actor = world.add(0,glm::mat4(1),std::array{0u});
    world.add(1,glm::scale(glm::translate(glm::mat4(1),{0,0,-1}),glm::vec3(3)),std::array{0u});
    RendererOptions opts;
    opts.validate = true;
    opts.optics = false;
    opts.ambient = AmbientMode::Off;
    opts.path = RenderPath::Visibility;
    opts.rays = RayMode::Automatic;
    opts.gi = GlobalIllumination::SurfaceCache;
    opts.debug = DebugView::CacheDirect;
    opts.pipelineCacheDirectory = "SunMapPipelines";
    Renderer renderer(OffscreenTarget{128,96},geometry,shaders(geometry),opts);
    View view{{0,0,2.4f},{0,0,0},glm::radians(61.f),0};
    const std::array lights{PointLight{{-1,1,1},6,glm::vec3(4000),.02f}};
    view.lighting.points = lights;
    view.lighting.daylight.direction = glm::normalize(glm::vec3(.4f,.3f,1));
    const bool hardware = renderer.info().rays==RayMode::Hardware;
    const auto sequence = [&](bool capped) {
        std::vector<uint32_t> initial, last;
        uint64_t resident = 0;
        for (int step=1;step<=44;++step) {
            view.cut = view.resetTransport = step == 1;
            std::array<DeformedVertex,4> v{};
            for (size_t i = 0; i < v.size(); ++i)
                v[i] = {geometry.vertices[i].position+glm::vec3(.005f*step,0,0),{0,0,1}};
            if (step <= 6) world.setTransform(actor,glm::translate(glm::mat4(1),{0,.01f*step,0}));
            world.setDeformation(0,v);
            const auto pixels = renderer.renderMappedDisplay(view,world);
            if (step == 6) {
                initial.assign(pixels.begin(),pixels.end());
                resident = renderer.memoryStats().allocatedBytes();
                if (capped) renderer.setAllocationLimit(resident);
            }
            const auto stats = renderer.sceneStats();
            if (hardware) {
                if (step<=6) require(stats.rayInstanceUploads==2,"A transform reused stale ray instances");
                if (step>=9) require(stats.raySceneBuilt && stats.geometryRefits==1 && !stats.rayInstanceUploads,
                                     "A pose rebuilt static ray records or skipped its hierarchy update");
            }
            if (step <= 6) continue;
            require(stats.capturedSurfaces && stats.movingReceivers && stats.movingReceivers < stats.surfaceTexels,
                    "Missing mixed receiver motion");
            if (capped) require(renderer.memoryStats().allocatedBytes() <= resident,
                                "Optional tables exceeded the memory cap");
            if (step == 44) last.assign(pixels.begin(),pixels.end());
        }
        renderer.setAllocationLimit(0);
        require(last != initial,"Stationary image during mixed receiver motion");
        return last;
    };
    const auto limited = sequence(true);
    require(sequence(false) == limited,"Degraded cached direct lighting at the memory cap");
    // A parked actor can still receive animation ticks. The visible
    // wall and the light rig have not changed. Keep both fenced slots,
    // the ray world, and any progressive samples current.
    world.setVisible(actor,false);
    const auto park = [&](float offset) {
        std::array<DeformedVertex,4> v{};
        for (size_t i=0;i<v.size();++i)
            v[i]={geometry.vertices[i].position+glm::vec3(offset,0,0),{0,0,1}};
        world.setDeformation(0,v);
        require(renderer.render(view,world),"Could not render parked pose");
        return renderer.sceneStats();
    };
    const auto parked=park(.22f);
    if (hardware) require(parked.rayInstanceUploads==1,"Hidden actor survived the ray instance list");
    park(.22f);
    const auto held = park(.33f);
    require(!held.capturedSurfaces && !held.raySceneBuilt && !held.shadowRendered,
            "Hidden-only pose restarted visible transport");
    require(!held.poseUploadBytes && !held.poseVertices && !held.skinnedVertices,
            "Parked vertex stream reached the GPU");
    if (renderer.canPathTrace()) {
        renderer.setPathTracing(true);
        const auto first = park(.33f), second = park(.11f);
        require(first.pathSamples && second.pathSamples > first.pathSamples && !second.raySceneBuilt,
                "Hidden-only pose restarted the reference integration");
        renderer.setPathTracing(false);
    }
    world.setVisible(actor,true);
    const auto pixels = renderer.renderMappedDisplay(view,world);
    const std::vector<uint32_t> revealed(pixels.begin(),pixels.end());
    if (hardware) require(renderer.sceneStats().rayInstanceUploads==2 && renderer.sceneStats().geometryRefits==1,
                          "Restoring visibility lost a parked actor");
    require(renderer.sceneStats().poseUploadBytes && renderer.sceneStats().capturedSurfaces,
            "Visible pose did not publish its new surface");
    view.resetTransport=true;
    const auto cold = renderer.renderMappedDisplay(view,world);
    require(std::ranges::equal(revealed,cold),"A hidden pose was stale on reveal");

    // A six-by-six grid of animated casters behind the eye casts onto
    // the same fixed wall. Compare projected updates with complete
    // recaptures for both small displacements and disjoint endpoints.
    world.remove(actor);
    std::vector<InstanceHandle> crowd;
    for (int y = 0; y < 6; ++y) for (int x = 0; x < 6; ++x) {
        const glm::vec3 center{(x-2.5f)*.75f,(y-2.5f)*.75f,3.4f};
        const auto place = glm::translate(glm::mat4(1),center);
        crowd.push_back(world.add(0,glm::scale(place,glm::vec3(.2f)),std::array{0u}));
    }
    view.lighting.points = {};
    view.lighting.daylight.direction = {0,0,1};
    const auto sample = [&](float offset, bool reset) {
        std::array<DeformedVertex,4> v{};
        for (size_t i = 0; i < v.size(); ++i)
            v[i] = {geometry.vertices[i].position+glm::vec3(offset,0,0),{0,0,1}};
        world.setDeformation(0,v);
        // Restarting the bounce sequence alone keeps direct captures.
        // Vary an unused emitter scale to force an independent recapture.
        if (reset) view.lighting.emissionScale=view.lighting.emissionScale==1.f ? .75f : 1.f;
        view.cut = view.resetTransport = reset;
        const auto display = renderer.renderMappedDisplay(view,world);
        const auto stats=renderer.sceneStats();
        if (reset) require(stats.capturedSurfaces && !stats.partialCapture && !stats.reusedOccluders &&
                           stats.surfaceIteration==1,"Missing full crowd control");
        else require(stats.surfaceIteration>1 && stats.reusedOccluders,"Crowd disabled shadow replay");
        return std::vector<uint32_t>(display.begin(),display.end());
    };
    const auto blocked = sample(0,true);
    for (float dx : {.125f,2.25f,0.f}) {
        const auto projected = sample(dx,false);
        require(projected == sample(dx,true),"Grouped shadows missed a moving caster");
        if (dx==2.25f) require(projected != blocked,"Off-camera crowd cast no moving shadow");
    }
    // Move one actor through its instance root with the shared pose
    // held and changing. The same wall must brighten and darken again.
    const auto walker=crowd[14];
    const auto rest=world.instance(walker).world;
    for (float offset : {0.f,.02f,0.f}) {
        auto shifted=rest;
        shifted[3].x+=offset==.02f ? .18f : 5.f;
        world.setTransform(walker,shifted);
        const auto moving=sample(offset,false);
        require(moving==sample(offset,true),
                "A character root lost cached shadow history");
        if (!offset) require(moving!=blocked,"Moving a character did not expose the wall");
        world.setTransform(walker,rest);
        const auto restored=sample(offset,false);
        require(restored==sample(offset,true),"A character root left stale direct lighting");
    }
    // A solid prop can be the sole reason a fixed receiver had no
    // potential light links. Move it away together with the crowd.
    const auto placed=[](float x) {
        return glm::scale(glm::translate(glm::mat4(1),{x,0,3.f}),glm::vec3(1.35f));
    };
    // The grid at rest covers every central sample of the coarse
    // wall chart. Move it between the samples to test the prop alone.
    const auto clear=sample(2.25f,true);
    const auto prop=world.add(1,placed(0),std::array{0u});
    const auto covered=sample(2.25f,true);
    require(covered!=clear,"Fixed prop did not cover any visible wall samples");
    for (float dx : {2.3f,.2f,0.f}) {
        world.setTransform(prop,placed(dx));
        const auto mixed=sample(2.25f+.01f*dx,false);
        require(mixed==sample(2.25f+.01f*dx,true),"Rigid and animated shadows disagreed with full capture");
        if (!dx) require(mixed==covered,"Returning a prop left a stale shadow");
    }
    world.setVisible(prop,false);
    const auto hidden=sample(2.27f,false);
    require(hidden==sample(2.27f,true),"Hidden rigid prop left a permanent blocker");
    require(hidden!=covered,"Hiding the prop did not reveal the wall");
    world.setVisible(prop,true);
    const auto revealedAgain=sample(2.25f,false);
    require(revealedAgain==sample(2.25f,true) && revealedAgain==covered,"Revealed rigid caster lost its shadow");

    // Move, hide and reveal many rigid casters on the same tick as
    // the animated grid. Only one prop casts onto the visible wall.
    // Distant activity must neither erase history nor miss that shadow.
    std::vector<InstanceHandle> props{prop};
    for (int i=0;i<24;++i)
        props.push_back(world.add(1,placed(30.f+3.f*(i+1)),std::array{0u}));
    const auto clusterShadow=sample(2.25f,true);
    for (unsigned step=0;step<4;++step) {
        for (size_t i=0;i<props.size();++i) {
            if (step<2) {
                const auto x=i ? 30.f+3.f*float(i) : 0.f;
                world.setTransform(props[i],placed(x+(step ? 0.f : 2.3f)));
            } else world.setVisible(props[i],step==3);
        }
        const float pose=step%2 ? 2.25f : 2.27f;
        const auto projected=sample(pose,false);
        require(projected==sample(pose,true),"A rigid crowd left stale lighting during animation");
        require((projected==clusterShadow)==(step%2!=0),"A grouped rigid shadow never left or failed to return");
    }
    // With the pose held, hiding every distant prop can skip the
    // complete direct pass. No chart on the wall sees their shadows.
    for (size_t i=1;i<props.size();++i) world.setVisible(props[i],false);
    view.cut=view.resetTransport=false;
    const auto parkedWall=renderer.renderMappedDisplay(view,world);
    const auto parkedStats=renderer.sceneStats();
    require(parkedStats.partialCapture && !parkedStats.capturedTexels && parkedStats.surfaceIteration>1 &&
            std::ranges::equal(parkedWall,clusterShadow),"Hiding a distant crowd invalidated fixed lighting");
    for (size_t i=1;i<props.size();++i) world.remove(props[i]);

    // Invert the roles. Even a nearly stationary animated receiver
    // must lose its accumulated lamp shadow as soon as the prop leaves.
    for (const auto person : crowd) world.remove(person);
    world.add(0,glm::scale(glm::mat4(1),glm::vec3(3)),std::array{0u});
    const std::array lamps{
        PointLight{{-.2f,0,5},10,glm::vec3(5600),.02f},
        PointLight{{ .2f,0,5},10,glm::vec3(5600),.02f},
        PointLight{{0,.2f,5},10,glm::vec3(5600),.02f}};
    view.lighting.points=lamps;
    view.lighting.skyLux=view.lighting.sunLux=0;
    view.lighting.ev100=8;
    const auto dark=sample(0,true);
    for (unsigned i=0;i<34;++i) sample(i%2 ? .0001f : -.0001f,false);
    world.setVisible(prop,false);
    const auto bright=sample(0,false);
    const auto response=renderer.sceneStats();
    require(response.lampRays && (renderer.info().rays!=RayMode::Hardware || response.fixedBouncePeriod>1),
            "Mixed motion did not retain the warmed lighting schedule");
    require(bright!=dark && bright==sample(0,true),"Rigid blocker left stale lamp history on a character");
    world.setVisible(prop,true);
    const auto shaded=sample(.0001f,false);
    require(shaded==sample(.0001f,true) && shaded!=bright,"Character missed an incoming lamp shadow");

    // Leave the actual pose untouched. The only change is the blocker
    // behind the eye, which must affect the very next submitted frame.
    const auto renderHeld=[&] {
        view.cut=view.resetTransport=false;
        const auto display=renderer.renderMappedDisplay(view,world);
        return std::vector<uint32_t>(display.begin(),display.end());
    };
    for (bool visible : {false,true}) {
        world.setVisible(prop,visible);
        const auto result=renderHeld();
        const auto stats=renderer.sceneStats();
        const auto reference=sample(.0001f,true);
        const auto differences=std::inner_product(result.begin(),result.end(),reference.begin(),
                                                  0u,std::plus<>(),std::not_equal_to<>());
        std::cout << "Held pose with " << (visible ? "incoming" : "departing")
                  << " prop, lamp rays " << stats.lampRays << ", changed pixels " << differences << std::endl;
        require(reference!=shaded || visible,"Held reference did not see the light");
        require(!differences && !stats.lampRays && stats.surfaceIteration>1,
                "Rigid edit left a lamp shadow on a parked character");
    }
    world.setTransform(prop,placed(70));
    renderHeld();
    world.setVisible(prop,false);
    renderHeld();
    const auto remote=renderer.sceneStats();
    require(remote.partialCapture && remote.capturedTexels==0 && remote.movingReceivers,
            "A distant prop forced the entire parked rig to relight");

    // A held actor and a walking actor can share a skinned mesh.
    // First move both through the shared pose, then move only the distant
    // instance root. The foreground actor should settle exactly once.
    const auto distant=world.add(0,placed(70),std::array{0u});
    const auto settled=sample(0,true);
    sample(.0001f,false);
    sample(0,false);
    const auto active=renderer.sceneStats();
    require(active.lampRays && active.movingReceivers,"Both actors missed moving lamp integration");
    for (unsigned i=0;i<6;++i) {
        world.setTransform(distant,placed(71.f+i));
        const auto display=renderHeld();
        const auto step=renderer.sceneStats();
        std::cout << "Distant actor step " << i << " capture " << step.capturedTexels
                  << " / " << active.capturedTexels << " moving " << step.movingReceivers
                  << " exact " << (display==settled) << std::endl;
        require(display==settled && step.surfaceIteration>1 && step.lampRays,
                "An unrelated walking actor unsettled a stationary character");
        if (i) require(step.partialCapture &&
                       step.capturedTexels+active.movingReceivers/2==active.capturedTexels,
                       "An unrelated walking actor forced a parked character to relight");
    }
    // Both endpoints of an intervening shadow must wake the character.
    for (float x : {0.f,80.f}) {
        world.setTransform(distant,placed(x));
        const auto changed=renderHeld();
        require(renderer.sceneStats().capturedTexels==active.capturedTexels,
                "An approaching or departing actor failed to update the receiver");
        if (!x) require(changed!=settled,"A walking actor cast no shadow");
    }
    world.setTransform(distant,placed(81));
    require(renderHeld()==settled,"A resting character retained a departed shadow");
}

// Pause and resume a rig while a flashlight crosses the stationary
// receiver. Compare the first dense resolve and both beam endpoints
// with an independent renderer that always recaptures every chart.
void heldLighting() {
    enum class Lamps { Interleaved, Suffix, Capped };
    const auto model=panels(true);
    auto geometry=model.geometry();
    const std::vector<MeshPrimitive> parts{model.primitive(0),model.primitive(1)};
    geometry.deformation=std::make_shared<DeformationLayout>(
        geometry.vertices,geometry.indices,parts,std::array{0u});
    const auto programs=shaders(geometry);
    for (auto mode : {RayMode::Automatic,RayMode::Software})
    for (auto order : {Lamps::Interleaved,Lamps::Suffix,Lamps::Capped}) {
        const bool suffix = order != Lamps::Interleaved;
        RenderScene scene({model.mesh(0),model.mesh(1)},parts,{opaque(0)},geometry.deformation,geometry.library);
        scene.add(0,glm::mat4(1),std::array{0u});
        const auto place=glm::translate(glm::mat4(1),{0,0,-1});
        scene.add(1,glm::scale(place,glm::vec3(3)),std::array{0u});
        RendererOptions opts;
        opts.validate=true;
        opts.optics=false;
        opts.ambient=AmbientMode::Off;
        opts.path=RenderPath::Visibility;
        opts.rays=mode;
        opts.gi=GlobalIllumination::SurfaceCache;
        opts.debug=DebugView::CacheDirect;
        opts.pipelineCacheDirectory="SunMapPipelines";
        Renderer local(OffscreenTarget{96,64},geometry,programs,opts);
        opts.localSurfaceUpdates=false;
        Renderer full(OffscreenTarget{96,64},geometry,programs,opts);
        if (order==Lamps::Capped) local.setAllocationLimit(512ull<<20);
        // Keep a fixed light after the mobile one. Losing its random
        // sample when the mobile source goes out of range is also a bug.
        std::array lights{
            PointLight{{-.8f,0,2},8,glm::vec3(120),.15f},
            PointLight{{0,0,2},4,glm::vec3(3500),.02f,{},{{0,0,-1},.21f,.31f},true},
            PointLight{{.5f,.5f,2},8,glm::vec3(240),.1f}};
        View view{{0,0,3},{0,0,0},.8f};
        view.lighting.sunLux=view.lighting.skyLux=0;
        view.lighting.ev100=8;
        view.lighting.points=lights;
        if (suffix) {
            std::swap(lights[1],lights[2]);
            view.lighting.sunLux=300;
        }
        bool previousBend=false;
        std::vector<uint32_t> far;
        for (unsigned step=0;step<35;++step) {
            lights[suffix ? 2 : 1].position.x=.375f*std::abs(17.f-step);
            // Move a caster across the beam and back. Different points
            // on the wall can reuse the fixed lights or need a new shadow
            // even though the same mobile source reaches them all.
            const bool crossing=step>=12 && step<=22;
            const bool bend=step==1 || step==2 || crossing || step==30;
            if (bend) {
                const float offset=crossing ? 1.6f-.24f*std::abs(17.f-step) : .001f*step;
                std::array<DeformedVertex,4> pose{};
                for (uint32_t i=0;i<4;++i)
                    pose[i]={geometry.vertices[i].position+glm::vec3(offset,0,0),{0,0,1}};
                scene.setDeformation(0,pose);
            }
            const auto result=local.renderMappedDisplay(view,scene);
            const auto stats=local.sceneStats();
            const auto reference=full.renderMappedDisplay(view,scene);
            require(std::ranges::equal(result,reference),"Held character disagreed with full beam capture");
            if (step==6) far.assign(result.begin(),result.end());
            if (step==17) require(!std::ranges::equal(result,far),"Beam did not light the held character");
            if (step && !bend)
                require(stats.receiverLightCulling && stats.relitLights==1 && !stats.lampRays,
                        "Held poses lost local light culling");
            if (bend) require(stats.lampRays,"Moving character did not resume lamp sampling");
            const bool settled=step && !bend && !previousBend;
            previousBend=bend;
            require(stats.reusedLightCount==(settled && order==Lamps::Suffix ? 2u : 0u),
                    "Unexpected stationary prefix across a pose, light order or memory limit");
        }
    }
}

// A single material slot owns two disconnected panels. Their coverage
// coordinates differ so a missing base on candidate hits hides both.
void partitionedHits() {
    const std::array<Vertex,8> vertices{{
        {{-2,-1,0},{0,0,1},{.2f,.2f}},{{-1,-1,0},{0,0,1},{.3f,.2f}},
        {{-1, 1,0},{0,0,1},{.3f,.8f}},{{-2, 1,0},{0,0,1},{.2f,.8f}},
        {{ 1,-1,0},{0,0,1},{.7f,.2f}},{{ 2,-1,0},{0,0,1},{.8f,.2f}},
        {{ 2, 1,0},{0,0,1},{.8f,.8f}},{{ 1, 1,0},{0,0,1},{.7f,.8f}}}};
    const std::array<uint32_t,12> indices{0,1,2,0,2,3,4,5,6,4,6,7};
    const std::array sources{MeshSource{vertices,indices}};
    const std::array<uint8_t,16> color{40,90,120,0,40,90,120,255,40,90,120,0,40,90,120,255};
    const std::array<uint8_t,4> surface{128,128,165,0};
    const std::array layers{TextureLayer{{2,color},{1,surface}}};
    const std::array materials{opaque(0),opaque(0,{.cutoff=.5f}),glass(0)};
    const Model model(sources,layers,materials,0);
    const auto geometry=model.geometry();
    RendererOptions opts;
    opts.validate=true;
    opts.optics=false;
    opts.ambient=AmbientMode::Off;
    opts.antialiasing=AntiAliasing::Off;
    opts.path=RenderPath::Visibility;
    opts.debug=DebugView::RayIdentity;
    opts.gi=GlobalIllumination::Environment;
    opts.viewportCapacity=1;
    opts.pipelineCacheDirectory="SunMapPipelines";
    constexpr uint32_t width=161,height=89;
    View view{{0,0,4},{0,0,0},glm::radians(49.f),0};
    File file;
    file.name+=".exr";
    std::vector<glm::vec3> expected;
    for (bool split : {false,true}) {
        auto programs=shaders(geometry);
        programs.rays.partitionedTriangles=split;
        Renderer renderer(OffscreenTarget{width,height},geometry,programs,opts);
        if (renderer.info().rays!=RayMode::Hardware) return;
        auto scene=model.createScene();
        const auto panel=scene->add(0,glm::mat4(1),std::array{0u});
        const auto mirror=scene->duplicate(panel,glm::scale(glm::mat4(1),{-1,1,1}));
        scene->setVisible(mirror,false);
        size_t cursor=0;
        auto verify=[&](InstanceHandle visible, unsigned triangles, unsigned builds=0) {
            // Material changes can move a packet past the hidden copy.
            const auto packets=scene->draws();
            const auto draw=std::ranges::find(packets,visible.slot,&Draw::instanceSlot);
            require(draw!=packets.end(),"Missing test packet");
            const auto packet=1+(draw-packets.begin());
            require(renderer.render(view,*scene,file.name.c_str()),"Missing partition hit frame");
            require(renderer.sceneStats().geometryBuilds==builds,"Rigid partitions rebuilt or missing");
            const LinearCapture ids(file.name,width,height);
            unsigned seen=0;
            for (auto hit:ids.rgb) {
                if (split) require(expected.at(cursor++)==hit,"Partition changed ray identity");
                else expected.push_back(hit);
                if (hit.r==0) continue;
                require(std::abs(hit.r)==float(packet) && hit.g>=0 && hit.g<4 && hit.b==0,
                        "Wrong packet or triangle hit");
                seen|=1u<<unsigned(hit.g);
            }
            require(seen==triangles,"Coverage or visibility selected the wrong triangles");
        };
        verify(panel,15,split ? 2 : 1);
        scene->setMaterial(panel,0,1);
        verify(panel,12);
        scene->setVisible(panel,false);
        scene->setMaterial(mirror,0,1);
        scene->setVisible(mirror,true);
        verify(mirror,12);
        scene->setTransform(mirror,glm::translate(glm::mat4(1),{.2f,.1f,0}));
        verify(mirror,12);
        scene->setMaterial(mirror,0,2);
        verify(mirror,0);
        scene->setMaterial(mirror,0,0);
        verify(mirror,15);
        // Keep the only visible draw unchanged as the hidden population
        // crosses the limit for keeping two pieces per copy.
        if (!split) continue;
        const LinearCapture reference(file.name,width,height);
        const auto inspector=renderer.createViewport(width,height);
        const auto inspect=[&] {
            require(renderer.renderViewport(inspector,view,*scene,file.name.c_str()) &&
                    LinearCapture(file.name,width,height).rgb==reference.rgb,"Stale inspector ray layout");
        };
        inspect();
        for (unsigned i=2;i<4096;++i) scene->duplicate(panel,glm::mat4(1));
        const auto before=renderer.sceneStats().submissionId;
        renderer.setAllocationLimit(renderer.memoryStats().allocatedBytes());
        try {
            renderer.render(view,*scene);
            throw std::runtime_error("Missed the ray crowd allocation limit");
        } catch (const AllocationLimitExceeded&) {
            require(renderer.sceneStats().submissionId==before,"Failed ray layout was published");
        }
        renderer.setAllocationLimit(0);
        const auto check=[&](uint32_t builds=0) {
            require(renderer.render(view,*scene,file.name.c_str()) &&
                    LinearCapture(file.name,width,height).rgb==reference.rgb,"Threshold changed visible ray hits");
            require(renderer.sceneStats().geometryBuilds==builds,"Rebuilt a resident ray layout");
        };
        check();
        for (unsigned i=0;i<5;++i) {
            const auto last=scene->duplicate(panel,glm::mat4(1));
            check(i==0 ? 1u : 0u);
            // Allocate both inspector frame slots at peak size before
            // leaving it idle for several layout changes under the cap.
            if (i<2 || i==4) inspect();
            scene->remove(last);
            check();
            if (i==2) renderer.setAllocationLimit(renderer.memoryStats().allocatedBytes());
        }
        renderer.setAllocationLimit(0);
        inspect();
        renderer.destroyViewport(inspector);
    }
    // The pane probe traverses both halves including the second base.
    // The sun probe uses a masked blocker behind the eye, exercising the
    // separate first-hit query. Both receivers stay in the camera frustum.
    view.lighting.daylight.direction={0,0,1};
    for (auto debug : {DebugView::PaneHit,DebugView::SunVisibility}) {
        opts.debug=debug;
        const bool pane=debug==DebugView::PaneHit;
        auto scene=model.createScene();
        scene->add(0,glm::mat4(1),std::array{0u});
        scene->add(0,glm::translate(glm::mat4(1),{0,0,pane ? .2f : 5.f}),std::array{pane ? 2u : 1u});
        for (bool split : {false,true}) {
            auto programs=shaders(geometry);
            programs.rays.partitionedTriangles=split;
            Renderer renderer(OffscreenTarget{width,height},geometry,programs,opts);
            require(renderer.render(view,*scene,file.name.c_str()),"Missing partition shadow frame");
            const LinearCapture frame(file.name,width,height);
            const auto center=(height/2)*width+width/2;
            const auto left=frame.rgb[center-37], right=frame.rgb[center+37];
            if (pane)
                require(left.g>.5f && right.g>.5f && std::abs(left.g-left.b)<.002f &&
                        std::abs(right.g-right.b)<.002f,"Partition lost a transmissive pane");
            else require(std::max(left.r,right.r)>.99f && std::min(left.r,right.r)<.01f,
                         "Partitioned cutout occluded the wrong receivers");
            if (split) require(frame.rgb==expected,"Partitions changed pane or shadow visibility");
            else expected=frame.rgb;
        }
    }
    std::cout << "Partitioned ray identity, coverage, mirror and pane edits passed\n";
}

// Camera-only draws may still need a new ray hierarchy. They never
// participate in the cached light field. A transparent pane does.
void decorativeMotion() {
    const auto model=panels(true);
    auto geometry=model.geometry();
    geometry.opaqueQueries=false;
    auto prop=opaque(0);
    prop.castShadow=false;
    RenderScene world({model.mesh(0),model.mesh(1)},{model.primitive(0),model.primitive(1)},
                      {opaque(0),prop,decal(0),glass(0,{.absorption=150})},{},geometry.library);
    world.add(0,glm::mat4(1),std::array{0u});
    const auto at=[](float x) { return glm::translate(glm::mat4(1),{x,0,1}); };
    const auto pane=world.add(1,at(5),std::array{3u});
    std::array<InstanceHandle,12> props;
    for (unsigned i=0;i<props.size();++i)
        props[i]=world.add(1,at(3+float(i)),std::array{1u+(i&1u)});
    const auto move=[&](float x) {
        for (unsigned i=0;i<props.size();++i) world.setTransform(props[i],at(x+float(i)));
    };
    RendererOptions opts;
    opts.validate=true;
    opts.optics=false;
    opts.ambient=AmbientMode::Off;
    opts.antialiasing=AntiAliasing::Off;
    opts.path=RenderPath::Visibility;
    opts.gi=GlobalIllumination::SurfaceCache;
    opts.debug=DebugView::CacheDirect;
    opts.pipelineCacheDirectory="SunMapPipelines";
    Renderer renderer(OffscreenTarget{64,64},geometry,shaders(geometry),opts);
    View view{{0,0,.4f},{0,0,0},.6f};
    view.lighting.daylight.direction={0,0,1};
    view.lighting.skyLux=0;
    view.lighting.sunLux=3500;
    File file;
    file.name+=".exr";
    const auto read=[&] {
        require(renderer.render(view,world,file.name.c_str()),"Missing decorative motion frame");
        return LinearCapture(file.name,64,64).rgb;
    };
    const auto clear=read();
    move(0);
    world.setVisible(props[1],false);
    require(read()==clear,"A non-caster blocked sunlight");
    const auto unchanged=renderer.sceneStats();
    std::cout << "Decorative capture " << unchanged.capturedTexels << '/' << unchanged.surfaceTexels
              << ", iteration " << unchanged.surfaceIteration << '\n';
    require(!unchanged.capturedSurfaces && unchanged.surfaceIteration==2 && unchanged.raySceneBuilt,
            "Camera-only motion restarted surface lighting");
    move(-13);
    world.setVisible(props[1],true);
    world.setTransform(pane,at(0));
    const auto dark=read();
    require(dark!=clear && renderer.sceneStats().surfaceIteration==3,"Missed a moving pane in a crowd");
    view.resetTransport=true;
    require(read()==dark,"Local pane lighting differed from full capture");
    view.resetTransport=false;
    world.setVisible(pane,false);
    move(0);
    require(read()==clear,"Hiding the pane retained an obsolete blocker");
    world.setMaterial(props[0],0,0);
    require(read()!=clear && renderer.sceneStats().surfaceIteration==1,"Shadow material change was ignored");
    world.setTransform(props[0],at(4));
    require(read()==clear,"Moving a newly opaque prop left a stale shadow");
}

// The camera lies between a receiver and an alpha-cutout blocker. Its
// direct card sees only the sun. An unrelated posed mesh exercises
// cached blocker links when the texture edit coincides with motion.
void editedCoverage() {
    const std::array finishes{opaque(0),opaque(0,{.cutoff=.5f})};
    const auto model = panels(true,3,finishes);
    auto geometry = model.geometry();
    require(geometry.alphaTests && !geometry.opaqueQueries,"Renderer omitted masked surface support");
    const std::vector<MeshPrimitive> parts{model.primitive(0),model.primitive(1),model.primitive(2)};
    geometry.deformation = std::make_shared<DeformationLayout>(
        geometry.vertices,geometry.indices,parts,std::array{0u});
    RenderScene world({model.mesh(0),model.mesh(1),model.mesh(2)},parts,
                      {finishes.begin(),finishes.end()},geometry.deformation,geometry.library);
    world.add(0,glm::translate(glm::mat4(1),{5,0,0}),std::array{0u});
    world.add(1,glm::mat4(1),std::array{0u});
    world.add(2,glm::translate(glm::mat4(1),{0,0,1}),std::array{1u});
    RendererOptions opts;
    opts.validate = true;
    opts.optics = false;
    opts.ambient = AmbientMode::Off;
    opts.path = RenderPath::Visibility;
    opts.rays = RayMode::Automatic;
    opts.gi = GlobalIllumination::SurfaceCache;
    opts.debug = DebugView::CacheDirect;
    opts.pipelineCacheDirectory = "SunMapPipelines";
    Renderer renderer(OffscreenTarget{128,96},geometry,shaders(geometry),opts);
    View view{{0,0,.4f},{0,0,0},glm::radians(44.f),0};
    view.lighting.daylight.direction = glm::normalize(glm::vec3(0,.15f,1));
    view.lighting.skyLux = 0;
    view.lighting.sunLux = 3500;
    view.lighting.ev100 = 10;
    File file;
    file.name += ".exr";
    const auto read = [&] {
        require(renderer.render(view,world,file.name.c_str()),"Missing receiver image");
        const LinearCapture pixels(file.name,128,96);
        double total = 0;
        for (const auto& rgb : pixels.rgb) total += LinearCapture::luma(rgb);
        return total/pixels.rgb.size();
    };
    const auto pose = [&](float offset) {
        std::array<DeformedVertex,4> v{};
        for (size_t i=0;i<v.size();++i)
            v[i] = {geometry.vertices[i].position+glm::vec3(offset,0,0),{0,0,1}};
        world.setDeformation(0,v);
    };
    const auto patch = [&](uint8_t alpha) {
        const std::array<uint8_t,4> color{58,185,238,alpha};
        renderer.replaceTextureLayers(geometry.library,std::array{TexturePatch{0,color,{}}});
        const double light = read();
        const auto stats = renderer.sceneStats();
        std::cout << "Updated coverage " << int(alpha) << ", direct " << light
                  << ", capture " << stats.capturedSurfaces << ", replay " << stats.reusedOccluders << '\n';
        require(stats.capturedSurfaces && !stats.partialCapture && !stats.reusedOccluders &&
                stats.surfaceIteration == 1,"Texture patch reused stale visibility");
        return light;
    };
    const auto blocked = read();
    (void)read();
    const auto open = patch(0);
    require(open > .001 && blocked < .01*open,"Alpha replacement did not remove the cached shadow");
    pose(.1f);
    require(patch(255) < .01*open,"Pose hid a newly opaque texture edit");
    pose(.2f);
    require(patch(0) > .99*open,"Pose retained an obsolete blocker");
    pose(.3f);
    require(read() > .99*open,"A cached blocker returned after an edit");
}

// Hidden-only poses keep the last published shadow and irradiance fields.
void volumePose() {
    const auto model = panels(false);
    auto geometry = model.geometry();
    const std::vector<MeshPrimitive> parts{model.primitive(0),model.primitive(1)};
    geometry.deformation = std::make_shared<DeformationLayout>(
        geometry.vertices,geometry.indices,parts,std::array{0u});
    RenderScene world({model.mesh(0),model.mesh(1)},parts,{opaque(0)},geometry.deformation,geometry.library);
    const auto actor = world.add(0,glm::mat4(1),std::array{0u});
    const auto wall = glm::scale(glm::translate(glm::mat4(1),glm::vec3(0,0,2.1f)),glm::vec3(6));
    world.add(1,wall,std::array{0u});
    RendererOptions opts;
    opts.validate = true;
    opts.optics = false;
    opts.ambient = AmbientMode::Off;
    opts.antialiasing = AntiAliasing::Off;
    opts.rays = RayMode::Off;
    opts.path = RenderPath::Visibility;
    opts.pipelineCacheDirectory = "SunMapPipelines";
    Renderer renderer(OffscreenTarget{128,96},geometry,shaders(geometry),opts);
    View view{{0,0,1.8f},{0,0,0},glm::radians(61.f),0};
    view.lighting.skyLux = 0;
    view.lighting.sunLux = 65000;
    view.lighting.daylight.direction = glm::normalize(glm::vec3(1,.15f,-1));
    File capture;
    capture.name += ".exr";
    const auto pose = [&](float offset) {
        std::array<DeformedVertex,4> v{};
        for (size_t i = 0; i < v.size(); ++i)
            v[i] = {geometry.vertices[i].position+glm::vec3(offset,0,0),{0,0,1}};
        world.setDeformation(0,v);
    };
    const auto sample = [&](bool depth, bool update, bool feedback) {
        require(renderer.render(view,world,capture.name.c_str()),"Missing animated volume frame");
        const auto stats = renderer.sceneStats();
        require(stats.shadowRendered == depth && stats.voxelLightingUpdated == update &&
                stats.voxelLightingPropagated == feedback,"Incorrect pose feedback or settle cadence");
        const LinearCapture frame(capture.name,128,96);
        return frame.rgb[128*48+64];
    };
    const auto rest = sample(true,true,false);
    require(rest.b > .01f,"No light reached the movable receiver");
    for (int i = 0; i < 6; ++i) {
        pose(.01f*(i+1));
        auto value = sample(true,true,true);
        require(value.b > .8f*rest.b && value.b < 2*rest.b,"Unstable light during pose feedback");
    }
    const auto settled = sample(false,true,false);
    require(glm::length(sample(false,false,false)-settled) < 1e-5f,"Frozen pose drifted after settling");
    view.resetTransport = true;
    require(glm::length(sample(false,true,false)-settled) < 1e-5f,"Cold lighting differs from settled pose");
    view.resetTransport = false;
    pose(.07f);
    sample(true,true,true);
    pose(.60f);
    pose(.08f);
    sample(true,true,false);
    pose(.09f);
    sample(true,true,true);
    pose(.10f);
    view.lighting.daylight.direction = glm::normalize(glm::vec3(.3f,.6f,-1));
    sample(true,true,false);
    sample(false,false,false);
    world.setVisible(actor,false);
    sample(true,true,false);
    sample(false,false,false);
    pose(.2f);
    sample(false,false,false);
    pose(.05f);
    sample(false,false,false);
    world.setVisible(actor,true);
    sample(true,true,false);
    // The visibility tail must not overwrite the static backup used by
    // animated receivers. Repeated poses must converge to a cold frame.
    std::vector<PointLight> rig(129,PointLight{});
    rig.back()={{0,0,1.3f},3.f,{200,320,500},.04f};
    view.lighting.points=rig;
    const auto bright=sample(true,true,false);
    pose(.06f);
    sample(true,true,true);
    const auto warm=sample(false,true,false);
    view.resetTransport=true;
    const auto cold=sample(false,true,false);
    require(bright.b>0 && cold.b>0 && glm::length(cold-warm)<.00001f,
            "Multi-page shadows corrupted a posed volume");
}

// The large panel is behind the camera. It must still shadow skylight
// and return its own material color to a receiver facing away from the sun.
void volumeBounce() {
    const std::array<Vertex,4> vertices{{
        {{-1,-1,0},{0,0,1},{0,0}},{{1,-1,0},{0,0,1},{1,0}},
        {{1,1,0},{0,0,1},{1,1}},{{-1,1,0},{0,0,1},{0,1}}}};
    const std::array<uint32_t,6> indices{0,1,2,0,2,3};
    const std::array sources{MeshSource{vertices,indices}};
    const std::array<uint8_t,4> neutral{195,195,195,255}, red{255,0,0,255}, green{0,255,0,255};
    const std::array<uint8_t,4> black{0,0,0,255};
    const std::array<uint8_t,4> surface{128,128,245,0};
    const std::array<uint8_t,4> metal{128,128,38,255};
    const std::array layers{TextureLayer{{1,neutral},{1,surface}},TextureLayer{{1,red},{1,surface}},
                            TextureLayer{{1,green},{1,surface}},TextureLayer{{1,black},{1,surface}},
                            TextureLayer{{1,neutral},{1,metal}}};
    const std::array table{opaque(0),opaque(1),opaque(2),opaque(3),opaque(4)};
    File capture;
    capture.name += ".exr";
    struct Variant { RenderPath path; RayMode mode; bool compact{}; };
    for (auto [path,mode,compact] : {Variant{RenderPath::Visibility,RayMode::Off},
                                    Variant{RenderPath::Visibility,RayMode::Off,true},
                                    Variant{RenderPath::GBuffer,RayMode::Off},
                                    Variant{RenderPath::Forward,RayMode::Off},
                                    Variant{RenderPath::Visibility,RayMode::Automatic},
                                    Variant{RenderPath::GBuffer,RayMode::Software}}) {
        TexturePlan textures;
        if (compact) {
            // The receiver is native. Red, green and black are now in
            // permanent slices 0, 1 and 2, one below their logical IDs.
            auto native=std::make_shared<NativeTextures>();
            native->images.push_back({1,1,true,[neutral](auto pixels) {
                std::ranges::copy(neutral,pixels.begin());
            }});
            native->layers.resize(layers.size());
            native->layers[0].active=true;
            native->layers[0].images[0]=1;
            native->layers[0].factors.finish={245.f/255.f,0,1,1};
            auto stream=std::make_shared<TextureSource>();
            stream->colorSide=stream->surfaceSide=1;
            stream->compactNative=true;
            // Deliberately give the red, green and black layers different
            // detail slots from their permanent voxel slices.
            stream->pinned={2,3,1,4};
            stream->budgetBytes=4*2*4; // Four pairs of one RGBA texel each.
            stream->read=[layers](uint32_t slot,auto paint,auto maps) {
                require(slot>0 && slot<layers.size(),"Voxel scene requested native fallback pixels");
                std::ranges::copy(layers[slot].color.rgba,paint.begin());
                std::ranges::copy(layers[slot].surface.rgba,maps.begin());
            };
            textures={1,stream,native};
        }
        const Model model(sources,layers,table,0,{},textures);
        auto geometry=model.geometry();
        const auto programs=shaders(geometry);
        RendererOptions opts;
        opts.validate = true;
        opts.optics = false;
        opts.ambient = AmbientMode::Off;
        opts.antialiasing = AntiAliasing::Off;
        opts.rays = mode;
        opts.path = path;
        opts.pipelineCacheDirectory = "SunMapPipelines";
        Renderer renderer(OffscreenTarget{128,96},geometry,programs,opts);
        const auto info = renderer.info();
        require(info.voxelLighting && info.sunShadowMap && !info.surfaceCache,"Missing volume for an uncharted model");
        require(mode == RayMode::Automatic || mode == info.rays,"Volume changed the direct-light backend");
        if (compact) require(renderer.textureStats().fallbackBytes==32 && renderer.textureResident(0),
                             "Mixed voxel scene retained a native working slice");
        auto world = model.createScene();
        const auto receiver = world->add(0,glm::mat4(1),std::array{0u});
        View view{{0,0,1.8f},{0,0,0},glm::radians(61.f),0};
        view.lighting.sunLux = 0;
        view.lighting.daylight.direction = glm::normalize(glm::vec3(1.f,.15f,-1.f));
        auto sample = [&](bool update) {
            require(renderer.render(view,*world,capture.name.c_str()),"Missing voxel frame");
            require(renderer.sceneStats().voxelLightingUpdated == update,"Incorrect volume invalidation");
            const LinearCapture frame(capture.name,128,96);
            glm::vec3 total{};
            for (int y=40;y<56;++y) for (int x=56;x<72;++x) total += frame.rgb[128*y+x];
            return total/256.f;
        };
        const auto open = sample(true);
        require(open.g > 0 && open == sample(false),"Stationary sky changed");
        view.eye.x += .03f;
        sample(false);
        view.eye.x -= .03f;
        const auto wall = glm::scale(glm::translate(glm::mat4(1),glm::vec3(0,0,2.1f)),glm::vec3(6));
        const auto bounce = world->add(0,wall,std::array{3u});
        const auto closed = sample(true);
        require(closed.g < .3f*open.g,"Off-camera wall did not block the sky");
        world->setMaterial(bounce,0,1);
        const auto redSky = sample(true);
        require(redSky.r > closed.r+.03f && std::abs(redSky.g-closed.g) < .001f,"Missing sky color bleeding");
        view.lighting.skyLux = 0;
        view.lighting.sunLux = 65000;
        const auto warm = sample(false);
        world->setMaterial(bounce,0,2);
        const auto cool = sample(true);
        world->setVisible(bounce,false);
        const auto unlit = sample(true);
        require(glm::length(unlit) < .001f,"The receiver lit its own back face");
        world->setVisible(bounce,true);
        sample(true);
        require(warm.r > .01f && warm.g+warm.b < .001f,"Missing or contaminated red solar reflection");
        require(cool.g > .01f && cool.r+cool.b < .001f,"Stale opaque material in reflected light");
        if (compact) {
            require(!renderer.textureStats().failed,"Mixed voxel scene failed a texture request");
            continue;
        }
        world->setMaterial(receiver,0,4);
        const auto polished = sample(true);
        require(polished.g > .5f*cool.g && polished.r+polished.b < .001f,
                "A metallic receiver lost the bounced sunlight");
        world->setMaterial(receiver,0,0);
        view.lighting.daylight.direction = glm::normalize(glm::vec3(0.7f,.15f,-1.f));
        sample(true);
        world->setTransform(bounce,glm::translate(wall,glm::vec3(.02f,0,0)));
        sample(true);
        world->setVisible(bounce,false);
        view.lighting.skyLux = 9000;
        view.lighting.sunLux = 0;
        require(glm::length(sample(true)-open) < .001f,"Hiding the blocker retained sky occlusion");
        std::cout << "Volume sky occlusion " << closed.g/open.g << ", solar bounce " << warm.r << "/" << cool.g << '\n';
        // A white spot points away from the receiver and illuminates only
        // the green panel behind the camera. The receiver has no direct
        // lighting. Source edits must preserve both depth and occupancy.
        view.lighting.skyLux = 0;
        world->setVisible(bounce,true);
        sample(true);
        PointLight spot{{0,0,1.1f},6.f,{2400,2400,2400},.025f};
        spot.spot = {{0,0,1},.4f,1.2f};
        view.lighting.points = {&spot,1};
        const auto lit = sample(true);
        require(!renderer.sceneStats().shadowRendered && lit.g > .001f && lit.r+lit.b < .0001f,
                "A spotlight failed to bounce from the green wall");
        require(glm::length(sample(false)-lit) < .0001f,"Static lamp did not retain its indirect light");
        spot.position.x = 20;
        require(glm::length(sample(true)) < .0001f && !renderer.sceneStats().shadowRendered,
                "Moving a lamp away retained indirect light");
        spot.position.x = 0;
        require(glm::length(sample(true)-lit) < .0001f,"Repeated spotlight did not recover its bounce");
        view.lighting.points = {};
        require(glm::length(sample(true)) < .0001f,"Removing lamps retained indirect light");
        world->setVisible(bounce,false);
        sample(true);
        {
            // A clear line of sight to co-located tiny spherical lights
            // isolates the discrete probabilities from area sampling.
            // Moving the same power from a single high bit into both
            // cluster words must preserve reflected light.
            view.lighting.skyLux = 0;
            std::array<PointLight,64> lamps;
            const glm::vec3 power(360.f,240.f,120.f);
            lamps.fill({{.1f,.2f,1.1f},5.f,{},.001f});
            lamps.back().intensity = power;
            view.lighting.points = lamps;
            const auto one = sample(true);
            for (auto& lamp : lamps) lamp.intensity = power/64.f;
            const auto many = sample(true);
            require(one.r > .01f && glm::length(one-many) < .005f*glm::length(one),
                    "Volume direct lighting lost power across cluster words");
            for (auto& lamp : lamps) lamp.position.z = 3.2f;
            const auto distant = sample(true);
            world->setMaterial(bounce,0,3);
            world->setVisible(bounce,true);
            const auto blocked = sample(true);
            require(distant.r > .001f && glm::length(blocked) < .005f*glm::length(distant),
                    "Off-camera wall did not shadow both lamp words");
            world->setVisible(bounce,false);
            require(glm::length(sample(true)-distant) < .0001f,"Removing the wall retained lamp shadows");
            for (auto& lamp : lamps) lamp.intensity = {};
            require(glm::length(sample(true)) < .0001f,"Volume direct lighting retained an empty cluster");
        }
        // Shift a visible source through both mask words and into a
        // fifth page. Compare the shadow against a single-source frame.
        {
            const PointLight light{{0,0,3.2f},5.f,{320,160,40},.001f};
            view.lighting.points={&light,1};
            const auto openLamp=sample(true);
            require(openLamp.r>.001f,"Missing direct lighting baseline");
            std::vector<PointLight> rig;
            for (size_t count : {65u,130u,259u,64u,33u,1u}) {
                rig.assign(count,PointLight{});
                rig.back()=light;
                view.lighting.points=rig;
                require(glm::length(sample(true)-openLamp)<.005f*glm::length(openLamp),
                        "A paged light changed its contribution");
                world->setVisible(bounce,true);
                require(glm::length(sample(true))<.005f*glm::length(openLamp),
                        "A light on an extra page missed a voxel shadow");
                world->setVisible(bounce,false);
                require(glm::length(sample(true)-openLamp)<.005f*glm::length(openLamp),
                        "Voxel shadow survived a removed blocker");
            }
            view.lighting.points={};
        }
        // An off-camera screen halfway to a tiny lamp casts its vertical
        // edge at twice the screen's x coordinate. Resolve a moving edge
        // against the unobstructed image, independent of the surface BRDF.
        for (bool cone : {false,true}) {
            PointLight lamp{{0,0,4.2f},8.f,{1200,1200,1200},.001f};
            if (cone) lamp.spot={{0,0,-1},.4f,.55f};
            view.lighting.points={&lamp,1};
            sample(true);
            const LinearCapture clear(capture.name,128,96);
            world->setVisible(bounce,true);
            const float dx=2*view.eye.z*std::tan(.5f*view.verticalFovRadians)/96;
            double error=0, width=0;
            unsigned rows=0;
            for (float edge : {-.18f,-.07f,0.f,.08f,.17f}) {
                const auto block=glm::translate(glm::mat4(1),glm::vec3(edge-3,0,2.1f));
                world->setTransform(bounce,glm::scale(block,glm::vec3(3,6,1)));
                sample(true);
                const LinearCapture screen(capture.name,128,96);
                for (int y=28;y<68;++y) {
                    ++rows;
                    for (int x=24;x<104;++x) {
                        const auto i=y*128+x;
                        require(clear.rgb[i].r>.0001f,"Dark shadow reference");
                        const float expected=(x+.5f-64)*dx>2*edge ? 1.f : 0.f;
                        const float v=glm::clamp(screen.rgb[i].r/clear.rgb[i].r,0.f,1.f);
                        error+=std::abs(v-expected);
                        width+=4*v*(1-v);
                    }
                }
            }
            error/=80*rows;
            width/=rows;
            std::cout << (cone ? "Spot" : "Point") << " shadow edge, path " << int(path) << " rays " << int(mode)
                      << ", mean error " << error << ", transition " << width << " pixels\n";
            require(error<.032 && width<4.2,"Unresolved edge in the local lamp shadow");
            world->setVisible(bounce,false);
        }
    }
}
} // namespace

// The same lighting shaders can run conservatively with a sun map. Prove
// both paths produce the same image, including a change in sun direction
// and switching to the reference camera on the same renderer.
static void sunStorage() {
    const auto model = panels(false);
    const auto geometry = model.geometry();
    const auto traced = shaders(geometry);
    auto mapped = traced;
    mapped.rays.tracedSun = mapped.software.tracedSun = false;
    auto world = model.createScene();
    world->add(0,glm::mat4(1),std::array{0u});
    world->add(1,glm::scale(glm::translate(glm::mat4(1),glm::vec3(.22f,.13f,.5f)),glm::vec3(.3f)),std::array{0u});
    File image;
    for (auto mode : {RayMode::Off,RayMode::Automatic,RayMode::Software}) {
        RendererOptions opts;
        opts.validate = true;
        opts.optics = false;
        opts.path = RenderPath::Visibility;
        opts.rays = mode;
        opts.gi = GlobalIllumination::Environment;
        opts.pipelineCacheDirectory = "SunMapPipelines";
        Renderer renderer(OffscreenTarget{289,165},geometry,traced,opts);
        require(!renderer.info().voxelLighting,"Environment-only mode allocated a volume");
        const bool rays = renderer.info().rays != RayMode::Off;
        auto exercise = [&](bool depth) {
            require(renderer.info().sunShadowMap == depth,"Unexpected sun map allocation");
            View view{{0,0,3},{0,0,0},glm::radians(61.f),0};
            view.lighting.daylight.direction = glm::normalize(glm::vec3(.15f,.7f,1.f));
            auto render = [&](bool refresh) {
                require(renderer.render(view,*world,image.name.c_str()),"Missing sun test frame");
                require(renderer.sceneStats().shadowRendered == (depth && refresh),"Sun pass ran on the wrong frame");
                checkedMemory(renderer);
                return image.read();
            };
            const auto first = render(true);
            render(false);
            view.lighting.daylight.direction = glm::normalize(glm::vec3(-.2f,.25f,1.f));
            const auto second = render(true);
            require(first != second,"Sun direction did not change lighting");
            render(false);
            if (rays && renderer.canPathTrace()) {
                File raw;
                raw.name += ".exr";
                bool stale = false;
                try { renderer.saveReferenceEXR(raw.name.c_str()); }
                catch (const std::invalid_argument&) { stale = true; }
                require(stale && !fs::exists(raw.name),"Real-time view exported a stale reference");
                renderer.setPathTracing(true);
                render(false);
                require(renderer.sceneStats().pathSamples > 0,"Traced sun reused the deferred plan for the path camera");
                require(renderer.render(view,*world,raw.name.c_str()),"Missing linear path frame");
                const auto expected = raw.read();
                const auto previous = renderer.sceneStats();
                const auto bytes = renderer.memoryStats().allocatedBytes();
                File copy;
                copy.name += ".copy.exr";
                renderer.saveReferenceEXR(copy.name.c_str());
                require(copy.read() == expected && renderer.sceneStats().submissionId == previous.submissionId &&
                        renderer.memoryStats().allocatedBytes() == bytes,"Reference export changed history or retained its readback");
                render(false);
                require(renderer.sceneStats().pathSamples == previous.pathSamples + 1,"Reference export interrupted accumulation");
                view.cut=true;
                renderer.accumulate(view,*world);
                view.cut=false;
                stale=false;
                try { renderer.saveReferenceEXR(copy.name.c_str()); }
                catch (const std::invalid_argument&) { stale=true; }
                require(stale && renderer.sceneStats().pathSamples==1,"Published an intermediate reference");
                require(renderer.render(view,*world,raw.name.c_str()) && raw.read()==expected,
                        "Skipping an intermediate display changed the linear reference");
                renderer.setPathTracing(false);
                render(false);
                require(!renderer.sceneStats().pathSamples,"The deferred view retained path history");
            }
            renderer.waitIdle();
            return std::pair{first,second};
        };
        const auto expected = exercise(!rays);
        const auto resident = renderer.memoryStats().allocatedBytes();
        if (!rays) continue;
        renderer.replaceGeometry(geometry,mapped);
        require(exercise(true) == expected,"Unused raster pass changed traced visibility");
        const auto extra = renderer.memoryStats().allocatedBytes();
        require(extra > resident,"Sun depth replacement did not account for shadow memory");
        renderer.replaceGeometry(geometry,traced);
        require(exercise(false) == expected,"Switching back to traced sun changed the output");
        require(renderer.memoryStats().allocatedBytes() == resident,"Retained a previous sun depth allocation");
        std::cout << (mode == RayMode::Software ? "Software" : "Hardware")
                  << " sun map released " << (extra-resident)/1048576.0 << " MiB, matched both images\n";
    }
}

void checkSunMap(std::string_view group) {
    bool ran=false;
    const auto run=[&](std::string_view name,void (*check)()) {
        if (group!="all" && group!=name) return;
        check();
        if (Renderer::validationErrors()) throw std::runtime_error("Sun map validation errors");
        ran=true;
    };
    run("geometry",roofline);
    run("motion",decorativeMotion);
    run("limb.auto",[] { grazingSun(RayMode::Automatic); });
    run("limb.software",[] { grazingSun(RayMode::Software); });
    run("offset",offsetShadows);
    run("solar",solarArea);
    run("volume.bounce",volumeBounce);
    run("volume.pose",volumePose);
    run("coverage",editedCoverage);
    run("partition",partitionedHits);
    run("collapsed",collapsedReceivers);
    run("limits",constrainedShadows);
    run("history",heldLighting);
    run("storage",sunStorage);
    if (!ran) throw std::invalid_argument("Unknown sun map test");
}
