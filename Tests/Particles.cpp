#include "ContentFixture.hpp"
#include <Application/Application.hpp>
#include <Content/RenderAssets.hpp>
#include <Core/Particles.hpp>
#include <Renderer/Standard.hpp>
#include <SDL3/SDL_main.h>

#include <cmath>
#include <iostream>
#include <limits>
#include <string_view>

namespace {
using namespace content_test;
using cosmic::ParticleEmitter;
using cosmic::ParticleSource;

void schedule() {
    // Compare the O(1) scheduler against enumerating births. Rates above,
    // below and indivisible by the clock all use the same event convention.
    ParticleEmitter e;
    e.burst=7;
    for (auto rate:{0u,1u,17u,119u,120u,121u,719u})
    for (auto lifetime:{1u,11u,300u})
    for (auto duration:{0u,1u,37u,270u})
    for (unsigned start=0;start<3;++start) {
        e.rate=rate;
        e.lifetime=lifetime;
        e.duration=duration;
        e.warmup=start==2 ? 200u : 0u;
        e.delay=start==1 ? 24u : 0u;
        e.validate();
        for (unsigned tick=0;tick<600;tick+=3) {
            const auto occupied=e.active(tick);
            const auto age=int(tick+e.warmup)-int(e.delay);
            uint32_t live=0,latest=0;
            if (rate && age>=0)
                for (uint32_t t=0;t<=unsigned(age)*rate && (!duration || t<duration*rate);t+=e.hertz)
                    if (unsigned(age)*rate-t<lifetime*rate) {
                        ++live;
                        latest=t/e.hertz;
                    }
            check(occupied.burst==(age>=0 && age<int(lifetime) ? 7u : 0u) &&
                  occupied.stream==live && (!live || occupied.latest==latest) &&
                  occupied.count()<=e.capacity(),"Particle schedule lost a birth or retirement");
            if (live) check(std::abs(occupied.latestAge-float(unsigned(age)*rate-latest*e.hertz)/(rate*e.hertz))<1e-6f,
                            "Incorrect fractional particle age");
        }
    }

    e=ParticleEmitter{};
    e.rate=171;
    e.warmup=std::numeric_limits<uint32_t>::max();
    auto old=e.active(std::numeric_limits<uint64_t>::max());
    const auto young=e.active(15);
    check(old.stream==171 && old.latestAge==young.latestAge,"Long-running particle phase overflow");
    e.delay=3;
    reject([&]{ e.validate(); });
    e.warmup=0;
    e.color.a=std::numeric_limits<float>::quiet_NaN();
    reject([&]{ e.validate(); });
    e=ParticleEmitter{};
    e.rate=ParticleEmitter::maxParticles;
    cosmic::ParticleBudget budget;
    budget.add(e);
    bool refused=false;
    try { budget.add(e); }
    catch (const std::length_error&) { refused=true; }
    check(refused && budget.emitters==1 && budget.particles==e.rate,"Budget rejection mutated the accepted aggregate");
    ++e.lifetime;
    reject([&]{ e.validate(); });
}

void authored() {
    using namespace cosmic::scene;
    Document d{2};
    d.objects.push_back({{1},"Transport"});
    d.objects.push_back({{2,1},"Jet"});
    Session game(std::move(d));
    const auto legacy=game.document().encode();
    auto root=[&]{ return game.world().find(1); };
    auto target=[&]{ return game.world().find(2); };
    ParticleState state;
    auto& e=state.emitter;
    e.seed=UINT32_MAX;
    e.rate=87;
    e.burst=4;
    e.duration=300;
    e.warmup=29;
    e.additive=false;
    e.extent={.7f,.1f,0};
    e.drag=.4f;
    e.stretch=.1f;
    state.age=153;
    const auto value=ParticleComponent(state);
    game.setParticles(game.revision(),target(),value);
    const auto bytes=game.document().encode();
    check(bytes.contains(R"("cosmicScene": 8)") && Document::decode(bytes).objects[1].particles==value &&
          game.particleBudget().particles==e.capacity(),"Scene omitted emitter settings");
    reject([&]{(void)Document::decode(change(bytes,R"("cosmicScene": 8)",R"("cosmicScene": 7)"));});
    reject([&]{(void)Document::decode(change(bytes,R"("seed":)",R"("extra":)"));});
    game.undo(game.revision());
    check(legacy==game.document().encode() && !game.particleBudget().emitters,"Particle undo left a version requirement");
    game.redo(game.revision());
    game.setComponents(game.revision(),target(),{},Camera{},{});
    check(game.document().objects[1].particles==value,"Independent component edit removed particles");
    game.undo(game.revision());

    const PrefabInfo info{PrefabInfo::parseId("11223344556677889900aabbccddeeff"),
                          PrefabInfo::parseId("cafef00d213745679999aabbccddeeff"),"Vehicle"};
    const auto prefab=game.capturePrefab(game.revision(),root(),info).encode();
    check(prefab.contains(R"("cosmicPrefab": 5)") && Prefab::decode(prefab).objects()[1].particles==value,
          "Prefab lost its emitter");
    game.duplicate(game.revision(),root());
    check(game.particleBudget().emitters==2,"A copied effect did not reserve storage");
    game.undo(game.revision());

    const auto full=ParticleComponent({ParticleEmitter{.rate=ParticleEmitter::maxParticles}});
    auto refused=[&](auto attempt) {
        const auto revision=game.revision();
        const auto prior=game.document().encode();
        bool failed=false;
        try {attempt();} catch (const std::length_error&) {failed=true;}
        check(failed && revision==game.revision() && prior==game.document().encode(),"Particle budget did not fail atomically");
    };
    refused([&]{ game.setParticles(game.revision(),root(),full); });
    game.setParticles(game.revision(),target(),full);
    const std::array requests{PlayReserve{root(),2}};
    refused([&]{game.enterPlay(game.revision(),requests);});
    check(!game.playing(),"Failed pool allocation started gameplay");
    game.undo(game.revision());
    game.enterPlay(game.revision(),requests);
    check(game.particleBudget().particles==2*e.capacity(),"Dormant copies were not counted");
    auto activate=[&](bool active,uint64_t tick) {
        const std::array edits{VisibilityEdit{root(),active}};
        game.simulate({},nullptr,edits,{},tick);
        game.finishTick(tick);
    };
    activate(true,90);
    game.finishTick(111);
    check(game.snapshot().objects[1].particles->age==state.age+21,"Pooled child inherited level uptime");
    activate(false,112);
    check(!game.snapshot().objects[1].particles,"A hidden pooled source escaped a snapshot");
    activate(true,135);
    check(game.snapshot().objects[1].particles->age==state.age,"Pooled effect failed to restart");
    std::array edits{VisualEdit{target(),{},{},{},full}};
    refused([&]{game.simulate({},nullptr,{},edits);});
    edits[0].particles=ParticleComponent{};
    game.simulate({},nullptr,{},edits);
    check(game.particleBudget().particles==2*e.capacity(),"Clearing a pooled override broke its restoration guarantee");
    game.leavePlay(game.revision());
    check(game.particleBudget().particles==e.capacity() && game.document().objects[1].particles==value,
          "Play settings escaped to the editor");
}

constexpr unsigned width=192,height=160;
using Image=std::vector<uint32_t>;
struct Blob {
    unsigned area{};
    double x{},y{};
};

Blob measure(const Image& pixels,const Image& base) {
    Blob blob;
    for (size_t i=0;i<pixels.size();++i) {
        auto green=[](uint32_t p) { return int(p>>8&255); };
        if (green(pixels[i])<green(base[i])+40) continue;
        ++blob.area;
        blob.x+=double(i%width)+.5;
        blob.y+=double(i/width)+.5;
    }
    if (blob.area) {
        blob.x/=blob.area;
        blob.y/=blob.area;
    }
    std::cout << "Particle coverage=" << blob.area << ", center=" << blob.x << ',' << blob.y << '\n';
    return blob;
}

void render() {
    Fixture f;
    (void)f.create();
    cosmic::Application app({.mode=cosmic::WindowMode::Offscreen});
    auto session=cosmic::scene::Session::load(f.scene);
    cc::RenderAssets assets(session,session.revision(),f.recipe,2);
    assets.publish();
    auto geometry=assets.geometry();
    const auto shaders=cosmic::standard::shaders(geometry);
    cosmic::RendererOptions options;
    options.validate=true;
    options.gi=cosmic::GlobalIllumination::Environment;
    options.ambient=cosmic::AmbientMode::Off;
    options.antialiasing=cosmic::AntiAliasing::Off;
    options.optics=false;
    options.viewportCapacity=1;
    options.lazyViewports=true;
    cosmic::Renderer renderer(cosmic::OffscreenTarget{width,height},geometry,shaders,options);
    cosmic::View view{};
    view.verticalFovRadians=1.f;
    view.eye={.125f,0,3};
    view.target={.125f,0,0};
    view.cut=view.resetTransport=true;
    view.lighting.sunLux=0;
    view.lighting.skyLux=.02f;
    view.lighting.ev100=0;
    auto image=[&] {
        Image pixels(width*height);
        renderer.renderDisplay(view,assets.target(),pixels);
        return pixels;
    };
    const auto base=image();
    ParticleSource source;
    auto& e=source.emitter;
    view.particles={&source,1};
    source.world[3]={.125f,0,.5f,1};
    e.rate=0;
    e.burst=1;
    e.velocity={1,0,0};
    e.acceleration={0,-1,0};
    e.spread=0;
    e.drag=.7f;
    e.radius=e.endRadius=.17f;
    e.color=e.endColor={0,5,0,1};
    e.edge=.5f;
    const auto first=image();
    auto start=measure(first,base);
    check(start.area>150 && std::abs(start.x-width*.5)<1 && std::abs(start.y-height*.5)<1,"Particle missing at birth");
    source.ticks=60;
    const auto moved=image();
    auto next=measure(moved,base);
    const auto a=(1-std::exp(-.35))/.7,b=(.5-a)/.7,pixelsPerMetre=.5*height/std::tan(.5)/2.5;
    check(next.area>150 && std::abs(next.x-start.x-a*pixelsPerMetre)<1 &&
          std::abs(next.y-start.y-b*pixelsPerMetre)<1,"GPU particle missed analytic trajectory");
    check(moved==image(),"A held tick advanced simulation");
    source.ticks=e.lifetime;
    check(base==image(),"A dead sprite remained visible");
    source.ticks=0;
    check(first==image(),"Seeking back to the first tick changed the particle");
    source.world[3].z=-1;
    check(base==image(),"Particle ignored a foreground surface");
    source.world[3].z=.5f;
    source.visible=false;
    check(base==image(),"Hidden particle still rendered");
    source.visible=true;
    e.radius=-1;
    reject([&]{ (void)image(); });
    e.radius=e.endRadius;
    check(first==image(),"An invalid emitter poisoned the next frame");

    e.rate=143;
    e.burst=0;
    e.extent={.7f,.5f,.2f};
    e.additive=false;
    e.stretch=.07f;
    e.spread=.6f;
    source.ticks=(uint64_t(1)<<34)+23;
    const auto field=image();
    check(measure(field,base).area>1000,"Stream dispersion did not cover the expected area");
    ++e.seed;
    check(field!=image(),"Seed did not affect particle placement");
    --e.seed;
    check(field==image(),"Restoring the seed changed the field");

    // Exercise prefix lookup across inactive sources, growth after both
    // slots have been submitted, and a view created after first dispatch.
    std::vector<ParticleSource> sources(257,source);
    for (unsigned i=0;i<sources.size();++i) {
        auto& current=sources[i];
        current.visible=(i%3)==1;
        current.emitter.seed=i;
        current.emitter.rate=1;
        current.emitter.burst=1;
        current.emitter.color=current.emitter.endColor={2,0,0,.5f};
    }
    sources.back()=source;
    view.particles=sources;
    auto mixed=image();
    check(mixed!=field && measure(mixed,base).area>1000,"Missing particles from a later active emitter");
    const auto secondary=renderer.createViewport(112,96);
    auto alternate=view;
    alternate.orthographicHeight=4;
    alternate.particles={&source,1};
    const cosmic::CameraRender views[]={{secondary,alternate},{{},view}};
    Image result(width*height);
    check(renderer.renderViews(assets.target(),views,{result}) && result==mixed,"Secondary camera mutated primary particles");
    renderer.destroyViewport(secondary);

    const auto buffers=renderer.frameBuffers();
    check(std::ranges::any_of(buffers,[](const auto& entry){return entry.name.ends_with("particleSprites") && entry.bytes>=64*512;}),
          "Particle GPU storage missing from memory accounting");
    // Drive both device limits in one frame, then reject a single extra
    // slot without losing the previous allocation or poisoning the camera.
    auto cloud=source;
    cloud.ticks=0;
    cloud.emitter.rate=0;
    cloud.emitter.burst=ParticleEmitter::maxParticles/ParticleEmitter::maxEmitters;
    cloud.emitter.extent={8,6,0};
    cloud.emitter.radius=.04f;
    cloud.emitter.color={0,1,0,1};
    cloud.emitter.additive=true;
    cloud.emitter.stretch=0;
    sources.assign(ParticleEmitter::maxEmitters,cloud);
    for (uint32_t i=0;i<sources.size();++i) sources[i].emitter.seed=i;
    view.particles=sources;
    auto full=image();
    check(measure(full,base).area>width*height/2,"GPU field at capacity did not cover the image");
    check(std::ranges::any_of(renderer.frameBuffers(),[](const auto& entry) {
        return entry.name.ends_with("particleSprites") && entry.bytes==64*ParticleEmitter::maxParticles;
    }),"Missing full particle allocation");
    ++sources.front().emitter.burst;
    bool refused=false;
    try { (void)image(); }
    catch (const std::length_error&) { refused=true; }
    --sources.front().emitter.burst;
    check(refused && full==image(),"A rejected particle allocation changed the next frame");

    if (renderer.info().pathTracingAvailable) {
        renderer.setPathTracing(true);
        view.particles={&source,1};
        source.visible=false;
        auto initial=image();
        source.visible=true;
        check(measure(image(),initial).area>1000,"Particle missing on reference camera");
        renderer.setPathTracing(false);
    }
    view.particles={};
    check(base==image(),"Removing the last particle changed the underlying image");
    check(std::ranges::none_of(renderer.frameBuffers(),[](const auto& entry){return entry.name.ends_with("particleSprites");}),
          "Particle storage outlived its view");
}
} // namespace

int main(int argc,char** argv) {
    try {
        if (argc==2 && std::string_view(argv[1])=="--schedule") {
            schedule();
            authored();
        }
        else {
            render();
            check(!cosmic::Renderer::validationErrors(),"GPU validation errors during particle checks");
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
