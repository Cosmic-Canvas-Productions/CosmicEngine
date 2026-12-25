#include <Core/Telemetry.hpp>
#include <Renderer/StandardModel.hpp>
#include <Renderer/RendererRestart.hpp>
#include <Renderer/FrameProgram.hpp>
#include <Renderer/Vulkan/Selection.hpp>
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <glm/ext/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace cosmic;
using namespace cosmic::standard;
namespace fs = std::filesystem;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
template<class E = std::invalid_argument> void reject(auto call) {
    try { call(); }
    catch (const E&) { return; }
    throw std::runtime_error("Invalid viewport request accepted");
}

struct Capture {
    std::string name = (fs::temp_directory_path() / ("cosmic-view-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".png")).string();
    ~Capture() { std::error_code ec; fs::remove(name,ec); }
    std::vector<char> read() const {
        std::ifstream input(name,std::ios::binary);
        std::vector<char> bytes(std::istreambuf_iterator<char>{input},{});
        require(bytes.size() > 200,"Missing camera output");
        return bytes;
    }
};

Model chart() {
    const std::array<Vertex,4> vertices{{
        {{-1,-1,0},{0,0,1},{0,0}},{{1,-1,0},{0,0,1},{1,0}},
        {{1,1,0},{0,0,1},{1,1}},{{-1,1,0},{0,0,1},{0,1}}}};
    const std::array<uint32_t,6> indices{0,1,2,0,2,3};
    const std::array sources{MeshSource{vertices,indices}};
    const std::array<uint8_t,16> color{217,31,20,255,36,202,68,255,33,119,252,255,231,173,56,255};
    const std::array<uint8_t,4> surface{128,128,165,0};
    const std::array layers{TextureLayer{{2,color},{1,surface}}};
    const std::array table{opaque(0)};
    return {sources,layers,table,8};
}

void run(SDL_Window& window, RayMode mode) {
    constexpr uint32_t width = 320, height = 192;
    const auto model = chart();
    auto geometry = model.geometry();
    const auto programs = shaders(geometry);
    auto world = model.createScene();
    const auto panel = world->add(0,glm::mat4(1),std::array{0u});
    RendererOptions opts;
    opts.metering = true;
    opts.validate = true;
    opts.path = RenderPath::Visibility;
    opts.rays = mode;
    opts.gi = GlobalIllumination::Environment;
    opts.viewportCapacity = 2;
    opts.renderScale = .75f;
    opts.pipelineCacheDirectory = "ViewportPipelines";
    unsigned windows = 0, textures = 0, presented = 0, published = 0;
    bool correct = true;
    opts.onTimings = [&](auto timings) {
        ++presented;
        correct &= !timings.empty() && timings.back().name == "cosmic.present";
    };
    opts.onViewportTimings = [&](ViewportHandle id, auto timings) {
        ++published;
        correct &= bool(id) && !timings.empty() && timings.back().name == "cosmic.publish";
    };
    Renderer renderer(window,geometry,programs,opts);
    auto game = View{{0,0,3.8f},{0,0,0},glm::radians(59.f),0};
    auto editor = View{{.7f,.4f,2.9f},{0,0,0},glm::radians(63.f),0};
    auto info = renderer.info();
    require(info.viewportCapacity == 2 && !info.activeViewports && !info.surfaceRevision,
            "Bad initial viewport count");
    reject([&] { (void)renderer.createViewport(0,1); });
    reject([&] { (void)renderer.createViewport(16,UINT32_MAX); });
    reject([&] { (void)renderer.viewportInfo({}); });
    auto a = renderer.createViewport(width,height);
    auto b = renderer.createViewport(167,101);
    reject<std::length_error>([&] { (void)renderer.createViewport(1,1); });
    reject([&] { renderer.resizeViewport(a,0,height); });
    require(a != b && !renderer.viewportInfo(a).ready && renderer.info().activeViewports == 2,
            "Missing unique viewport handles");

    Capture image;
    auto submit = [&](ViewportHandle viewport, const View& view, bool save = false) {
        const auto* path = save ? image.name.c_str() : nullptr;
        bool ok = false;
        for (int i = 0; i < 10 && !ok; ++i) {
            SDL_PumpEvents();
            ok = viewport ? renderer.renderViewport(viewport,view,*world,path) : renderer.render(view,*world,path);
        }
        require(ok,"Camera submission failed");
        if (viewport) ++textures;
        else ++windows;
        return save ? image.read() : std::vector<char>{};
    };

    // No swapchain, independent metering, jitter, upscaling and picking.
    reject([&] { renderer.accumulate(game,*world); });
    auto sample = game;
    sample.pick = PickRequest{{.5f,.5f},11};
    const auto early = submit(a,sample,true);
    const auto pick = renderer.pollPick();
    require(pick && pick->id == 11 && pick->viewport == a && pick->hit && pick->hit->instance == panel,
            "Offscreen selection lost its viewport or identity");
    auto first = renderer.viewportInfo(a);
    require(!renderer.info().surfaceRevision && renderer.presentMode() == PresentMode::Fifo &&
            !renderer.memoryStats().width && first.ready && first.rasterWidth == 240 && first.rasterHeight == 144 &&
            first.targetRevision == 1 && !renderer.sceneStats(a).host.present,"Offscreen submission touched presentation");
    require(early == submit({},game,true),"First camera differed between texture and display");
    // A published camera is sampled in its display color space. A
    // full-size overlay should exactly match that camera's own PNG.
    std::array<ViewportLayer,1> layers{{{a}}};
    auto composed = editor;
    composed.layers = layers;
    reject([&] { submit(a,composed); });
    layers.front().source = b;
    reject([&] { submit({},composed); });
    layers.front().source = a;
    layers.front().origin.x = .5f;
    reject([&] { submit({},composed); });
    layers.front().origin = {};
    require(submit({},composed,true) == early,"Layer applied a second display transform");
    layers.front() = {a,{.5f,.5f},{.5f,.5f},1.f};
    require(layers.front().coordinates({.75f,.75f}) == glm::vec2(.5f) &&
            !layers.front().coordinates({.2f,.7f}) && !layers.front().coordinates({1.f,.7f}),
            "Viewport pointer mapping failed");
    require(submit({},composed,true) != early,"Sub-rectangle layer covered the entire image");
    game.cut = true;
    require(submit({},game,true) == early,"Layer leaked into the next frame");
    game.cut = false;
    const auto surface = renderer.info().surfaceRevision;
    const auto targets = renderer.info().targetRevision;
    const auto resized = [&] {
        renderer.resizeViewport(b,237,135);
        require(!renderer.viewportInfo(b).ready,"Viewport exposed stale pixels after resize");
        submit(b,editor);
        require(!renderer.sceneStats(b).viewPhase && renderer.viewportInfo(b).targetRevision == 2,
                "Resized camera did not restart");
    };
    for (unsigned i = 1; i <= 8; ++i) {
        const auto before = renderer.sceneStats();
        editor.eye.x += .07f;
        editor.cut = i == 6;
        if (i == 4) resized();
        else submit(b,editor);
        if (i == 6) require(!renderer.sceneStats(b).viewPhase,"Editor cut ignored");
        renderer.resizeViewport(a,width,height);
        const auto texture = submit(a,game,true);
        require(renderer.sceneStats().submissionId == before.submissionId,"Offscreen view committed a window frame");
        require(texture == submit({},game,true),"Independent camera perturbed temporal color");
        require(renderer.sceneStats().viewPhase == i && renderer.sceneStats(a).viewPhase == i &&
                renderer.info().surfaceRevision == surface && renderer.info().targetRevision == targets &&
                renderer.viewportInfo(a).targetRevision == 1,"Viewport change reset unrelated history");
    }

    // One camera can switch reconstruction modes without touching its
    // sibling's histories, or the swapchain. Equal effective scales reuse.
    reject([&] { renderer.setRenderScale(-1.f); });
    reject([&] { renderer.setRenderScale(a,1.1f); });
    reject([&] { renderer.setRenderScale(std::numeric_limits<float>::quiet_NaN()); });
    require(renderer.info().renderScale == .75f && renderer.viewportInfo(a).ready,
            "Bad render scale changed valid cameras");
    renderer.setRenderScale(b,1.f);
    require(!renderer.viewportInfo(b).ready && renderer.viewportInfo(a).ready,
            "Pending native scale exposed old pixels or invalidated another camera");
    auto scaleRev = renderer.viewportInfo(b).targetRevision;
    submit(b,editor);
    require(renderer.viewportInfo(b).rasterWidth == 237 && renderer.viewportInfo(b).rasterHeight == 135 &&
            renderer.viewportInfo(b).targetRevision == scaleRev+1 && !renderer.sceneStats(b).viewPhase,
            "Native switch did not allocate the correct camera targets");
    renderer.setRenderScale(b,.5f);
    submit(b,editor);
    require(renderer.viewportInfo(b).rasterWidth == 119 && renderer.viewportInfo(b).rasterHeight == 68 &&
            renderer.viewportInfo(b).targetRevision == scaleRev+2 && !renderer.sceneStats(b).viewPhase,
            "Half-resolution input rounded incorrectly");
    renderer.setRenderScale(b,.50001f);
    require(renderer.viewportInfo(b).ready,"Equivalent scale invalidated a published camera");
    submit(b,editor);
    require(renderer.viewportInfo(b).targetRevision == scaleRev+2 && renderer.sceneStats(b).viewPhase == 1 &&
            renderer.info().surfaceRevision == surface && renderer.info().targetRevision == targets,
            "Equivalent scale reallocated or reset camera history");
    // A failed resize of B must leave the window and A intact.
    renderer.resizeViewport(b,559,329);
    renderer.setAllocationLimit(1);
    reject<AllocationLimitExceeded>([&] { submit(b,editor); });
    renderer.setAllocationLimit(0);
    require(!renderer.viewportInfo(b).ready && renderer.viewportInfo(a).ready,
            "Failed resize invalidated a sibling");
    submit(b,editor);
    require(submit(a,game,true) == submit({},game,true),"Recovery perturbed the game view");

    if (renderer.canPathTrace()) {
        renderer.setPathTracing(b,true);
        editor.cut = false;
        for (unsigned i = 1; i <= 5; ++i) {
            if (i == 3) renderer.setRenderScale(b,1.f);
            submit(b,editor);
            submit({},game);
            require(renderer.sceneStats(b).pathSamples == i && renderer.sceneStats().pathSamples == 0 &&
                    !renderer.info().pathTracingActive && renderer.viewportInfo(b).pathTracing,
                    "Reference history was shared across cameras");
        }
        editor.eye.x -= .1f;
        submit(b,editor);
        require(renderer.sceneStats(b).pathSamples == 1,"Camera motion retained path samples");
        renderer.setPathTracing(b,false);
    } else reject([&] { renderer.setPathTracing(b,true); });
    renderer.destroyViewport(b);
    reject([&] { renderer.destroyViewport(b); });
    auto c = renderer.createViewport(171,209);
    reject([&] { renderer.resizeViewport(b,100,100); });
    reject([&] { submit(b,editor); });
    reject([&] { renderer.setRenderScale(b,.6f); });
    require(c != b && renderer.viewportInfo(c).renderScale == .75f &&
            !renderer.viewportInfo(c).ready && !renderer.sceneStats(c).submissionId,
            "Recycled viewport inherited identity");
    submit(c,editor);
    reject([&] { (void)renderer.trySetQuality(RayQuality(99)); });
    const auto revision=renderer.viewportInfo(c).targetRevision;
    require(renderer.trySetQuality(RayQuality::Balanced),"Cannot update a live lighting budget");
    submit(c,editor);
    require(renderer.viewportInfo(c).targetRevision==revision && !renderer.sceneStats(c).viewPhase,
            "Changing quality reallocated targets or reused temporal history");
    require(renderer.trySetQuality(RayQuality::Balanced),"Setting the current quality failed");
    submit(c,editor);
    require(renderer.sceneStats(c).viewPhase==1,"Setting the same quality restarted history");
    require(renderer.trySetQuality(RayQuality::High),"Restoring the lighting budget failed");
    submit(c,editor);
    const auto oldId = renderer.sceneStats(c).submissionId;
    require(renderer.viewportInfo(c).ready && !renderer.sceneStats(c).viewPhase,"Recycled viewport inherited history");
    // A new library preserves handles but no old pixel is current.
    const auto replacement = chart();
    renderer.setRenderScale(c,.5f);
    renderer.setRenderScale(1.f);
    renderer.recreateSurface();
    {
        trace::Recorder recorder(512);
        recorder.configure(0,true);
        trace::Binding binding(recorder);
        const auto changed = replacement.geometry();
        renderer.replaceGeometry(changed,programs);
        std::array<trace::Event,512> events;
        const auto page = recorder.read(0,events);
        unsigned uploads = 0, overlaps = 0;
        for (const auto& event : std::span(events).first(page.count)) {
            const std::string_view label(event.label.data());
            require(event.kind != trace::Kind::ResourceBytes || label != "displayTables",
                    "Display storage duplicated during library exchange");
            if (event.kind == trace::Kind::Allocation && label == "geometryOverlap")
                overlaps += event.value > renderer.memoryStats().allocatedBytes();
            if (event.kind != trace::Kind::RenderStage) continue;
            require(label != "displayTables","Display tables reopened during library exchange");
            if (label == "staticUpload") {
                require(event.value == changed.vertices.size_bytes()+changed.indices.size_bytes(),
                        "Extra static transfer during library exchange");
                ++uploads;
            }
        }
        require(!page.missed && uploads == 1 && overlaps == 1,"Missing exchange measurements");
    }
    require(renderer.info().renderScale == 1.f && renderer.viewportInfo(c).renderScale == .5f &&
            !renderer.viewportInfo(c).ready && renderer.viewportInfo(c).width == 171 &&
            !renderer.viewportInfo(a).ready && renderer.info().surfaceRevision == surface,
            "Library exchange broke viewport lifetime");
    reject([&] { submit(c,editor); });
    world = replacement.createScene();
    world->add(0,glm::mat4(1),std::array{0u});
    require(early == submit(a,game,true) && renderer.sceneStats(a).submissionId > oldId,
            "New library failed to recreate the camera");
    submit(c,editor);
    layers.front().source = c;
    submit({},composed);
    require(renderer.info().surfaceReconnects == 1 && renderer.info().surfaceRevision == surface+1 &&
            renderer.viewportInfo(c).ready,"Presentation request lost across a library exchange");
    const auto activeBytes = renderer.memoryStats().allocatedBytes();
    renderer.destroyViewport(c);
    reject([&] { submit({},composed); });
    renderer.destroyViewport(a);
    require(renderer.memoryStats().allocatedBytes() < activeBytes && !renderer.info().activeViewports,
            "Closed viewport retained images");
    renderer.waitIdle();
    // A one-shot preview can be much larger than the game. Both slots
    // must release per-scene storage and pick buffers when the tab closes.
    const auto idle = renderer.memoryStats().allocatedBytes();
    auto preview = renderer.createViewport(171,209);
    InstanceHandle last{};
    for (int i = 0; i < 2048; ++i)
        last = world->add(0,glm::translate(glm::mat4(1),glm::vec3(20.f+i,0,0)),std::array{0u});
    auto probe = game;
    probe.pick = PickRequest{{.5f,.5f},701};
    submit(preview,probe);
    world->setTransform(last,glm::translate(glm::mat4(1),glm::vec3(18,0,0)));
    submit(preview,game);
    const auto expanded = renderer.memoryStats().allocatedBytes();
    renderer.destroyViewport(preview);
    const auto closed = renderer.memoryStats().allocatedBytes();
    const auto savedPick = renderer.pollPick();
    std::cout << "Temporary viewport bytes " << idle << " -> " << expanded << " -> " << closed << '\n';
    require(savedPick && savedPick->id == 701 && savedPick->viewport == preview && savedPick->hit,
            "Closing the viewport lost a pending pick");
    require(expanded > idle && closed <= idle,"Closed preview kept its scene working set");
    const auto reopened = renderer.createViewport(171,209);
    submit(reopened,game);
    submit(reopened,editor);
    renderer.destroyViewport(reopened);
    require(renderer.memoryStats().allocatedBytes() <= idle,"Reopened preview retained per-scene allocations");
    if (info.timestamps)
        require(correct && windows == presented && textures == published,"GPU timings crossed cameras");
    std::cout << "Viewport test: " << textures << " texture frames and " << windows
              << " presented frames, independent captures matched\n";
}
// A quality change invalidates accumulated samples, without reallocating
// the image or waiting for the other camera's last submission.
void changeQuality() {
    const auto model = chart();
    const auto geometry = model.geometry();
    auto world = model.createScene();
    world->add(0,glm::mat4(1),std::array{0u});
    RendererOptions opts;
    opts.validate = true;
    opts.path = RenderPath::Visibility;
    opts.rays = RayMode::Automatic;
    opts.gi = GlobalIllumination::SurfaceCache;
    opts.antialiasing = AntiAliasing::Temporal;
    opts.viewportCapacity = 1;
    opts.pipelineCacheDirectory = "ViewportPipelines";
    Renderer renderer(OffscreenTarget{144,96},geometry,shaders(geometry),opts);
    const auto companion = renderer.createViewport(112,81);
    const View view{{0,0,3.8f},{0,0,0},glm::radians(59.f),0};
    std::array<CameraRender,2> views{{{companion,view},{{},view}}};
    require(renderer.renderViews(*world,views),"Missing first quality frame");
    const auto primary = renderer.info().targetRevision;
    const auto other = renderer.viewportInfo(companion).targetRevision;
    for (unsigned i=0;i<8;++i) {
        const auto quality = i%2 ? RayQuality::High : RayQuality::Balanced;
        require(renderer.trySetQuality(quality) && renderer.renderViews(*world,views),"Quality switch failed");
        require(!renderer.sceneStats().viewPhase && !renderer.sceneStats(companion).viewPhase &&
                renderer.info().targetRevision == primary && renderer.viewportInfo(companion).targetRevision == other,
                "Repeated quality switches reused history or replaced a target");
    }
    require(renderer.renderViews(*world,views) && renderer.sceneStats().viewPhase==1 &&
            renderer.sceneStats(companion).viewPhase==1,"Camera histories failed to resume");
}

// Compare an uninterrupted one-camera sequence against the same animated
// sequence with two other cameras, surface transport and fog enabled.
void grouped(SDL_Window& window, RayMode mode) {
    const auto model = chart();
    const auto geometry = model.geometry();
    const auto programs = shaders(geometry);
    RendererOptions opts;
    opts.path = RenderPath::Visibility;
    opts.validate = opts.volumetrics = opts.metering = true;
    opts.rays = mode;
    opts.gi = GlobalIllumination::SurfaceCache;
    opts.renderScale = .75f;
    opts.pipelineCacheDirectory = "ViewportPipelines";
    Capture main, twin;
    constexpr uint32_t count = 10;
    std::array<std::vector<char>,count> expected;
    for (bool multi : {false,true}) {
        auto scene = model.createScene();
        const auto panel = scene->add(0,glm::mat4(1),std::array{0u});
        opts.viewportCapacity = multi ? 2 : 0;
        unsigned transport = 0, cameras = 0;
        auto inspect = [&](std::span<const PassTiming> passes) {
            ++cameras;
            for (const auto& pass : passes)
                if (pass.name == "cosmic.surfaceTransport") ++transport;
        };
        opts.onTimings = inspect;
        opts.onViewportTimings = [&](ViewportHandle,auto passes) { inspect(passes); };
        Renderer renderer(window,geometry,programs,opts);
        require(!renderer.trySetQuality(RayQuality::Balanced) && renderer.trySetQuality(opts.quality),
                "A live quality change invalidated a fixed fog grid");
        const auto edit = multi ? renderer.createViewport(161,95) : ViewportHandle{};
        const auto copy = multi ? renderer.createViewport(320,192) : ViewportHandle{};
        auto view = View{{0,0,3.8f},{0,0,0},glm::radians(59.f),0};
        view.fog.extinction = .003f;
        view.lighting.daylight.direction = {.12f,1,.6f};
        std::array<CameraRender,3> set{{{edit,view},{copy,view,twin.name.c_str()},{{},view,main.name.c_str()}}};
        if (multi) {
            reject([&] { (void)renderer.renderViews(*scene,{}); });
            auto invalid = set;
            invalid[2].view.eye = invalid[2].view.target;
            reject([&] { (void)renderer.renderViews(*scene,invalid); });
            invalid = set;
            invalid[2].view.lighting.skyLux += 100;
            reject([&] { (void)renderer.renderViews(*scene,invalid); });
            invalid = set;
            invalid[1].target = edit;
            reject([&] { (void)renderer.renderViews(*scene,invalid); });
            invalid[1].target = {};
            reject([&] { (void)renderer.renderViews(*scene,invalid); });
            invalid = set;
            ViewportLayer layer{edit,{.75f,.2f},{.4f,.3f}};
            invalid.back().view.layers = {&layer,1};
            reject([&] { (void)renderer.renderViews(*scene,invalid); });
            layer = {edit,{.1f,.1f},{.3f,.2f},50};
            invalid = set;
            invalid[1].view.layers = {&layer,1};
            reject([&] { (void)renderer.renderViews(*scene,invalid); });
            invalid = set;
            renderer.setPathTracing(copy,true);
            invalid[1].view.shutter.fraction = 1.5f;
            reject([&] { (void)renderer.renderViews(*scene,invalid); });
            invalid[1].view.shutter = {.5f,invalid[1].view.camera()};
            invalid[1].view.shutter.previous->eye = invalid[1].view.target;
            reject([&] { (void)renderer.renderViews(*scene,invalid); });
            invalid[1].view.shutter = {};
            invalid[1].view.exposure = ExposureSlice{1,1,1};
            reject([&] { (void)renderer.renderViews(*scene,invalid); });
            invalid[1].view.exposure = ExposureSlice{1,1,4};
            reject([&] { (void)renderer.renderViews(*scene,invalid); });
            renderer.setPathTracing(copy,false);
            require(!renderer.sceneStats(edit).submissionId && !renderer.info().surfaceRevision,
                    "Rejected camera group partially submitted");
        }
        for (unsigned i = 0; i < count; ++i) {
            SDL_PumpEvents();
            if (i > 1 && i < 7)
                scene->setTransform(panel,glm::translate(glm::mat4(1),glm::vec3(.11f*i,.03f*i,0)));
            view.time = i/30.f;
            view.eye.y += .02f;
            view.cut = i == 7;
            view.resetTransport = i == 8;
            // On the last frame the mirror takes ownership with the
            // same scene revision. Its last two slots held only lookups.
            const bool swapOwner = i == 9;
            if (swapOwner) view.lighting.skyLux *= .25f;
            if (multi) {
                for (auto& request : set) request.view = view;
                set[0].view.eye += glm::vec3(-1,.03f*i,.5f);
                set[0].view.cut = i == 3;
                set[0].view.lighting.ev100 = 9;
                if (i == 4) {
                    const auto prev = renderer.sceneStats(edit).submissionId;
                    ViewportLayer invalid{edit,{.3f,.2f},{.1f,.1f},30};
                    set.back().view.layers = {&invalid,1};
                    reject([&] { (void)renderer.renderViews(*scene,set); });
                    require(prev == renderer.sceneStats(edit).submissionId,
                            "Invisible window layer caused a partial submission");
                    set.back().view.layers = {};
                    renderer.resizeViewport(edit,211,131);
                }
                if (i == 5) renderer.setPathTracing(edit,true);
                if (i == 7) renderer.setPathTracing(edit,false);
                if (i == 2) renderer.setRenderScale(edit,1.f);
                if (i == 4) renderer.recreateSurface();
                if (i == 6) renderer.setRenderScale(edit,.5f);
                if (swapOwner) std::swap(set[0],set[1]);
                require(renderer.renderViews(*scene,set),"Lost presentation during a camera batch");
                require(renderer.info().surfaceReconnects == (i >= 4 ? 1u : 0u),
                        "Camera group lost its surface refresh");
                const auto game = renderer.sceneStats();
                const auto mirror = renderer.sceneStats(copy);
                const auto side = renderer.sceneStats(edit);
                const auto builds = int(game.raySceneBuilt) + int(mirror.raySceneBuilt) + int(side.raySceneBuilt);
                require(builds == (i == 0 || (i >= 2 && i < 7) ? 1 : 0),
                        "Cameras rebuilt a shared ray world or skipped a moving frame");
                require(game.sharedTransport && !game.capturedSurfaces && game.surfaceIteration &&
                        game.surfaceIteration == mirror.surfaceIteration &&
                        mirror.sharedTransport == (i != 5 && i != 6 && !swapOwner) &&
                        side.sharedTransport == swapOwner && game.viewPhase == mirror.viewPhase &&
                        game.submissionId == side.submissionId+(swapOwner ? 1 : 2),
                        "Lighting or camera phase advanced incorrectly in a batch");
                if (swapOwner)
                    require(mirror.capturedSurfaces && mirror.capturedTexels && mirror.surfaceIteration == 1,
                            "Read-only camera failed to rebuild its surface work");
                if (i == 5 || i == 6)
                    require(side.pathSamples && !game.pathSamples,"Mixed reference and real-time camera failed");
                require(scene->records()[panel.slot].previous == scene->records()[panel.slot].world &&
                        scene->lastWorldRevision() == scene->worldRevision(),"Missing scene history commit");
                require(main.read() == twin.read(),"Simultaneous cameras saw different geometry or lighting");
                if (main.read() != expected[i])
                    throw std::runtime_error("Companion camera changed game pixels on frame "+std::to_string(i));
            } else {
                require(renderer.render(view,*scene,main.name.c_str()),"Lost reference window");
                expected[i] = main.read();
            }
        }
        renderer.waitIdle();
        if (renderer.info().timestamps)
            require(transport == count && cameras == count*(multi ? 3u : 1u),
                    "Expected exactly one surface transport pass per world snapshot");
        if (multi) {
            scene->setTransform(panel,glm::translate(glm::mat4(1),glm::vec3(.3f,0,0)));
            require(renderer.render(view,*scene) && renderer.renderViewport(copy,view,*scene) &&
                    !renderer.sceneStats(copy).viewPhase,"Skipped motion replayed the wrong prior pose");
            // No blocking captures here. Overlap successive poses with
            // rotating first cameras and a peer that skips several frames.
            std::array<CameraRender,3> moving{{{copy,view},{edit,view},{{},view}}};
            for (int tick = 0; tick < 11; ++tick) {
                scene->setTransform(panel,glm::translate(glm::mat4(1),glm::vec3(.02f*tick,.16f,0)));
                if (tick%3 == 0) std::swap(moving[0],moving[1]);
                const auto requests = std::span(moving).subspan(tick%4 < 2 ? 1 : 0);
                require(renderer.renderViews(*scene,requests),"Skipped peer broke a camera batch");
                for (const auto& request : requests) {
                    const auto stats = request.target ? renderer.sceneStats(request.target) : renderer.sceneStats();
                    require(stats.raySceneBuilt == (&request == requests.data()),
                            "A shared ray hierarchy was stale or built twice");
                }
            }
            renderer.destroyViewport(moving[0].target);
            require(renderer.renderViewport(moving[1].target,view,*scene) &&
                    !renderer.sceneStats(moving[1].target).raySceneBuilt,
                    "Retiring a camera invalidated a shared hierarchy");

            // Park the last companion immediately after two shared reads.
            // Grow the receiver allocation twice without a device idle.
            // Completed submissions must retire the old buffers even if
            // this camera never returns. Its own mapping may still grow.
            const auto peer=moving[1].target;
            const auto demand=renderer.sceneStats(peer).surfaceDemand;
            require(demand && demand<=renderer.sceneStats(peer).surfaceCapacity,"Missing initial receiver allocation");
            size_t instances=1;
            for (int step=0;step<2;++step) {
                const std::array<CameraRender,2> pair{{{peer,view},{{},view}}};
                require(renderer.renderViews(*scene,pair) && renderer.renderViews(*scene,pair),
                        "Lost a camera before storage growth");
                const auto capacity=renderer.sceneStats().surfaceCapacity;
                while (instances*demand<=capacity) {
                    const auto shift=glm::vec3(3.f*float(++instances),0,0);
                    (void)scene->duplicate(panel,glm::translate(glm::mat4(1),shift));
                }
                for (int i=0;i<4;++i)
                    require(renderer.render(view,*scene),"Storage growth lost the primary camera");
                require(renderer.sceneStats().surfaceCapacity>capacity,"Receiver allocation did not grow");
                const auto parked=renderer.memoryStats().allocatedBytes();
                renderer.waitIdle();
                const auto idle=renderer.memoryStats();
                require(!idle.frameLeases,"Idle camera retained a display pipeline");
                require(renderer.renderViewport(peer,view,*scene) && renderer.renderViewport(peer,view,*scene),
                        "Failed to resume the parked camera");
                renderer.waitIdle();
                const auto resumed=renderer.memoryStats().allocatedBytes();
                std::cout << "Parked camera at capacity " << capacity << ", bytes " << parked << " after growth, "
                          << idle.allocatedBytes() << " idle, " << resumed << " resumed" << std::endl;
                require(parked<=resumed && idle.allocatedBytes()<=resumed,
                        "Resuming a parked camera released a retired lighting allocation");
            }
        }
    }
    std::cout << "Camera batch: " << count << " moving game frames byte-identical with 2 extra cameras\n";
}
void presentationFeedback(SDL_Window& window) {
    const auto model = chart();
    const auto replacement = chart();
    auto geometry = model.geometry();
    const auto programs = shaders(geometry);
    auto world = model.createScene();
    world->add(0,glm::mat4(1),std::array{0u});
    RendererOptions opts;
    opts.present = PresentMode::Immediate;
    opts.presentTiming = opts.validate = true;
    opts.rays = RayMode::Off;
    opts.ambient = AmbientMode::Off;
    opts.antialiasing = AntiAliasing::Off;
    opts.optics = opts.multisample = false;
    opts.viewportCapacity = 1;
    Renderer renderer(window,geometry,programs,opts);
    auto view = View{{0,0,3},{0,0,0},glm::radians(65.f),0};
    std::array<PresentTiming,3> records{};
    require(!renderer.readPresentationTimings(records),"Timing without a swapchain");
    const auto camera = renderer.createViewport(120,72);
    auto present = [&] {
        SDL_PumpEvents();
        require(renderer.render(view,*world),"Unexpected window change during presentation test");
        return renderer.sceneStats();
    };
    const auto first = present();
    const auto info = renderer.info();
    require(info.presentation.active == first.presentationTimed,"Presentation capability mismatch");
    if (!info.presentation.active) {
        require(!renderer.readPresentationTimings(records),"Unsupported timing returned a report");
        std::cout << "Presentation feedback unavailable, window fallback passed\n";
        return;
    }
    require(info.presentation.pending == 1 && info.presentation.queueEnd,"No present timing queue");
    require(!renderer.readPresentationTimings({}),"Empty read consumed feedback");
    require(renderer.renderViewport(camera,view,*world) && !renderer.sceneStats(camera).presentationTimed &&
            renderer.info().presentation.pending == 1,"Offscreen camera requested window timing");
    const auto extra = renderer.sceneStats(camera).submissionId;

    // Leave the driver queue completely full. Later frames must present
    // normally without a timing request or a blocking read.
    uint32_t requested = 1, omitted = 0;
    std::array<uint64_t,64> expected{first.submissionId};
    for (unsigned i = 1; i < 80; ++i) {
        const auto frame = present();
        if (frame.presentationTimed) {
            require(requested < expected.size(),"Presentation queue overflow");
            expected[requested++] = frame.submissionId;
        } else ++omitted;
    }
    require(requested == 64 && omitted == 16 && renderer.info().presentation.pending == requested,
            "Unbounded or blocked presentation queue");
    renderer.replaceGeometry(replacement.geometry(),programs);
    world = replacement.createScene();
    world->add(0,glm::mat4(1),std::array{0u});
    require(renderer.info().presentation.pending == requested &&
            renderer.info().surfaceRevision == info.surfaceRevision,"Library exchange lost feedback");

    uint64_t previous = 0;
    uint32_t reported = 0, outputTimes = 0;
    auto read = [&](uint64_t revision) {
        const auto n = renderer.readPresentationTimings(records);
        require(n <= records.size(),"Timing overrun");
        for (uint32_t j = 0; j < n; ++j) {
            const auto& r = records[j];
            require(r.surfaceRevision == revision && r.submissionId > previous && r.submissionId != extra &&
                    r.submissionId <= renderer.sceneStats().submissionId,"Wrong present ID or surface");
            if (revision == info.surfaceRevision)
                require(reported+j < requested && expected[reported+j] == r.submissionId,
                        "Skipped or substituted an outstanding presentation record");
            previous = r.submissionId;
            outputTimes += r.firstPixelOutNs != 0;
        }
        reported += n;
        return n;
    };
    // A GPU fence cannot force the window system to retire pixel-out
    // queries. Keep the hidden swapchain moving, but don't add records
    // to the exact set being checked. Wall-clock polling alone may stall.
    const auto deadline = SDL_GetTicks()+3000;
    view.skipPresentTiming = true;
    uint32_t followup = 0;
    do {
        const auto pending = renderer.info().presentation.pending;
        require(!present().presentationTimed && renderer.info().presentation.pending == pending,
                "Unmeasured present changed the number of requested reports");
        ++followup;
        while (read(info.surfaceRevision)) {}
        require(reported+renderer.info().presentation.pending == requested,
                "Presentation report accounting changed while draining");
        if (reported != requested) SDL_Delay(2);
    } while (reported != requested && SDL_GetTicks() < deadline);
    std::cout << "Drained " << reported << " of " << requested << " reports in " << followup
              << " unmeasured presentations, pending " << renderer.info().presentation.pending << '\n';
    require(reported == requested && !renderer.info().presentation.pending,
            "Presentation reports did not release all queue slots");
    view.skipPresentTiming = false;
    const auto resumed = present();
    require(resumed.presentationTimed,"Timing did not resume after draining");
    renderer.recreateSurface();
    const auto renewed = present();
    const auto active = renderer.info();
    require(active.surfaceRevision == info.surfaceRevision+1 &&
            active.presentation.pending == uint32_t(renewed.presentationTimed),
            "Surface replacement inherited old timing records");
    previous = resumed.submissionId;
    for (int i = 0; i < 8; ++i) {
        present();
        read(active.surfaceRevision);
    }
    renderer.waitIdle();
    read(active.surfaceRevision);
    std::cout << "Presentation feedback " << reported << " reports, " << outputTimes
              << " pixel-out timestamps, " << omitted << " intentional gaps\n";
}
} // namespace

void checkPresentation() {
    SDL_SetMainReady();
    if (!SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
    {
        const auto flags = SDL_WINDOW_HIDDEN | SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE;
        std::unique_ptr<SDL_Window,decltype(&SDL_DestroyWindow)> window(
            SDL_CreateWindow("Presentation timing",320,192,flags),SDL_DestroyWindow);
        if (!window) throw std::runtime_error(SDL_GetError());
        presentationFeedback(*window);
    }
    SDL_Quit();
    if (Renderer::validationErrors()) throw std::runtime_error("Vulkan presentation validation errors");
}

void checkViewports() {
    SDL_SetMainReady();
    if (!SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
    changeQuality();
    for (auto mode : {RayMode::Off, RayMode::Automatic, RayMode::Software}) {
        const auto flags = SDL_WINDOW_HIDDEN | SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE;
        std::unique_ptr<SDL_Window,decltype(&SDL_DestroyWindow)> window(
            SDL_CreateWindow("Camera lifetimes",320,192,flags),SDL_DestroyWindow);
        if (!window) throw std::runtime_error(SDL_GetError());
        run(*window,mode);
        if (mode != RayMode::Off) grouped(*window,mode);
    }
    SDL_Quit();
    if (Renderer::validationErrors()) throw std::runtime_error("Vulkan viewport validation errors");
}

void checkDeviceRestart() {
    SDL_SetMainReady();
    if (!SDL_Init(0)) throw std::runtime_error(SDL_GetError());
    const auto model = chart();
    auto geometry = model.geometry();
    const auto programs = shaders(geometry);
    auto world = model.createScene();
    const auto instance = world->add(0,glm::mat4(1),std::array{0u});
    constexpr OffscreenTarget original{320,192}, resized{395,209};
    RendererOptions opts;
    opts.validate = opts.diagnostics = true;
    opts.viewportCapacity = 3;
    opts.path = RenderPath::Visibility;
    opts.gi = GlobalIllumination::Environment;
    opts.rays = RayMode::Software;
    opts.pipelineCacheDirectory = "RestartPipelines";
    unsigned primary{}, secondary{};
    opts.onTimings = [&](auto) { ++primary; };
    opts.onViewportTimings = [&](auto,auto) { ++secondary; };
    auto owner = std::make_unique<Renderer>(original,geometry,programs,opts);
    auto view = View{{0,0,3.8f},{0,0,0},glm::radians(59.f),0};
    const auto first = owner->createViewport(59,63);
    const auto expired = owner->createViewport(65,71);
    const auto second = owner->createViewport(83,89);
    owner->destroyViewport(expired);
    owner->setRenderScale(first,.625f);
    const FrameProgram::Instruction expression[]={
        {FrameProgram::Op::Scene},{FrameProgram::Op::Constant,0,0,0,{.25f,1,.75f,1}},
        {FrameProgram::Op::Multiply,0,1}
    };
    const FrameProgram grade(expression);
    owner->setFrameProgram(&grade);
    owner->setPathTracing(second,true);
    owner->setRenderScale(.75f);
    owner->resize(resized);
    owner->resizeViewport(first,157,95);
    Capture image;
    auto draw = [&](ViewportHandle raster, ViewportHandle path) {
        const ViewportLayer layer{raster,{.05f,.05f},{.4f,.4f},1.f};
        std::array<CameraRender,3> group{{{raster,view},{path,view},{{},view,image.name.c_str()}}};
        group.front().view.eye.x += .7f;
        group.back().view.layers = {&layer,1};
        group.back().view.pick = PickRequest{{.5f,.5f},17};
        require(owner->renderViews(*world,group),"Restart camera group rejected");
        require(owner->sceneStats(path).pathSamples == 1 && owner->sceneStats().submissionId == 3,
                "Invalid restart history");
        return image.read();
    };
    const auto baseline = draw(first,second);
    // Leave an outstanding pick and a second submission on the old device.
    require(owner->render(view,*world),"Restart setup failed");
    const auto before = owner->info();
    const RendererRestartPlan plan(*owner);
    owner.reset();
    auto malformed = geometry;
    malformed.indices = {};
    reject([&] { (void)plan.create(malformed,programs); });
    const auto invalid = chart();
    reject([&] { (void)plan.create(invalid.geometry(),programs); });
    auto restored = plan.create(geometry,programs);
    const auto raster = restored.remap(first), path = restored.remap(second);
    require(!restored.remap({}) && raster && path && raster != first && path != second && raster != path,
            "Reused stale viewport identities");
    reject([&] { (void)restored.remap(expired); });
    owner = std::move(restored.renderer);
    reject([&] { (void)owner->viewportInfo(first); });
    reject([&] { (void)owner->viewportInfo(second); });
    const auto info = owner->info();
    require(info.offscreen && !info.targetRevision && !info.surfaceRevision && !info.checkpointCount &&
            info.activeViewports == 2 && info.viewportCapacity == 3 && info.renderScale == .75f &&
            info.driver == before.driver && info.vendorId == before.vendorId && info.deviceId == before.deviceId &&
            info.faultReports == before.faultReports && !owner->pollPick() && !owner->sceneStats().submissionId,
            "Stale resources or lost options on restart");
    const auto a = owner->viewportInfo(raster), b = owner->viewportInfo(path);
    require(!a.ready && !b.ready && a.width == 157 && a.height == 95 && !a.pathTracing &&
            a.renderScale == .625f && b.pathTracing && b.width == 83 && b.height == 89,
            "Viewport settings did not survive device restart");
    const auto p = primary, s = secondary;
    require(draw(raster,path) == baseline,"Restart changed output pixels");
    const auto memory = owner->memoryStats();
    require(memory.width == resized.width && memory.height == resized.height &&
            (!info.timestamps || (primary == p+1 && secondary == s+2)),
            "Restart lost size or timing callbacks");
    const auto hit = owner->pollPick();
    require(hit && hit->id == 17 && hit->hit && hit->hit->instance == instance && !owner->pollPick(),
            "Restart lost the original scene or published an obsolete pick");
    require(!info.diagnosticCheckpoints || owner->info().checkpointCount > 0,"No checkpoint markers");
    owner.reset();
    require(!SDL_WasInit(SDL_INIT_VIDEO),"Headless device restart initialized video");
    SDL_Quit();
    if (Renderer::validationErrors()) throw std::runtime_error("Vulkan device restart validation errors");
    std::cout << "Headless device restart restored two camera handles and identical game output\n";
}

void checkHeadless() {
    SDL_SetMainReady();
    if (!SDL_Init(0)) throw std::runtime_error(SDL_GetError());
    const auto model = chart();
    auto geometry = model.geometry();
    const auto programs = shaders(geometry);
    auto world = model.createScene();
    const auto panel = world->add(0,glm::mat4(1),std::array{0u});
    constexpr OffscreenTarget original{320,192};
    constexpr OffscreenTarget other{303,177};
    // Mixed adapters, including a GPU advertising ray queries that cannot
    // bind a deferred path for this scene. The required path wins first.
    static_assert(vk::adapterScore(RayMode::Hardware,2,true,false,false,false) < 0);
    static_assert(vk::adapterScore(RayMode::Hardware,1,true,true,true,true) >
                  vk::adapterScore(RayMode::Hardware,2,true,true,false,true));
    static_assert(vk::adapterScore(RayMode::Automatic,1,true,true,true,true) >
                  vk::adapterScore(RayMode::Automatic,2,true,true,false,true));
    static_assert(vk::adapterScore(RayMode::Software,2,false,true,false,false) < 0);
    {
        RendererOptions opts;
        opts.rays = RayMode::Off;
        opts.gi = GlobalIllumination::Environment;
        opts.path = RenderPath::Forward;
        opts.validate = true;
        opts.viewportCapacity = UINT8_MAX;
        opts.lazyViewports = true;
        opts.applicationName = "Headless forward";
        opts.renderScale = 2.f/3;
        Renderer renderer(original,geometry,programs,opts);
        const auto info = renderer.info();
        require(!info.temporalAA && info.renderScale == 1.f && info.requestedRenderScale == opts.renderScale &&
                info.applicationName == opts.applicationName,"Forward performance preset did not negotiate capabilities");
        const auto monitor = renderer.createViewport(107,83);
        renderer.setRenderScale(monitor,.55f);
        renderer.setRenderScale(.75f);
        require(renderer.viewportInfo(monitor).renderScale == 1.f && renderer.info().renderScale == 1.f &&
                renderer.info().requestedRenderScale == .75f,"Runtime scale did not retain the native fallback");
        const View view{{0,0,3.8f},{0,0,0},glm::radians(59.f),0};
        require(renderer.render(view,*world),"Forward fallback failed to draw");
        View left=view, right=view;
        left.viewport={0,0,.5f,1};
        right.orthographicHeight=3;
        right.nearClip=0;
        right.eye.z=320;
        right.farClip=450;
        renderer.resizeViewport(monitor,original.width/2,original.height);
        const std::array layers{ViewportLayer{monitor,{.5f,0},{.5f,1}}};
        left.layers=layers;
        right.pick=PickRequest{{.5f,.5f},99};
        std::array batch{CameraRender{monitor,right},CameraRender{{},left}};
        std::span<const uint32_t> mapped;
        require(renderer.renderViews(*world,batch,{.mapped=&mapped}) &&
                mapped.size()==size_t(original.width)*original.height,"Split-screen readback failed");
        const auto hit=renderer.pollPick();
        require(hit && hit->viewport==monitor && hit->hit && hit->hit->instance==panel &&
                std::abs(hit->hit->depth-320)<.05f,"Secondary parallel camera used stale picking planes");
        require((mapped[original.height/2*original.width+original.width/4]&0xffffffu) &&
                (mapped[original.height/2*original.width+original.width*3/4]&0xffffffu),
                "A split-screen camera left its output blank");
        renderer.destroyViewport(monitor);
        reject([&] { (void)vk::rasterScale(.5f,false,AntiAliasing::Off); });
        reject([&] { renderer.setRenderScale(.49f); });
        renderer.waitIdle();
    }
    for (auto mode : {RayMode::Off,RayMode::Automatic,RayMode::Software}) {
        RendererOptions opts;
        opts.viewportCapacity = 1;
        opts.validate = true;
        opts.rays = mode;
        opts.gi = GlobalIllumination::Environment;
        opts.path = RenderPath::Visibility;
        opts.renderScale = .75f;
        opts.pipelineCacheDirectory = "HeadlessPipelines";
        opts.applicationName = "Headless deferred";
        unsigned primary = 0, companion = 0;
        bool published = true;
        auto inspect = [&](std::span<const PassTiming> passes) {
            published &= !passes.empty() && passes.back().name == "cosmic.publish";
        };
        opts.onTimings = [&](auto passes) { ++primary; inspect(passes); };
        opts.onViewportTimings = [&](auto,auto passes) { ++companion; inspect(passes); };
        Renderer renderer(original,geometry,programs,opts);
        require(renderer.info().offscreen && !renderer.info().surfaceRevision,"Headless renderer created a surface");
        require(renderer.info().applicationName == opts.applicationName,"Unexpected Vulkan application identity");
        reject<std::logic_error>([&] { (void)renderer.presentMode(); });
        reject<std::logic_error>([&] { renderer.resize(); });
        reject<std::logic_error>([&] { renderer.recreateSurface(); });
        reject([&] { renderer.resize({0,1}); });
        reject([&] { renderer.resize({UINT32_MAX,1}); });
        auto view = View{{0,0,3.8f},{0,0,0},glm::radians(59.f),0};
        const auto monitor = renderer.createViewport(107,83);
        Capture image;
        view.pick = PickRequest{{.5f,.5f},17};
        reject([&] { renderer.accumulate(view,*world); });
        require(renderer.render(view,*world,image.name.c_str()),"First offscreen frame failed");
        const auto baseline = image.read();
        const auto hit = renderer.pollPick();
        require(hit && hit->id == 17 && !hit->viewport && hit->hit && hit->hit->instance == panel,
                "Primary texture lost the picked instance");
        view.pick.reset();
        renderer.resize(original);
        require(renderer.render(view,*world) && renderer.sceneStats().viewPhase == 1 &&
                renderer.info().targetRevision == 1,"Duplicate size reset headless history");
        renderer.resize(other);
        renderer.setAllocationLimit(1);
        reject<AllocationLimitExceeded>([&] { (void)renderer.render(view,*world); });
        renderer.setAllocationLimit(0);
        require(renderer.render(view,*world) && renderer.memoryStats().width == other.width &&
                renderer.memoryStats().height == other.height && !renderer.sceneStats().viewPhase,
                "Headless resize did not recover");
        renderer.resize(original);
        require(renderer.render(view,*world,image.name.c_str()) && image.read() == baseline,
                "Size round-trip changed the offscreen output");
        const auto revision = renderer.info().geometryRevision;
        renderer.setAllocationLimit(1);
        reject<AllocationLimitExceeded>([&] { renderer.replaceGeometry(geometry,programs); });
        renderer.setAllocationLimit(0);
        require(renderer.info().geometryRevision == revision,"Rejected headless replacement was published");
        renderer.replaceGeometry(geometry,programs);
        require(renderer.info().geometryRevision == revision+1 && !renderer.viewportInfo(monitor).ready &&
                renderer.render(view,*world,image.name.c_str()) && image.read() == baseline,
                "Headless library replacement changed output, target or camera slots");
        const ViewportLayer inset{monitor,{.05f,.05f},{.4f,.4f},1.f};
        std::array<CameraRender,2> group{{{monitor,view},{{},view,image.name.c_str()}}};
        group.front().view.eye.x += .7f;
        group.back().view.layers = {&inset,1};
        reject([&] { renderer.accumulate(group.back().view,*world); });
        require(renderer.renderViews(*world,group) && image.read() != baseline &&
                renderer.viewportInfo(monitor).ready,"Cannot compose into an offscreen primary");
        const auto stats = renderer.sceneStats();
        require(!stats.host.present && !stats.host.acquire && !renderer.info().surfaceRevision,
                "Headless submission acquired or presented");
        renderer.setRenderScale(1.f);
        renderer.setAllocationLimit(1);
        reject<AllocationLimitExceeded>([&] { (void)renderer.render(view,*world); });
        renderer.setAllocationLimit(0);
        require(renderer.viewportInfo(monitor).ready && renderer.render(view,*world,image.name.c_str()) &&
                renderer.memoryStats().rasterWidth == original.width && renderer.info().renderScale == 1.f &&
                !renderer.sceneStats().viewPhase && image.read() != baseline,
                "Headless native targets failed to recover");
        renderer.setRenderScale(.75f);
        require(renderer.render(view,*world,image.name.c_str()) && image.read() == baseline &&
                renderer.memoryStats().rasterWidth == 240 && renderer.memoryStats().width == 320,
                "Restoring input scale changed game pixels or display size");
        // Compare an odd-sized, upscaled sequence, including the first
        // submission after a resize. Pick only on the final display.
        auto settle = [&](bool skip) {
            renderer.resize(other);
            auto shot = view;
            for (int i=0;i<7;++i) {
                shot.cut = i==0;
                if (skip) renderer.accumulate(shot,*world);
                else require(renderer.render(shot,*world),"Incomplete settled view");
            }
            shot.pick = PickRequest{{.5f,.5f},23};
            const auto mapped = renderer.renderMappedDisplay(shot,*world);
            const auto selected = renderer.pollPick();
            require(selected && selected->id==23 && selected->hit && selected->hit->instance==panel &&
                    renderer.sceneStats().viewPhase==7,"Intermediate sample disrupted picking or history");
            return std::vector<uint32_t>(mapped.begin(),mapped.end());
        };
        const auto settled = settle(true);
        require(settled==settle(false),"Intermediate samples changed settled pixels");
        unsigned frames = 8 + 16;
        if (renderer.canPathTrace()) {
            renderer.setPathTracing(true);
            for (unsigned i = 1; i <= 3; ++i) {
                require(renderer.render(view,*world) && renderer.sceneStats().pathSamples == i,
                        "Headless reference sample count lost");
                ++frames;
            }
        }
        renderer.waitIdle();
        if (renderer.info().timestamps)
            require(published && primary == frames && companion == 1,"Incomplete headless timing results");
        require(!SDL_WasInit(SDL_INIT_VIDEO),"Headless test initialized video");
        std::cout << "Headless primary " << frames << " frames with resize, selection, replacement and inset\n";
    }
    SDL_Quit();
    if (Renderer::validationErrors()) throw std::runtime_error("Vulkan headless validation errors");
}
