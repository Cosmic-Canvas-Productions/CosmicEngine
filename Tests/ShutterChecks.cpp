#include "LinearCapture.hpp"
#include <Renderer/StandardModel.hpp>

#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <format>
#include <iostream>

namespace {
using Image = LinearCapture;
constexpr unsigned width = 512, height = 288;

Image load(const std::string& base, const std::string& frame) {
    return Image(base+"/"+frame+".exr",width,height);
}

double delta(const Image& a, const Image& b) {
    double sum = 0, power = 0;
    for (size_t i = 0; i < a.rgb.size(); ++i) {
        sum += Image::luma(glm::abs(a.rgb[i]-b.rgb[i]));
        power += Image::luma(b.rgb[i]);
    }
    return sum/std::max(power,1e-10);
}

void measure(const std::string& dir, const std::string& shot) {
    const auto still = load(dir,shot+"-still");
    const auto result = load(dir,shot);
    const auto moving = load(dir,shot+"-moving");
    std::vector<double> reference(still.rgb.size());
    for (int i = 0; i < 25; ++i) {
        auto frame = load(dir,std::format("{}/frame-{:06}",shot,i));
        if (frame.gain != result.gain || frame.samples) throw std::runtime_error("Mismatched shutter sample");
        for (size_t j = 0; j < reference.size(); ++j)
            reference[j] += Image::luma(frame.rgb[j])/25;
    }
    double energy = 0, signal = 0, sharp = 0, blur = 0, dynamic = 0;
    for (size_t i = 0; i < reference.size(); ++i) {
        double truth = reference[i];
        double y = Image::luma(result.rgb[i]);
        energy += truth;
        signal += y;
        sharp += std::abs(Image::luma(still.rgb[i])-truth);
        blur += std::abs(y-truth);
        dynamic += std::abs(Image::luma(moving.rgb[i])-truth);
    }
    const double velocity = delta(moving,result);
    std::cout << shot << " pinhole, fixed pose, geometry velocity " << sharp/energy << ", "
              << blur/energy << ", " << dynamic/energy << ". Energy " << signal/energy
              << ", dynamic vs fixed " << velocity << '\n';
    if (!(energy > 100 && sharp > 0.015*energy && std::abs(signal/energy-1) < 0.018 &&
          std::max(blur,dynamic) < std::min(0.048*energy,0.64*sharp) && velocity < 0.003))
        throw std::runtime_error(shot+" shutter differs from temporal supersampling");
}

// Pixel k sees a one-pixel foreground for the intersection of
// [k-1/2,k+1/2] and [-r,r] during a centered box shutter.
void checkStripe(const std::string& dir, cosmic::RenderPath path) {
    using namespace cosmic;
    using namespace cosmic::standard;
    constexpr int w=257,h=65;
    constexpr float pixel=1.5f/h;
    const std::array<Vertex,4> wall{{
        {{-1,-1,0},{0,0,1},{0,0}},{{1,-1,0},{0,0,1},{1,0}},
        {{1,1,0},{0,0,1},{1,1}},{{-1,1,0},{0,0,1},{0,1}}}};
    const std::array indices{0u,1u,2u,0u,2u,3u};
    const std::array meshes{MeshSource{wall,indices}};
    using Texel=std::array<uint8_t,4>;
    const Texel black{0,0,0,255}, white{255,255,255,255}, matte{128,128,255,0}, metal{128,128,255,255};
    const std::array layers{TextureLayer{{1,black},{1,metal}},TextureLayer{{1,white},{1,matte}}};
    std::array table{opaque(0),opaque(1)};
    table[1].castShadow=false;
    const Model model(meshes,layers,table,0);
    const auto geometry=model.geometry();
    auto scene=model.createScene();
    glm::mat4 background(1);
    background[0].x=4.1f;
    background[1].y=1.1f;
    scene->add(0,background,std::array{0u});
    glm::mat4 pose(1);
    pose[0].x=.49f*pixel;
    pose[3].z=1;
    const auto bar=scene->add(0,pose,std::array{1u});

    RendererOptions opts;
    opts.path=path;
    opts.rays=RayMode::Off;
    opts.gi=GlobalIllumination::Environment;
    opts.ambient=AmbientMode::Off;
    opts.antialiasing=AntiAliasing::Off;
    opts.optics=opts.multisample=opts.denoise=false;
    opts.motionBlur=opts.validate=true;
    Renderer renderer(OffscreenTarget{w,h},geometry,shaders(geometry),opts);
    auto view=View{{0,0,4},{0,0,0},2*std::atan(.25f),0};
    view.lighting.skyLux=0;
    view.lighting.ev100=14;
    view.lighting.daylight.direction={0,0,1};
    const auto file=dir+"/stripe.exr";
    const auto capture=[&] {
        if (!renderer.render(view,*scene,file.c_str())) throw std::runtime_error("Missed shutter frame");
        return Image(file,w,h);
    };
    // The black metal still has a weak view-dependent highlight.
    // Normalize every pixel against its own uncovered background.
    scene->setVisible(bar,false);
    const auto clear=capture();
    scene->setVisible(bar,true);
    const auto still=capture();
    constexpr int center=w*(h/2)+w/2;
    const double whiteLevel=Image::luma(still.rgb[center]);
    const auto coverage=[&](const Image& image,int index) {
        const double base=Image::luma(clear.rgb[index]);
        if (!(whiteLevel>0 && base<.01*whiteLevel)) throw std::runtime_error("Invalid shutter target");
        return (Image::luma(image.rgb[index])-base)/(whiteLevel-base);
    };
    bool valid=true;
    for (float r : {.49f,.74f,.76f,1.f,8.f,16.f,24.f,32.f}) {
        auto prior=pose;
        prior[3].x=2*r*pixel;
        scene->setTransform(bar,prior);
        view.shutter.fraction=0;
        if (!renderer.render(view,*scene)) throw std::runtime_error("Missing shutter lead-in");
        view.shutter.fraction=1;
        scene->setTransform(bar,pose);
        const auto image=capture();
        double total=0, error=0;
        for (int k=-36;k<=36;++k) {
            const double actual=coverage(image,center+k);
            const double expected=std::max(0.f,std::min(r,k+.5f)-std::max(-r,k-.5f))/(2*r);
            total+=actual;
            error+=std::abs(actual-expected);
        }
        std::cout << "Stripe radius " << r << ", exposure " << total << ", L1 " << error << '\n';
        valid &= std::abs(total-1)<.015 && error<.035;
    }
    // A one-pixel square can visit two rows in one column. Integrate
    // the two slab intervals independently of the shader's traversal.
    pose[1].y=pose[0].x;
    for (auto v : {glm::vec2{0,15.75f},glm::vec2{18,18},glm::vec2{-11,20},glm::vec2{27,-9}}) {
        auto prior=pose;
        prior[3].x=2*v.x*pixel;
        prior[3].y=-2*v.y*pixel;
        scene->setTransform(bar,prior);
        view.shutter.fraction=0;
        if (!renderer.render(view,*scene)) throw std::runtime_error("Missing point lead-in");
        view.shutter.fraction=1;
        scene->setTransform(bar,pose);
        const auto image=capture();
        double total=0, error=0;
        for (int j=-25;j<=25;++j) for (int i=-33;i<=33;++i) {
            double lo=-1, hi=1;
            const auto clip=[&](double distance,double speed) {
                if (speed==0) {
                    if (distance!=0) hi=-2;
                    return;
                }
                lo=std::max(lo,distance/speed-.5/std::abs(speed));
                hi=std::min(hi,distance/speed+.5/std::abs(speed));
            };
            clip(i,v.x);
            clip(j,v.y);
            const double actual=coverage(image,center+j*w+i);
            total+=actual;
            error+=std::abs(actual-.5*std::max(hi-lo,0.));
        }
        std::cout << "Moving point " << v.x << ", " << v.y << ", exposure " << total << ", L1 " << error << '\n';
        valid &= std::abs(total-1)<.015 && error<.035;
    }
    if (!valid) throw std::runtime_error("Moving foreground lost coverage across the shutter");
}
} // namespace

int checkShutter(const std::string& dir) {
    double jitter = delta(load(dir,"jitter"),load(dir,"jitter-raw"));
    double cut = delta(load(dir,"cut"),load(dir,"cut-raw"));
    double forward = delta(load(dir,"forward"),load(dir,"arc"));
    double gbuffer = delta(load(dir,"gbuf"),load(dir,"arc"));
    std::cout << "Stationary shutter delta " << jitter << ", edit " << cut
              << ", forward " << forward << ", G-buffer " << gbuffer << '\n';
    if (jitter > 1e-5 || cut > 3e-4 || forward > 0.009 || gbuffer > 0.003)
        throw std::runtime_error("Camera jitter, cuts or motion input differs");
    for (auto shot : {"arc","chain","fall"}) measure(dir,shot);
    const auto path = load(dir,"path"), moving = load(dir,"open"), still = load(dir,"closed");
    double motion = delta(moving,path), sharp = delta(still,path);
    std::cout << "Path-traced exposure, pinhole time vs shutter " << sharp << ", " << motion << '\n';
    if (path.samples != 256 || path.gain != moving.gain || motion >= 0.96*sharp || motion > 0.155)
        throw std::runtime_error("Time sampling in reference camera");
    SDL_SetMainReady();
    if (!SDL_Init(0)) throw std::runtime_error(SDL_GetError());
    checkStripe(dir,cosmic::RenderPath::Visibility);
    checkStripe(dir,cosmic::RenderPath::GBuffer);
    SDL_Quit();
    if (cosmic::Renderer::validationErrors()) throw std::runtime_error("Shutter validation errors");
    return 0;
}
