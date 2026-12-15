#include <Renderer/StandardModel.hpp>
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <glm/ext/matrix_transform.hpp>

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace cosmic;
using namespace cosmic::standard;

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

// Two overlapping panels, a cutout covering only the right half, a
// glass layer and a decal. Each triangle of the cutout has its own ID.
Model fixture() {
    std::array<Vertex,4> vertices{{
        {{-1,-1,0},{0,0,1},{0,0}},{{1,-1,0},{0,0,1},{1,0}},
        {{1,1,0},{0,0,1},{1,1}},{{-1,1,0},{0,0,1},{0,1}}}};
    std::array<uint32_t,6> indices{0,1,2,0,2,3};
    std::array<MeshRange,2> parts{{{0,3},{3,3}}};
    const std::array sources{MeshSource{vertices,indices},MeshSource{vertices,indices,parts}};
    std::array<uint8_t,8*8*4> paint{};
    for (size_t i = 0; i < 64; ++i) {
        paint[i*4] = paint[i*4+1] = paint[i*4+2] = 170;
        paint[i*4+3] = i%8 < 4 ? 0 : 255;
    }
    const std::array<uint8_t,4> surface{128,128,200,0};
    const std::array layers{TextureLayer{{8,paint},{1,surface}}};
    const std::array table{opaque(0),opaque(0,{0,.5f}),glass(0),decal(0)};
    return Model(sources,layers,table,0);
}

glm::mat4 plane(float z) {
    return glm::translate(glm::mat4(1),{0,0,z});
}

struct Expected {
    PickRequest request;
    uint64_t submission{}, library{}, scene{}, world{};
    InstanceHandle instance;
    uint32_t primitive{};
    float z{};
    CameraFrame camera;
    glm::vec2 uv;
    std::optional<InstanceKey> resolved{};
};

void run(SDL_Window& window, RenderPath path, bool stress) {
    auto library = fixture();
    auto geometry = library.geometry();
    RendererOptions opts;
    opts.validate = true;
    opts.rays = RayMode::Off;
    opts.path = path;
    opts.optics = false;
    opts.ambient = AmbientMode::Off;
    if (path == RenderPath::GBuffer) opts.renderScale = 2.f/3;
    Renderer renderer(window,geometry,shaders(geometry),opts);
    auto info = renderer.info();
    check(info.pickingAvailable && !renderer.pollPick(),"Missing picking support or spurious first result");
    auto world = library.createScene();
    View view{{0,0,4},{0,0,0},glm::radians(59.f),0};
    std::vector<Expected> expected;
    uint64_t counter = 0;
    auto submit = [&] {
        for (int i = 0; i < 20; ++i) {
            SDL_PumpEvents();
            if (renderer.render(view,*world)) return;
        }
        throw std::runtime_error("Picking presentation did not resume");
    };
    auto sample = [&](glm::vec3 aim, InstanceHandle id, uint32_t primitive, float z, bool glass = false) {
        int w{},h{};
        check(SDL_GetWindowSizeInPixels(&window,&w,&h) && w > 0 && h > 0,"Invalid window size");
        const auto size = glm::vec2(float(w),float(h));
        CameraFrame camera(view.camera(),size.x/size.y);
        const auto point = camera.project(aim);
        check(bool(point),"Invalid selection target");
        view.pick = PickRequest{point->uv,++counter,glass};
        const auto revision = world->worldRevision();
        submit();
        const auto stats = renderer.sceneStats();
        if (id.scene) check(stats.pickDraws > 0,"No selection candidates");
        expected.push_back({*view.pick,stats.submissionId,renderer.info().geometryRevision,
                            world->id(),revision,id,primitive,z,camera,(glm::floor(point->uv*size)+.5f)/size});
        view.pick.reset();
    };
    auto drain = [&] {
        renderer.waitIdle();
        for (auto& e : expected) {
            auto result = renderer.pollPick();
            check(result && e.request.id == result->id && e.submission == result->submissionId &&
                  e.library == result->geometryRevision && e.scene == result->scene &&
                  e.world == result->worldRevision && e.uv == result->uv,"Incorrect selection provenance or FIFO order");
            check(world->pickedKey(*result) == e.resolved,"Pick resolved to the wrong game object");
            if (!e.instance.scene) {
                check(!result->hit,"Expected background");
                continue;
            }
            const auto& hit = result->hit;
            if (!hit || hit->instance != e.instance || hit->primitiveIndex != e.primitive) {
                std::cerr << "Selection " << result->id << " expected " << e.instance.slot << '/' << e.primitive;
                if (hit) std::cerr << " got " << hit->instance.slot << '/' << hit->primitiveIndex;
                std::cerr << '\n';
                throw std::runtime_error("Wrong selected surface or generation");
            }
            const auto depth = 4.f-e.z;
            check(std::abs(hit->depth-depth) < 1e-4f &&
                  glm::length(hit->world-e.camera.unproject({e.uv,depth})) < 2e-4f,"Selection point is off the plane");
        }
        check(!renderer.pollPick(),"Duplicate pick after drain");
        expected.clear();
    };

    for (glm::vec2 bad : {glm::vec2(1,.5f),glm::vec2(-.01f,.5f),glm::vec2(.5f,NAN)}) {
        view.pick = PickRequest{bad};
        try {
            submit();
            throw std::runtime_error("Invalid selection accepted");
        } catch (const std::invalid_argument&) {}
    }
    sample({0,0,1},{},0,0);
    const auto back = world->add(0,plane(0),std::array{0u});
    const auto first = world->add(1,plane(1),std::array{1u,1u});
    const auto pane = world->add(0,plane(1.5f),std::array{2u});
    world->add(0,plane(1.8f),std::array{3u});
    sample({-.56f,.2f,1},back,0,0);
    sample({.48f,.72f,1},first,2,1);
    sample({.54f,-.2f,1},first,1,1);
    // Keep an outstanding result for the removed generation through reuse.
    world->remove(first);
    const auto next = world->add(1,plane(1),std::array{1u,1u});
    check(first.slot == next.slot && !world->contains(first) && world->contains(next),"Slot reuse failed");
    sample({.54f,-.2f,1},next,1,1);
    sample({.54f,-.2f,1},pane,0,1.5f,true);
    sample({2.25f,0,1},{},0,0);
    const auto stable = renderer.info().targetRevision;
    submit();
    check(!renderer.sceneStats().pickDraws && renderer.info().targetRevision == stable,"Optional picking changed targets");
    view.up = {.33f,1,0};
    sample({-.55f,.34f,1},back,0,0);
    if (!SDL_SetWindowSize(&window,405,231) || !SDL_SyncWindow(&window))
        throw std::runtime_error(SDL_GetError());
    renderer.resize();
    sample({.56f,.1f,1},next,1,1);
    // Delay consumption across a reload, removal, undo and a mesh
    // replacement. An unchanged part can move without losing identity.
    constexpr InstanceKey key{0x71a4'7b10'6940'1849ull,0x5612'0364'1032'8256ull};
    const std::array binding{0u};
    const std::array pair{0u,0u};
    InstanceInput panel{key,0,plane(2),binding};
    auto publish = [&] {
        world->extract({&panel,1});
        return world->find(key).value();
    };
    auto oldKeyed = publish();
    sample({.48f,-.2f,2},oldKeyed,0,2);
    const auto other = fixture();
    const auto replacement = other.geometry();
    renderer.replaceGeometry(replacement,shaders(replacement));
    world = other.createScene();
    sample({0,0,1},{},0,0);
    const auto fresh = publish();
    sample({.48f,-.2f,2},fresh,0,2);
    world->extract({});
    const auto restored = publish();
    check(fresh.slot == restored.slot && fresh.generation != restored.generation,"Undo reused a pick");
    sample({.48f,-.2f,2},restored,0,2);
    panel.mesh = 1;
    panel.materials = pair;
    const auto changedMesh = publish();
    sample({.48f,-.2f,2},changedMesh,1,2);
    expected.back().resolved = key;
    panel.world = plane(1);
    check(publish() == changedMesh,"Moving a panel changed its identity");
    sample({.48f,-.2f,1},changedMesh,1,1);
    expected.back().resolved = key;
    drain();
    world->extract({});

    if (stress) {
        const auto planeId = world->add(0,plane(0),std::array{0u});
        for (uint32_t i = 0; i < Renderer::maxPendingPicks; ++i)
            sample({i%2 ? -.42f : .52f,.25f,0},planeId,0,0);
        view.pick = PickRequest{{.5f,.5f}};
        try {
            submit();
            throw std::runtime_error("Unread results were overwritten");
        } catch (const std::length_error&) {}
        view.pick.reset();
        submit();
        drain();
        sample({0,0,0},planeId,0,0);
        drain();
    }
    std::cout << "Checked " << counter << " GPU picks, samples " << info.samples << ", scale " << info.renderScale << '\n';
}
} // namespace

void checkPicking() {
    SDL_SetMainReady();
    if (!SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
    for (auto path : {RenderPath::Visibility,RenderPath::GBuffer,RenderPath::Forward}) {
        const auto flags = SDL_WINDOW_HIDDEN | SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE;
        std::unique_ptr<SDL_Window,decltype(&SDL_DestroyWindow)> window(
            SDL_CreateWindow("Selection test",320,192,flags),SDL_DestroyWindow);
        if (!window) throw std::runtime_error(SDL_GetError());
        run(*window,path,path==RenderPath::Visibility);
    }
    SDL_Quit();
    if (Renderer::validationErrors()) throw std::runtime_error("Vulkan pick validation errors");
}
