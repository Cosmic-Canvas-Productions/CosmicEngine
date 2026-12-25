#include <Renderer/Camera.hpp>
#include <Renderer/Emitters.hpp>
#include <Renderer/StandardModel.hpp>
#include "LinearCapture.hpp"

#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <numbers>

namespace {
using namespace cosmic;
using namespace cosmic::standard;
namespace fs = std::filesystem;
constexpr uint32_t width = 192, height = 128;
constexpr float pitch = .002f;
constexpr float radius = .75f;
constexpr float eye = 1.2f;
constexpr float radiance = 1.2f * 256;

struct Capture {
    std::string path = (fs::temp_directory_path()/("cosmic-panel-"+
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".exr")).string();
    ~Capture() { std::error_code ec; fs::remove(path,ec); }
};

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

// A white wall at z = 0 and a panel on x = 0 extending from z = 0
// to radius. Every camera ray sees the wall. The panel subtends almost
// half the projected hemisphere at the seam, even a millimeter away.
// Integrate x*z/(x*x + y*y + z*z)^2 first over z and then over y.
// Unit-albedo rough white is close to Lambertian at these view angles.
double projected(double x, double y, double depth = radius) {
    const auto integral = [=](double d) {
        return (std::atan((radius-y)/d)+std::atan((radius+y)/d))/d;
    };
    return .5*x*(integral(x)-integral(std::hypot(x,depth)))/std::numbers::pi;
}

void measure(const LinearCapture& image, bool reverse, bool lit, bool mirror) {
    double sum = 0, target = 0, back = 0, peak = 0, worst = 0;
    for (uint32_t j = 0; j < width/2; ++j) {
        const auto x = reverse ? width/2-1-j : width/2+j;
        double column = 0, expected = 0;
        for (uint32_t y = 0; y < height; ++y) {
            const auto offset = size_t(y)*width;
            double a = LinearCapture::luma(image.rgb[offset+x]);
            double b = LinearCapture::luma(image.rgb[offset+width-1-x]);
            require(std::isfinite(a) && std::isfinite(b) && a >= 0 && b >= 0,"Invalid mesh irradiance");
            peak = std::max({peak,a,b});
            back += b;
            column += a;
            expected += mirror ? 1 : projected((j+.5)*pitch,(y+.5-height/2)*pitch);
        }
        sum += column;
        target += expected;
        worst = std::max(worst,std::abs(column/expected-1));
    }
    std::cout << (mirror ? "Mirror " : lit ? "Panel " : "Disabled panel ") << (reverse ? "reversed" : "front") << " spp " << image.samples
              << ", energy ratio " << sum/target << ", worst column " << worst
              << ", reverse energy " << back/target << ", peak " << peak << std::endl;
    if (lit) {
        require(std::abs(sum/target-1) < .055 && worst < .16,"Panel illumination changed with distance");
        require(back < target*.0001 && peak < 1.2,"Unbounded or backfacing mesh emission");
    } else require(peak < .0001,"Disabled panel still emits");
}

// A strip on edge subtends only a small fraction of the hemisphere
// despite being inside the near field of the emitter's bounding sphere.
// Check every pixel independently so that bright isolated samples cannot
// cancel out the dark ones.
void measureStrip(const LinearCapture& image, bool reverse, float depth) {
    double sum = 0, target = 0, variance = 0, peak = 0;
    uint32_t count = 0, dark = 0;
    for (uint32_t j = 20; j < width/2; ++j) {
        const auto x = reverse ? width/2-1-j : width/2+j;
        for (uint32_t y = 0; y < height; ++y) {
            double value = LinearCapture::luma(image.rgb[size_t(y)*width+x]);
            double expected = projected((j+.5)*pitch,(y+.5-height/2)*pitch,depth);
            require(std::isfinite(value) && value >= 0,"Invalid strip irradiance");
            sum += value;
            target += expected;
            const auto ratio = value/expected;
            variance += (ratio-1)*(ratio-1);
            peak = std::max(peak,ratio);
            dark += ratio < .1;
            ++count;
        }
    }
    const auto rms = std::sqrt(variance/count);
    std::cout << "Strip " << (reverse ? "reversed" : "front") << ", energy ratio " << sum/target
              << ", relative RMS " << rms << ", peak ratio " << peak << ", dark " << dark
              << "/" << count << std::endl;
    require(std::abs(sum/target-1) < .09 && rms < .14 && peak < 1.6 && !dark,
            "Sparse or unstable illumination from a thin emitter");
}

void panel(RayMode mode, uint32_t divisions = 1, uint32_t columns = 0) {
    const std::array<Vertex,4> wall{{
        {{-1,-1,0},{0,0,1},{0,0}},{{1,-1,0},{0,0,1},{1,0}},
        {{1,1,0},{0,0,1},{1,1}},{{-1,1,0},{0,0,1},{0,1}}}};
    std::vector<Vertex> lamp;
    std::vector<uint32_t> faces;
    if (!columns) columns = divisions;
    const auto stride = columns+1;
    for (uint32_t j = 0; j <= divisions; ++j) {
        for (uint32_t i = 0; i <= columns; ++i) {
            const float u = float(i)/columns, v = float(j)/divisions;
            lamp.push_back({{0,(2*u-1)*radius,v*radius},{1,0,0},{u,v}});
            if (i < columns && j < divisions) {
                const auto k = j*stride+i;
                faces.insert(faces.end(),{k,k+1,k+stride+1,k,k+stride+1,k+stride});
            }
        }
    }
    const std::array<uint32_t,6> indices{0,1,2,0,2,3};
    const std::array sources{MeshSource{wall,indices},MeshSource{lamp,faces}};
    const std::array<uint8_t,4> color{255,255,255,255};
    const std::array<uint8_t,4> surface{128,128,255,0};
    // A tilted smooth conductor reflects the panel across the whole
    // lit half. It should approach unit radiance even for tiny facets.
    const std::array<uint8_t,4> left{64,128,20,255}, right{191,128,20,255};
    const std::array layers{TextureLayer{{1,color},{1,surface}},TextureLayer{{1,color},{1,left}},
                            TextureLayer{{1,color},{1,right}}};
    const std::array materials{opaque(0),meshEmitter(0),opaque(1),opaque(2)};
    Model model(sources,layers,materials,0);
    auto world = model.createScene();
    const auto receiver = world->add(0,glm::mat4(1),std::array{0u});
    const auto source = world->add(1,glm::mat4(1),std::array{1u});
    EmitterGeometry emitters;
    emitters.add(1,{0,uint32_t(faces.size())},lamp,faces);
    auto geometry = model.geometry();
    auto programs = shaders(geometry);
    RendererOptions opts;
    opts.path = RenderPath::Visibility;
    opts.rays = mode;
    opts.gi = GlobalIllumination::Environment;
    opts.ambient = AmbientMode::Off;
    opts.antialiasing = AntiAliasing::Off;
    opts.optics = opts.multisample = opts.denoise = false;
    opts.validate = true;
    // Exercise both the complementary BSDF sample and a terminal
    // vertex, which has to estimate all direct illumination by itself.
    opts.reference = {8,mode == RayMode::Software ? 0u : 1u,239};
    opts.pipelineCacheDirectory = "PanelPipelines";
    Renderer renderer(OffscreenTarget{width,height},geometry,programs,opts);
    if (renderer.info().rays == RayMode::Off && mode != RayMode::Off) return;
    std::cout << "Panel triangles " << faces.size()/3 << " rays " << int(renderer.info().rays) << std::endl;
    auto view = View{{0,0,eye},{0,0,0},2*std::atan(.5f*height*pitch/eye),0};
    view.lighting.sunLux = view.lighting.skyLux = 0;
    view.lighting.ev100 = 8;
    Capture file;
    for (bool reverse : {false,true}) {
        glm::mat4 transform(1);
        if (reverse) transform[1][1] = -1;
        world->setMaterial(receiver,0,0);
        world->setTransform(source,transform);
        auto rig = emitters.build(*world,glm::vec3(.5f*radius*radius*radiance),4);
        require(rig.sources.size() == 1,"Missing test panel");
        // Put the reversed panel in the high word of a second page.
        if (reverse) rig.sources.insert(rig.sources.begin(),127,PointLight{{0,0,1},2,glm::vec3(0),.05f});
        rig.bind(view.lighting);
        auto render = [&](unsigned frames, bool lit, bool mirror = false) {
            for (unsigned i = 0; i < frames; ++i) {
                view.cut = i == 0;
                require(renderer.render(view,*world,i+1 == frames ? file.path.c_str() : nullptr),
                        "Near emitter capture failed");
            }
            measure({file.path,width,height},reverse,lit,mirror);
        };
        render(1,true);
        world->setMaterial(receiver,0,reverse ? 3 : 2);
        render(mode == RayMode::Off ? 1 : 8,true,true);
        if (renderer.canPathTrace()) {
            renderer.setPathTracing(true);
            render(8,true,true);
            world->setMaterial(receiver,0,0);
            render(8,true);
            renderer.setPathTracing(false);
        }
        if (mode != RayMode::Off) {
            world->setMaterial(receiver,0,0);
            constexpr float factor = 1.f/32;
            transform[2][2] = factor;
            world->setTransform(source,transform);
            rig = emitters.build(*world,glm::vec3(.5f*radius*radius*radiance*factor),4);
            rig.bind(view.lighting);
            view.cut = true;
            require(renderer.render(view,*world,file.path.c_str()),"Strip capture failed");
            measureStrip({file.path,width,height},reverse,radius*factor);
        }
        rig.sources.back().intensity = {};
        render(1,false);
    }
}

// The first pane reflects the panel behind the camera. The second sees
// the same source through the first, with repeated internal reflections
// between the two sheets. Sum these round trips analytically at normal
// incidence and measure per-pixel error with no temporal accumulation.
void glassReflection(RayMode mode) {
    const std::array<Vertex,4> quad{{
        {{-1,-1,0},{0,0,1},{0,0}},{{1,-1,0},{0,0,1},{1,0}},
        {{1,1,0},{0,0,1},{1,1}},{{-1,1,0},{0,0,1},{0,1}}}};
    const std::array<uint32_t,6> indices{0,1,2,0,2,3};
    const std::array sources{MeshSource{quad,indices}};
    const std::array<uint8_t,4> color{255,255,255,255}, surface{128,128,255,0};
    const std::array layers{TextureLayer{{1,color},{1,surface}}};
    const std::array materials{glass(0,{1.5f,0,0}),meshEmitter(0),glass(0,{1.f,0,0})};
    Model model(sources,layers,materials,0);
    auto world = model.createScene();
    glm::mat4 transform(1);
    world->add(0,transform,std::array{0u});
    transform[3].z = .15f;
    world->add(0,transform,std::array{0u});
    transform[0].x = -1;
    transform[3].z = 2;
    world->add(0,transform,std::array{1u});
    EmitterGeometry emitters;
    emitters.add(0,{0,6},quad,indices);
    auto rig = emitters.build(*world,glm::vec3(radiance),8);
    auto geometry = model.geometry();
    RendererOptions opts;
    opts.path = RenderPath::Visibility;
    opts.rays = mode;
    opts.gi = GlobalIllumination::Environment;
    opts.ambient = AmbientMode::Off;
    opts.antialiasing = AntiAliasing::Off;
    opts.optics = opts.multisample = opts.denoise = false;
    opts.validate = true;
    opts.pipelineCacheDirectory = "PanelPipelines";
    Renderer renderer(OffscreenTarget{width,height},geometry,shaders(geometry),opts);
    if (renderer.info().rays == RayMode::Off) return;
    auto view = View{{0,0,eye},{0,0,0},.08f,0};
    view.lighting.sunLux = view.lighting.skyLux = 0;
    view.lighting.ev100 = 8;
    rig.bind(view.lighting);
    Capture file;
    require(renderer.render(view,*world,file.path.c_str()),"Double pane capture failed");
    LinearCapture image(file.path,width,height);
    constexpr double r = 2*.04/(1+.04), t = 1-r;
    constexpr double expected = r + t*t*r/(1-r*r);
    double sum = 0, variance = 0, peak = 0;
    for (auto rgb : image.rgb) {
        double ratio = LinearCapture::luma(rgb)/expected;
        require(std::isfinite(ratio) && ratio >= 0,"Invalid double pane radiance");
        sum += ratio;
        variance += (ratio-1)*(ratio-1);
        peak = std::max(peak,std::abs(ratio-1));
    }
    const auto energy = sum/image.rgb.size(), rms = std::sqrt(variance/image.rgb.size());
    std::cout << "Double pane rays " << int(renderer.info().rays) << ", energy ratio " << energy
              << ", relative RMS " << rms << ", worst pixel " << peak << std::endl;
    require(std::abs(energy-1) < .004 && rms < .005 && peak < .02,
            "Unstable double reflection or a missed shared edge");

    if (!renderer.canPathTrace()) return;
    // A front-facing luminous card fills the frustum. Its corners can be
    // further than 150 m from the eye while still inside the far plane.
    // Passing through a clear pane must not restart that clip interval.
    auto clip = [&](float distance, bool pane) {
        auto scene = model.createScene();
        glm::mat4 scale(1);
        const float side=.55f*distance;
        scale[0].x=scale[1].y=side;
        scale[3].z=-distance;
        scene->add(0,scale,std::array{1u});
        if (pane) {
            scale[3].z=-31;
            scene->add(0,scale,std::array{2u});
        }
        auto lights=emitters.build(*scene,glm::vec3(1.2f*side*side),140);
        auto camera=View{{0,0,0},{0,0,-1},.6f,0};
        camera.cut=true;
        camera.lighting.sunLux=camera.lighting.skyLux=camera.lighting.ev100=0;
        lights.bind(camera.lighting);
        const bool inside=distance>CameraFrame::nearPlane && distance<CameraFrame::farPlane;
        double worst=0;
        for (bool reference : {false,true}) {
            renderer.setPathTracing(reference);
            require(renderer.render(camera,*scene,file.path.c_str()),"Clip plane capture failed");
            LinearCapture frame(file.path,width,height);
            for (auto pixel : frame.rgb) {
                const auto y=LinearCapture::luma(pixel);
                require(std::isfinite(y),"Invalid clip plane radiance");
                worst=std::max(worst,std::abs(double(y)-double(inside)));
            }
        }
        std::cout << "Panel depth " << distance << ", pane " << pane << ", worst error " << worst << std::endl;
        require(worst<.005,"Camera rays disagree with raster clip planes");
    };
    clip(145,false);
    clip(151,false);
    clip(151,true);
    clip(.047f,false);
}
// A transparent edge has no motion vector. Move it one raster sample over
// a uniformly emitting wall, where only the foreground can change the color.
void movingPane(RayMode mode, float scale) {
    const std::array<Vertex,4> quad{{
        {{-1,-1,0},{0,0,1},{0,0}},{{1,-1,0},{0,0,1},{1,0}},
        {{1,1,0},{0,0,1},{1,1}},{{-1,1,0},{0,0,1},{0,1}}}};
    const std::array<uint32_t,6> indices{0,1,2,0,2,3};
    const std::array sources{MeshSource{quad,indices}};
    const std::array<uint8_t,4> color{255,255,255,255}, surface{128,128,255,0};
    const std::array layers{TextureLayer{{1,color},{1,surface}}};
    const std::array materials{glass(0,{1,.01f,100*std::log(2.f)}),meshEmitter(0),opaque(0)};
    Model model(sources,layers,materials,4);
    auto world=model.createScene();
    world->add(0,glm::mat4(1),std::array{1u});
    glm::mat4 offscreen(1);
    offscreen[3].x=4;
    world->add(0,offscreen,std::array{2u});
    const auto at=[](float right) {
        glm::mat4 m(1);
        m[0].x=m[1].y=24*pitch;
        m[3]={pitch*(right-24),0,eye-1,1};
        return m;
    };
    const auto pane=world->add(0,at(0),std::array{0u});
    const auto outside=world->add(0,at(210),std::array{0u});
    // A separate stationary subpixel edge should keep its old coverage.
    world->add(0,at(80.5f),std::array{0u});
    EmitterGeometry emitters;
    emitters.add(0,{0,6},quad,indices);
    auto rig=emitters.build(*world,glm::vec3(radiance),8);
    auto geometry=model.geometry();
    RendererOptions opts;
    opts.path=RenderPath::Visibility;
    opts.rays=mode;
    opts.gi=GlobalIllumination::SurfaceCache;
    opts.ambient=AmbientMode::Off;
    opts.antialiasing=AntiAliasing::Temporal;
    opts.optics=opts.multisample=false;
    opts.validate=true;
    opts.renderScale=scale;
    opts.pipelineCacheDirectory="PanelPipelines";
    Renderer renderer(OffscreenTarget{width,height},geometry,shaders(geometry),opts);
    if (renderer.info().rays==RayMode::Off) return;
    auto view=View{{0,0,eye},{0,0,0},2*std::atan(.5f*height*pitch),0};
    view.lighting.sunLux=view.lighting.skyLux=0;
    view.lighting.ev100=8;
    rig.bind(view.lighting);
    Capture file;
    const auto capture=[&](unsigned steps) {
        for (unsigned i=0;i<steps;++i)
            require(renderer.render(view,*world,i+1==steps ? file.path.c_str() : nullptr),"Missing moving glass frame");
        return LinearCapture(file.path,width,height);
    };
    const auto sample=[](const LinearCapture& image,unsigned x) {
        double y=0;
        for (unsigned row=height/2-8;row<height/2+8;++row)
            y+=LinearCapture::luma(image.rgb[row*width+width/2+x]);
        return y/16;
    };
    const unsigned step=scale==1 ? 1u : 3u;
    const auto open=capture(32);
    world->setTransform(pane,at(float(step)));
    world->setTransform(outside,at(212));
    const auto entering=capture(1);
    const auto closed=capture(31);
    world->setTransform(pane,at(0));
    world->setTransform(outside,at(210));
    const auto leaving=capture(1);
    const auto x=step/2;
    std::cout << "Moving glass " << int(mode) << " at " << scale << ", open " << sample(open,x)
              << ", entering " << sample(entering,x) << ", closed " << sample(closed,x)
              << ", leaving " << sample(leaving,x) << ", distant " << sample(open,80)
              << " to " << sample(entering,80) << std::endl;
    require(std::abs(sample(open,x)-1)<.06 && std::abs(sample(closed,x)-.5)<.06,
            "Incorrect steady glass transmission");
    require(std::abs(sample(entering,x)-sample(closed,x))<.12 &&
            std::abs(sample(leaving,x)-sample(open,x))<.12,"Moving glass retained the background color");
    if (scale==1)
        require(std::abs(sample(open,80)-sample(entering,80))<.08,"Glass motion reset a separate edge");
}

} // namespace

void checkNearEmitters() {
    SDL_SetMainReady();
    if (!SDL_Init(0)) throw std::runtime_error(SDL_GetError());
    panel(RayMode::Automatic);
    panel(RayMode::Software,1,6);
    panel(RayMode::Off,8);
    panel(RayMode::Off,24);
    glassReflection(RayMode::Automatic);
    glassReflection(RayMode::Software);
    for (auto mode : {RayMode::Automatic,RayMode::Software}) {
        movingPane(mode,1);
        movingPane(mode,2.f/3);
    }
    SDL_Quit();
    require(Renderer::validationErrors() == 0,"Vulkan errors while rendering near emitters");
}
