#include <Renderer/StandardModel.hpp>
#include "LinearCapture.hpp"

#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>

namespace {
using namespace cosmic;
using namespace cosmic::standard;
using glm::vec3;
using Texel = std::array<uint8_t,4>;

constexpr unsigned side = 64;
constexpr Texel white{255,255,255,255};
constexpr std::array maps{Texel{195,128,168,0},Texel{128,202,168,0},Texel{87,188,168,0}};

struct Result {
    std::string path = (std::filesystem::temp_directory_path()/("cosmic-normal-"+
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".exr")).string();
    ~Result() { std::error_code ec; std::filesystem::remove(path,ec); }
};

struct Frame {
    vec3 u, v;
    bool back = false;
};

// Geometry supplies exact world-space derivatives. This test never
// reconstructs a Jacobian from screen-space samples.
vec3 expected(const Frame& f, Texel encoded, bool degenerate) {
    auto n = glm::normalize(glm::cross(f.u,f.v));
    if ((n.z < 0) != f.back) n = -n;
    if (degenerate) return n;
    const auto t = glm::normalize(f.u);
    const auto b = glm::normalize(f.v-glm::dot(f.v,t)*t);
    const float x = encoded[0]/127.5f-1, y = encoded[1]/127.5f-1;
    return x*t-y*b+std::sqrt(1-x*x-y*y)*n;
}

void checkFrames(RenderPath path) {
    constexpr std::array<Frame,7> cases{{
        {{1,0,0},{0,1,0}},{{-1,0,0},{0,1,0}},{{1,0,0},{0,-1,0}},
        {{0,1,0},{-1,0,0}},{{2.4f,0,.2f},{.9f,.6f,.11f}},
        {{.64f,.4f,.1f},{.2f,1.9f,-.2f},true},{{-1,0,.14f},{0,1,.04f},true}}};
    const std::array<Vertex,4> wall{{
        {{-1,-1,0},{0,0,1},{0,0}},{{1,-1,0},{0,0,1},{1,0}},
        {{1,1,0},{0,0,1},{1,1}},{{-1,1,0},{0,0,1},{0,1}}}};
    auto collapsed = wall;
    for (auto& vertex : collapsed) vertex.uv.y = vertex.uv.x;
    const std::array indices{0u,1u,2u,0u,2u,3u};
    const std::array meshes{MeshSource{wall,indices},MeshSource{collapsed,indices}};
    std::array<TextureLayer,maps.size()> layers;
    std::array<SceneMaterial,maps.size()> materials;
    for (uint32_t i = 0; i < layers.size(); ++i) {
        layers[i] = {{1,white},{1,maps[i]}};
        materials[i] = opaque(i);
    }
    Model model(meshes,layers,materials,0);
    auto world = model.createScene();
    auto geometry = model.geometry();
    RendererOptions opts;
    opts.path = path;
    opts.rays = RayMode::Off;
    opts.gi = GlobalIllumination::Environment;
    opts.ambient = AmbientMode::Off;
    opts.antialiasing = AntiAliasing::Off;
    opts.optics = opts.multisample = opts.denoise = false;
    opts.debug = DebugView::Normal;
    opts.validate = true;
    opts.pipelineCacheDirectory = "NormalPipelines";
    Renderer renderer(OffscreenTarget{side,side},geometry,shaders(geometry),opts);
    Result file;
    size_t tested = 0;
    float worst = 0;
    for (uint32_t mesh : {0u,1u}) {
        const auto receiver = world->add(mesh,glm::mat4(1),std::array{0u});
        for (const auto& frame : cases) {
            glm::mat4 transform(1);
            transform[0] = glm::vec4(frame.u,0);
            transform[1] = glm::vec4(frame.v,0);
            world->setTransform(receiver,transform);
            View view{{.14f,.02f,frame.back ? -2.f : 2.f},{0,0,0},.42f,0};
            view.cut = true;
            for (uint32_t i = 0; i < (mesh ? 1u : maps.size()); ++i) {
                world->setMaterial(receiver,0,i);
                if (!renderer.render(view,*world,file.path.c_str()))
                    throw std::runtime_error("Missing surface normal image");
                const LinearCapture capture(file.path,side,side);
                const auto reference = expected(frame,maps[i],mesh != 0);
                for (uint32_t y = 16; y < 48; ++y) {
                    for (uint32_t x = 16; x < 48; ++x) {
                        const auto actual = 2.f*capture.rgb[y*side+x]-1.f;
                        const float error = glm::length(actual-reference);
                        if (!(error <= .003f)) {
                            std::cerr << "normal at " << x << "," << y << " case " << tested
                                      << " got (" << actual.x << "," << actual.y << "," << actual.z
                                      << ") expected (" << reference.x << "," << reference.y << "," << reference.z << ")\n";
                            throw std::runtime_error("Normal direction or magnitude changed");
                        }
                        worst = std::max(worst,error);
                    }
                }
                ++tested;
            }
        }
        world->remove(receiver);
    }
    std::cout << (path == RenderPath::Visibility ? "Visibility" : "G-buffer")
              << " tested " << tested << " frames, worst normal error " << worst << std::endl;
}
} // namespace

void checkNormalFrames() {
    SDL_SetMainReady();
    if (!SDL_Init(0)) throw std::runtime_error(SDL_GetError());
    checkFrames(RenderPath::Visibility);
    checkFrames(RenderPath::GBuffer);
    SDL_Quit();
    if (Renderer::validationErrors()) throw std::runtime_error("Validation error on normal frames");
}
