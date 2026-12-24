#include <Renderer/StandardModel.hpp>
#include "LinearCapture.hpp"

#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <vector>

namespace {
using namespace cosmic;
using namespace cosmic::standard;
using glm::vec3;
using Texel = std::array<uint8_t,4>;

constexpr unsigned side = 64;
constexpr Texel white{255,255,255,255};
enum : uint32_t { rimInside = 3, rimOutside, diagonal };
constexpr std::array maps{Texel{195,128,168,0},Texel{128,202,168,0},Texel{87,188,168,0},
                          Texel{254,128,168,0},Texel{255,128,168,0},Texel{218,128,168,0}};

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
            for (uint32_t i = 0; i < (mesh ? 1u : rimInside); ++i) {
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
        // At the rim of a two-channel UNORM map the last code can be
        // just outside the unit disk. Also sweep through the view
        // horizon of a 45-degree perturbation, on both faces and UV signs.
        if (!mesh) for (float sign : {-1.f,1.f}) for (float face : {-1.f,1.f}) {
            glm::mat4 transform(1);
            transform[0].x = sign;
            world->setTransform(receiver,transform);
            const auto sample = [&](uint32_t material, float angle) {
                const auto a = glm::radians(angle);
                const vec3 eye{-sign*std::sin(a),0,face*std::cos(a)};
                View view{2.f*eye,{0,0,0},.2f,0};
                view.cut = true;
                world->setMaterial(receiver,0,material);
                if (!renderer.render(view,*world,file.path.c_str()))
                    throw std::runtime_error("Missing steep normal image");
                const LinearCapture capture(file.path,side,side);
                const auto n = 2.f*capture.rgb[32*side+32]-1.f;
                if (!(sign*n.x>.59f && face*n.z>.007f && glm::dot(n,eye)>-.004f &&
                      std::abs(glm::length(n)-1)<.003f))
                    throw std::runtime_error("Steep normal left the visible hemisphere or snapped flat");
                return n;
            };
            const auto edge = sample(rimInside,0);
            if (!(glm::length(edge-sample(rimOutside,0))<.15f))
                throw std::runtime_error("Discontinuous normal at the map boundary");
            auto prior = sample(diagonal,39);
            for (int angle = 40; angle <= 51; ++angle) {
                const auto n = sample(diagonal,float(angle));
                if (!(glm::length(n-prior)<.035f))
                    throw std::runtime_error("Discontinuous normal across the view horizon");
                prior = n;
            }
        }
        world->remove(receiver);
    }
    std::cout << (path == RenderPath::Visibility ? "Visibility" : "G-buffer")
              << " tested " << tested << " frames, worst normal error " << worst << std::endl;
}

// A chart stores the receiver in its original projection. Stretching
// a missing third dimension cannot change the albedo of an XY wall.
void checkCaptureFootprint() {
    const std::array<Vertex,4> wall{{
        {{-1,-1,0},{0,0,1},{0,0}},{{1,-1,0},{0,0,1},{1,0}},
        {{1,1,0},{0,0,1},{1,1}},{{-1,1,0},{0,0,1},{0,1}}}};
    const std::array indices{0u,1u,2u,0u,2u,3u};
    const std::array meshes{MeshSource{wall,indices},MeshSource{wall,indices}};
    std::array<uint8_t,side*side*4> paint{};
    for (unsigned i = 0; i < side*side; ++i) {
        const auto level = uint8_t(i&4 ? 235 : 35);
        std::ranges::copy(Texel{level,level,level,255},paint.data()+4*i);
    }
    const Texel normal{128,128,165,0};
    const std::array layers{TextureLayer{{side,paint},{1,normal}}};
    const std::array materials{opaque(0)};
    Model model(meshes,layers,materials,32);
    auto geometry = model.geometry();
    const std::vector<MeshPrimitive> parts{model.primitive(0),model.primitive(1)};
    geometry.deformation = std::make_shared<DeformationLayout>(
        geometry.vertices,geometry.indices,parts,std::array{1u});
    RenderScene scene({model.mesh(0),model.mesh(1)},parts,{opaque(0)},geometry.deformation,geometry.library);
    RendererOptions opts;
    opts.validate = true;
    opts.path = RenderPath::Visibility;
    opts.ambient = AmbientMode::Off;
    opts.antialiasing = AntiAliasing::Off;
    opts.gi = GlobalIllumination::SurfaceCache;
    opts.optics = false;
    opts.debug = DebugView::CacheAlbedo;
    opts.pipelineCacheDirectory = "NormalPipelines";
    Renderer renderer(OffscreenTarget{side,side},geometry,shaders(geometry),opts);
    Result file;
    View view{{0,0,4},{0,0,0},2*std::atan(.25f),0};
    view.cut = true;
    view.resetTransport = true;
    const auto read = [&] {
        if (!renderer.render(view,scene,file.path.c_str()))
            throw std::runtime_error("Missing surface-cache material image");
        return LinearCapture(file.path,side,side).rgb;
    };
    for (uint32_t mesh : {0u,1u}) {
        const auto id = scene.add(mesh,glm::mat4(1),std::array{0u});
        const auto base = read();
        float contrast = 0;
        for (size_t i = 4; i < base.size(); ++i)
            contrast += std::abs(base[i].g-base[i-4].g);
        if (!(contrast > side*side*.2f)) throw std::runtime_error("Surface chart lost the control stripes");
        for (vec3 axis : {vec3{0,0,16},vec3{5,-6,1}}) {
            glm::mat4 transform(1);
            transform[2] = glm::vec4(axis,0);
            scene.setTransform(id,transform);
            if (read()!=base) throw std::runtime_error("A perpendicular stretch changed cached albedo");
        }
        if (mesh) {
            // Compress the live pose and undo it with the instance scale.
            // Barycentrics, UVs and the final world positions all agree.
            std::array<DeformedVertex,4> pose{};
            for (size_t i = 0; i < pose.size(); ++i)
                pose[i] = {wall[i].position*vec3(.25f,.5f,1),wall[i].normal};
            glm::mat4 restore(1);
            restore[0].x = 4;
            restore[1].y = 2;
            scene.setDeformation(1,pose);
            scene.setTransform(id,restore);
            if (read()!=base) throw std::runtime_error("Compensated pose changed cached albedo");
        }
        scene.remove(id);
    }
}

// A dark object crosses the middle of the frame. The striped wall above
// it sees the same lighting throughout. Discarding all history for each
// object transform makes those stripes swim with the camera jitter.
void checkMotionDetail(RenderPath path,float scale,GlobalIllumination gi) {
    constexpr float tile=.61f;
    const std::array<Vertex,4> wall{{
        {{-1,-1,0},{0,0,1},{0,0}},{{1,-1,0},{0,0,1},{tile,0}},
        {{1,1,0},{0,0,1},{tile,tile}},{{-1,1,0},{0,0,1},{0,tile}}}};
    const std::array indices{0u,1u,2u,0u,2u,3u};
    const std::array meshes{MeshSource{wall,indices}};
    std::array<uint8_t,side*side*4> paint{}, dark{};
    for (unsigned i=0;i<side*side;++i) {
        const auto v=uint8_t(i&1 ? 235 : 92);
        std::ranges::copy(Texel{v,v,v,255},paint.data()+4*i);
        dark[4*i+3]=255;
    }
    const Texel matte{128,128,255,0}, metal{128,128,255,255};
    const std::array layers{TextureLayer{{side,paint},{1,matte}},TextureLayer{{side,dark},{1,metal}}};
    std::array table{opaque(0),opaque(1)};
    table[1].castShadow=false;
    const Model model(meshes,layers,table,0);
    const auto geometry=model.geometry();
    auto scene=model.createScene();
    scene->add(0,glm::mat4(1),std::array{0u});
    const auto actor=scene->add(0,glm::mat4(1),std::array{1u});
    RendererOptions opts;
    opts.path=path;
    opts.rays=RayMode::Off;
    opts.gi=gi;
    opts.ambient=AmbientMode::Off;
    opts.antialiasing=AntiAliasing::Temporal;
    opts.optics=opts.multisample=opts.denoise=false;
    opts.validate=true;
    opts.renderScale=scale;
    opts.pipelineCacheDirectory="NormalPipelines";
    Renderer renderer(OffscreenTarget{side,side},geometry,shaders(geometry),opts);
    auto view=View{{0,0,4},{0,0,0},2*std::atan(.25f),0};
    view.lighting.skyLux=0;
    view.lighting.ev100=14;
    view.lighting.daylight.direction={0,0,1};
    Result file;
    using Profile=std::array<double,side>;
    // Rejecting all history is a flicker control. Contrast should be
    // judged against normal accumulation with the actor standing still.
    const auto sequence=[&](bool reset,bool moving,Profile& profile) {
        view.resetTransport=reset;
        double delta=0, energy=0, subject=0, uncovered=0;
        std::vector<vec3> prior;
        for (int i=0;i<32;++i) {
            view.cut=i==0;
            glm::mat4 transform(1);
            transform[0].x=.10f;
            transform[1].y=.18f;
            const float dx=moving ? float(i-16)*.035f : 0.f;
            transform[3]={dx,0,1,1};
            scene->setTransform(actor,transform);
            if (!renderer.render(view,*scene,i>=15 ? file.path.c_str() : nullptr))
                throw std::runtime_error("Missed motion detail frame");
            if (i<15) continue;
            LinearCapture image(file.path,side,side);
            if (!prior.empty()) {
                for (int x=5;x<59;++x) {
                    const auto k=side*10+x;
                    delta+=std::abs(LinearCapture::luma(image.rgb[k]-prior[k]));
                    energy+=LinearCapture::luma(image.rgb[k]);
                    profile[x]+=LinearCapture::luma(image.rgb[k]);
                }
                const int center=32+int(std::round(dx*32/.75f));
                subject+=LinearCapture::luma(image.rgb[side*32+center]);
                uncovered+=LinearCapture::luma(image.rgb[side*32+center-8]);
            }
            prior=std::move(image.rgb);
        }
        if (!(energy>0 && uncovered>0 && subject<.1*uncovered))
            throw std::runtime_error("Moving foreground lost the dark strip or its revealed background");
        return delta/energy;
    };
    Profile fresh{}, reference{}, resolved{};
    const auto reset=sequence(true,true,fresh), tracked=sequence(false,true,resolved);
    const auto resting=sequence(false,false,reference);
    double error=0, energy=0, edges=0, detail=0;
    for (int x=6;x<59;++x) {
        energy+=reference[x];
        error+=std::abs(reference[x]-resolved[x]);
        edges+=std::abs(reference[x]-reference[x-1]);
        detail+=std::abs(resolved[x]-resolved[x-1]);
    }
    std::cout << "Moving foreground " << int(path) << " scale " << scale << " GI " << int(gi)
              << ", relative wall change " << reset << " reset, " << tracked << " tracked, "
              << resting << " stationary, mean profile drift "
              << error/energy << ", contrast ratio " << detail/edges << std::endl;
    if (!(reset>.005 && tracked<.6*reset))
        throw std::runtime_error("Moving geometry discarded the whole camera history");
    if (!(error<.12*energy && detail>.8*edges && detail<1.25*edges))
        throw std::runtime_error("Reprojection lost stationary wall detail");
}

// A remote lamp can reset light history but cannot change the footprint
// of a stationary normal map. Keep both camera and temporal phases fixed.
void checkStaticDetail() {
    constexpr float tile = 1.5f;
    const std::array<Vertex,4> wall{{
        {{-1,-1,0},{0,0,1},{0,0}},{{1,-1,0},{0,0,1},{tile,0}},
        {{1,1,0},{0,0,1},{tile,tile}},{{-1,1,0},{0,0,1},{0,tile}}}};
    const std::array indices{0u,1u,2u,0u,2u,3u};
    const std::array meshes{MeshSource{wall,indices}};
    std::array<uint8_t,side*side*4> packed{};
    for (unsigned i=0;i<side*side;++i) {
        const Texel normal{uint8_t(i&1 ? 203 : 53),128,125,255};
        std::ranges::copy(normal,packed.data()+4*i);
    }
    const std::array layers{TextureLayer{{1,white},{side,packed}}};
    const std::array materials{opaque(0)};
    Model model(meshes,layers,materials,0);
    auto scene = model.createScene();
    scene->add(0,glm::mat4(1),std::array{0u});
    const auto geometry = model.geometry();
    RendererOptions opts;
    opts.path = RenderPath::Visibility;
    opts.rays = RayMode::Off;
    opts.gi = GlobalIllumination::Environment;
    opts.ambient = AmbientMode::Off;
    opts.antialiasing = AntiAliasing::Temporal;
    opts.optics = opts.multisample = opts.denoise = false;
    opts.validate = true;
    opts.pipelineCacheDirectory = "NormalPipelines";
    Renderer renderer(OffscreenTarget{side,side},geometry,shaders(geometry),opts);
    auto render = [&](bool animate, bool independent) {
        View view{{0,0,4},{0,0,0},2*std::atan(.25f),0};
        view.lighting.skyLux = 0;
        view.lighting.ev100 = 14;
        view.lighting.daylight.direction = {0,0,1};
        // Also average independent subpixel samples with lighting reset
        // every frame. This lamp overlaps the frustum but cannot reach
        // the wall. It exercises material filtering without help from TAA.
        view.resetTransport = independent;
        PointLight lamp{independent ? vec3(0,0,3) : vec3(30,0,1),2,vec3(500),.05f};
        lamp.moving = true;
        view.lighting.points = {&lamp,1};
        Result file;
        double total = 0;
        size_t count = 0;
        for (int i=0;i<24;++i) {
            view.cut = i==0;
            if (animate) lamp.position.x += .01f;
            const bool read = independent || i==23;
            if (!renderer.render(view,*scene,read ? file.path.c_str() : nullptr))
                throw std::runtime_error("Missing material footprint frame");
            if (!read) continue;
            const LinearCapture image(file.path,side,side);
            for (const auto& rgb : image.rgb) total += LinearCapture::luma(rgb);
            count += image.rgb.size();
        }
        return total/count;
    };
    const auto held = render(false,false);
    const auto moved = render(true,false);
    const auto fresh = render(true,true);
    std::cout << "Stationary metal, remote light held " << held << ", animated " << moved
              << ", independent " << fresh << std::endl;
    if (!(held>0 && std::abs(moved/held-1)<.05 && std::abs(fresh/held-1)<.05))
        throw std::runtime_error("A distant lamp changed the stationary material filter");
}

// Subpixel highlights on a grid of curved metal samples. Vary curvature
// by column and move each highlight to a different fraction of a pixel.
// Degenerate UVs deliberately isolate geometric normal filtering.
void checkHighlights() {
    constexpr uint32_t count = 8, extent = count*16, scale = 16;
    constexpr Texel polished{128,128,21,255};
    View view{{0,0,4},{0,0,0},2*std::atan(.25f),0};
    view.cut = true;
    view.lighting.skyLux = 0;
    view.lighting.ev100 = 14;
    view.lighting.daylight.angularRadius = .0001f;
    view.lighting.daylight.direction = {0,0,1};
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    for (uint32_t j = 0; j < count; ++j) {
        for (uint32_t i = 0; i < count; ++i) {
            const vec3 center{(2*i+1.f)/count-1,(2*j+1.f)/count-1,0};
            const auto eye = glm::normalize(view.eye-center);
            const auto h = glm::normalize(eye+view.lighting.daylight.direction);
            const float slope = .05f + .04f*i;
            const float a = (float((i+j*3)%count)+.5f)/count-.5f;
            const float b = (float((i*3+j*2)%count)+.5f)/count-.5f;
            const auto first = uint32_t(vertices.size());
            for (float y : {-1.f,1.f}) {
                for (float x : {-1.f,1.f}) {
                    const auto n = glm::normalize(h+slope*vec3(x+a/8,y+b/8,0));
                    vertices.push_back({center+vec3(x,y,0)/float(count),n,{}});
                }
            }
            for (uint32_t k : {0u,1u,3u,0u,3u,2u}) indices.push_back(first+k);
        }
    }
    const std::array meshes{MeshSource{vertices,indices}};
    const std::array layers{TextureLayer{{1,white},{1,polished}}};
    const std::array materials{opaque(0)};
    Model model(meshes,layers,materials,0);
    auto world = model.createScene();
    world->add(0,glm::mat4(1),std::array{0u});
    auto geometry = model.geometry();
    const auto programs = shaders(geometry);

    auto sample = [&](uint32_t size, RenderPath path, bool temporal = false) {
        RendererOptions opts;
        opts.path = path;
        opts.rays = RayMode::Off;
        opts.gi = GlobalIllumination::Environment;
        opts.ambient = AmbientMode::Off;
        opts.antialiasing = temporal ? AntiAliasing::Temporal : AntiAliasing::Off;
        opts.optics = opts.multisample = opts.denoise = false;
        opts.validate = true;
        opts.pipelineCacheDirectory = "NormalPipelines";
        Renderer renderer(OffscreenTarget{size,size},geometry,programs,opts);
        Result file;
        auto camera = view;
        if (temporal) {
            for (int i = 0; i < 15; ++i) {
                if (!renderer.render(camera,*world)) throw std::runtime_error("Skipped metal test frame");
                camera.cut = false;
            }
        }
        if (!renderer.render(camera,*world,file.path.c_str()))
            throw std::runtime_error("Missing polished metal image");
        return LinearCapture(file.path,size,size);
    };
    const auto sharp = sample(extent*scale,RenderPath::Visibility);
    for (auto path : {RenderPath::Visibility, RenderPath::GBuffer, RenderPath::Forward, RenderPath::Automatic}) {
        const auto actual = sample(extent,path,path==RenderPath::Automatic);
        double energy = 0, target = 0, difference = 0, square = 0, norm = 0, worst = 0;
        for (uint32_t y = 0; y < extent; ++y) {
            for (uint32_t x = 0; x < extent; ++x) {
                double b = 0;
                for (uint32_t v = y*scale; v < (y+1)*scale; ++v)
                    for (uint32_t u = x*scale; u < (x+1)*scale; ++u)
                        b += LinearCapture::luma(sharp.rgb[v*sharp.width+u]);
                b /= scale*scale;
                const double a = LinearCapture::luma(actual.rgb[y*extent+x]);
                energy += a;
                target += b;
                difference += std::abs(a-b);
                square += (a-b)*(a-b);
                norm += b*b;
                worst = std::max(worst,std::abs(a-b));
            }
        }
        std::cout << "Curved metal path " << int(path) << " energy " << energy/target
                  << ", relative L1 " << difference/target << ", normalized RMS " << std::sqrt(square/norm)
                  << ", peak error " << worst << std::endl;
        const bool accumulated = path == RenderPath::Automatic;
        if (!(target > 100 && norm > 0 && std::abs(energy/target-1) < .045 &&
              difference/target < (accumulated ? .105 : .19) &&
              std::sqrt(square/norm) < (accumulated ? .10 : .16)))
            throw std::runtime_error("Subpixel highlights diverged from 256-sample integration");
    }
}

// Numerically integrate single scattering over the spherical cap. The
// conductor is white, so its Fresnel factor is one. Wet samples isolate
// the water interface over a black diffuse base.
double diskIntegral(glm::dvec3 v, const Lighting& sun, double roughness, bool wet) {
    constexpr double pi = 3.141592653589793;
    constexpr int samples = 16384;
    const auto axis = glm::normalize(glm::dvec3(sun.daylight.direction));
    const auto tangent = glm::normalize(glm::dvec3(axis.y,-axis.x,0));
    const auto bitangent = glm::cross(tangent,axis);
    const double extent = 1-std::cos(double(sun.daylight.angularRadius));
    const double a2 = std::pow(roughness,4);
    const double gv = std::sqrt(a2+(1-a2)*v.y*v.y);
    double sum = 0;
    for (int i = 0; i < samples; ++i) {
        const double c = 1-extent*(i+.5)/samples;
        const double r = std::sqrt(1-c*c), phi = i*2.399963229728653;
        const auto l = c*axis + r*std::cos(phi)*tangent + r*std::sin(phi)*bitangent;
        if (l.y<=0) continue;
        const auto h = glm::normalize(l+v);
        const double gl = std::sqrt(a2+(1-a2)*l.y*l.y);
        const double d = (a2-1)*h.y*h.y+1;
        double f = 1;
        if (wet) {
            const double cosI = glm::dot(h,v);
            const double eta = sun.film.ior;
            const double g = std::sqrt(eta*eta-1+cosI*cosI);
            const double rs = (cosI-g)/(cosI+g);
            const double rp = (cosI*eta*eta-g)/(cosI*eta*eta+g);
            f = .5*(rs*rs+rp*rp);
        }
        sum += f*l.y*a2/(d*d*(l.y*gv+v.y*gl));
    }
    return sum*sun.sunLux/(pi*(2-extent)*samples);
}

void checkSolarHighlights() {
    constexpr uint32_t size = 65;
    constexpr Texel metal{128,128,21,255};
    const std::array<Vertex,4> floor{{
        {{-4,0,4},{0,1,0},{}}, {{4,0,4},{0,1,0},{}},
        {{4,0,-4},{0,1,0},{}}, {{-4,0,-4},{0,1,0},{}}}};
    const std::array indices{0u,1u,2u,0u,2u,3u};
    const std::array meshes{MeshSource{floor,indices}};
    const std::array layers{TextureLayer{{1,white},{1,metal}}};
    const std::array materials{opaque(0,{.wettable=1})};
    Model model(meshes,layers,materials,0);
    auto world = model.createScene();
    world->add(0,glm::mat4(1),std::array{0u});
    auto geometry = model.geometry();
    RendererOptions opts;
    opts.path = RenderPath::Visibility;
    opts.rays = RayMode::Off;
    opts.gi = GlobalIllumination::Environment;
    opts.ambient = AmbientMode::Off;
    opts.antialiasing = AntiAliasing::Off;
    opts.optics = opts.multisample = opts.denoise = false;
    opts.validate = true;
    opts.pipelineCacheDirectory = "NormalPipelines";
    Renderer renderer(OffscreenTarget{size,size},geometry,shaders(geometry),opts);
    Result file;
    opts.rays = RayMode::Automatic;
    opts.gi = GlobalIllumination::Automatic;
    opts.reference = {.samplesPerFrame=8,.bounces=0};
    Renderer traced(OffscreenTarget{size,size},geometry,shaders(geometry),opts);
    for (bool wet : {false,true}) for (float cosine : {1.f,.72f,.41f}) {
        const vec3 axis{std::sqrt(1-cosine*cosine),cosine,0};
        View view{4.f*axis,{0,0,0},.2f,0};
        view.up = {0,0,-1};
        view.cut = true;
        auto& light = view.lighting;
        light.daylight.direction = {-axis.x,axis.y,0};
        light.daylight.color = vec3(1);
        light.ev100 = 14;
        light.skyLux = 0;
        light.film.coverage = wet ? 1.f : 0.f;
        light.film.roughness = .07f;
        const double rough = wet ? light.film.roughness : double(metal[2])/255.;
        for (float radius : {.00465f,.03f,.085f}) {
            light.daylight.angularRadius = radius;
            view.verticalFovRadians = std::max(.08f,3.8f*radius);
            if (!renderer.render(view,*world,file.path.c_str()))
                throw std::runtime_error("Missing solar reflection image");
            const LinearCapture frame(file.path,size,size);
            const double step = 2*std::tan(.5*view.verticalFovRadians)/size;
            const glm::dvec3 right(axis.y,-axis.x,0);
            double reference = 0, deviation = 0, peak = 0;
            for (int j = -30; j <= 30; j += 3) for (bool horizontal : {false,true}) {
                const auto along = horizontal ? right : glm::dvec3(0,0,-1);
                const auto eye = glm::normalize(glm::dvec3(axis)-step*j*along);
                const double b = diskIntegral(eye,light,rough,wet);
                const size_t pixel = int(size*size/2) + j*(horizontal ? 1 : int(size));
                const double a = LinearCapture::luma(frame.rgb[pixel])/frame.gain;
                reference += b;
                deviation += std::abs(a-b);
                if (!j) peak = std::max(peak,std::abs(a/b-1));
            }
            std::cout << "Specular " << (wet ? "water " : "metal ") << cosine << ", radius " << radius
                      << ", relative L1 " << deviation/reference << ", peak drift " << peak << std::endl;
            const double tolerance = cosine == 1 ? .008 : cosine > .5f ? .045 : .095;
            if (!(reference > 0 && deviation < tolerance*reference && peak < .01))
                throw std::runtime_error("Solar highlight diverged from the disk integral");
        }
        // Replace the infinitely distant disk with an actual spherical
        // source. Reconstruct the axis, subtended angle and illuminance
        // separately at each receiver on the plane.
        light.sunLux = 0;
        light.ev100 = 10;
        PointLight lamp{5.f*light.daylight.direction,15,vec3(2500),0};
        light.points = {&lamp,1};
        for (auto *host : {&renderer,&traced}) for (float radius : {.03f,.12f,.25f}) {
            lamp.sourceRadius = 5.f*std::sin(radius);
            view.verticalFovRadians = std::min(.58f,2.1f*radius);
            if (!host->render(view,*world,file.path.c_str()))
                throw std::runtime_error("Missing spherical reflection image");
            const LinearCapture frame(file.path,size,size);
            const double step = 2*std::tan(.5*view.verticalFovRadians)/size;
            const glm::dvec3 right(axis.y,-axis.x,0), camera=4.*glm::dvec3(axis);
            auto integrate = [&](glm::dvec3 offset) {
                const auto v = glm::normalize(glm::dvec3(axis)-step*offset);
                const auto p = camera-v*(camera.y/v.y);
                const auto delta = glm::dvec3(lamp.position)-p;
                auto source = light;
                source.daylight.direction = vec3(glm::normalize(delta));
                source.daylight.angularRadius = float(std::asin(lamp.sourceRadius/glm::length(delta)));
                source.sunLux = float(lamp.intensity.x/glm::dot(delta,delta));
                return diskIntegral(v,source,rough,wet);
            };
            double reference = 0, deviation = 0, peak = 0;
            for (int j = -30; j <= 30; j += 3) for (bool horizontal : {false,true}) {
                const double b = integrate(horizontal ? double(j)*right : glm::dvec3(0,0,j));
                const size_t pixel = int(size*size/2) + j*(horizontal ? 1 : int(size));
                const double a = LinearCapture::luma(frame.rgb[pixel])/frame.gain;
                reference += b;
                deviation += std::abs(a-b);
                if (!j) peak = std::max(peak,std::abs(a/b-1));
            }
            std::cout << "Spherical " << int(host->info().rays) << " " << (wet ? "water " : "metal ") << cosine << ", radius " << radius
                      << ", relative L1 " << deviation/reference << ", peak drift " << peak << std::endl;
            const double tolerance = cosine > .9f ? .02 : cosine > .6f ? .06 : .15;
            if (!(reference > 0 && deviation < tolerance*reference && peak < .012))
                throw std::runtime_error("Spherical reflection diverged from the disk integral");

            // A sphere has no physical mesh for a continuing ray to hit.
            // Test the explicit direct estimate alone on a polished patch,
            // including the last allowed vertex with no continuation.
            if (host != &traced || !traced.canPathTrace() || radius < .1f) continue;
            std::array<double,49> target;
            for (int y=-3; y<=3; ++y) for (int x=-3; x<=3; ++x)
                target[(y+3)*7+x+3] = integrate(double(x)*right+glm::dvec3(0,0,y));
            traced.setPathTracing(true);
            auto shot = view;
            for (int batch=1; batch<=16; ++batch) {
                shot.cut = batch == 1;
                const bool capture = batch==1 || batch==16;
                if (!traced.render(shot,*world,capture ? file.path.c_str() : nullptr))
                    throw std::runtime_error("Missing direct path estimate");
                if (!capture) continue;
                const LinearCapture paths(file.path,size,size);
                double sum=0, expected=0, squared=0, error=0;
                for (int y=-3; y<=3; ++y) for (int x=-3; x<=3; ++x) {
                    const double b = target[(y+3)*7+x+3];
                    const size_t pixel = int(size*size/2) + x + y*int(size);
                    const double a = LinearCapture::luma(paths.rgb[pixel])/paths.gain;
                    sum += a;
                    expected += b;
                    squared += b*b;
                    error += (a-b)*(a-b);
                }
                std::cout << "Sphere paths " << 8*batch << " spp " << (wet ? "water " : "metal ") << cosine
                          << ", radius " << radius << ", brightness " << sum/expected
                          << ", RMS " << std::sqrt(error/squared) << std::endl;
                const double rmsLimit = batch==1 ? .10 : .015;
                const double meanLimit = batch==1 ? .04 : .005;
                if (!(expected>0 && std::abs(sum/expected-1)<meanLimit && error<rmsLimit*rmsLimit*squared))
                    throw std::runtime_error("Analytic lamp sampling lost the specular peak");
            }
            traced.setPathTracing(false);
        }
    }
}
// Looking down at a surface from the reflected eye must agree with
// seeing it in a pane. A strongly absorbing slab isolates the first
// reflection, whose Fresnel factor we compute independently per pixel.
void checkPaneLighting() {
    const std::array<Vertex,4> floor{{
        {{-4,-1,4},{0,1,0},{}},{{4,-1,4},{0,1,0},{}},
        {{4,-1,-4},{0,1,0},{}},{{-4,-1,-4},{0,1,0},{}}}};
    const std::array<Vertex,4> mirror{{
        {{-1,-.6f,-.8f},{0,-.8f,.6f},{}},{{1,-.6f,-.8f},{0,-.8f,.6f},{}},
        {{1,.6f,.8f},{0,-.8f,.6f},{}},{{-1,.6f,.8f},{0,-.8f,.6f},{}}}};
    const std::array indices{0u,1u,2u,0u,2u,3u};
    const std::array meshes{MeshSource{floor,indices},MeshSource{mirror,indices}};
    constexpr Texel color{217,171,105,255}, surface{128,128,154,0}, leaf{128,128,154,130};
    const std::array layers{TextureLayer{{1,color},{1,surface}},TextureLayer{{1,color},{1,leaf}}};
    const std::array materials{glass(0,{2,.1f,600}),opaque(0),textile(0,{.85f}),foliage(1),
                               opaque(0,{.wettable = 1})};
    Model model(meshes,layers,materials,0);
    const auto geometry = model.geometry();
    const auto programs = shaders(geometry);
    RendererOptions opts;
    opts.path = RenderPath::Visibility;
    opts.gi = GlobalIllumination::Environment;
    opts.optics = false;
    opts.ambient = AmbientMode::Off;
    opts.antialiasing = AntiAliasing::Off;
    opts.validate = true;
    opts.pipelineCacheDirectory = "NormalPipelines";
    Result capture;
    constexpr float fov = .48f;
    const double scale = std::tan(.5*fov)/side;
    bool matched = true;
    for (auto mode : {RayMode::Automatic,RayMode::Software}) {
        opts.rays = mode;
        Renderer renderer(OffscreenTarget{side,side},geometry,programs,opts);
        for (uint32_t m = 1; m < materials.size(); ++m) {
            auto scene = model.createScene();
            scene->add(0,glm::mat4(1),std::array{m});
            const auto render = [&](vec3 eye) {
                View view{eye,{0,0,0},fov};
                view.lighting.sunLux = 0;
                view.lighting.film.coverage = 1;
                view.lighting.film.absorption = {400,800,1200};
                view.cut = true;
                if (!renderer.render(view,*scene,capture.path.c_str()))
                    throw std::runtime_error("Missing glass reflection capture");
                return LinearCapture(capture.path,side,side);
            };
            // Reflect (0,0,2) across the plane with normal (0,-.8,.6).
            const auto direct = render({0,1.92f,.56f});
            scene->add(1,glm::mat4(1),std::array{0u});
            const auto reflected = render({0,0,2});
            double sum = 0, error = 0;
            for (unsigned y = side/4; y < 3*side/4; ++y) {
                for (unsigned x = side/4; x < 3*side/4; ++x) {
                    const double u = (2.*x+1-side)*scale, v = (side-1.-2*y)*scale;
                    const double a = (.6+.8*v)/std::sqrt(1+u*u+v*v);
                    const double b = std::sqrt(1-(1-a*a)/4);
                    const double rs = (a-2*b)/(a+2*b), rp = (b-2*a)/(b+2*a);
                    // The mirror reverses the vertical image axis.
                    for (int c = 0; c < 3; ++c) {
                        const double target = .5*(rs*rs+rp*rp)*direct.rgb[(side-1-y)*side+x][c];
                        sum += target;
                        error += std::abs(target-reflected.rgb[y*side+x][c]);
                    }
                }
            }
            std::cout << "Pane " << (mode == RayMode::Automatic ? "auto " : "software ")
                      << std::array{"glass","dry","cloth","leaf","wet"}[m] << " relative error " << error/sum << std::endl;
            matched &= sum > 0 && error < .01*sum;
        }
    }
    if (!matched) throw std::runtime_error("Pane reflection disagrees with the reflected eye");
}

} // namespace

void checkNormalFrames() {
    SDL_SetMainReady();
    if (!SDL_Init(0)) throw std::runtime_error(SDL_GetError());
    checkFrames(RenderPath::Visibility);
    checkFrames(RenderPath::GBuffer);
    checkCaptureFootprint();
    checkMotionDetail(RenderPath::Visibility,1.f,GlobalIllumination::Environment);
    checkMotionDetail(RenderPath::GBuffer,.67f,GlobalIllumination::Environment);
    checkMotionDetail(RenderPath::Visibility,1.f,GlobalIllumination::Volume);
    checkStaticDetail();
    checkHighlights();
    checkSolarHighlights();
    checkPaneLighting();
    SDL_Quit();
    if (Renderer::validationErrors()) throw std::runtime_error("Validation error on normal frames");
}
