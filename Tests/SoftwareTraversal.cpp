#include <Renderer/StandardModel.hpp>
#include "LinearCapture.hpp"

#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <iostream>

namespace {
using namespace cosmic;
using namespace cosmic::standard;
constexpr uint32_t side = 32;
constexpr float fov = .11f;
struct Output {
    std::string path = (std::filesystem::temp_directory_path()/("cosmic-trail-"+
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".exr")).string();
    ~Output() { std::error_code ec; std::filesystem::remove(path,ec); }
};

struct Source {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    void append(float z, bool visible) {
        // Every box covers the entire image. Only the last triangle
        // covers any pixel. All others lie below x+y = -1.
        const auto first = uint32_t(vertices.size());
        const float span = visible ? 4.f : 1.f;
        vertices.push_back({{-2,-2,z},{0,0,1},{0,0}});
        vertices.push_back({{span,-2,z},{0,0,1},{1,0}});
        vertices.push_back({{-2,span,z},{0,0,1},{0,1}});
        indices.insert(indices.end(),{first,first+1,first+2});
    }
};

glm::mat4 place(float z, bool mirror) {
    glm::mat4 m(1);
    m[0][0] = mirror ? -1.6f : 1.f;
    m[1][1] = .83f;
    m[3][2] = z;
    return m;
}

void checkTree() {
    Source miss, final;
    miss.append(0,false);
    for (unsigned i = 0; i < 2048; ++i) final.append(1.f-float(i)/2048.f,false);
    final.append(0,true);
    const std::array sources{MeshSource{miss.vertices,miss.indices},MeshSource{final.vertices,final.indices}};
    constexpr std::array<uint8_t,4> color{255,255,255,255}, surface{128,128,255,0};
    const std::array layers{TextureLayer{{1,color},{1,surface}}};
    const std::array materials{opaque(0)};
    Model model(sources,layers,materials,0);
    auto world = model.createScene();
    const auto geometry = model.geometry();
    const auto tree = geometry.softwareGeometry();
    if (tree.depth < 7) throw std::runtime_error("Software test tree is too shallow");
    for (uint32_t i = 0; i < 256; ++i)
        world->add(0,place(2.5f-float(i)/256.f,i%2 == 0),std::array{0u});
    const auto target = world->add(1,place(0,false),std::array{0u});

    RendererOptions opts;
    opts.path = RenderPath::Visibility;
    opts.rays = RayMode::Software;
    opts.gi = GlobalIllumination::Environment;
    opts.ambient = AmbientMode::Off;
    opts.debug = DebugView::RayCoordinates;
    opts.antialiasing = AntiAliasing::Off;
    opts.validate = true;
    opts.optics = opts.multisample = opts.denoise = false;
    opts.pipelineCacheDirectory = "TrailPipelines";
    Renderer renderer(OffscreenTarget{side,side},geometry,shaders(geometry),opts);
    if (renderer.info().rays != RayMode::Software)
        throw std::runtime_error("Software traversal was not selected");
    Output file;
    View view{{0,0,3.5f},{0,0,0},fov,0};
    float worst = 0;
    for (uint32_t pass = 0; pass < 4; ++pass) {
        const float z = -.1f*float(pass);
        if (pass == 3) world->remove(target);
        else world->setTransform(target,place(z,pass == 1));
        if (!renderer.render(view,*world,file.path.c_str()))
            throw std::runtime_error("Missing software traversal result");
        const LinearCapture capture(file.path,side,side);
        for (uint32_t y = 0; y < side; ++y) {
            for (uint32_t x = 0; x < side; ++x) {
                const auto hit = capture.rgb[y*side+x];
                if (pass == 3) {
                    if (hit != glm::vec3(0)) throw std::runtime_error("Phantom software hit");
                    continue;
                }
                const float u = (2*(x+.5f)/side-1)*std::tan(fov/2);
                const float v = (1-2*(y+.5f)/side)*std::tan(fov/2);
                const float distance = 3.5f-z;
                const glm::vec3 reference{
                    distance*std::sqrt(1+u*u+v*v),
                    (2+u*distance/(pass == 1 ? -1.6f : 1.f))/6,
                    (2+v*distance/.83f)/6};
                const auto error = glm::abs(hit-reference);
                if (!glm::all(glm::lessThan(error,glm::vec3(.002f,.0006f,.0006f))))
                    throw std::runtime_error("Wrong hit after reconstructing the software traversal path");
                worst = std::max(worst,error.x);
            }
        }
    }
    std::cout << "Deep traversal, 257 instances, mesh depth " << tree.depth
              << ", 3072 hits and 1024 misses, largest distance error " << worst << std::endl;
}
} // namespace

void checkTraversal() {
    SDL_SetMainReady();
    if (!SDL_Init(0)) throw std::runtime_error(SDL_GetError());
    checkTree();
    SDL_Quit();
    if (Renderer::validationErrors()) throw std::runtime_error("Validation error on deep software traversal");
}
