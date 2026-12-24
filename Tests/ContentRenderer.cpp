#include "ContentFixture.hpp"
#include <Application/Application.hpp>
#include <Content/RenderAssets.hpp>
#include <Renderer/Standard.hpp>
#include <Renderer/Emitters.hpp>
#include <SDL3/SDL_main.h>

#include <iostream>
#include <thread>

namespace {
using namespace content_test;
using Clock = std::chrono::steady_clock;
using cc::ReloadState;

void sharedPack(bool rays) {
    Fixture f;
    const auto first = f.create();
    const auto recipe = f.directory/"Both.json";
    write(f.source/"Second.gltf",change(model(),"Tex%20%C3%A9.png","Second.png"));
    write(f.source/"Second.png",image(blue));
    cc::Loader loader(2);
    auto library = loader.addSource(f.recipe,"Source/Second.gltf",recipe,{},first);
    library->saveNew(f.pack);
    cosmic::Application host({.mode=cosmic::WindowMode::Offscreen});
    auto session = cosmic::scene::Session::load(f.scene);
    const auto child = session.document().objects[1].transform.id;
    const auto camera = session.document().objects[2].transform.id;
    cc::RenderAssets assets(session,session.revision(),f.pack,2);
    const auto geometry = assets.geometry();
    const auto materials=assets.target().materials();
    check(materials.size()==assets.library().materials().size(),"Lost material bindings");
    for (size_t i=0;i<materials.size();++i) {
        const auto& pixels=*assets.library().materials()[i].data;
        const auto& material=materials[i];
        if (pixels.decal) check(material.decal,"Water response replaced decal opacity");
        else check(material.parameters.z==(pixels.cutoff>0 ? 0.f : 1.f) && material.parameters.w==pixels.cutoff,
                   "Game lighting lost water response or cutout coverage");
    }
    check(geometry.vertices.size() == 6 && geometry.indices.size() == 6 &&
          geometry.baseColor.rgba.size() == 2*16*16*4 && geometry.surface.rgba.size() == 2*16*16*4 &&
          geometry.surfaces && geometry.surfaces->ranges.size() == 2,"Upload expanded shared streams");
    cosmic::RendererOptions options;
    options.validate = true;
    options.rays = rays ? cosmic::RayMode::Automatic : cosmic::RayMode::Off;
    options.ambient = cosmic::AmbientMode::Off;
    options.antialiasing = cosmic::AntiAliasing::Off;
    options.optics = false;
    cosmic::Renderer renderer(cosmic::OffscreenTarget{320,180},geometry,cosmic::standard::shaders(geometry),options);
    assets.releaseUpload();
    const auto capture = [&](uint64_t id) {
        const auto& mesh = *assets.library().mesh(id);
        session.setComponents(session.revision(),session.world().find(child),
                              cosmic::scene::Mesh{id,mesh.materials},{},{});
        assets.publish();
        cosmic::View view{};
        view.setCamera(cosmic::scene::cameraPose(session,session.world().find(camera)));
        view.lighting.sunLux = 2000;
        view.lighting.skyLux = 900;
        view.lighting.ev100 = 9;
        view.cut = true;
        const auto file = f.root/"Shared.png";
        const auto path = cosmic::pathToUtf8(file);
        check(renderer.render(view,assets.target(),path.c_str()),"Shared image failed");
        renderer.waitIdle();
        return read(file);
    };
    unsigned revision = 0;
    const auto reload = [&](ReloadState state, uint32_t layers) {
        library = loader.open(recipe,library);
        const auto next = f.root/(std::to_string(++revision)+".cpack");
        library->saveNew(next);
        // Test-only pack path in the private fixture. No worker is active
        // while switching the input for the next explicit reload.
        fs::copy_file(next,f.pack,fs::copy_options::overwrite_existing);
        const auto request = assets.requestReload();
        const auto end = Clock::now()+std::chrono::seconds(30);
        while (Clock::now() < end) {
            if (const auto result = assets.poll(renderer)) {
                if (result->error) std::rethrow_exception(result->error);
                check(result->request == request && result->stats.packed && result->state == state &&
                      result->stats.pixelStreams == layers && result->stats.geometryStreams == 1,
                      "Wrong packed reload plan");
                if (state == ReloadState::Patched)
                    check(result->patchedLayers == 1 && result->patchedBytes == 16*16*4,
                          "Shared texture was patched more than once");
                if (state == ReloadState::Unchanged)
                    check(result->stats.meshesReused == 2 && result->stats.materialsReused == 4,
                          "Identical pack was rebuilt before the upload");
                return;
            }
            std::this_thread::yield();
        }
        throw std::runtime_error("Shared pack reload timeout");
    };
    const auto original = capture(1);
    check(capture(2) == original,"Alias changed material or geometry");
    reload(ReloadState::Unchanged,2);
    write(f.source/"Second.png",image(red));
    reload(ReloadState::Replaced,3);
    const auto revised = capture(2);
    check(revised != original && capture(1) == original,"Detached texture modified the other material");
    write(f.source/f.texture,image(red));
    reload(ReloadState::Replaced,2);
    check(capture(1) == revised && capture(2) == revised,"Merged alias used the wrong texture");
    const auto warm = assets.library().material(1)->data;
    write(f.source/f.texture,image(blue));
    write(f.source/"Second.png",image(blue));
    reload(ReloadState::Patched,2);
    check(capture(2) == original && capture(1) == original,"Shared upload did not reach both assets");

    // Consecutive changes with no intervening render own one staging
    // buffer at most. Destroy caller storage immediately after enqueue.
    const auto bytes = renderer.memoryStats().allocatedBytes();
    const auto changeLayer = [&](const cc::Pixels& layer) {
        auto temporary = layer.color;
        const cosmic::TexturePatch edit{assets.library().material(1)->storage.slot,temporary,{}};
        renderer.replaceTextureLayers(assets.target().geometryKey(),std::array{edit});
        std::ranges::fill(temporary,0);
    };
    const auto& cool = *assets.library().material(1)->data;
    changeLayer(*warm);
    const auto staging = renderer.memoryStats().allocatedBytes();
    check(staging > bytes,"Dropped upload storage before completion");
    for (unsigned i = 0; i < 16; ++i) {
        changeLayer(i%2 ? *warm : cool);
        check(renderer.memoryStats().allocatedBytes() == staging,"Accumulated upload buffers");
    }
    renderer.setAllocationLimit(1);
    try {
        changeLayer(cool);
        throw std::runtime_error("Accepted a denied texture change");
    } catch (const cosmic::AllocationLimitExceeded&) {}
    renderer.setAllocationLimit(0);
    check(capture(1) == revised && renderer.memoryStats().allocatedBytes() == bytes,
          "Rejected upload changed submitted pixels or retained storage");
    changeLayer(cool);
    renderer.waitIdle();
    check(renderer.memoryStats().allocatedBytes() == bytes && capture(2) == original,"Idle retained an upload");
    changeLayer(*warm); // Renderer teardown must also drain the pending work.
    std::cout << "Packed aliases shared, split, merged and patched correctly\n";
}

void verify(unsigned cycles, bool rays) {
    Fixture f;
    const auto original = f.create();
    cosmic::Application host({.mode=cosmic::WindowMode::Offscreen});
    auto session = cosmic::scene::Session::load(f.scene);
    const auto& objects = session.document().objects;
    check(objects.size() == 3 && objects[1].mesh && objects[2].camera,"Invalid imported fixture");
    const auto parentId = objects[0].transform.id;
    const auto childId = objects[1].transform.id;
    const auto cameraId = objects[2].transform.id;
    cc::RenderAssets assets(session,session.revision(),f.recipe,2);
    cosmic::RendererOptions options;
    options.validate = true;
    options.rays = rays ? cosmic::RayMode::Automatic : cosmic::RayMode::Off;
    options.viewportCapacity = 1;
    options.ambient = cosmic::AmbientMode::Off;
    options.antialiasing = cosmic::AntiAliasing::Off;
    options.optics = false;
    const auto geometry = assets.geometry();
    cosmic::Renderer renderer(cosmic::OffscreenTarget{320,180},geometry,cosmic::standard::shaders(geometry),options);
    assets.releaseUpload();
    check(renderer.usesGeometry(assets.target().geometryKey()) &&
          !renderer.usesGeometry(std::make_shared<cosmic::GeometryIdentity>()) &&
          !renderer.usesGeometry({}),"Wrong renderer library identity");
    check(!assets.pending() && !assets.poll(renderer),"Unexpected reload at startup");
    check(!assets.waitForReload(renderer,std::chrono::seconds(1)),"Idle wait returned an asset");
    reject([&] { (void)assets.waitForReload(renderer,std::chrono::milliseconds(-1)); });
    const auto camera = [&] {
        cosmic::View view{};
        view.setCamera(cosmic::scene::cameraPose(session,session.world().find(cameraId)));
        view.lighting.sunLux = 2000;
        view.lighting.skyLux = 900;
        view.lighting.ev100 = 9;
        return view;
    };
    const auto capture = [&](bool cut = true) {
        assets.publish();
        auto view = camera();
        view.cut = cut;
        const auto imageFile = f.root/"Render.png";
        const auto path = cosmic::pathToUtf8(imageFile);
        check(renderer.render(view,assets.target(),path.c_str()),"Offscreen frame failed");
        renderer.waitIdle();
        return read(imageFile);
    };
    const auto await = [&](uint64_t token, ReloadState expected) {
        const auto start = Clock::now();
        check(assets.pending(),"Lost reload request");
        while (Clock::now()-start < std::chrono::seconds(30)) {
            if (auto result = assets.poll(renderer)) {
                if (result->error && expected != ReloadState::Failed) std::rethrow_exception(result->error);
                check(result->request == token && result->state == expected && !assets.pending() &&
                      !assets.poll(renderer),"Superseded or incorrect load result");
                std::cout << "Reload " << token << " prepare="
                          << std::chrono::duration<double,std::milli>(result->preparation).count()
                          << " ms install=" << std::chrono::duration<double,std::milli>(result->installation).count()
                          << " ms patched=" << result->patchedBytes << " bytes\n";
                return *result;
            }
            std::this_thread::yield();
        }
        throw std::runtime_error("Reload timed out");
    };
    // Both in-flight slots acquire their capture buffers lazily. Compare
    // allocation counts at the same point after every full replacement.
    const auto firstImage = capture();
    const auto firstBytes = renderer.memoryStats().allocatedBytes();
    const auto initial = capture();
    const auto bytes = renderer.memoryStats().allocatedBytes();
    std::cout << "First two captures " << firstImage.size() << " vs " << initial.size()
              << " same=" << (firstImage == initial) << " allocations=" << firstBytes << " vs " << bytes << '\n';
    check(initial == capture(),"Successive unchanged captures differ");
    const auto firstScene = assets.target().id();
    const auto first = assets.target().find({childId,0}).value();
    const auto version = renderer.info().geometryRevision;
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
        (void)assets.requestReload();
        const auto token = assets.requestReload();
        auto complete = assets.waitForReload(renderer,std::chrono::milliseconds::zero());
        if (!complete) {
            check(assets.pending(),"Zero wait discarded a request");
            complete = assets.waitForReload(renderer,std::chrono::seconds(30));
        }
        check(complete && complete->request == token && complete->state == ReloadState::Unchanged &&
              !assets.pending() && !assets.poll(renderer),"Offline wait accepted the wrong request");
    }
    const auto same = await(assets.requestReload(),ReloadState::Unchanged);
    check(same.stats.materialsReused == 2 && !same.stats.imagesDecoded && !same.stats.chartsBaked &&
          !same.installation.count() &&
          renderer.info().geometryRevision == version && assets.target().contains(first),"Unchanged reload replaced geometry");

    // A pack with identical pixels must still become the new source.
    // Exercise both rollback and supersession with the old recipe broken.
    original->saveNew(f.pack);
    reject([&] { (void)assets.requestLibrary({}); });
    await(assets.requestLibrary(f.pack),ReloadState::Unchanged);
    write(f.source/f.texture,"partial image");
    check(bool(await(assets.requestLibrary(f.recipe),ReloadState::Failed).error),"Lost replacement error");
    await(assets.requestReload(),ReloadState::Unchanged);
    (void)assets.requestLibrary(f.recipe);
    await(assets.requestReload(),ReloadState::Unchanged);
    write(f.source/f.texture,image(blue));
    await(assets.requestLibrary(f.recipe),ReloadState::Unchanged);

    // A project edit can supersede a completed but unconsumed result.
    // The later failed decode proves the stale pack did not become active.
    const auto stale = assets.requestLibrary(f.pack);
    session.select(session.revision(),session.world().find(childId));
    await(stale,ReloadState::Stale);
    const auto oldPlay = assets.requestReload();
    session.enterPlay(session.revision());
    await(oldPlay,ReloadState::Stale);
    const auto revision = session.revision();
    const auto checkOld = [&] {
        check(renderer.info().geometryRevision == version,"Rejected change advanced GPU generation");
        check(assets.target().id() == firstScene && assets.target().contains(first),"Rejected change replaced target");
        check(assets.library().digest() == original->digest(),"Rejected change replaced library");
        check(session.revision() == revision,"Rejected change altered revision");
        check(capture() == initial,"Rejected change altered captured pixels");
        check(renderer.memoryStats().allocatedBytes() == bytes,"Rejected change altered memory usage");
    };
    checkOld();
    write(f.source/f.texture,"partial image");
    check(bool(await(assets.requestReload(),ReloadState::Failed).error),"Lost decode error");
    checkOld();
    write(f.source/f.texture,image(red));
    const auto recipe = read(f.recipe);
    write(f.recipe,change(recipe,R"("name": "Panel")",R"("name": "Replacement")"));
    check(bool(await(assets.requestReload(),ReloadState::Failed).error),"Accepted incompatible layout");
    checkOld();
    write(f.recipe,recipe);
    const auto deny = [&] {
        renderer.setAllocationLimit(1);
        auto failed = await(assets.requestReload(),ReloadState::Failed);
        check(bool(failed.error),"Missing allocation failure");
        try {
            std::rethrow_exception(failed.error);
        } catch (const cosmic::AllocationLimitExceeded&) {}
        renderer.setAllocationLimit(0);
        checkOld();
    };
    deny();
    write(f.source/"Shape.bin",shape(-.6f));
    deny();
    write(f.source/"Shape.bin",shape());
    const auto& key = assets.target().geometryKey();
    const auto& pixels = assets.library().materials()[0].data->color;
    const cosmic::TexturePatch valid{0,pixels,{}};
    const auto invalid = [&](const cosmic::GeometryKey& expected, auto patches) {
        try {
            renderer.replaceTextureLayers(expected,patches);
            throw std::runtime_error("Invalid texture batch accepted");
        } catch (const std::invalid_argument&) {}
    };
    invalid({},std::array{valid});
    invalid(std::make_shared<cosmic::GeometryIdentity>(),std::array{valid});
    invalid(key,std::array<cosmic::TexturePatch,0>{});
    invalid(key,std::array{valid,valid});
    invalid(key,std::array{valid,cosmic::TexturePatch{1,{},std::span(pixels).first(3)}});
    invalid(key,std::array{valid,cosmic::TexturePatch{2,{},pixels}});
    invalid(key,std::array{cosmic::TexturePatch{0,{},{}}});
    checkOld();

    const auto parent = session.world().find(parentId);
    auto pose = session.world().local(parent);
    const auto rest = pose;
    const auto replace = [&](unsigned index) {
        const auto old = assets.target().find({childId,0}).value();
        const auto identity = renderer.info().geometryRevision;
        write(f.source/f.texture,image(index%2 ? blue : red));
        for (int i = 0; i < 32; ++i) (void)assets.requestReload();
        const auto latest = assets.requestReload();
        // Advance the play world after scheduling, before polling.
        pose[3].x = .15f+.005f*float(index%10);
        session.simulate(std::array{cosmic::scene::TransformEdit{parent,pose,{}}});
        const auto report = await(latest,ReloadState::Patched);
        check(report.stats.meshesReused == 1 && report.stats.materialsReused == 1 && !report.stats.chartsBaked &&
              report.stats.imagesDecoded == 1 && renderer.info().geometryRevision == identity+1 &&
              report.patchedBytes == 16*16*4 && report.patchedLayers == 1 &&
              assets.target().contains(old) && session.revision() == revision && session.selection() == childId,
              "Pixel reload changed handles, unrelated channels or gameplay");
        assets.publish();
        const auto handle = assets.target().find({childId,0}).value();
        check(assets.target().instance(handle).world == pose,"Installed stale pose");
        session.simulate(std::array{cosmic::scene::TransformEdit{parent,rest,{}}});
        const auto current = capture(false);
        check(renderer.sceneStats().viewPhase == 0,"Texture reload retained old history");
        check((index%2 != 0) == (current == initial),"Incorrect rendered texture after reload");
        const auto firstSlot = renderer.memoryStats().allocatedBytes();
        check(firstSlot == firstBytes || firstSlot == bytes,"First slot did not match warmed memory levels");
        check(capture() == current,"Reloaded image changed across frame slots");
        check(renderer.memoryStats().allocatedBytes() == bytes,"GPU allocation growth across reloads");
    };
    for (unsigned i = 0; i < 2*cycles; ++i) replace(i);
    uint64_t alternateBytes{};
    for (unsigned i = 0; i < 4; ++i) {
        const auto old = assets.target().find({childId,0}).value();
        const auto identity = renderer.info().geometryRevision;
        const bool restored = i%2 != 0;
        write(f.source/"Shape.bin",restored ? shape() : shape(-.6f));
        const auto token = assets.requestReload();
        session.simulate(std::array{cosmic::scene::TransformEdit{parent,pose,{}}});
        const auto report = await(token,ReloadState::Replaced);
        check(!report.stats.meshesReused && report.stats.materialsReused == 2 && !report.patchedBytes &&
              report.stats.chartsBaked == 1 && renderer.usesGeometry(assets.target().geometryKey()) &&
              !assets.target().contains(old) && renderer.info().geometryRevision == identity+1 &&
              assets.target().instance(assets.target().find({childId,0}).value()).world == pose,
              "Geometry replacement retained stale state");
        session.simulate(std::array{cosmic::scene::TransformEdit{parent,rest,{}}});
        const auto current = capture();
        check(restored == (current == initial) && current == capture(),"Replaced mesh mismatch");
        // A different mesh can have a different surface atlas and BLAS.
        // Compare equal geometry after each round trip.
        const auto active = renderer.memoryStats().allocatedBytes();
        if (!i) alternateBytes = active;
        check(active == (restored ? bytes : alternateBytes),"GPU growth after geometry round trip");
    }

    // Keep an unread selection and two live cameras across a combined
    // roughness and color edit. Both histories must restart independently.
    const auto auxiliary = renderer.createViewport(128,96);
    if (rays && renderer.canPathTrace()) renderer.setPathTracing(auxiliary,true);
    const auto before = renderer.info().geometryRevision;
    std::array views{cosmic::CameraRender{auxiliary,camera()},cosmic::CameraRender{{},camera()}};
    check(renderer.renderViews(assets.target(),views),"First camera pair failed");
    views[1].view.pick = cosmic::PickRequest{{.5f,.5f},17};
    check(renderer.renderViews(assets.target(),views) && renderer.sceneStats(auxiliary).viewPhase == 1 &&
          renderer.sceneStats().viewPhase > 0,"Camera phase did not advance");
    views[1].view.pick.reset();
    check(renderer.viewportInfo(auxiliary).ready,"Missing auxiliary camera output before the edit");
    write(f.source/"Panel.gltf",change(model(),R"("roughnessFactor":0.45)",R"("roughnessFactor":0.75)"));
    write(f.source/f.texture,image(red));
    const auto both = await(assets.requestReload(),ReloadState::Patched);
    check(both.patchedLayers == 2 && both.patchedBytes == 2*16*16*4,"Wrong number of changed channels");
    check(!renderer.viewportInfo(auxiliary).ready,"Published old camera image after texture change");
    const cosmic::ViewportLayer staleLayer{auxiliary};
    views[1].view.layers = {&staleLayer,1};
    try {
        renderer.renderViews(assets.target(),std::span(views).last(1));
        throw std::runtime_error("Composited stale viewport after texture patch");
    } catch (const std::invalid_argument&) {}
    check(renderer.renderViews(assets.target(),views) && !renderer.sceneStats().viewPhase &&
          !renderer.sceneStats(auxiliary).viewPhase && renderer.viewportInfo(auxiliary).ready,
          "Retained a stale view after texture patch");
    renderer.waitIdle();
    const auto pick = renderer.pollPick();
    check(pick && pick->id == 17 && pick->geometryRevision == before &&
          pick->geometryRevision != renderer.info().geometryRevision,"Old pick looks current");
    write(f.source/"Panel.gltf",model());
    write(f.source/f.texture,image(blue));
    await(assets.requestReload(),ReloadState::Patched);
    session.leavePlay(session.revision());
    check(capture() == initial && session.selection() == childId,"Did not restore authored scene");
    // Identical color and surface bytes can still require different
    // pipelines, ray visibility and double-sided lighting charts.
    const auto finish = profiled(recipe);
    write(f.recipe,finish);
    const auto optical = await(assets.requestReload(),ReloadState::Replaced);
    const auto table = assets.target().materials();
    check(!optical.patchedBytes && !optical.stats.imagesDecoded && table.size() == 2 &&
          table[0].thinSheet && table[0].alphaCutoff == .2f && table[0].parameters.z == .44f &&
          table[1].pane && !table[1].castShadow && table[1].alphaBlend &&
          table[1].parameters.z == -1.41f && table[1].parameters.w == -.18f,"Incorrect optical material binding");
    const auto glass = capture();
    check(glass != initial,"Assigned profiles left unmodified pixels");
    write(f.recipe,change(finish,"1.41","4.1"));
    await(assets.requestReload(),ReloadState::Failed);
    check(capture()==glass,"A rejected material profile changed the image");
    write(f.recipe,change(finish,R"("model":"textile","transmission":0.44)",
                                R"("model":"foliage","thickness":0.63)"));
    await(assets.requestReload(),ReloadState::Replaced);
    const auto leaf = assets.target().materials()[0];
    check(leaf.thinSheet && leaf.parameters.z == .63f && capture()!=glass,
          "Leaf response did not replace fabric");
    const auto lit=change(finish,R"("model":"glass","ior":1.41,"opticalDepth":0.18)",
                                 R"("model":"emitter","nits":2400)");
    write(f.recipe,lit);
    await(assets.requestReload(),ReloadState::Replaced);
    const auto bright=capture();
    auto& emitting=assets.target();
    check(emitting.materials()[1].emissive && emitting.materialLights(),"Emitting geometry was not registered");
    auto verifyLamp=[&] {
        auto view=camera();
        assets.target().materialLights()->bind(assets.target(),view.lighting);
        check(view.lighting.points.size()==1 && view.lighting.triangles.size()==1,"Bad emitter section");
        return view.lighting.points[0].intensity;
    };
    const auto amber=verifyLamp();
    check(amber.r>amber.g && amber.g>amber.b && amber.b>0,"Emitting material lost its tint");
    auto dark=camera();
    dark.cut=true;
    dark.lighting.emissionScale=0;
    const auto unlit=f.root/"Dim.png";
    check(renderer.render(dark,emitting,cosmic::pathToUtf8(unlit).c_str()),"Emission scale failed");
    renderer.waitIdle();
    check(bright!=read(unlit) && bright==capture(),"Offscreen material emission was not visible or failed to restore");
    write(f.source/f.texture,image(red));
    write(f.source/"Panel.gltf",change(model(),"0.85,0.62,0.07","0.05,0.62,0.85"));
    const auto tinted=await(assets.requestReload(),ReloadState::Replaced);
    const auto blueLight=verifyLamp();
    check(!tinted.patchedBytes && blueLight.b>blueLight.g && blueLight.g>blueLight.r && capture()!=bright,
          "Texture changes failed to rebuild an emissive light");
    write(f.source/f.texture,image(blue));
    write(f.source/"Panel.gltf",model());
    write(f.recipe,recipe);
    await(assets.requestReload(),ReloadState::Replaced);
    check(capture() == initial && !assets.target().materialLights() && session.selection() == childId,
          "Surface profile reload did not round trip");

    // Identical coverage and pigment. Only the RGB under zero alpha
    // changes. Check both a magnified edge and a minified texture.
    const auto panel=[&](float distance) {
        assets.publish();
        auto view=camera();
        view.eye={.125f,0,distance};
        view.target={.125f,0,0};
        view.cut=view.resetTransport=true;
        const auto pixels=renderer.renderMappedDisplay(view,assets.target());
        return std::vector<uint32_t>(pixels.begin(),pixels.end());
    };
    const auto baseline=panel(28);
    write(f.source/f.texture,image(maskPink));
    await(assets.requestReload(),ReloadState::Patched);
    const auto edge=panel(3), distant=panel(28);
    check(distant!=baseline && edge!=distant,"Missing minified cutout");
    write(f.source/f.texture,image(maskDark));
    const auto unchanged=await(assets.requestReload(),ReloadState::Unchanged);
    check(!unchanged.patchedBytes && panel(3)==edge && panel(28)==distant,
          "Hidden pixels changed the rendered cutout");
    write(f.source/f.texture,image(blue));
    await(assets.requestReload(),ReloadState::Patched);
    check(panel(28)==baseline,"Mask test could not restore the original surface");

    const auto obsolete = assets.requestReload();
    session.setCatalog(session.revision(),original->catalog());
    await(obsolete,ReloadState::Stale);
    try {
        assets.publish();
        throw std::runtime_error("Kept a publication for a replaced catalog");
    } catch (const std::logic_error&) {}
    {
        cc::RenderAssets stopping(session,session.revision(),f.recipe);
        for (int i = 0; i < 100; ++i) (void)stopping.requestReload();
    }
    std::cout << cycles << " reload cycles, " << bytes << " active GPU bytes, zero lost edits\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        const auto cycles = argc > 1 ? std::stoul(argv[1]) : 2ul;
        if (cycles < 1 || cycles > 500) throw std::invalid_argument("Use 1..500 cycles");
        if (argc > 3 || (argc == 3 && std::string_view(argv[2]) != "--rays"))
            throw std::invalid_argument("Use [cycles [--rays]]");
        verify(unsigned(cycles),argc == 3);
        sharedPack(argc == 3);
        check(!cosmic::Renderer::validationErrors(),"GPU validation errors during content reload");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
