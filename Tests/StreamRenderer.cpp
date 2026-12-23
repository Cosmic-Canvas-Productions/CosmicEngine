#include "ContentFixture.hpp"
#include <Application/Application.hpp>
#include <Content/LevelView.hpp>
#include <Core/Telemetry.hpp>
#include <Core/JobScheduler.hpp>
#include <Renderer/Standard.hpp>
#include <SDL3/SDL_main.h>

#include <iostream>

namespace {
using namespace content_test;
namespace sc=cosmic::scene;

void exercise(bool rays) {
    Fixture f;
    const auto source=f.create();
    const auto index=f.root/"Game.cindex";
    cc::StreamPack::saveNew(*source,f.pack,index);
    const auto full=source->stats().payloadBytes;
    const auto pool=cc::StreamPack::open(f.pack,index,full);
    cosmic::Application application({.mode=cosmic::WindowMode::Offscreen});
    auto a=sc::Session::load(f.scene), b=sc::Session::load(f.scene);
    const auto camera=a.document().objects[2].transform.id;
    auto bind=[&](sc::Session& room,uint64_t layer) {
        const auto child=room.document().objects[1].transform.id;
        room.setCatalog(room.revision(),pool.catalog());
        room.setComponents(room.revision(),room.world().find(child),sc::Mesh{1,{layer,layer}},{},{});
    };
    bind(a,1);
    bind(b,2);
    auto selected=pool.prepare(a.document());
    const uint64_t stage=cc::LevelUpload::requiredBytes(*selected);
    check(stage>0 && stage<=pool.activeBytes(),"Bad staging size");
    bool refused=false;
    try { cc::LevelUpload tooLarge(selected,stage-1); }
    catch (const std::length_error&) { refused=true; }
    check(refused,"Staging limit ignored");
    std::stop_source stop;
    stop.request_stop();
    reject([&] { cc::LevelUpload cancelled(selected,stage,stop.get_token()); });
    std::optional<cc::LevelUpload> first(std::in_place,std::move(selected),stage);
    cosmic::RendererOptions options;
    options.validate=true;
    options.shareFrameScratch=rays;
    options.rays=rays ? cosmic::RayMode::Automatic : cosmic::RayMode::Off;
    options.ambient=cosmic::AmbientMode::Off;
    options.antialiasing=cosmic::AntiAliasing::Off;
    options.optics=false;
    const auto geometry=first->geometry();
    cosmic::trace::Recorder recorder(128);
    cosmic::trace::Binding binding(recorder,{1,2,7,0});
    cosmic::Renderer renderer(cosmic::OffscreenTarget{320,180},geometry,cosmic::standard::shaders(geometry),options);
    cc::LevelView live(renderer,a,*first);
    check(!first->pending(),"Initial upload was not consumed");
    first.reset();

    // The disabled recorder still exposes bounded device accounting. A
    // successful submit pins the pipeline until the queue is known idle.
    live.publish(a);
    cosmic::View start{};
    start.setCamera(sc::cameraPose(a,a.world().find(camera)));
    check(renderer.render(start,live.target()),"No initial asynchronous submission");
    const auto sample=recorder.memory();
    check(!sample.traceBytes && sample.device.submission && sample.device.world==7 &&
          sample.device.frameLeases==1 && sample.device.allocated &&
          sample.device.reserved>=sample.device.allocated &&
          renderer.memoryStats().frameLeases==1,"Missing display lease or GPU memory reading");
    renderer.waitIdle();
    check(renderer.memoryStats().frameLeases==0,"Pipeline remained pinned after queue drain");

    const auto capture=[&](const sc::Session& room) {
        live.publish(room);
        cosmic::View view{};
        view.setCamera(sc::cameraPose(room,room.world().find(camera)));
        view.lighting.sunLux=2000;
        view.lighting.skyLux=900;
        view.lighting.ev100=9;
        view.cut=true;
        const auto file=f.root/"Frame.png";
        const auto path=cosmic::pathToUtf8(file);
        check(renderer.render(view,live.target(),path.c_str()),"Missing streaming frame");
        renderer.waitIdle();
        check(renderer.memoryStats().frameLeases==0,"Capture leaked a display lease");
        return read(file);
    };
    const auto expected=capture(a);
    check(capture(a)==expected,"Unstable reference frame");
    const auto before=renderer.memoryStats().allocatedBytes();
    const auto key=live.target().geometryKey();
    const auto revision=renderer.info().geometryRevision;
    {
        auto landing=pool.prepare(b.document(),live.assets());
        check(pool.activeBytes()==full && landing->usage().reusedMeshes==1,"Shared mesh missing");
        cc::LevelUpload next(std::move(landing),stage);
        cosmic::JobScheduler jobs(4);
        const auto plan=renderer.surfacePlan();
        check(!next.prepareSurface(plan,jobs,0),"Zero preparation budget ignored");
        const auto derived=next.prepareSurface(plan,jobs,128ull<<20);
        check(bool(derived)==bool(next.geometry().preparedSurface),"Inconsistent surface analysis");
        reject([&] { live.replace(renderer,a,next); });
        check(next.pending() && renderer.usesGeometry(key),"Mismatched scene was published");
        renderer.setAllocationLimit(before);
        bool budgeted=false;
        try { live.replace(renderer,b,next); }
        catch (const cosmic::AllocationLimitExceeded& e) {
            budgeted=e.limit==before && e.active+e.requested>e.limit;
        }
        check(budgeted && next.pending() && renderer.usesGeometry(key) &&
              renderer.info().geometryRevision==revision && renderer.memoryStats().allocatedBytes()==before,
              "Rejected upload changed renderer ownership, revision or allocations");
        renderer.setAllocationLimit(0);
        check(capture(a)==expected,"Rejected level changed the visible frame");
        constexpr uint64_t slice=32ull<<20;
        using Step=cosmic::GeometryStage;
        check(live.prepare(renderer,next,1).stage==Step::Direct,"Oversized layer scheduled");
        const auto side=next.geometry().baseColor.size;
        const auto oneLayer=uint64_t(side)*side*4;
        auto progress=live.prepare(renderer,next,oneLayer,false);
        check(progress.stage==Step::Textures && progress.bytes==oneLayer,"Missing speculative texture upload");
        progress=live.prepare(renderer,next,oneLayer,false);
        check(progress.stage==Step::Textures && progress.bytes==oneLayer,"Second texture slot stalled");
        live.cancel(renderer);
        check(renderer.memoryStats().allocatedBytes()==before && capture(a)==expected,
              "Cancelled upload leaked or changed the visible frame");
        for (int i=0;i<32;++i) {
            progress=live.prepare(renderer,next,slice);
            check(progress.stage!=Step::Direct && progress.bytes<=slice && next.pending() &&
                  renderer.usesGeometry(key) && renderer.info().geometryRevision==revision &&
                  capture(a)==expected,"Prepared geometry affected the active level");
            if (progress.stage==Step::Ready) break;
        }
        check(progress.stage==Step::Ready,"No publishable binding");
        renderer.setAllocationLimit(before);
        check(renderer.memoryStats().allocatedBytes()==before &&
              live.prepare(renderer,next,slice).stage==Step::Direct,"Budget change retained prepared binding");
        renderer.setAllocationLimit(0);
        for (int i=0;i<32;++i) {
            progress=live.prepare(renderer,next,slice);
            if (progress.stage==Step::Ready) break;
            live.publish(a);
            check(renderer.render(start,live.target()),"Retry disturbed the active level");
        }
        check(progress.stage==Step::Ready,"Retry did not finish");
        const auto leases=renderer.memoryStats().frameLeases;
        check(leases>0,"No live frames during exchange");
        live.replace(renderer,b,next);
        check(!next.pending() && !renderer.usesGeometry(key) &&
              renderer.usesGeometry(live.target().geometryKey()),"Failed to exchange bindings");
        check(renderer.memoryStats().frameLeases==leases,"Retiring frames disappeared at publication");
        live.publish(b);
        check(renderer.render(start,live.target()) && renderer.memoryStats().frameLeases==leases+1,
              "New submission overtook a retired frame");
        check(renderer.render(start,live.target()) && renderer.memoryStats().frameLeases==2,
              "Retired frames outlived their fence");
        bool consumed=false;
        try { live.replace(renderer,b,next); }
        catch (const std::logic_error&) { consumed=true; }
        check(consumed && capture(b)!=expected,"Consumed upload reused or material failed to change");
        check(pool.activeBytes()==full,"Retired pages freed before upload disposal");
    }
    check(pool.activeBytes()==live.assets()->usage().residentBytes && pool.activeBytes()<full,
          "Retired CPU art still resident");
    {
        cc::LevelUpload home(pool.prepare(a.document(),live.assets()),stage);
        const auto side=home.geometry().baseColor.size;
        check(live.prepare(renderer,home,uint64_t(side)*side*4,false).stage==cosmic::GeometryStage::Textures,
              "Partial return did not begin");
        live.replace(renderer,a,home);
    }
    check(capture(a)==expected && capture(a)==expected,"Round trip changed visible pixels");
    const auto after=renderer.memoryStats().allocatedBytes();
    check(after==before,"Round trip changed steady GPU allocations");
    live.releasePayload();
    check(!pool.activeBytes() && !live.assets(),"The fixed GPU binding retained CPU pages");
    a.setCatalog(a.revision(),pool.catalog());
    check(capture(a)==expected && !pool.activeBytes(),"Releasing CPU payload changed presentation");
    // A prepared binding may own complete attachments for the current
    // extent. Resize after it becomes ready, without an intervening draw.
    cc::LevelUpload resized(pool.prepare(b.document()),stage);
    cosmic::JobScheduler jobs(2);
    (void)resized.prepareSurface(renderer.surfacePlan(),jobs,128ull<<20);
    for (int i=0;;++i) {
        const auto step=live.prepare(renderer,resized,32ull<<20).stage;
        if (step==cosmic::GeometryStage::Ready) break;
        check(i<31 && step!=cosmic::GeometryStage::Direct,"Resize test did not stage a binding");
        live.publish(a);
        check(renderer.render(start,live.target()),"Missing frame during resize preparation");
    }
    renderer.resize(cosmic::OffscreenTarget{281,159});
    check(live.prepare(renderer,resized,32ull<<20).stage==cosmic::GeometryStage::Ready,
          "Resize restarted geometry uploads");
    renderer.resize(cosmic::OffscreenTarget{277,149});
    live.replace(renderer,b,resized);
    live.publish(b);
    const auto mapped=renderer.renderMappedDisplay(start,live.target());
    const auto size=renderer.memoryStats();
    check(mapped.size()==277*149 && size.width==277 && size.height==149,
          "Prepared level replacement reverted an offscreen resize");
    std::cout << "Level swap preserved pixels after a failed graphics upload and a return. CPU payload peak "
              << pool.peakBytes() << ", upload " << stage << ", GPU steady " << after << " bytes.\n";
}
} // namespace

int main(int argc,char** argv) {
    try {
        if (argc>2 || (argc==2 && std::string_view(argv[1])!="--rays")) throw std::invalid_argument("Use [--rays]");
        exercise(argc==2);
        check(!cosmic::Renderer::validationErrors(),"GPU validation errors during level swap");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
