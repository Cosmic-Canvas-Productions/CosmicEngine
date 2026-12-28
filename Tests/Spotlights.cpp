#include <Assets/Environment.hpp>
#include <Renderer/Lighting.hpp>
#include <Renderer/StandardModel.hpp>
#include "LinearCapture.hpp"

#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <glm/ext/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <string_view>
#include <vector>

namespace {
using namespace cosmic;
using namespace cosmic::standard;
namespace fs = std::filesystem;
constexpr uint32_t side = 193;
constexpr uint32_t center = side/2;
constexpr OffscreenTarget target{side,side};

struct Capture {
    std::string path = (fs::temp_directory_path()/("cosmic-spot-"+
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".exr")).string();
    ~Capture() { std::error_code ec; fs::remove(path,ec); }
};

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

Model card(bool projected=false,bool backgroundOnly=false) {
    const std::array<Vertex,4> vertices{{
        {{-2,-2,0},{0,0,1},{0,0}},{{2,-2,0},{0,0,1},{1,0}},
        {{2,2,0},{0,0,1},{1,1}},{{-2,2,0},{0,0,1},{0,1}}}};
    const std::array<uint32_t,6> indices{0,1,2,0,2,3};
    const std::array sources{MeshSource{vertices,indices}};
    const std::array<uint8_t,4> color{190,190,190,255};
    const std::array<uint8_t,4> surface{128,128,220,0};
    const std::array layers{TextureLayer{{1,color},{1,surface}}};
    const std::array table{opaque(0)};
    if (!projected) return {sources,layers,table,12};
    // Keep the working layer deliberately neutral. Only a native image
    // fetch can produce the expected quadrant colors and half-alpha.
    auto native=std::make_shared<NativeTextures>();
    native->layers.resize(2);
    auto& filter=native->layers[1];
    filter.active=filter.alpha=true;
    filter.images[0]=1;
    native->images.push_back({8192,17,true,[](std::span<uint8_t> rgba) {
        size_t at{};
        for (unsigned w=8192,h=17;w||h;w>>=1,h>>=1) {
            for (unsigned y=0;y<std::max(1u,h);++y) for (unsigned x=0;x<std::max(1u,w);++x) {
                const bool right=x>=w/2, bottom=y>=h/2;
                rgba[at++]=uint8_t((right!=bottom)*255);
                rgba[at++]=uint8_t((!bottom)*255);
                rgba[at++]=uint8_t(right*255);
                rgba[at++]=right && !bottom ? uint8_t(128) : uint8_t(255);
            }
        }
        require(at==rgba.size(),"Wrong projected texture mip size");
    }});
    const std::array projectedLayers{layers[0],layers[0]};
    const std::array projectedTable{opaque(0),opaque(1)};
    return {std::span(sources).first(backgroundOnly ? 0 : sources.size()),projectedLayers,projectedTable,
            12,{},TexturePlan{0,{},native}};
}

LinearCapture expose(Renderer& renderer, RenderScene& world, View view, unsigned frames) {
    Capture capture;
    for (unsigned i = 0; i < frames; ++i) {
        view.cut = i == 0;
        require(renderer.render(view,world,i+1 == frames ? capture.path.c_str() : nullptr),
                "Offscreen spotlight capture failed");
    }
    return {capture.path,side,side};
}

// Two coplanar surfaces deliberately make depth and normal tests
// inconclusive. A glow has no lighting sample to lend. A red diffuse
// surface cannot lend its already shaded lamp color to a green one.
void checkLightEdges(RayMode mode,unsigned workers,bool persist) {
    const std::array<Vertex,4> vertices{{
        {{-2,-2,0},{0,0,1},{0,0}},{{2,-2,0},{0,0,1},{1,0}},
        {{2,2,0},{0,0,1},{1,1}},{{-2,2,0},{0,0,1},{0,1}}}};
    const std::array indices{0u,1u,2u,0u,2u,3u};
    const std::array sources{MeshSource{vertices,indices}};
    using Color=std::array<uint8_t,4>;
    constexpr Color red{255,0,0,255}, green{0,148,0,255}, surface{128,128,255,0};
    const std::array layers{TextureLayer{{1,red},{1,surface}},TextureLayer{{1,green},{1,surface}}};
    std::array table{opaque(0),opaque(1),opaque(0)};
    table[2].parameters.y=2;
    const Model model(sources,layers,table,12);
    auto world=model.createScene();
    const auto geometry=model.geometry();
    const auto half=[](float x) {
        glm::mat4 m(1);
        m[3].x=x-1.f/side;
        return m;
    };
    world->add(0,half(-2),std::array{0u});
    const auto right=world->add(0,half(2),std::array{1u});
    RendererOptions opts;
    opts.rays=mode;
    opts.gather=mode==RayMode::Software ? GatherMode::Fragment : GatherMode::Automatic;
    opts.path=RenderPath::Visibility;
    opts.gi=GlobalIllumination::SurfaceCache;
    opts.validate=true;
    opts.denoise=true;
    opts.ambient=AmbientMode::Off;
    opts.antialiasing=AntiAliasing::Off;
    opts.multisample=opts.optics=false;
    opts.pipelineWorkers=workers;
    if (persist) opts.pipelineCacheDirectory="SpotlightPipelines";
    Renderer renderer(target,geometry,shaders(geometry),opts);
    auto view=View{{0,0,4},{0,0,0},2*std::atan(.5f),0};
    PointLight lamp{{0,0,3},12.f,glm::vec3(3000),.005f};
    view.lighting.points={&lamp,1};
    view.lighting.sunLux=view.lighting.skyLux=0;
    view.lighting.emissionScale=0;
    view.lighting.ev100=8;
    Capture file;
    bool valid=true;
    // The boundary stays between the same two pixels through a
    // half-pixel camera move, so temporal color leakage is visible too.
    for (int i=0;i<18;++i) {
        view.cut=i==0;
        if (i==17) view.eye.x=view.target.x=2.f/side;
        const bool measure=i==0 || i>=16;
        require(renderer.render(view,*world,measure ? file.path.c_str() : nullptr),"Missing color edge");
        if (!measure) continue;
        const LinearCapture image(file.path,side,side);
        const auto mean=[&](int x) {
            glm::dvec3 value{};
            for (unsigned row=48;row<=144;++row) value+=image.rgb[int(side*row+center)+x];
            return value/97.;
        };
        auto a=mean(-1),b=mean(0),left=mean(-8),rightColor=mean(7);
        double spill=std::max((a.g-left.g)/rightColor.g,(b.r-rightColor.r)/left.r);
        std::cout << "Lamp edge " << int(mode) << " phase " << i << " spill " << spill
                  << ", edge red " << a.r/left.r << " green " << b.g/rightColor.g << std::endl;
        valid &= left.r>0 && rightColor.g>0 && spill<.025 && a.r>.95*left.r && b.g>.95*rightColor.g;
    }

    view.eye.x=view.target.x=0;
    view.lighting.points={};
    view.lighting.skyLux=500;
    world->setMaterial(right,0,2);
    for (unsigned frames : {1u,20u}) {
        const auto image=expose(renderer,*world,view,frames);
        double edge=0,interior=0;
        for (unsigned row=48;row<=144;++row) {
            edge+=image.rgb[side*row+center-1].r;
            interior+=image.rgb[side*row+center-36].r;
        }
        std::cout << "Glow edge " << int(mode) << " frames " << frames
                  << ", wall ratio " << edge/interior << std::endl;
        valid &= interior>0 && std::abs(edge/interior-1)<.06;
    }
    require(valid,"Filtered lighting crossed the material boundary");
}

// A square opening outside the emitter's volume, just beyond the
// nearest point of the sphere. The sampled rays to its rim still cross
// the screen. Integrate the projected opening with a separate CPU rule.
void sphereOcclusion(RayMode mode, unsigned workers, bool persist) {
    constexpr float aperture = .45f, height = 1.1f;
    constexpr int steps = 192;
    constexpr double spacing = 2.*aperture/steps;
    double expected = 0;
    for (int j = 0; j < steps; ++j) for (int i = 0; i < steps; ++i) {
        const double x = (i+.5)*spacing-aperture, y = (j+.5)*spacing-aperture;
        const double z2 = double(height)*height;
        const double distance2 = x*x+y*y+z2;
        if (x*x+y*y < .25*distance2) expected += z2*spacing*spacing/(distance2*distance2);
    }
    expected /= .25*glm::pi<double>();
    const auto model = card();
    const auto geometry = model.geometry();
    const auto programs = shaders(geometry);
    for (auto debug : {DebugView::CacheDirect,DebugView::LampLight}) {
        auto scene = model.createScene();
        scene->add(0,glm::scale(glm::mat4(1),glm::vec3(.02f)),std::array{0u});
        RendererOptions opts;
        opts.validate = true;
        opts.path = RenderPath::Visibility;
        opts.rays = mode;
        opts.gi = debug==DebugView::CacheDirect ? GlobalIllumination::SurfaceCache :
                                                  GlobalIllumination::Environment;
        opts.debug = debug;
        opts.ambient = AmbientMode::Off;
        opts.antialiasing = AntiAliasing::Off;
        opts.multisample = opts.optics = opts.denoise = false;
        opts.pipelineWorkers = workers;
        if (persist) opts.pipelineCacheDirectory = "SpotlightPipelines";
        Renderer renderer(target,geometry,programs,opts);
        View view{{0,0,.2f},{0,0,0},.25f,0};
        view.lighting.sunLux = view.lighting.skyLux = 0;
        view.lighting.ev100 = 8;
        PointLight lamp{{0,0,2},6.f,glm::vec3(1200),1};
        view.lighting.points = {&lamp,1};
        const auto measure = [&](std::vector<double>* curve = nullptr) {
            auto image = expose(renderer,*scene,view,1);
            double sum = 0;
            for (const auto& rgb : image.rgb) {
                require(rgb.g>=0 && rgb.g<1,"Invalid sphere lighting");
                const double value = rgb.g/(1.-rgb.g); // Undo the debug view's compression.
                if (curve) curve->push_back(value);
                sum += value;
            }
            return sum/image.rgb.size();
        };
        const double clear = measure();
        if (debug == DebugView::CacheDirect) {
            // The whole disk lies above the horizon. At fixed candela
            // changing its radius cannot change irradiance on a clear card.
            lamp.position = {1.6f,0,1.2f};
            std::vector<double> broad, narrow;
            measure(&broad);
            lamp.sourceRadius = .01f;
            measure(&narrow);
            lamp.sourceRadius = 1;
            double error = 0, power = 0;
            for (size_t i = 0; i < narrow.size(); ++i) {
                error += std::abs(narrow[i]-broad[i]);
                power += narrow[i];
            }
            std::cout << "Unblocked sphere flux error " << error/power << '\n';
            require(power>0 && error<.002*power,"Changing unobstructed lamp size added noise");
        }
        // A grazing source entirely below an edge immediately in front
        // of it. Biasing the origin must not shift the endpoint upward.
        for (bool cone : {false,true}) {
            lamp.position = {1,0,.1f};
            lamp.sourceRadius = .001f;
            lamp.spot = cone ? SpotCone{{-1,0,0},.8f,1.f} : SpotCone{};
            const double whole = measure();
            const auto pose = glm::translate(glm::mat4(1),glm::vec3(.99f,0,.12010f));
            const auto edge = glm::rotate(pose,glm::half_pi<float>(),glm::vec3(0,1,0));
            const auto id = scene->add(0,glm::scale(edge,glm::vec3(.01f,.05f,1)),std::array{0u});
            const double transmitted = measure();
            scene->remove(id);
            std::cout << "Near-lamp clearance " << transmitted/whole << " spot " << cone << '\n';
            require(whole>0 && std::abs(transmitted/whole-1)<.01,"Ray origin offset moved the lamp endpoint");
        }
        lamp.sourceRadius = 1;
        lamp.spot = {};
        lamp.position = {2,0,-.125f};
        const double low = measure();
        lamp.spot = {{-1,0,0},.8f,1.f};
        const double lowSpot = measure();
        lamp.spot = {};
        lamp.position = {0,0,2};
        const auto panel = [&](float x, float y, float halfX, float halfY) {
            const auto pose = glm::translate(glm::mat4(1),glm::vec3(x,y,height));
            scene->add(0,glm::scale(pose,glm::vec3(halfX*.5f,halfY*.5f,1)),std::array{0u});
        };
        for (float sign : {-1.f,1.f}) {
            panel(sign*(aperture+1),0,1,2);
            panel(0,sign*(aperture+1),aperture,1);
        }
        const double visible = measure()/clear;
        std::cout << "Sphere shadow " << visible << " expected " << expected
                  << ", grazing " << low << " vs full cone " << lowSpot << '\n';
        require(clear>0 && std::abs(visible-expected)<.045,"Sphere shadow missed blockers near the rim");
        require(lowSpot>0 && std::abs(low/lowSpot-1)<.05,"Partially visible source lost its upper cap");
    }
}

// Identical candela and geometry cancel the BRDF and distance. Compute the
// expected angular attenuation independently with double-precision cosines.
void compare(const LinearCapture& omni, const LinearCapture& spot, const View& view, SpotCone cone) {
    const auto axis = glm::normalize(glm::dvec3(cone.direction));
    const auto inner = std::cos(double(cone.inner)), outer = std::cos(double(cone.outer));
    const double pitch = 6*std::tan(.5*view.verticalFovRadians)/side;
    double sum = 0, peak = 0, weight = 0, leak = 0, error = 0;
    for (uint32_t y = 0; y < side; ++y) {
        for (uint32_t x = 0; x < side; ++x) {
            const size_t index = size_t(y)*side+x;
            const double a = LinearCapture::luma(omni.rgb[index]), b = LinearCapture::luma(spot.rgb[index]);
            const glm::dvec3 d = glm::normalize(glm::dvec3{
                (double(x)-center)*pitch,(center-double(y))*pitch,-1.5});
            const double cosAngle = glm::dot(d,axis);
            const double ramp = std::clamp((cosAngle-outer)/(inner-outer),0.,1.);
            const double expected = ramp*ramp;
            const double residual = std::abs(b-a*expected);
            if (cosAngle < outer-.025) leak += std::abs(b);
            sum += a*expected;
            weight += a;
            peak = std::max(peak,residual);
            error += residual;
        }
    }
    std::cout << "Spotlight weighted error " << error/sum << ", leakage " << leak/sum
              << ", lit fraction " << sum/weight << ", peak " << peak << '\n';
    require(sum > 0 && weight > sum && error < .017*sum && leak < .0005*sum,
            "Spotlight crossed its cutoff or changed beam shape");
}

void chartTest(RenderPath path, RayMode ray, bool cache, unsigned workers, bool persist) {
    auto model = card();
    auto geometry = model.geometry();
    geometry.localLights = path == RenderPath::GBuffer ? LocalLights::Spheres : LocalLights::Mixed;
    auto programs = shaders(geometry);
    auto world = model.createScene();
    (void)world->add(0,glm::mat4(1),std::array{0u});
    RendererOptions opts;
    opts.path = path;
    opts.rays = ray;
    opts.gi = cache ? GlobalIllumination::SurfaceCache : GlobalIllumination::Environment;
    opts.ambient = AmbientMode::Off;
    opts.antialiasing = AntiAliasing::Off;
    opts.optics = opts.multisample = opts.denoise = false;
    opts.validate = true;
    opts.reference = {8,0,365};
    opts.pipelineWorkers = workers;
    if (persist) opts.pipelineCacheDirectory = "SpotlightPipelines";
    // Keep the last completed stage available to CTest even on a
    // process failure during driver initialization or shutdown.
    std::cout << "Creating spotlight renderer, path " << int(path) << " rays " << int(ray) << std::endl;
    Renderer renderer(target,geometry,programs,opts);
    auto view = View{{0,0,3},{0,0,0},glm::radians(60.f),0};
    view.lighting.sunLux = view.lighting.skyLux = 0;
    view.lighting.ev100 = 8;
    const SpotCone cone{{.16f,.08f,-1},glm::radians(9.f),glm::radians(31.f)};
    auto light = spotLight({0,0,1.5f},cone,1700,blackbody(3650),8,.001f);
    view.lighting.points = {&light,1};
    std::cout << "Spotlight path " << int(path) << " rays " << int(renderer.info().rays)
              << " cache " << renderer.usesSurfaceCache() << std::endl;
    for (bool trace : {false,true}) {
        if (trace) {
            if (ray == RayMode::Off || !renderer.canPathTrace()) break;
            renderer.setPathTracing(true);
            std::cout << "Reference beam\n";
        }
        const unsigned frames = trace ? 6 : 1;
        light.spot = {};
        const auto omni = expose(renderer,*world,view,frames);
        light.spot = cone;
        const auto spot = expose(renderer,*world,view,frames);
        require(spot.samples == (trace ? 8*frames : 0),"Spotlight reference sample count changed");
        compare(omni,spot,view,cone);
        light.spot.direction = {0,0,1};
        const auto back = expose(renderer,*world,view,frames);
        for (const auto& c : back.rgb)
            require(glm::length(c) < .0001f,"Receiver behind spotlight is illuminated");
        // A small motion may retain the interactive cache but must
        // discard all old camera paths, including with a stationary eye.
        if (trace || renderer.usesSurfaceCache()) {
            light.spot = cone;
            light.moving = true;
            auto sample = [&] {
                require(renderer.render(view,*world),"Offscreen beam motion failed");
                return renderer.sceneStats();
            };
            (void)sample();
            const auto still = sample();
            light.spot.direction.x += .03f;
            const auto moved = sample();
            const auto held = sample();
            light.spot.direction = {0,0,1};
            const auto edit = sample();
            if (trace) {
                require(still.pathSamples == 16 && moved.pathSamples == 8 &&
                        held.pathSamples == 16 && edit.pathSamples == 8,
                        "Reference retained paths from a different light");
            } else {
                require(still.surfaceIteration == 2 && moved.surfaceIteration == 3 &&
                        moved.relitLights == 1 && moved.capturedSurfaces && moved.receiverLightCulling &&
                        !held.receiverLightCulling && held.surfaceIteration == 4 &&
                        !held.relitLights && !held.capturedSurfaces && edit.surfaceIteration == 1 &&
                        !edit.partialCapture && !edit.relitLights,"Unstable spotlight cache history");

                // A cut discards the camera's light profiles but not the
                // world solution. Reuse starts again on the next step,
                // even when a light mask spans both 32-bit words.
                light.spot = cone;
                std::array<PointLight,64> lights;
                lights.fill(light);
                view.lighting.points = lights;
                const auto initial = sample();
                for (auto k : {0,31,32,63}) lights[k].position.x += .011f*(1.f+float(k)/32.f);
                view.cut = true;
                const auto skipped = sample();
                view.cut = false;
                for (auto k : {0,31,32,63}) lights[k].spot.direction.y += .02f;
                const auto resumed = sample();
                require(initial.surfaceIteration == 1 && skipped.surfaceIteration == 2 &&
                        skipped.relitLights == 4 && !skipped.receiverLightCulling &&
                        resumed.surfaceIteration == 3 && resumed.relitLights == 4 &&
                        resumed.receiverLightCulling,"Mismatched view and world beam histories");
                view.lighting.points = {&light,1};
            }
        }
    }
    std::cout << "Releasing spotlight renderer, path " << int(path) << std::endl;
}

Model opposingCards(std::span<const TextureLayer> layers,std::span<const SceneMaterial> materials) {
    constexpr float s = .25f;
    const std::array<Vertex,4> cardVertices{{
        {{-s,-s,0},{0,0,1},{0,0}},{{s,-s,0},{0,0,1},{1,0}},
        {{s,s,0},{0,0,1},{1,1}},{{-s,s,0},{0,0,1},{0,1}}}};
    const std::array<Vertex,4> panel{{
        {{2,-2,1},{0,0,-1},{0,0}},{{-2,-2,1},{0,0,-1},{1,0}},
        {{-2,2,1},{0,0,-1},{1,1}},{{2,2,1},{0,0,-1},{0,1}}}};
    const std::array<uint32_t,6> indices{0,1,2,0,2,3};
    const std::array sources{MeshSource{cardVertices,indices},MeshSource{panel,indices}};
    return {sources,layers,materials,48};
}

// Only the +Z sky face is bright. The camera looks along -Z at a
// polished metal mirror. Reflected rays hit a transmitting leaf behind
// the eye, so light along +Z must cross the sheet to reach the camera.
std::array<double,2> reflectedSheet(const Environment& sky,RayMode mode,uint32_t budget) {
    const std::array<uint8_t,4> white{255,255,255,255};
    const std::array<uint8_t,4> mirror{128,128,20,255}, leaf{128,128,190,255};
    const std::array layers{TextureLayer{{1,white},{1,mirror}},TextureLayer{{1,white},{1,leaf}}};
    const auto model=opposingCards(layers,std::array{opaque(0),foliage(1)});
    const auto geometry=model.geometry(&sky);
    auto scene=model.createScene();
    scene->add(0,glm::mat4(1),std::array{0u});
    scene->add(1,glm::mat4(1),std::array{1u});
    RendererOptions opts;
    opts.path=RenderPath::Visibility;
    opts.rays=mode;
    opts.gi=GlobalIllumination::SurfaceCache;
    opts.surfaceBudgetMiB=budget;
    opts.ambient=AmbientMode::Off;
    opts.antialiasing=AntiAliasing::Off;
    opts.multisample=opts.optics=false;
    opts.validate=true;
    opts.diagnostics=true;
    opts.pipelineCacheDirectory="StationaryPipelines";
    Renderer renderer(target,geometry,shaders(geometry),opts);
    auto view=View{{0,0,.25f},{0,0,0},glm::radians(35.f),0};
    view.lighting.sunLux=0;
    view.lighting.skyLux=1500;
    view.lighting.ev100=8;
    const auto measure=[&](float rotation) {
        view.lighting.daylight.skyRotation=rotation;
        const auto image=expose(renderer,*scene,view,24);
        double total=0;
        for (const auto& rgb : image.rgb) total+=LinearCapture::luma(rgb);
        return total/image.rgb.size();
    };
    const auto back=measure(0), front=measure(glm::pi<float>());
    const auto stats=renderer.sceneStats();
    std::cout << "Reflected leaf " << int(mode) << ", " << budget << " MiB, " << stats.surfaceTexels
              << "/" << stats.surfaceDemand << " resident, transmitted " << back << ", reflected " << front << std::endl;
    require(stats.surfaceTexels && (stats.surfaceTexels<stats.surfaceDemand)==(budget==1),
            "Leaf test did not exercise the missing chart");
    return {back,front};
}

void checkReflectedSheet() {
    auto sky=Environment::uniform();
    size_t base=0;
    for (uint32_t edge=Environment::side;edge;edge>>=1) {
        const size_t words=2*edge*edge;
        for (unsigned face=0;face<6;++face,base+=words)
            if (face!=4) std::fill_n(sky.radiance.begin()+base,words,0u);
    }
    for (auto mode : {RayMode::Automatic,RayMode::Software}) {
        const auto cached=reflectedSheet(sky,mode,8);
        const auto fallback=reflectedSheet(sky,mode,1);
        require(cached[0]>.01 && cached[1]>0 && cached[0]>5*cached[1],
                "Missing difference between reflection and transmission");
        require(std::abs(fallback[0]/cached[0]-1)<.15 && fallback[1]<.2*cached[0],
                "Glossy reflection sampled sky on the wrong side of an uncached leaf");
    }
}

// The lamp faces away from the visible matte card. The only lamp path to
// the camera goes via the conductor behind the eye. Give the conductor
// more texels than the small budget can hold, keeping the matte card
// resident. Missing GI coverage must retain metal reflections from all sources.
std::array<double,10> reflectedConductor(uint32_t budget) {
    const std::array<uint8_t,4> paint{150,150,150,255}, color{240,225,182,255};
    const std::array<uint8_t,4> matte{128,128,255,0}, metal{128,128,176,255};
    const std::array layers{TextureLayer{{1,paint},{1,matte}},TextureLayer{{1,color},{1,metal}}};
    const std::array table{opaque(0),opaque(1,{.wettable=1})};
    auto model=opposingCards(layers,table);
    auto geometry = model.geometry();
    auto world = model.createScene();
    // Tilt both cards together so the reflector faces up and can hold a film.
    const auto turn = glm::rotate(glm::mat4(1),glm::radians(77.f),glm::vec3(1,0,0));
    const glm::vec3 axis = turn[2];
    (void)world->add(0,turn,std::array{0u});
    (void)world->add(1,turn,std::array{1u});
    RendererOptions opts;
    opts.path = RenderPath::Visibility;
    opts.rays = RayMode::Automatic;
    opts.gi = GlobalIllumination::SurfaceCache;
    opts.surfaceBudgetMiB = budget;
    opts.ambient = AmbientMode::Off;
    opts.antialiasing = AntiAliasing::Off;
    opts.multisample = opts.optics = false;
    opts.validate = true;
    opts.diagnostics = true;
    opts.pipelineCacheDirectory = "StationaryPipelines";
    Renderer renderer(target,geometry,shaders(geometry),opts);
    auto view = View{.25f*axis,{0,0,0},glm::radians(56.f),0};
    view.lighting.sunLux = view.lighting.skyLux = 0;
    view.lighting.ev100 = 8;
    const SpotCone cone{axis,glm::radians(50.f),glm::radians(72.f)};
    auto light = spotLight(.10f*axis,cone,1700,blackbody(3650),8,.012f);
    view.lighting.points = {&light,1};
    const auto reflected = [&](float wet) {
        view.lighting.film.coverage = wet;
        const auto image = expose(renderer,*world,view,24);
        double total = 0;
        for (const auto& rgb : image.rgb) total += LinearCapture::luma(rgb);
        return total/image.rgb.size();
    };
    const double mean = reflected(0), partial = reflected(.5f), coated = reflected(1);
    const auto stats = renderer.sceneStats();
    std::cout << "Conductor budget " << budget << " MiB, " << stats.surfaceTexels
              << "/" << stats.surfaceDemand << " resident, capacity " << stats.surfaceCapacity
              << ", reflected luminance " << mean << ", partial " << partial << ", coated " << coated << std::endl;
    require(stats.surfaceTexels > 0 && (stats.surfaceTexels < stats.surfaceDemand) == (budget == 1),
            "Conductor residency test failed to exercise both paths");
    require(coated > .025*mean && coated < .20*mean && std::abs(partial-.5*(mean+coated)) < .04*mean,
            "The projected lamp response did not follow water coverage");
    // The matte card faces away from the sun. Direct solar energy
    // must reach it via the conductor, even without a resident chart.
    view.lighting.points = {};
    view.lighting.daylight.direction = glm::normalize(glm::vec3(.45f,0,0)-axis);
    view.lighting.sunLux = 1500;
    const auto sun = reflected(0), halfSun = reflected(.5f), wetSun = reflected(1);
    view.lighting.sunLux = 0;
    view.lighting.skyLux = 1500;
    const auto sky = reflected(0), halfSky = reflected(.5f), wetSky = reflected(1);
    // Full coverage leaves the water interface in charge of the
    // reflected lobe. A rough top surface loses more single scattering.
    view.lighting.film.roughness = 1;
    const auto roughSky = reflected(1);
    view.lighting.sunLux = 1500;
    view.lighting.skyLux = 0;
    const auto roughSun = reflected(1);
    std::cout << "Half-covered sun " << halfSun << ", sky " << halfSky
              << ", rough coat sun " << roughSun << ", sky " << roughSky << std::endl;
    std::cout << "Conductor budget " << budget << " MiB, sun " << sun << ", wet sun " << wetSun
              << ", sky " << sky << ", wet sky " << wetSky << std::endl;
    require(wetSun > roughSun*1.3 && wetSky > roughSky*1.1,
            "Bounced sunlight or sky ignored the water roughness");
    require(std::abs(halfSun-.5*(sun+wetSun)) < .08*sun &&
            std::abs(halfSky-.5*(sky+wetSky)) < .08*sky,
            "Half coverage changed the reflected conductor energy");
    return {mean,coated,sun,wetSun,sky,wetSky,roughSun,roughSky,halfSun,halfSky};
}

// The dry lobe of a tilted polish sees a dark board beyond the camera.
// A flat water film sees primarily sky. One coverage step must not
// switch the dry reflection's spatial filter to the water's distance.
void partialPolish(RayMode mode) {
    const std::array<Vertex,4> floor{{
        {{-4,0,4},{0,1,0},{0,0}},{{4,0,4},{0,1,0},{1,0}},
        {{4,0,-4},{0,1,0},{1,1}},{{-4,0,-4},{0,1,0},{0,1}}}};
    const std::array<Vertex,4> board{{
        {{.8f,2.4f,-4},{0,-1,0},{}},{{2.7f,2.4f,-4},{0,-1,0},{}},
        {{2.7f,2.4f,4},{0,-1,0},{}},{{.8f,2.4f,4},{0,-1,0},{}}}};
    const std::array indices{0u,1u,2u,0u,2u,3u};
    const std::array sources{MeshSource{floor,indices},MeshSource{board,indices}};
    const std::array<uint8_t,4> white{235,235,235,255}, black{0,0,0,255};
    const std::array<uint8_t,4> tilted{167,128,64,255}, matte{128,128,245,255};
    const std::array layers{TextureLayer{{1,white},{1,tilted}},TextureLayer{{1,black},{1,matte}}};
    const std::array materials{opaque(0,{.wettable=1}),opaque(1)};
    Model model(sources,layers,materials,8);
    auto world = model.createScene();
    world->add(0,glm::mat4(1),std::array{0u});
    world->add(1,glm::mat4(1),std::array{1u});
    const auto geometry = model.geometry();
    RendererOptions opts;
    opts.path = RenderPath::Visibility;
    opts.rays = mode;
    opts.gi = GlobalIllumination::SurfaceCache;
    opts.ambient = AmbientMode::Off;
    opts.antialiasing = AntiAliasing::Off;
    opts.multisample = opts.optics = false;
    opts.debug = DebugView::Reflections;
    opts.validate = true;
    opts.diagnostics = true;
    opts.pipelineCacheDirectory = "StationaryPipelines";
    Renderer renderer(target,geometry,shaders(geometry),opts);
    View view{{0,1.8f,.42f},{0,0,0},.86f};
    view.lighting.sunLux = 0;
    view.lighting.skyLux = 600;
    view.lighting.ev100 = 11;
    view.lighting.film.normalStrength = 0;
    const auto sample = [&](float wet) {
        view.lighting.film.coverage = wet;
        return expose(renderer,*world,view,1);
    };
    const auto dry = sample(0);
    const auto trace = sample(1.f/254);
    const auto half = sample(.5f);
    const auto full = sample(1);
    const auto error = [&](const LinearCapture& image) {
        double sum = 0;
        for (size_t i=0;i<dry.rgb.size();++i)
            sum += std::abs(LinearCapture::luma(image.rgb[i]-dry.rgb[i]));
        return sum/dry.rgb.size();
    };
    const auto first=error(trace), middle=error(half), total=error(full);
    std::cout << "Polished reflection " << int(mode) << ", first step " << first
              << ", half " << middle << ", full " << total << std::endl;
    require(total>.1 && middle>.15*total && middle<.8*total,"Missing polish transition");
    require(first<.01*total,"A thin film displaced the dry reflection");
}

// Exercise the exact FP32 irradiance checkpoint. A 64-light list can
// straddle three 31-bit link groups, two change-mask words and include
// static lights interleaved after the first mobile one.
using Images = std::vector<std::vector<glm::vec3>>;
Images checkpointSeries(RayMode ray, bool local, bool constrained) {
    auto model = card();
    auto geometry = model.geometry();
    auto programs = shaders(geometry);
    auto world = model.createScene();
    (void)world->add(0,glm::mat4(1),std::array{0u});
    RendererOptions opts;
    opts.path = RenderPath::Visibility;
    opts.rays = ray;
    opts.gi = GlobalIllumination::SurfaceCache;
    opts.debug = DebugView::CacheDirect;
    opts.localSurfaceUpdates = local;
    opts.ambient = AmbientMode::Off;
    opts.antialiasing = AntiAliasing::Off;
    opts.multisample = opts.optics = opts.denoise = false;
    opts.validate = true;
    opts.diagnostics = true;
    opts.pipelineCacheDirectory = "StationaryPipelines";
    Renderer renderer(target,geometry,programs,opts);
    auto view = View{{0,0,3},{0,0,0},glm::radians(60.f),0};
    view.lighting.sunLux = 220;
    view.lighting.skyLux = 0;
    view.lighting.ev100 = 7;
    const SpotCone cone{{.16f,.08f,-1},glm::radians(9.f),glm::radians(31.f)};
    std::array<PointLight,64> lights;
    for (uint32_t i = 0; i < lights.size(); ++i) {
        const glm::vec3 p{float(i%8)*.25f-.8f,float(i/8)*.2f-.6f,1.5f};
        lights[i] = spotLight(p,cone,i==32 || i==63 ? 1250.f : 35.f,blackbody(2500.f+50.f*i),8,.04f);
        if ((i%3)==0) lights[i].spot = {};
        // Vary the number of skipped samples across the card.
        if (i%5==1) lights[i].range = 2.f;
    }
    view.lighting.points = lights;
    for (int i = 0; i < 4; ++i)
        require(renderer.render(view,*world),"Stationary checkpoint warmup failed");
    if (constrained) {
        // Exercise the refusal of the additional cache allocation.
        const auto limit = renderer.memoryStats().allocatedBytes();
        renderer.setAllocationLimit(limit);
        lights[32].moving = lights[63].moving = true;
        require(renderer.render(view,*world) && renderer.memoryStats().allocatedBytes() <= limit,
                "Optional checkpoint displaced a resident allocation");
        renderer.setAllocationLimit(0);
    }
    Images result;
    auto frame = [&](uint32_t retained) {
        Capture file;
        require(renderer.render(view,*world,file.path.c_str()),"Mobile checkpoint render failed");
        const auto stats = renderer.sceneStats();
        require(stats.reusedLightCount == (local && !constrained ? retained : 0),
                "Incorrect number of retained sources");
        result.push_back(LinearCapture(file.path,side,side).rgb);
    };
    lights[32].moving = lights[63].moving = true;
    frame(0);
    lights[32].position.x += .07f;
    lights[63].position.y += .10f;
    frame(32);
    view.cut = true;
    lights[32].spot.direction.y += .025f;
    frame(32);
    view.cut = false;
    lights[12].intensity *= 3.f;
    frame(0);
    lights[63].position.x -= .16f;
    frame(32);
    lights[1].moving = true;
    frame(0);
    lights[1].position.x -= .13f;
    lights[32].position.y += .14f;
    frame(1);
    view.lighting.sunLux *= .5f;
    frame(0);
    lights[1].position.x += .04f;
    frame(1);
    lights[0].moving = true;
    frame(0);
    lights[0].position.x += .04f;
    frame(0);
    require(result[0] != result[1] && result[1] != result[2] && result[3] != result[4] &&
            result[6] != result[7],"Checkpoint comparison has no dynamic range");
    return result;
}
} // namespace

// Compare the offscreen light integrators against independent quadrature.
// At fixed axial candela, spherical shells and uniform emissive balls
// have the same integrated irradiance outside their support. A panel
// must instead respect its orientation and the transformed emitting area.
void checkExtendedLights(std::string_view mode) {
    require(mode=="hardware" || mode=="software" || mode=="raster","Unknown emitter backend");
    auto model=card(true);
    const auto geometry=model.geometry();
    const auto programs=shaders(geometry);
    auto scene=model.createScene();
    scene->add(0,glm::scale(glm::mat4(1),glm::vec3(.02f)),std::array{0u});
    RendererOptions opts;
    opts.validate=true;
    opts.rays=mode=="raster" ? RayMode::Off : mode=="software" ? RayMode::Software : RayMode::Automatic;
    opts.path=RenderPath::Visibility;
    opts.gi=GlobalIllumination::Environment;
    opts.ambient=AmbientMode::Off;
    opts.antialiasing=AntiAliasing::Off;
    opts.multisample=opts.optics=opts.denoise=false;
    opts.reference={8,0,295};
    opts.volumetrics=true;
    opts.pipelineCacheDirectory="SpotlightPipelines";
    Renderer renderer(target,geometry,programs,opts);
    View view{{0,0,.2f},{0,0,0},.25f,0};
    view.lighting.sunLux=view.lighting.skyLux=0;
    view.lighting.ev100=8;
    PointLight lamp{{0,0,2},0,glm::vec3(1200),0};
    view.lighting.points={&lamp,1};
    const auto channels=[&](bool tracing) {
        const auto image=expose(renderer,*scene,view,tracing ? 3 : 1);
        require(image.samples==(tracing ? 24u : 0u),"Missing extended light samples");
        glm::dvec3 sum(0);
        for (const auto& rgb:image.rgb) {
            require(rgb.g>=0 && std::isfinite(rgb.g),"Invalid extended source lighting");
            sum+=glm::dvec3(rgb.r,rgb.g,rgb.b);
        }
        return sum/double(image.rgb.size());
    };
    const auto read=[&](bool tracing){return channels(tracing).g;};
    constexpr int n=256;
    double expected=0;
    for (int j=0;j<n;++j) for (int i=0;i<n;++i) {
        const double a=(2*i+1.)/n-1.,b=(2*j+1.)/n-1.;
        const double x=a+.25*b,y=.5*b;
        const double d2=x*x+y*y+4.;
        expected+=16./(d2*d2);
    }
    expected/=n*n;
    for (bool trace:{false,true}) {
        if (trace) {
            if (mode=="raster" || !renderer.canPathTrace()) break;
            renderer.setPathTracing(true);
        }
        lamp={{0,0,2},0,glm::vec3(1200),0};
        const auto reference=channels(trace);
        const auto base=reference.g;
        require(base>0,"No reference illumination");
        for (auto [decay,ratio]:{std::pair{LightDecay::Constant,4.},std::pair{LightDecay::Linear,2.},
                               std::pair{LightDecay::Cubic,.5}}) {
            lamp.emission.decay=decay;
            const auto response=read(trace)/base;
            require(std::abs(response-ratio)<.008*ratio,"Incorrect light decay");
        }
        lamp.emission={};
        auto& falloff=lamp.emission.falloff;
        falloff.decayStart=.5f;
        require(std::abs(read(trace)/base-.25)<.004,"Decay did not start at the authored distance");
        falloff.decayStart=3;
        require(std::abs(read(trace)/base-4)<.035,"Light decayed within its start distance");
        falloff={0,1,3,1,3,true,false};
        require(std::abs(read(trace)/base-2)<.02,"Near attenuation did not precede decay");
        falloff.farEnabled=true;
        require(std::abs(read(trace)/base-1)<.01,"Overlapping near and far ramps changed");
        falloff={0,0,0,1,1,false,true};
        require(read(trace)/base<.0001,"Hard far cutoff leaked illumination");
        lamp.emission={};
        lamp.emission.cone=true;
        require(read(trace)/base<.0001,"A closed cone emitted light");
        lamp.spot={{0,0,-1},.2f,.2f};
        require(std::abs(read(trace)/base-1)<.01,"Hard-edged cone lost on-axis energy");
        auto& controls=lamp.emission.controls;
        controls.volumetric=false;
        controls.barnDoors=true;
        controls.doorAngles={0,.25f,.25f,.25f};
        const auto half=read(trace)/base;
        lamp.position.x=.1f;
        const auto left=read(trace)/base;
        lamp.position={0,.1f,2};
        lamp.frame={glm::vec3(0,2,0),glm::vec3(-1,0,0),glm::vec3(0,0,1)};
        const auto rolled=read(trace)/base;
        lamp.frame[0]*=-1.f;
        const auto reflectedDoor=read(trace)/base;
        lamp.position={.1f,0,2};
        controls.doorAngles={.25f,.25f,0,.25f};
        const auto top=read(trace)/base;
        controls.doorAngles={.25f,.25f,.25f,0};
        const auto bottom=read(trace)/base;
        std::cout << "Doors half " << half << " left " << left << " rolled " << rolled
                  << " mirror " << reflectedDoor << " top " << top << " bottom " << bottom << std::endl;
        require(std::abs(half-.5)<.012 && left<.0001 && rolled<.0001 && top<.0001 &&
                std::abs(reflectedDoor-1)<.012 && std::abs(bottom-1)<.012,
                "Barn door aperture, roll, reflection or surface energy changed");
        lamp.position={0,0,2};
        lamp.frame=glm::mat3(1);
        controls={};
        lamp.position={.12f,.12f,2};
        const auto unfiltered=channels(trace);
        lamp.projectionMaterial=1;
        const auto red=channels(trace)/unfiltered;
        lamp.frame[0]*=-1.f;
        const auto blue=channels(trace)/unfiltered;
        lamp.frame={glm::vec3(0,2,0),glm::vec3(-1,0,0),glm::vec3(0,0,1)};
        const auto green=channels(trace)/unfiltered;
        lamp.frame[0]*=-1.f;
        const auto translucent=channels(trace)/unfiltered;
        controls.groundProjection=false;
        const auto plain=channels(trace)/unfiltered;
        std::cout << "Projection RGB " << red.r << " " << green.g << " " << blue.b
                  << " half " << translucent.r << " plain " << plain.r << std::endl;
        require(glm::length(red-glm::dvec3(1,0,0))<.015 && glm::length(blue-glm::dvec3(0,0,1))<.015 &&
                glm::length(green-glm::dvec3(0,1,0))<.015 && glm::length(plain-glm::dvec3(1))<.015 &&
                glm::length(translucent-glm::dvec3(128./255))<.015,
                "Projected native image, handedness, roll, alpha or surface switch changed");
        lamp.projectionMaterial=UINT32_MAX;
        lamp.frame=glm::mat3(1);
        lamp.position={0,0,2};
        controls={};
        lamp.spot.direction={1,0,0};
        require(read(trace)/base<.0001,"A hard cone emitted outside its axis");
        lamp.spot.inner=1.7f;
        lamp.spot.outer=2.5f;
        require(std::abs(read(trace)/base-1)<.01,"Wide spotlight was clipped");
        lamp={{0,0,2},0,glm::vec3(300),0};
        lamp.directional=true;
        lamp.spot.direction={0,0,-1};
        require(std::abs(read(trace)/base-1)<.01,"Parallel illumination lost energy");
        lamp.emission.falloff={0,0,0,1,3,false,true};
        require(std::abs(read(trace)/base-.5)<.01,"Parallel source lost its axial attenuation");
        lamp.position.z=4;
        require(read(trace)/base<.0001,"Parallel cutoff ignored the emitter plane");
        lamp={{0,0,2},0,glm::vec3(1200),0};
        if (mode!="raster") {
            const auto pose=glm::translate(glm::mat4(1),glm::vec3(0,0,.7f));
            const auto blocker=scene->add(0,glm::scale(pose,glm::vec3(.2f)),std::array{0u});
            const double blocked=read(trace)/base;
            lamp.emission.controls.shadowColor={.25f,.5f,.75f};
            const auto colored=channels(trace)/reference;
            std::cout << "Occluded RGB " << colored.r << " " << colored.g << " " << colored.b << std::endl;
            require(glm::length(colored-glm::dvec3(.25,.5,.75))<.018,"Occluded RGB response changed");
            lamp.emission.shadows=false;
            const double clear=read(trace)/base;
            scene->remove(blocker);
            require(blocked<.0001 && std::abs(clear-1)<.01,"CastShadows did not control occlusion");
        }
        lamp.emission={};
        lamp.sourceRadius=.5f;
        lamp.emission.shape=LightShape::Sphere;
        const auto sphere=read(trace)/base;
        lamp.emission.shape=LightShape::Volume;
        const auto volume=read(trace)/base;
        lamp.emission.shape=LightShape::Rectangle;
        lamp.frame={glm::vec3(2,0,0),glm::vec3(.5f,1,0),glm::vec3(0,0,1)};
        const auto panel=read(trace)/base;
        lamp.frame[0].x=-2;
        const auto mirror=read(trace)/base;
        lamp.frame[2].z=-1;
        const auto back=read(trace)/base;
        lamp.frame=glm::mat3(1);
        lamp.emission.enabled=false;
        const auto disabled=read(trace)/base;
        std::cout << mode << " paths " << trace << " shell " << sphere << " volume " << volume
                  << " panel " << panel << " mirrored " << mirror << " expected " << expected
                  << " back " << back << " disabled " << disabled << std::endl;
        require(std::abs(sphere-1)<.02 && std::abs(volume-1)<.02,"Changed spherical flux");
        require(std::abs(panel-expected)<.02 && std::abs(mirror-expected)<.02,
                "Wrong panel shape, shear, reflected scale or normalization");
        require(back<.0001 && disabled<.0001,"Disabled light or back of a one-sided rectangle emitted");

        // Cross both mask words, every page boundary and the old 8-bit limit.
        const PointLight dark{{0,0,2},0,glm::vec3(0),0};
        std::vector<PointLight> lamps(260,dark);
        constexpr std::array active{31u,32u,63u,64u,127u,128u,255u,256u,259u};
        for (auto i:active) lamps[i].intensity=glm::vec3(1200.f/float(active.size()));
        view.lighting.points=lamps;
        const double pages=read(trace)/base;
        require(std::abs(pages-1)<.015,"Paged direct lighting lost a source");
        // Look away from the receiver so only scattering can light this view.
        const auto previous=view;
        view=View{{0,0,.2f},{0,0,2},.25f,0};
        view.lighting=previous.lighting;
        view.fog.extinction=.5f;
        view.fog.anisotropy=0;
        view.fog.falloff=0;
        view.fog.radius=.5f;
        lamp={{0,0,-.8f},0,glm::vec3(1200),0};
        lamp.emission.shadows=false;
        view.lighting.points={&lamp,1};
        const auto medium=read(trace);
        require(medium>0,"No scattered reference illumination");
        std::ranges::fill(lamps,dark);
        lamps.back()=lamp;
        view.lighting.points=lamps;
        const double last=read(trace)/medium;
        lamps.back().spot={{0,0,1},.4,.4};
        lamps.back().emission.controls.fogIntensity=.25f;
        const auto reduced=read(trace)/medium;
        lamps.back().emission.controls.volumetric=false;
        const auto off=read(trace)/medium;
        std::cout << "Fog adjusted " << reduced << " disabled " << off << std::endl;
        require(std::abs(reduced-.25)<.015 && off<.0001,"Spot fog amount or visibility switch ignored");
        auto& projector=lamps.back();
        projector=lamp;
        projector.position={.17f,.17f,-.8f};
        projector.spot={{0,0,1},.45,.45};
        projector.frame[2]*=-1.f;
        const auto lit=channels(trace);
        projector.projectionMaterial=1;
        projector.emission.controls.groundProjection=false;
        const auto scattered=channels(trace)/lit;
        projector=lamp;
        projector.position.z=1.2f;
        projector.spot={{0,0,-1},.4,.4};
        const auto facing=read(trace);
        projector.emission.controls.frontFacingVolumetric=false;
        const auto hidden=read(trace);
        std::cout << "Projection in fog " << scattered.r << " " << scattered.g << " " << scattered.b
                  << " front " << facing << " hidden " << hidden << std::endl;
        require(glm::length(scattered-glm::dvec3(1,0,0))<.025 && facing>0 && hidden<.0001*facing,
                "Projected image or camera-facing beam lost in atmospheric scattering");
        lamps.back()=lamp;
        lamps.back().emission.falloff={0,0,0,.2f,.3f,false,true};
        const double cutoff=read(trace)/medium;
        std::cout << "Paged direct " << pages << " fog " << medium << " last " << last
                  << " fog cutoff " << cutoff << std::endl;
        require(std::abs(last-1)<.025 && cutoff<.0001,"Paged fog lost light or attenuation");
        view=previous;
        view.lighting.points={&lamp,1};
    }
    if (mode=="raster") {
        // A light rig can be the first object dropped into an empty level.
        // Its projection must reach fog without an unrelated mesh.
        auto background=card(true,true);
        const auto data=background.geometry();
        renderer.replaceGeometry(data,shaders(data));
        scene=background.createScene();
        view=View{{0,0,.2f},{0,0,2},.25f,0};
        view.lighting.sunLux=view.lighting.skyLux=0;
        view.lighting.ev100=8;
        view.fog.extinction=.5f;
        view.fog.anisotropy=view.fog.falloff=0;
        view.fog.radius=.5f;
        lamp={{.17f,.17f,-.8f},0,glm::vec3(1200),0};
        lamp.emission.shadows=false;
        lamp.spot={{0,0,1},.45,.45};
        lamp.frame[2]*=-1.f;
        view.lighting.points={&lamp,1};
        const auto lit=channels(false);
        lamp.projectionMaterial=1;
        const auto filtered=channels(false)/lit;
        std::cout << "Projection without geometry " << filtered.r << " " << filtered.g << " " << filtered.b << std::endl;
        require(lit.g>0 && glm::length(filtered-glm::dvec3(1,0,0))<.025,
                "Empty stage lost a projected texture");
    }
    require(!Renderer::validationErrors(),"Extended light validation error");
}

void checkStationaryLights() {
    SDL_SetMainReady();
    if (!SDL_Init(0)) throw std::runtime_error(SDL_GetError());
    checkReflectedSheet();
    const auto resident = reflectedConductor(8);
    const auto missing = reflectedConductor(1);
    for (size_t i=0;i<resident.size();++i)
        require(resident[i] > .0001 && std::abs(missing[i]/resident[i]-1) < .15,
                "Missing surface chart changed the reflected conductor radiance");
    for (const auto ray : {RayMode::Automatic,RayMode::Software}) {
        partialPolish(ray);
        const auto reference = checkpointSeries(ray,false,false);
        for (bool constrained : {false,true}) {
            const auto measured = checkpointSeries(ray,true,constrained);
            for (size_t i = 0; i < reference.size(); ++i)
                if (reference[i] != measured[i])
                    throw std::runtime_error("Checkpoint mismatch on frame " + std::to_string(i));
            std::cout << "Stationary light comparison, ray mode " << int(ray)
                      << ", constrained " << constrained << ", " << reference.size()
                      << " exact HDR frames" << std::endl;
        }
    }
    SDL_Quit();
    require(Renderer::validationErrors() == 0,"Vulkan errors while reusing stationary lighting");
}

void checkSpotlights(unsigned workers, bool persist) {
    SDL_SetMainReady();
    if (!SDL_Init(0)) throw std::runtime_error(SDL_GetError());
    for (auto mode : {RayMode::Automatic,RayMode::Software}) checkLightEdges(mode,workers,persist);
    for (auto mode : {RayMode::Automatic,RayMode::Software}) sphereOcclusion(mode,workers,persist);
    chartTest(RenderPath::Forward,RayMode::Off,false,workers,persist);
    chartTest(RenderPath::GBuffer,RayMode::Off,false,workers,persist);
    chartTest(RenderPath::Visibility,RayMode::Automatic,true,workers,persist);
    chartTest(RenderPath::Visibility,RayMode::Software,false,workers,persist);
    std::cout << "Spotlight renderers released" << std::endl;
    SDL_Quit();
    require(Renderer::validationErrors() == 0,"Vulkan errors while rendering spotlights");
}
