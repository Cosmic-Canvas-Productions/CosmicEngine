#include "SceneFixture.hpp"
#include <Application/Application.hpp>
#include <Assets/SceneCache.hpp>
#include <Core/Paths.hpp>
#include <Renderer/StandardModel.hpp>
#include <Scene/Publication.hpp>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <iostream>
#include <numeric>

namespace {
using namespace scene_test;
using cosmic::InstanceKey;
using cosmic::standard::Model;
constexpr std::array<AssetId,1> meshes{UINT64_MAX};
constexpr std::array<AssetId,2> materials{302,301};
constexpr InstanceKey first{4,0}, second{5,0};

Model fixture(float density=0) {
    using namespace cosmic::standard;
    const std::array<cosmic::Vertex,4> vertices{{
        {{-1,-1,0},{0,0,1},{0,0}},{{1,-1,0},{0,0,1},{1,0}},
        {{1,1,0},{0,0,1},{1,1}},{{-1,1,0},{0,0,1},{0,1}}}};
    const std::array<uint32_t,6> indices{0,1,2,0,2,3};
    const std::array sources{MeshSource{vertices,indices}};
    const std::array<uint8_t,4> paint{172,130,91,255}, surface{128,128,200,0};
    const std::array layers{TextureLayer{{1,paint},{1,surface}}};
    const std::array table{opaque(0),opaque(0,{0,.5f})};
    return Model(sources,layers,table,density);
}

void catalogReload() {
    auto model = fixture();
    auto target = model.createScene();
    Session session(example());
    constexpr std::string_view manifest = R"({
        "cosmicAssets":1,
        "meshes":[{"id":"18446744073709551615","name":"Board","source":"panel","slots":1}],
        "materials":[{"id":"302","name":"Dark","source":"dark"},{"id":"301","name":"Pale","source":"pale"}]
    })";
    const std::array provider{MeshSlot{"panel",model.mesh(0).primitiveCount}};
    std::array<std::string_view,2> finishes{"pale","dark"};
    auto active = Publication::bind(session,session.revision(),AssetCatalog::decode(manifest),provider,finishes);
    active->publish(session,*target);
    const auto old = session.revision();
    const auto a = target->find(first).value();
    const auto previous = target->worldRevision();
    check(target->materialBindings(a)[0] == 0,"Catalog did not resolve the model");
    auto reload = [&](Revision revision, std::string_view text) {
        active = Publication::bind(session,revision,AssetCatalog::decode(text),provider,finishes);
    };
    finishes[0] = "unknown";
    reject([&] { reload(old,manifest); });
    finishes[0] = "pale";
    auto missing = std::string(manifest);
    missing.replace(missing.find("301"),3,"700");
    reject([&] { reload(old,missing); });
    check(session.revision() == old && active->publish(session,*target).unchanged == 2 &&
          target->worldRevision() == previous && target->find(first) == a,"Failed replacement damaged the live scene");
    std::swap(finishes[0],finishes[1]);
    auto stale = std::move(active);
    reload(old,manifest);
    reject([&] { stale->publish(session,*target); });
    reject([&] { reload(old,manifest); });
    active->publish(session,*target);
    check(target->find(first) == a && target->materialBindings(a)[0] == 1,"Rebinding retired a live instance");
    session.enterPlay(session.revision());
    reject([&] { reload(session.revision(),manifest); });
    session.leavePlay(session.revision());
    check(active->publish(session,*target).unchanged == 2,"Play damaged the model bindings");
    std::cout << "Asset catalog replacement, invalidation and recovery passed\n";
}

// The editor and player can publish at different cadences. Meshes that
// move on the first tick of a frame must survive the later camera ticks.
void sparsePublication() {
    using Clock=std::chrono::steady_clock;
    constexpr uint32_t count=65536;
    auto model=fixture();
    auto target=model.createScene(), delayed=model.createScene();
    Document doc{count+3};
    doc.objects.reserve(count+3);
    doc.objects.push_back({{1,0,pose(0)},"Rig"});
    doc.objects.push_back({{2,1,pose(0,0,4)},"Camera",{},Camera{1.04f}});
    doc.objects.push_back({{3,1,pose(1,2,2)},"Light",{},{},PointLight{{40,60,55},12,.1f}});
    for (uint32_t i=0;i<count;++i)
        doc.objects.push_back({{count+3-i,0,pose(0)},"Board",Mesh{UINT64_MAX,{301}}});
    Session session(std::move(doc));
    session.enterPlay(session.revision());
    Publication live(meshes,materials),other(meshes,materials);
    live.publish(session,*target);
    other.publish(session,*delayed);
    const auto& graph=session.world();
    const auto rig=graph.find(1), camera=graph.find(2), board=graph.find(4);
    const auto a=target->find(first).value(), b=delayed->find(first).value();
    const auto tick=[&](Entity item,float x) {
        session.simulate(std::array{TransformEdit{item,pose(x),{}}});
    };
    constexpr unsigned frames=48;
    for (bool moving : {false,true}) {
        auto elapsed=Clock::duration::zero();
        for (unsigned i=1;i<=frames;++i) {
            tick(moving ? board : rig,float(i));
            tick(camera,-float(i));
            const auto start=Clock::now();
            const auto stats=live.publish(session,*target);
            elapsed+=Clock::now()-start;
            const auto expected=moving ? pose(float(i)) : pose(0);
            check(stats.transformed==uint32_t(moving) && stats.unchanged+stats.transformed==count &&
                  target->instance(a).world==expected,"A camera update lost a mesh transform");
            check(live.lights().size()==1 && live.lights()[0].position.x==1+(moving ? float(frames) : float(i)),
                  "Sparse updates left a stale child light");
            if (i%4==0) {
                other.publish(session,*delayed);
                check(delayed->instance(b).world==expected && other.lights()[0].position==live.lights()[0].position,
                      "One reader consumed the changes of another");
            }
        }
        std::cout << "Publication meshes=" << count << " ticks=2 frames=" << frames << " moving=" << moving
                  << " meanUs=" << std::chrono::duration<double,std::micro>(elapsed).count()/frames << '\n';
    }
    // A duplicate within one observation window is one transform, and
    // visibility changes apply to the final transform in the same commit.
    tick(board,180);
    tick(board,240);
    session.simulate({},nullptr,std::array{VisibilityEdit{board,false}});
    auto stats=live.publish(session,*target);
    check(stats.transformed==1 && stats.visibilityChanged==1 && stats.unchanged==count-1 &&
          target->instance(a).world==pose(240) && !target->instance(a).visible(),"Duplicate sparse edit");
    // Reparent, then move the new parent. Cover both a delayed reader
    // and a long gap that needs the complete snapshot.
    session.simulate(std::array{TransformEdit{board,pose(5),rig}});
    tick(rig,4);
    live.publish(session,*target);
    check(target->instance(a).world==pose(9),"A changed parent missed its new child");
    for (int i=0;i<10;++i) tick(camera,float(i));
    other.publish(session,*delayed);
    check(delayed->instance(b).world==pose(9) && !delayed->instance(b).visible(),"Long catch-up missed a hidden child");
    std::array<TransformEdit,64> batch;
    for (uint32_t i=0;i<batch.size();++i) batch[i]={graph.find(20+i),pose(700+float(i)),{}};
    session.simulate(batch);
    tick(camera,8);
    check(live.publish(session,*target).transformed==batch.size() &&
          other.publish(session,*delayed).transformed==batch.size(),"Dense intervening change was dropped");
}

void publication() {
    sparsePublication();
    catalogReload();
    auto model = fixture();
    auto target = model.createScene();
    Session session(Document::decode(example().encode()));
    Publication bridge(meshes,materials);
    check(bridge.publish(session,*target).added == 2,"Initial publication");
    const auto a = target->find(first).value(), b = target->find(second).value();
    check(target->materialBindings(a)[0] == 1 && target->materialBindings(b)[0] == 0,"Stable asset mapping");
    const auto initial = target->worldRevision();
    target->submitted();
    check(bridge.publish(session,*target).unchanged == 2 && target->worldRevision() == initial,"Repeated publication");
    target->setTransform(a,pose(20));
    check(bridge.publish(session,*target).transformed == 1 && target->instance(a).world == pose(0),
          "External renderer changes escaped synchronization");
    reject([&] { Publication invalid(meshes,std::array<AssetId,2>{1,1}); });
    const std::array<AssetId,2> pair{77,78};
    reject([&] { Publication invalid(pair,materials,std::array{0u}); });
    reject([&] { Publication invalid(pair,materials,std::array{0u,2u}); });
    reject([&] { Publication invalid(pair,materials,std::array{1u,0u}); });
    Publication missing(meshes,std::array<AssetId,1>{301});
    const auto prior = target->worldRevision();
    reject([&] { missing.publish(session,*target); });
    check(target->worldRevision() == prior && target->find(second) == b,"Unresolved asset changed renderer state");

    const auto camera = session.world().find(2);
    const auto light=session.world().find(3);
    const PointLight profile{{40,60,55},12,.1f,.1f,.42f,true};
    session.setComponents(session.revision(),light,{},{},profile);
    const auto parent=glm::scale(glm::rotate(pose(4),.6f,glm::vec3(0,1,0)),glm::vec3(.75f,1.25f,3));
    session.transform(session.revision(),std::array{Transform{1,0,parent}});
    bridge.publish(session,*target);
    const auto& spot=bridge.lights().front();
    check(spot.spot.inner==.1f && spot.spot.outer==.42f && spot.moving &&
          glm::distance(spot.spot.direction,-glm::normalize(glm::vec3(parent[2])))<1e-6f &&
          spot.range==12 && spot.sourceRadius==.1f,"World pose or inherited scale changed spotlight shape");
    session.undo(session.revision());
    session.undo(session.revision());
    bridge.publish(session,*target);
    check(!bridge.lights()[0].moving && bridge.lights()[0].spot.outer==0,"Spotlight profile survived undo");
    reject([&] { cameraPose(session,session.world().find(3)); });
    session.transform(session.revision(),std::array{Transform{1,0,pose(4)}});
    check(bridge.publish(session,*target).transformed == 2 && target->instance(b).world == pose(7),
          "Parent translation missed a child");
    check(cameraPose(session,camera).eye == glm::vec3(4,0,4) && bridge.lights().size() == 1 &&
          bridge.lights().front().position == glm::vec3(5,2,2),"Camera or light inherited wrong world pose");
    session.enterPlay(session.revision());
    reject([&] { cameraPose(session,camera); });
    bridge.publish(session,*target);
    // Two distinct changes between output frames. A single last-dirty
    // list would silently drop the move of object 4.
    session.simulate(std::array{TransformEdit{session.world().find(4),pose(1),{}}});
    session.simulate(std::array{TransformEdit{session.world().find(5),pose(2),{}}});
    check(bridge.publish(session,*target).transformed == 2 && target->instance(a).world == pose(5) &&
          target->instance(b).world == pose(6),"Missed intervening simulation tick");
    session.leavePlay(session.revision());
    check(bridge.publish(session,*target).transformed == 2 && target->instance(a).world == pose(4),
          "Play transforms survived restoration");

    cosmic::PickResult click;
    click.id = 7;
    click.scene = target->id();
    click.geometryRevision = 2;
    click.hit = cosmic::PickHit{a,0,{},1};
    const PickTicket ticket{session.revision(),click.id,target->id(),click.geometryRevision};
    check(resolvePick(session,*target,ticket,click) == session.world().find(4),"Valid pick lost");
    for (auto wrong : {PickTicket{ticket.revision,1,click.scene,2},PickTicket{ticket.revision,7,click.scene,3},
                       PickTicket{ticket.revision,7,click.scene,2,{3}},PickTicket{ticket.revision,7,0,2}})
        check(!resolvePick(session,*target,wrong,click),"Wrong pick provenance accepted");

    // Delete and undo before extraction. No renderer generation has changed.
    session.erase(session.revision(),session.world().find(4));
    session.undo(session.revision());
    check(bridge.publish(session,*target).unchanged == 2 && target->find(first) == a &&
          !resolvePick(session,*target,ticket,click),"An old pick crossed edit generations");
    session.erase(session.revision(),session.world().find(4));
    check(bridge.publish(session,*target).removed == 1,"Deletion was not published");
    session.undo(session.revision());
    check(bridge.publish(session,*target).added == 1 && target->find(first) != a && target->find(second) == b,
          "Undo reused a retired renderer generation or disturbed a sibling");
    auto replacement = model.createScene();
    check(bridge.publish(session,*replacement).added == 2,"Published cache escaped to a different renderer");
    const auto active = session.world().find(4);
    const auto generation = session.world().generation();
    session.setComponents(session.revision(),active,{},Camera{.75f},PointLight{{2,3,4}});
    check(bridge.publish(session,*replacement).removed == 1 && bridge.lights().size() == 2 &&
          cameraPose(session,active).verticalFovRadians == .75f && session.world().generation() == generation,
          "Component edits failed to invalidate publication");
    session.undo(session.revision());
    check(bridge.publish(session,*replacement).added == 1 && bridge.lights().size() == 1,
          "Component undo failed to invalidate publication");
    const auto restored = replacement->find(first).value();
    session.setComponents(session.revision(),active,Mesh{UINT64_MAX,{302}},{},{});
    bridge.publish(session,*replacement);
    check(replacement->find(first) == restored && replacement->materialBindings(restored)[0] == 0,
          "Changing a material discarded instance identity or kept the previous binding");
    session.setComponents(session.revision(),active,Mesh{1234,{302}},{},{});
    const auto beforeFailure = replacement->worldRevision();
    reject([&] { bridge.publish(session,*replacement); });
    check(replacement->worldRevision() == beforeFailure,"Bad asset changed the previously rendered scene");
    session.undo(session.revision());
    check(bridge.publish(session,*replacement).unchanged == 2,"Recovering from a missing asset changed instances");
    session.duplicate(session.revision(),session.world().find(1));
    check(bridge.publish(session,*replacement).added == 2 && bridge.lights().size() == 2,
          "Duplicate hierarchy did not publish independent instances");
    std::cout << "Asset remapping, camera, light, missed ticks, picks and play isolation passed\n";
}

void displayBindings() {
    auto model=fixture();
    auto target=model.createScene();
    auto doc=example();
    doc.objects.push_back({{16,0,pose(7)},"Fill",{},{},PointLight{{1,2,3},4,.1f}});
    Session session(std::move(doc));
    Publication bridge(meshes,materials);
    bridge.publish(session,*target);
    const auto a=target->find(first).value(), b=target->find(second).value();
    const auto topology=target->topologyRevision();
    check(bridge.lightSlots().size()==2 && bridge.lightSlots()[0]==4 && bridge.lightSlots()[1]==5,"Light order");
    session.enterPlay(session.revision());
    auto set=[&](ObjectId id,bool visible) {
        session.simulate({},nullptr,std::array{VisibilityEdit{session.world().find(id),visible}});
    };
    set(1,false);
    auto stats=bridge.publish(session,*target);
    check(stats.visibilityChanged==2 && !target->instance(a).visible() && !target->instance(b).visible() &&
          bridge.lights().size()==1 && bridge.lightSlots()[0]==5 && bridge.lights()[0].intensity==glm::vec3(1,2,3),
          "First play snapshot kept disabled geometry or the wrong light");
    check(bridge.publish(session,*target).unchanged==2,"Repeated hidden frame invalidated the cache");
    // Out-of-band edits to a hidden slot must still be noticed by
    // publication even though no rendering work is needed.
    const auto before=target->worldRevision();
    const auto hidden=target->instance(a).world;
    target->setTransform(a,pose(317));
    check(bridge.publish(session,*target).transformed==1 && target->instance(a).world==hidden &&
          target->worldRevision()==before,"Publication lost a hidden transform edit");
    set(1,true);
    set(4,false);
    set(16,false);
    stats=bridge.publish(session,*target);
    check(stats.visibilityChanged==1 && !target->instance(a).visible() && target->instance(b).visible() &&
          bridge.lights().size()==1 && bridge.lightSlots()[0]==4,"Missed a visibility tick");
    set(3,false);
    check(bridge.publish(session,*target).unchanged==2 && bridge.lights().empty() && bridge.lightSlots().empty(),
          "Unchanged matrices lost a light-only edit");
    session.leavePlay(session.revision());
    check(bridge.publish(session,*target).visibilityChanged==1 && bridge.lights().size()==2 &&
          target->instance(a).visible() && target->instance(b).visible() &&
          target->topologyRevision()==topology,"Play visibility leaked into the editor");
}

void importedColumn(const std::filesystem::path& path) {
    // Only the cooked topology, names and bindings are needed. Leave the
    // vertex, index and texture payload in the existing Sponza file.
    using namespace cosmic::cache;
    std::ifstream file(path,std::ios::binary);
    Header header;
    check(file.read(reinterpret_cast<char*>(&header),sizeof(header)).good() && header.magic == signature &&
          fileSize(header) == std::filesystem::file_size(path),"Incorrect Sponza cache");
    auto read = [&]<class T>(uint32_t count) {
        std::vector<T> result(count);
        check(file.read(reinterpret_cast<char*>(result.data()),std::streamsize(sizeof(T)*count)).good(),
              "Incomplete Sponza table");
        return result;
    };
    (void)read.operator()<Surface>(header.materials);
    auto shapes = read.operator()<cosmic::MeshAsset>(header.meshes);
    auto primitives = read.operator()<cosmic::MeshPrimitive>(header.primitives);
    const auto objects = read.operator()<Instance>(header.instances);
    const auto slots = read.operator()<uint32_t>(header.bindings);
    const auto found = std::ranges::find_if(objects,[](const auto& item) {
        return std::string_view(item.name.begin(),std::ranges::find(item.name,'\0')) == "column_2ndfloor_10";
    });
    check(found != objects.end(),"Missing Sponza column");
    const auto& mesh = shapes.at(found->mesh);
    std::vector<AssetId> meshIds(shapes.size()), materialIds(header.materials);
    std::iota(meshIds.begin(),meshIds.end(),1'000'000ull);
    std::iota(materialIds.begin(),materialIds.end(),2'000'000ull);
    auto source = example();
    for (auto& object : source.objects) {
        if (!object.mesh) continue;
        object.transform.local *= found->world;
        object.mesh->asset = meshIds[found->mesh];
        object.mesh->materials.clear();
        for (uint32_t i = 0; i < mesh.primitiveCount; ++i)
            object.mesh->materials.push_back(materialIds.at(slots.at(size_t(found->firstBinding)+i)));
    }
    const auto count = mesh.primitiveCount;
    // Material slots here are deliberately reordered. The actual texture
    // layers and shading are covered by the separate Sponza renderer tests.
    std::ranges::reverse(materialIds);
    cosmic::RenderScene target(std::move(shapes),std::move(primitives),
                               std::vector<cosmic::SceneMaterial>(header.materials));
    Session scene(Document::decode(source.encode()));
    Publication bridge(meshIds,materialIds);
    check(bridge.publish(scene,target).added == 2,"Missing imported instances");
    scene.transform(scene.revision(),std::array{Transform{1,0,pose(.5f)}});
    check(bridge.publish(scene,target).transformed == 2,"Imported mesh parent did not move");
    scene.select(scene.revision(),scene.world().find(4));
    scene.erase(scene.revision(),scene.world().find(4));
    check(bridge.publish(scene,target).removed == 1,"Missing column deletion");
    scene.undo(scene.revision());
    check(bridge.publish(scene,target).added == 1 && scene.selection() == 4,"Missing column restoration");
    const auto handle = target.find(first).value();
    check(target.instance(handle).world == pose(.5f)*found->world &&
          target.materialBindings(handle).size() == count,"Imported transform or binding count changed");
    for (uint32_t i = 0; i < count; ++i)
        check(target.materialBindings(handle)[i] == header.materials-1-slots.at(size_t(found->firstBinding)+i),
              "Imported material order changed");
    std::cout << "Sponza column, " << count << " material slots, parenting, selection and undo passed\n";
}

// Compare complete display pixels against a scene in which the hidden
// object was never created. Exercise both frame slots with real picks,
// an empty world, a large teleport, and repeated appearances in motion.
void visibilityFrames(cosmic::RayMode rays, cosmic::DrawMode mode) {
    using Clock=std::chrono::steady_clock;
    const auto start=Clock::now();
    constexpr uint32_t width=256,height=144;
    const bool lit=rays!=cosmic::RayMode::Off;
    auto model=fixture(lit ? 8.f : 0.f);
    auto geometry=model.geometry();
    cosmic::RendererOptions options;
    options.validate=true;
    options.multisample=false;
    options.rays=rays;
    options.drawMode=mode;
    options.ambient=cosmic::AmbientMode::Off;
    options.optics=false;
    options.antialiasing=cosmic::AntiAliasing::Off;
    options.denoise=false;
    if (lit) options.gi=cosmic::GlobalIllumination::SurfaceCache;
    cosmic::Renderer renderer(cosmic::OffscreenTarget{width,height},geometry,
                              cosmic::standard::shaders(geometry),options);
    auto control=model.createScene(), game=model.createScene();
    const auto rear=pose(0,0,-1);
    const auto panel=control->add(0,rear,std::array{0u});
    const auto wall=game->add(0,rear,std::array{0u});
    const auto front=game->add(0,pose(0),std::array{1u});
    const auto topology=game->topologyRevision();
    cosmic::View view{{0,0,4},{0,0,0},1.04f,0,true};
    const std::array<cosmic::PointLight,1> lamps{{{{2,1,3},12.f,{1800,1200,1000},.2f}}};
    view.lighting.points=lamps;
    std::vector<uint32_t> pixels(size_t(width)*height);
    uint64_t frame{};
    auto draw=[&](cosmic::RenderScene& world, cosmic::InstanceHandle wanted, bool reset=false) {
        view.pick=cosmic::PickRequest{{.5f,.5f},++frame};
        view.resetTransport=reset;
        renderer.renderDisplay(view,world,pixels);
        const auto picked=renderer.pollPick();
        check(picked && picked->id==frame && !renderer.pollPick(),"Visibility frame lost or duplicated a pick");
        if (wanted.scene) check(picked->hit && picked->hit->instance==wanted,"Hidden geometry intercepted a pick");
        else check(!picked->hit,"Empty display returned a pick");
        check(game->topologyRevision()==topology,"Visibility rebuilt draw topology");
        const auto stats=renderer.sceneStats();
        if (mode==cosmic::DrawMode::Direct)
            check(stats.submission==cosmic::Submission::Direct,"Missed direct path");
        return stats;
    };
    const auto ready=Clock::now();
    (void)draw(*control,panel,true);
    const auto rearOnly=pixels;
    game->setVisible(front,false);
    const auto initial=draw(*game,wall,true);
    check(pixels==rearOnly && initial.pickDraws==1,"Hidden geometry changed the independent rear image");
    // Warm both frame slots, then move only the invisible panel.
    // The rear object and its lighting have not changed.
    (void)draw(*game,wall);
    game->setTransform(front,pose(10));
    const auto parked=draw(*game,wall);
    check(!parked.shadowRendered && !parked.raySceneBuilt && !parked.capturedSurfaces,
          "Hidden move repeated shadow, ray or surface work");
    if (lit) {
        renderer.setPathTracing(true);
        view.cut=false;
        const auto startSamples=draw(*game,wall).pathSamples;
        game->setTransform(front,pose(20));
        const auto continued=draw(*game,wall);
        check(startSamples && continued.pathSamples>startSamples && !continued.raySceneBuilt,
              "Hidden movement reset the reference image");
        renderer.setPathTracing(false);
        view.cut=true;
    }
    game->setTransform(front,pose(0));
    game->setVisible(front,true);
    const auto full=draw(*game,front,true);
    const auto shown=pixels;
    check(shown!=rearOnly && full.pickDraws==2,"Showing a panel produced no visual change");
    if (lit) check(initial.surfaceTexels && full.surfaceTexels==initial.surfaceTexels*3 &&
                   initial.surfaceCapacity==full.surfaceCapacity,"Hidden card reservation or coverage");
    else check(full.shadowRendered,"Showing a panel did not refresh the raster shadow");
    uint64_t baseline{};
    for (uint32_t i=0;i<8;++i) {
        game->setVisible(front,false);
        const auto hidden=draw(*game,wall);
        check(hidden.pickDraws==1,"Disabled surface still issued a picking draw");
        game->setTransform(front,pose(0,0,200));
        game->setVisible(wall,false);
        const auto empty=draw(*game,{});
        check(!empty.pickDraws && !empty.surfaceTexels,"Hidden scene submitted receivers");
        game->setVisible(wall,true);
        const auto returned=draw(*game,wall);
        game->setTransform(front,pose(0));
        game->setVisible(front,true);
        check(game->instance(front).previous==pose(0),"Unhidden movement started at the parked location");
        const auto both=draw(*game,front);
        if (lit) {
            check(hidden.surfaceTexels==initial.surfaceTexels && returned.surfaceTexels==initial.surfaceTexels &&
                  both.surfaceTexels==full.surfaceTexels && both.surfaceCapacity==full.surfaceCapacity &&
                  both.surfaceIteration==hidden.surfaceIteration+3 && both.raySceneBuilt,
                  "Visibility lost surface history, lighting capacity or an acceleration update");
        }
        (void)draw(*game,front,true);
        check(pixels==shown,"A repeated visible frame differs after reset");
        game->setVisible(front,false);
        (void)draw(*game,wall,true);
        check(pixels==rearOnly,"A hidden frame differs after reset");
        game->setVisible(front,true);
        uint64_t bytes{};
        for (const auto& heap:renderer.memoryStats().heaps) bytes+=heap.allocated;
        if (i<2) baseline=bytes;
        else check(bytes==baseline,"Visibility cycles increased allocated GPU memory");
    }
    std::cout << "Play visibility " << frame << " frames, backend=" << int(renderer.info().rays)
              << ", submission=" << int(full.submission) << ", receivers=" << full.surfaceTexels
              << ", GPU bytes=" << baseline
              << ", setup seconds=" << std::chrono::duration<double>(ready-start).count()
              << ", verified frames seconds=" << std::chrono::duration<double>(Clock::now()-ready).count() << std::endl;
}

void visibleGpu(std::string_view backend) {
    cosmic::Application app({.mode=cosmic::WindowMode::Offscreen});
    if (backend=="raster") visibilityFrames(cosmic::RayMode::Off,cosmic::DrawMode::Direct);
    else if (backend=="software") visibilityFrames(cosmic::RayMode::Software,cosmic::DrawMode::Fixed);
    else if (backend=="automatic") visibilityFrames(cosmic::RayMode::Automatic,cosmic::DrawMode::Automatic);
    else throw std::invalid_argument("Unknown visibility backend");
    check(!cosmic::Renderer::validationErrors(),"Play visibility GPU validation errors");
}

void delayedPicks() {
    constexpr uint32_t cycles = 16, period = 6;
    cosmic::Application app({.mode = cosmic::WindowMode::Offscreen,.schedule = {{120,12},4},
                             .frameLimit = cycles*period});
    auto model = fixture();
    const auto geometry = model.geometry();
    cosmic::RendererOptions options;
    options.validate = true;
    options.rays = cosmic::RayMode::Off;
    options.optics = false;
    options.ambient = cosmic::AmbientMode::Off;
    cosmic::Renderer renderer(cosmic::OffscreenTarget{320,180},geometry,cosmic::standard::shaders(geometry),options);
    auto target = model.createScene();
    Session session(Document::decode(example().encode()));
    Publication bridge(meshes,materials);
    session.select(session.revision(),session.world().find(4));
    cosmic::ApplicationCallbacks callbacks;
    PickTicket ticket;
    cosmic::InstanceHandle submitted;
    uint64_t baseline{}, stale{}, fresh{};
    auto collect = [&](bool expectLive) {
        renderer.waitIdle();
        const auto result = renderer.pollPick();
        check(result && result->hit && result->hit->instance == submitted && !renderer.pollPick(),
              "Missing, duplicate or wrong GPU hit");
        const auto object = resolvePick(session,*target,ticket,*result);
        if (expectLive) {
            check(object == session.world().find(4),"Fresh GPU hit was rejected");
            ++fresh;
        } else {
            check(!object,"Retired GPU hit crossed undo or play");
            ++stale;
        }
    };
    callbacks.frame.begin = [&](const cosmic::FrameTime& frame) {
        switch (frame.index%period) {
        case 1: session.erase(session.revision(),session.world().find(4)); break;
        case 2: session.undo(session.revision()); break;
        case 3: session.enterPlay(session.revision()); break;
        case 4:
            session.leavePlay(session.revision());
            collect(false);
            break;
        case 5: collect(true); break;
        }
    };
    callbacks.frame.fixedUpdate = [&](const cosmic::FixedTime& fixed) {
        if (session.playing())
            session.simulate(std::array{TransformEdit{session.world().find(1),pose(.1f*float(fixed.tick%4+1)),{}}});
    };
    callbacks.frame.update = [&](const cosmic::FrameTime& frame) {
        const auto stats = bridge.publish(session,*target);
        if (frame.index%period == 1) check(stats.removed == 1,"Renderer did not drop child");
        if (frame.index%period == 2) check(stats.added == 1 && session.selection() == 4,"Undo lost child");
        if (frame.index%period == 3 || frame.index%period == 4)
            check(stats.transformed == 2,"Enter or leave play lost transforms");
    };
    callbacks.frame.render = [&](const cosmic::FrameTime& frame) {
        const auto camera = cameraPose(session,session.world().find(2));
        cosmic::View view{camera.eye,camera.target,camera.verticalFovRadians,0};
        view.up = camera.up;
        view.lighting.points = bridge.lights();
        if (frame.index%period == 0 || frame.index%period == 4) {
            ticket = {session.revision(),frame.index+1,target->id(),renderer.info().geometryRevision};
            view.pick = cosmic::PickRequest{{.5f,.5f},ticket.request};
            submitted = target->find(first).value();
        }
        if (!renderer.render(view,*target)) return cosmic::FrameResult::Retry;
        if (frame.index%period == 5) {
            renderer.waitIdle();
            uint64_t bytes{};
            for (const auto& heap : renderer.memoryStats().heaps) bytes += heap.allocated;
            if (frame.index == period-1) baseline = bytes;
            else check(bytes == baseline,"Allocated GPU memory changed between cycles");
        }
        return cosmic::FrameResult::Complete;
    };
    const auto run = app.run(callbacks);
    check(stale == cycles && fresh == cycles && run.fixedTicks == cycles*period*4,"Incorrect game dispatch");
    std::cout << cycles << " cycles, " << fresh << " fresh GPU picks, " << stale
              << " retired hits rejected, " << baseline << " allocated GPU bytes\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1) { publication(); displayBindings(); }
        else if (argc == 3 && std::string_view(argv[1]) == "--visibility") visibleGpu(argv[2]);
        else if (argc == 3 && std::string_view(argv[1]) == "--sponza") importedColumn(cosmic::pathFromUtf8(argv[2]));
        else if (argc == 2 && std::string_view(argv[1]) == "--gpu") {
            delayedPicks();
            check(!cosmic::Renderer::validationErrors(),"Scene GPU validation errors");
        } else throw std::invalid_argument("Unknown scene publication check");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
