#include "ContentFixture.hpp"
#include <Application/Application.hpp>
#include <Content/LevelView.hpp>
#include <Core/Telemetry.hpp>
#include <Core/JobScheduler.hpp>
#include <Renderer/Emitters.hpp>
#include <Renderer/PreparedSurface.hpp>
#include <Renderer/Standard.hpp>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <vector>

namespace {
using namespace content_test;
namespace sc=cosmic::scene;

void checkDeferredView(const sc::Session& room,const cc::LevelAssetsPtr& assets,cosmic::RendererOptions options,
                       cosmic::DebugView debug) {
    using namespace cosmic;
    constexpr uint32_t width=96,height=64;
    const bool depth=debug==DebugView::Depth;
    options.debug=debug;
    enum class Program { Standard, Original, Override };
    const auto capture=[&](Program program) {
        cc::LevelUpload upload(assets,cc::LevelUpload::requiredBytes(*assets));
        const auto geometry=upload.geometry();
        auto shaders=standard::shaders(geometry);
        std::vector<uint32_t> original;
        if (program==Program::Original) {
            // Owning an identical copy requests the full programmable
            // pipeline, providing a pixel reference for the specialization.
            const auto code=shaders.deferred.lighting;
            original.assign(code.begin(),code.end());
            shaders.deferred.lighting=original;
        } else if (program==Program::Override) {
            shaders.deferred.lighting=shaders.skyFragment;
        }
        trace::Recorder recorder(1024);
        recorder.configure(0,true);
        trace::Binding binding(recorder,{1,2,7,0});
        Renderer renderer(OffscreenTarget{width,height},geometry,shaders,options);
        std::vector<trace::Event> jobs(1024);
        jobs.resize(recorder.read(0,jobs).count);
        const auto built=[&](std::string_view label) {
            return std::ranges::any_of(jobs,[&](const auto& job) {
                return job.kind==trace::Kind::PipelineJob && job.label.data()==label;
            });
        };
        const bool compact=program==Program::Standard;
        check(built(depth ? "depth" : "background")==compact && built("lighting")!=compact &&
              built("resolve")==(!compact && renderer.info().path==RenderPath::Visibility),
              "Unexpected deferred pipelines for an empty or depth-only view");
        cc::LevelView live(renderer,room,upload);
        live.publish(room);
        View view{};
        view.eye={.125f,0,4};
        view.target={.125f,0,0};
        view.verticalFovRadians=1;
        view.cut=true;
        std::array<std::vector<uint32_t>,2> images;
        for (auto& pixels:images) {
            pixels.resize(width*height);
            renderer.renderDisplay(view,live.target(),pixels);
            if (depth && program==Program::Standard) {
                const auto hit=renderer.pickDisplay({{.55f,.55f},1},live.target());
                check(hit.hit && std::abs(hit.hit->depth-view.eye.z)<.01f &&
                      !renderer.pickDisplay({{.01f,.01f},2},live.target()).hit,
                      "Depth inspection changed the visible surface or pick depth");
            }
            view.orthographicHeight=3.25f;
            view.eye.z=350;
            view.nearClip=0;
            view.farClip=500;
        }
        return images;
    };
    const auto pixels=capture(Program::Standard);
    check(pixels==capture(Program::Original),"Compact deferred view changed the original display pixels");
    for (const auto& image:pixels) {
        check(std::ranges::any_of(image,[](uint32_t color){ return (color&0xffffffu)!=0; }),
              "Expected visible sky or a surface in the deferred view");
        if (depth) check(!(image.front()&0xffffffu) && (image[(height/2)*width+width/2]&0xffffffu),
                         "Depth view lost foreground or background coverage");
    }
    if (depth) check(pixels!=capture(Program::Override),"A custom deferred lighting shader was replaced");
}

void exercise(bool rays, bool windowed) {
    Fixture f;
    const auto source=f.create();
    const auto index=f.root/"Game.cindex";
    cc::StreamPack::saveNew(*source,f.pack,index);
    const auto full=source->stats().payloadBytes;
    const auto pool=cc::StreamPack::open(f.pack,index,full);
    cosmic::Application application({.width=320, .height=180,
        .mode=windowed ? cosmic::WindowMode::Hidden : cosmic::WindowMode::Offscreen});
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
    if (!windowed) {
        // A title screen and pause menu are allowed to have no models.
        // Exercise real device startup, arrival and retirement at zero cost.
        auto title=sc::Session::load(f.scene);
        const auto menu=cc::StreamPack::open(f.pack,index,full);
        title.setCatalog(title.revision(),menu.catalog());
        title.setComponents(title.revision(),title.world().find(title.document().objects[1].transform.id),{},{},{});
        if (!rays) {
            checkDeferredView(title,menu.prepare(title.document()),options,cosmic::DebugView::Lit);
            checkDeferredView(a,menu.prepare(a.document()),options,cosmic::DebugView::Depth);
        }
        cc::LevelUpload initial(menu.prepare(title.document()),0);
        const auto background=initial.geometry();
        check(background.backgroundOnly && !initial.uploadBytes() && !menu.activeBytes(),
              "Empty screen retained a payload");
        initial.checkScene(title);
        auto menuOptions=options;
        menuOptions.viewportCapacity=1;
        cosmic::Renderer display(cosmic::OffscreenTarget{320,180},background,cosmic::standard::shaders(background),menuOptions);
        // Only the secondary camera requests tracing on the first world.
        // It must provision the backend even when the primary is raster.
        const auto extra=display.createViewport(64,64);
        display.setPathTracing(extra,rays);
        check(!display.canPathTrace() && !display.info().pathTracingActive && !display.viewportInfo(extra).pathTracing,
              "An empty title activated a missing tracing backend");
        cc::LevelView screen(display,title,initial);
        cosmic::View view{};
        view.setCamera(sc::cameraPose(title,title.world().find(camera)));
        check(display.render(view,screen.target()),"Failed to present an empty title");
        {
            cc::LevelUpload world(menu.prepare(a.document(),screen.assets()),stage);
            const auto candidate=world.geometry();
            const auto current=display.info().geometryRevision;
            try {
                display.replaceGeometry(candidate,cosmic::standard::shaders(candidate),1);
                throw std::runtime_error("A new world bypassed its GPU allocation limit");
            } catch (const cosmic::AllocationLimitExceeded&) {}
            check(display.info().geometryRevision==current &&
                  display.memoryStats().allocationLimit==menuOptions.allocationLimit &&
                  display.render(view,screen.target()),"Failed exchange lost the menu or its original GPU limit");
            screen.replace(display,a,world);
            check(menu.activeBytes() && !display.info().pathTracingActive &&
                  display.viewportInfo(extra).pathTracing==rays && display.render(view,screen.target()) &&
                  display.renderViewport(extra,view,screen.target()),"Failed to restore tracing after an empty title");
            display.setPathTracing(rays);
        }
        {
            cc::LevelUpload pause(menu.prepare(title.document(),screen.assets()),0);
            screen.replace(display,title,pause);
            check(!display.info().pathTracingActive && !display.viewportInfo(extra).pathTracing &&
                  display.render(view,screen.target()),"Failed to return to a menu");
        }
        check(!menu.activeBytes(),"A departed world remained resident in the menu");
        if (rays) {
            display.setPathTracing(extra,false);
            cc::LevelUpload resumed(menu.prepare(a.document(),screen.assets()),stage);
            screen.replace(display,a,resumed);
            check(display.info().pathTracingActive && !display.viewportInfo(extra).pathTracing &&
                  display.render(view,screen.target()),"Paused tracing did not preserve each camera's latest request");
        }
    }
    cosmic::trace::Recorder recorder(128);
    cosmic::trace::Binding binding(recorder,{1,2,7,0});
    // The geometry descriptor owns the native image callbacks. Drop that
    // test-only lease before measuring the resident level's CPU payload.
    auto renderer=[&] {
        const auto geometry=first->geometry();
        const auto programs=cosmic::standard::shaders(geometry);
        return windowed ? cosmic::Renderer(*application.window(),geometry,programs,options) :
                          cosmic::Renderer(cosmic::OffscreenTarget{320,180},geometry,programs,options);
    }();
    cc::LevelView live(renderer,a,*first);
    check(!first->pending(),"Initial upload was not consumed");
    first.reset();

    // The disabled recorder still exposes bounded device accounting. A
    // successful submit pins the pipeline until the queue is known idle.
    live.publish(a);
    cosmic::View start{};
    start.setCamera(sc::cameraPose(a,a.world().find(camera)));
    const auto initial=renderer.memoryStats().allocatedBytes();
    renderer.setAllocationLimit(initial);
    bool limited=false;
    try { renderer.reserveFrames(start,live.target()); }
    catch (const cosmic::AllocationLimitExceeded&) { limited=true; }
    check(limited && !renderer.sceneStats().submissionId &&
          !renderer.memoryStats().frameLeases && renderer.memoryStats().allocatedBytes()==initial,
          "Failed startup reservation leaked resources or submitted a frame");
    renderer.setAllocationLimit(0);
    check(renderer.reserveFrames(start,live.target()),"Missing initial frame reservation");
    const auto reserved=renderer.memoryStats().allocatedBytes();
    const auto targetVersion=renderer.info().targetRevision;
    check(reserved>initial && !renderer.sceneStats().submissionId && !recorder.memory().device.submission &&
          !renderer.memoryStats().frameLeases && renderer.reserveFrames(start,live.target()) &&
          reserved==renderer.memoryStats().allocatedBytes(),"Startup reservation was not idempotent");
    check(renderer.render(start,live.target()),"No initial asynchronous submission");
    check(renderer.sceneStats().submissionId==1 && renderer.info().targetRevision==targetVersion &&
          renderer.memoryStats().allocatedBytes()==reserved,"The initial frame ignored its reservation");
    reject([&] { (void)renderer.reserveFrames(start,live.target()); });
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
        // Activate midway through a layer. The upload must resume at
        // the next row without discarding or uploading the prefix twice.
        const auto partial=live.prepare(renderer,home,4ull*side*(side/2),false);
        check(partial.stage==cosmic::GeometryStage::Textures && partial.bytes==2ull*side*side,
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
    // The active world keeps drawing during a level prefetch. A resize
    // must not discard texture progress or an uploaded library, even if
    // the old level uses the new dimensions before publication.
    cc::LevelUpload resized(pool.prepare(b.document()),stage);
    cosmic::JobScheduler jobs(2);
    (void)resized.prepareSurface(renderer.surfacePlan(),jobs,128ull<<20);
    const auto incoming=resized.geometry();
    const auto layerBytes=uint64_t(incoming.baseColor.size)*incoming.baseColor.size*4;
    const auto firstLayer=live.prepare(renderer,resized,layerBytes/2,false);
    check(firstLayer.stage==cosmic::GeometryStage::Textures && firstLayer.bytes==layerBytes/2,
          "Resize test missed the first texture slice");
    uint64_t uploaded=firstLayer.bytes;
    auto drawCurrent=[&] {
        live.publish(a);
        check(renderer.render(start,live.target()),"Missing frame during resize preparation");
    };
    auto resize=[&](uint32_t width,uint32_t height) {
        if (windowed) {
            if (!SDL_SetWindowSize(application.window(),int(width),int(height)) || !SDL_SyncWindow(application.window()))
                throw std::runtime_error(SDL_GetError());
            renderer.resize();
        } else renderer.resize(cosmic::OffscreenTarget{width,height});
    };
    const auto surface=renderer.info().surfaceRevision;
    resize(307,171);
    drawCurrent();
    for (int i=0;;++i) {
        const auto step=live.prepare(renderer,resized,32ull<<20);
        if (step.stage==cosmic::GeometryStage::Textures) uploaded+=step.bytes;
        if (step.stage==cosmic::GeometryStage::Ready) break;
        check(i<31 && step.stage!=cosmic::GeometryStage::Direct,"Resize test did not stage a binding");
        drawCurrent();
    }
    const auto payload=incoming.baseColor.rgba.size_bytes()+incoming.surface.rgba.size_bytes();
    std::cout << "Texture bytes during resize: " << uploaded << " for " << payload << " bytes of data\n";
    check(uploaded==payload,"Resize uploaded a texture twice");
    // Resize once before a draw and once with a live render in between.
    resize(281,159);
    check(live.prepare(renderer,resized,32ull<<20).stage==cosmic::GeometryStage::Ready,
          "Resize restarted geometry uploads");
    drawCurrent();
    const auto ready=live.prepare(renderer,resized,32ull<<20);
    check(ready.stage==cosmic::GeometryStage::Ready && !ready.bytes,"Active draw discarded a prepared level");
    // The Player can publish directly from Ready, without pumping the
    // upload again after the user resizes the window.
    resize(277,149);
    drawCurrent();
    const auto targets=renderer.info().targetRevision;
    const auto frames=renderer.memoryStats().frameLeases;
    live.replace(renderer,b,resized);
    check(frames && renderer.memoryStats().frameLeases==frames &&
          renderer.info().targetRevision==targets+1,"Resize forced a cold level exchange");
    live.publish(b);
    if (windowed) {
        check(renderer.render(start,live.target()) && renderer.info().surfaceRevision>surface,
              "Window resize did not refresh the swapchain");
    } else {
        const auto mapped=renderer.renderMappedDisplay(start,live.target());
        check(mapped.size()==277*149,"Prepared level returned the wrong mapped size");
    }
    const auto size=renderer.memoryStats();
    check(size.width==277 && size.height==149,"Prepared level replacement reverted a resize");
    if (rays && renderer.usesSurfaceCache()) {
        // Automatic GI can change when travelling between levels. Drop
        // the current charts but keep the same renderer, device and art.
        cc::LevelUpload plain(pool.prepare(a.document(),live.assets()),stage);
        live.releasePayload();
        auto uncharted=plain.geometry();
        uncharted.surfaces=nullptr;
        renderer.replaceGeometry(uncharted,cosmic::standard::shaders(uncharted));
        cc::LevelView fallback(renderer,a,plain);
        check(!renderer.usesSurfaceCache() && renderer.render(start,fallback.target()),
              "Missing level without a surface atlas");
        cc::LevelUpload charted(pool.prepare(b.document(),fallback.assets()),stage);
        const auto data=charted.geometry();
        const auto mesh=data.vertices.size_bytes()+data.indices.size_bytes();
        const auto layer=uint64_t(data.baseColor.size)*data.baseColor.size*4;
        const auto limit=std::max<uint64_t>(mesh,layer);
        check(data.surfaces && mesh+data.surfaces->words.size()*sizeof(uint32_t)>limit,
              "Invalid atlas slice fixture");
        using Step=cosmic::GeometryStage;
        const auto prepareLibrary=[&](cosmic::Renderer& active,uint64_t budget) {
            for (int i=0;i<32;++i) {
                const auto step=fallback.prepare(active,charted,budget);
                if (step.stage!=Step::Textures && step.stage!=Step::Waiting) return step;
                check(step.bytes<=budget && active.render(start,fallback.target()),"Texture prefetch exceeded slice");
            }
            throw std::runtime_error("Texture prefetch stalled");
        };
        {
            // An untraced sky has no sampling distribution. Enabling
            // tracing must charge it to the same bounded queue.
            auto basic=cosmic::standard::shaders(uncharted);
            basic.deferred={};
            auto environment=options;
            environment.gi=cosmic::GlobalIllumination::Environment;
            environment.atmosphere=false;
            cosmic::Renderer forward(cosmic::OffscreenTarget{128,96},uncharted,basic,environment);
            check(forward.info().path==cosmic::RenderPath::Forward && forward.render(start,fallback.target()),
                  "Initial forward level was not rendered");
            auto sky=prepareLibrary(forward,limit);
            check(sky.stage==Step::Library && sky.bytes>=mesh && sky.bytes<=limit,
                  "Missing sky distribution prevented the bounded mesh upload");
            uint64_t skyBytes=sky.bytes;
            for (int i=0;i<32 && sky.stage!=Step::Ready;++i) {
                sky=fallback.prepare(forward,charted,1ull<<20);
                check(sky.stage!=Step::Direct && sky.bytes<=1ull<<20 &&
                      forward.render(start,fallback.target()),"Sky transfer exceeded its next slice");
                skyBytes+=sky.bytes;
            }
            check(sky.stage==Step::Ready && skyBytes>mesh,"No sampling distribution staged for the traced level");
            fallback.cancel(forward);
            check(forward.render(start,fallback.target()),"Forward world lost after cancelled sky upload");
            forward.replaceGeometry(data,cosmic::standard::shaders(data));
            check(forward.info().rays==cosmic::RayMode::Hardware,"Direct activation did not enable tracing");
        }
        auto pending=prepareLibrary(renderer,limit);
        check(pending.stage==Step::Direct && !pending.bytes,"Unprepared atlas bypassed the upload limit");
        check(charted.prepareSurface(renderer.surfacePlan(),jobs,128ull<<20)>0,
              "Uncharted level did not request incoming atlas analysis");
        // Account for the native material directory and other auxiliary
        // buffers without duplicating the renderer's private layout. Measure
        // a complete transfer, then verify the exact same charge in slices.
        const auto& indexed=charted.geometry().preparedSurface->upload();
        const auto minimum=mesh+sizeof(uint32_t)*(indexed.empty() ? data.surfaces->words.size() : indexed.size());
        constexpr uint64_t fullSlice=32ull<<20;
        const auto whole=fallback.prepare(renderer,charted,fullSlice);
        const auto bytes=whole.bytes;
        check(whole.stage==Step::Library && bytes>=minimum && bytes<=fullSlice && bytes%4==0 &&
              fallback.prepare(renderer,charted,fullSlice).stage==Step::Ready,"Incomplete library transfer");
        fallback.cancel(renderer);
        // Cancel immediately after the mesh and chart copies are
        // submitted. The old level may still have later work in flight.
        pending=prepareLibrary(renderer,bytes-1);
        check(pending.stage==Step::Library && pending.bytes==bytes-4,"Atlas ignored the aligned slice boundary");
        pending=fallback.prepare(renderer,charted,bytes);
        check(pending.stage==Step::Library && pending.bytes==4,"Library repeated the submitted prefix");
        check(renderer.render(start,fallback.target()),"Failed to queue a draw during prefetch");
        fallback.cancel(renderer);
        check(renderer.render(start,fallback.target()),"Cancellation damaged the active world");
        for (int i=0;i<32;++i) {
            pending=fallback.prepare(renderer,charted,bytes);
            if (pending.stage!=Step::Textures && pending.stage!=Step::Waiting) break;
            check(renderer.render(start,fallback.target()),"Cancelled library could not be restaged");
        }
        check(pending.stage==Step::Library && pending.bytes==bytes,"Cancelled upload could not retry");
        check(fallback.prepare(renderer,charted,bytes).stage==Step::Ready,"No incoming lighting targets");
        fallback.replace(renderer,b,charted);
        check(renderer.usesSurfaceCache() && renderer.render(start,fallback.target()),"Prepared atlas was not installed");
        std::cout << "Staged charted level from uncharted world, mesh " << mesh << " bytes, total " << bytes << '\n';
    }
    if (rays) {
        // With an emitting material, any section in the installed
        // binding can become a light after the initial preload.
        write(f.recipe,change(read(f.recipe),R"("select": "Gold")",
                              R"("select": "Gold", "surface":{"model":"emitter","nits":3000})"));
        const auto lit=cc::Library::open(f.recipe,source);
        const auto pack=f.root/"Lights.cpack", directory=f.root/"Lights.cindex";
        cc::StreamPack::saveNew(*lit,pack,directory);
        auto lamps=cc::StreamPack::open(pack,directory,full);
        auto room=sc::Session::load(f.scene);
        const auto id=room.world().find(room.document().objects[1].transform.id);
        room.setCatalog(room.revision(),lamps.catalog());
        room.setComponents(room.revision(),id,sc::Mesh{1,{1,2}},{},{});
        std::optional<cc::LevelUpload> staged(std::in_place,lamps.prepare(room.document()),full);
        {
            const auto data=staged->geometry();
            renderer.replaceGeometry(data,cosmic::standard::shaders(data));
        }
        cc::LevelView fixed(renderer,room,*staged);
        staged.reset();
        const auto& mesh=fixed.assets()->meshes().front();
        check(bool(mesh.charts),"Missing emitter chart");
        const auto retained=mesh.data->bytes(), charts=mesh.charts->bytes();
        fixed.releasePayload();
        std::cout << "Preloaded lights retained " << lamps.activeBytes() << ", geometry " << retained
                  << ", charts " << charts << std::endl;
        check(charts && lamps.activeBytes()==retained,"Light geometry retained unrelated chart or texture pages");
        const auto emitter=[&] {
            auto& target=fixed.target();
            cosmic::Lighting lighting;
            check(target.materialLights()!=nullptr,"Missing streamed emitters");
            target.materialLights()->bind(target,lighting);
            check(lighting.points.size()==1 && lighting.triangles.size()==1,"Bad light after preload");
            check(renderer.render(start,target),"Could not render a preloaded emitter");
            const auto& t=lighting.triangles.front();
            return t.a+(t.u+t.v)/3.f;
        };
        const auto beforeChange=emitter();
        room.setComponents(room.revision(),id,sc::Mesh{1,{2,1}},{},{});
        fixed.publish(room);
        check(emitter()!=beforeChange && lamps.activeBytes()==retained,"Changing a light lost the mesh lease");
    }
    std::cout << "Level swap preserved pixels after a failed graphics upload and a return. CPU payload peak "
              << pool.peakBytes() << ", upload " << stage << ", GPU steady " << after << " bytes.\n";
}
} // namespace

int main(int argc,char** argv) {
    try {
        const std::string_view mode=argc==2 ? argv[1] : "";
        if (argc>2 || (argc==2 && mode!="--rays" && mode!="--window"))
            throw std::invalid_argument("Use [--rays|--window]");
        exercise(mode=="--rays",mode=="--window");
        check(!cosmic::Renderer::validationErrors(),"GPU validation errors during level swap");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
