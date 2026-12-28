#include "ContentFixture.hpp"
#include <Content/LevelAssets.hpp>
#include <Core/JobScheduler.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <future>
#include <chrono>
#include <thread>
#include <iostream>
#include <utility>

namespace {
using namespace content_test;
namespace sc=cosmic::scene;

sc::Document scene(uint64_t id, sc::AssetIds materials) {
    sc::Document result;
    result.objects.emplace_back().mesh=sc::Mesh{id,std::move(materials)};
    return result;
}

void limits(float density, bool scaled=false) {
    Fixture f;
    if (scaled) write(f.original,change(model(),R"("scale":[1,1,1])",R"("scale":[0.25,0.25,0.25])"));
    f.options.chartDensity=density;
    const auto library=f.create();
    const auto index=f.root/"Game.cindex";
    const auto full=library->stats().payloadBytes;
    const auto layer=library->material(2)->data->bytes();
    const auto shapeBytes=library->mesh(1)->cookedBytes();
    check(full==shapeBytes+layer+library->material(1)->data->bytes(),"Unexpected fixture");
    const auto left=scene(1,{1,1}), right=scene(1,{2,2}), both=scene(1,{1,2});
    const auto none=sc::Document{};
    const cc::SceneAssets emptyView({library,none}),leftView({library,left}),rightView({library,right});
    check(!emptyView.usage().residentBytes && emptyView.meshes().empty() && emptyView.materials().empty() &&
          leftView.usage().residentBytes==full-layer && leftView.materials().size()==1 &&
          leftView.materials().front().data==library->material(1)->data && !leftView.sameLayout(rightView),
          "Editable selection retained unreferenced art or missed a material change");
    auto hidden=left;
    hidden.objects.front().nodeFlags=sc::Object::hidden;
    check(cc::SceneAssets::Selection(library,hidden)==leftView.selection(),"Hiding a mesh invalidated its upload");
    hidden.objects.emplace_back().light.emplace().projectionMaterial=2;
    const cc::SceneAssets projected({library,hidden});
    check(projected.usage().residentBytes==full && projected.sameLayout(cc::SceneAssets({library,both})),
          "Projector dependency or hidden mesh omitted from editable selection");
    auto activeBindings=leftView.selection();
    activeBindings.retain(rightView.selection(),{});
    auto swapped=rightView.selection();
    swapped.retain(activeBindings,{});
    check(swapped==activeBindings && activeBindings==projected.selection() && leftView.selection()!=swapped,
          "A repeated live swap rebuilt the upload or changed edit bindings");
    using Limits=cc::SceneAssets::Limits;
    const auto cap=std::max(leftView.usage().residentBytes,rightView.usage().residentBytes);
    check(cap<cc::SceneAssets(activeBindings).usage().residentBytes,"Expected a larger joint payload");
    const uint32_t row=4*library->textureSize();
    for (const auto& limit:{Limits{.uploadBytes=cap},Limits{.gpuBytes=cap},
                           Limits{.textures={.detailBytes=cap}},Limits{.textures={.bytesPerFrame=row-1}}}) {
        auto current=activeBindings;
        for (const auto* target:{&leftView,&rightView,&leftView}) {
            auto next=target->selection();
            next.retain(current,limit);
            check(next==target->selection() && cc::SceneAssets(next).usage().residentBytes<=cap,
                  "Earlier Play bindings displaced an individually affordable appearance");
            current=std::move(next);
        }
    }
    auto materialSwap=leftView.selection();
    materialSwap.retain(rightView.selection(),{.solverBytes=cap});
    check(materialSwap==activeBindings,"A solver-only budget rebuilt an unchanged mesh on a material swap");
    auto noMesh=emptyView.selection();
    noMesh.retain(materialSwap,{.solverBytes=cap});
    check(noMesh==emptyView.selection(),"A solver cap retained an obsolete mesh");
    auto adaptive=leftView.selection();
    adaptive.retain(rightView.selection(),{.textures={.bytesPerFrame=row}});
    check(adaptive==activeBindings,"A valid one-row transfer disabled adaptive Play binding reuse");
    reject([&] { (void)cc::SceneAssets::Selection(library,scene(1,{1,999})); });
    std::stop_source stop;
    stop.request_stop();
    reject([&] { cc::StreamPack::saveNew(*library,f.pack,index,stop.get_token()); });
    check(!fs::exists(f.pack) && !fs::exists(index),"Cancelled publication");
    cc::StreamPack::saveNew(*library,f.pack,index);
    const auto original=f.root/"Eager.cpack";
    library->saveNew(original);
    check(read(original)==read(f.pack),"Index changed ordinary pack bytes");
    reject([&] { cc::StreamPack::saveNew(*library,f.pack,index); });
    reject([&] { cc::StreamPack::open(f.pack,index,full,stop.get_token()); });
    auto store=cc::StreamPack::open(f.pack,index,full);
    check(std::ranges::equal(store.catalog().entries(),library->catalog().entries()) &&
          store.openBytes()<fs::file_size(f.pack) && store.payloadLimit()==full &&
          !store.activeBytes() && !store.peakBytes(),"Opened extra data or wrong catalog");
    reject([&] { store.prepare(scene(2,{1,2})); });
    reject([&] { store.prepare(scene(1,{1})); });
    reject([&] { store.prepare(scene(1,{1,9})); });
    reject([&] { store.prepare(left,{},stop.get_token()); });
    check(!store.levelCount() && !store.plan().overlap && store.together()==cc::StreamCosts{},
          "Unexpected resident set in a generic pack");
    reject([&] { store.prepareTogether(); });
    check(!store.peakBytes(),"Invalid bindings charged payload");
    auto empty=store.prepare(none);
    check(!empty->usage().bytesRead && !store.activeBytes(),"Empty document loaded art");
    auto active=store.prepare(left,empty);
    check(active->meshes().size()==1 && active->materials().size()==1 &&
          active->usage().residentBytes==full-layer && store.activeBytes()==full-layer &&
          active->usage().addedBytes()==full-layer && active->usage().bytesRead>full-layer &&
          bool(active->meshes()[0].charts)==bool(density),"Selective load failed");
    const auto& mesh=active->meshes().front();
    check(mesh.chartDensity==(scaled ? density*.25f : density) &&
          (!density || (mesh.charts->ranges.front().density==mesh.chartDensity &&
                        mesh.chartTests==library->mesh(1)->chartTests)),
          "Indexed mesh rate or chart work did not match the eager library");
    auto repeated=store.prepare(left,active);
    check(repeated->sameSelection(*active) && !repeated->usage().bytesRead &&
          repeated->usage().reusedBytes==full-layer && repeated->usage().reusedMeshes==1 &&
          repeated->usage().reusedLayers==1 && repeated->meshes()[0].data==active->meshes()[0].data,
          "Repeated a physical read");
    auto next=store.prepare(right,active);
    check(next->usage().addedBytes()==layer && store.activeBytes()==full &&
          next->usage().reusedBytes==shapeBytes && !active->sameSelection(*next) &&
          next->materials().front().id==2,"Material override changed residency of unrelated geometry");
    auto pinned=next->materials()[0].data;
    next.reset();
    check(store.activeBytes()==full,"Retained pixels were not charged");
    reject([&] { store.prepare(both,active); });
    pinned.reset();
    check(store.activeBytes()==full-layer,"Retired pixels still charged");
    auto latest=store.prepare(both,active);
    repeated.reset();
    active.reset();
    auto geometry=latest->meshes()[0].data;
    auto charts=latest->meshes()[0].charts;
    latest.reset();
    const auto geometryBytes=geometry->bytes(), chartBytes=charts ? charts->bytes() : 0;
    check(store.activeBytes()==shapeBytes && geometryBytes+chartBytes==shapeBytes,"Missing shape data");
    geometry.reset();
    check(store.activeBytes()==chartBytes,"A retained chart pinned the mesh payload");
    charts.reset();
    geometry=store.prepare(both)->meshes()[0].data;
    check(store.activeBytes()==geometryBytes,"A retained mesh pinned its lighting charts");
    geometry.reset();
    check(!store.activeBytes() && store.peakBytes()==full,"Leaked page or wrong peak");

    auto constrained=cc::StreamPack::open(f.pack,index,full-1);
    auto live=constrained.prepare(left);
    reject([&] { constrained.prepare(left,empty); });
    bool specific=false;
    try { constrained.prepare(right,live); }
    catch (const cc::PayloadLimitExceeded& e) {
        specific=e.active==full-layer && e.requested==layer && e.limit==full-1;
    }
    check(specific && constrained.activeBytes()==full-layer && constrained.peakBytes()==full-layer &&
          !constrained.prepare(left,live)->usage().bytesRead,"Failed budget displaced active data");
    reject([&] { constrained.prepare(left,live,stop.get_token()); });
    check(live->materials()[0].data->surface==library->material(1)->data->surface,"Cancellation damaged live data");
    auto denied=cc::StreamPack::open(f.pack,index,0);
    check(!denied.prepare(none)->usage().residentBytes,"Zero budget charged empty space");
    reject([&] { denied.prepare(left); });

    // Each winning future pins the only remaining layer. Exactly one
    // reservation can fit, regardless of thread order or task duration.
    for (int round=0;round<8;++round) {
        auto initial=store.prepare(left);
        std::array<std::future<cc::LevelAssetsPtr>,8> jobs;
        for (auto& job : jobs) job=std::async(std::launch::async,[&] { return store.prepare(right,initial); });
        cc::LevelAssetsPtr winner;
        int deniedCount{};
        for (auto& job : jobs) {
            try { auto view=job.get(); check(!winner,"Racing reads exceeded budget"); winner=std::move(view); }
            catch (const cc::PayloadLimitExceeded&) { ++deniedCount; }
        }
        check(winner && deniedCount==7 && store.activeBytes()==full && winner->usage().addedBytes()==layer,
              "Reservations raced or double-charged a shared page");
    }
    check(!store.activeBytes(),"Worker payload remained after the reads");
    auto held=store.prepare(left)->materials()[0].data->native.maps[0].encoded;
    check(store.activeBytes()==blue.size() && image(held)==image(blue),"Legacy inline image lost its lease");
    held={};
    check(!store.activeBytes(),"Legacy inline image did not release its lease");
}

void profiles() {
    Fixture f;
    auto first = f.create();
    const auto recipe = read(f.recipe);
    auto source = profiled(recipe);
    write(f.recipe,source);
    auto lib = cc::Library::open(f.recipe,first);
    const cc::SurfaceProfile fabric{cc::SurfaceModel::Textile,.44f};
    const cc::SurfaceProfile pane{cc::SurfaceModel::Glass,1,1.41f,.18f};
    auto verify = [&](const auto& assets) {
        const auto& a = *assets.materials()[0].data;
        const auto& b = *assets.materials()[1].data;
        check(a.profile == fabric && a.cutoff == .2f && b.profile == pane && b.cutoff == 0,
              "Optical profile mismatch");
        check(a.color == first->material(1)->data->color && b.surface == first->material(2)->data->surface,
              "Optics changed a texture channel");
    };
    verify(*lib);
    check(lib->stats().imagesDecoded == 0 && lib->stats().materialsReused == 0,
          "Material profile changes should reuse channels only");
    // Clone the original glTF, with its original material settings.
    // The identical pixels must not alias incompatible surface models.
    const auto extended = f.directory/"Extended.json";
    write(f.source/"Copy.gltf",model());
    const auto added = cc::Loader(2).addSource(f.recipe,"Source/Copy.gltf",extended,{},lib);
    check(added->stats().pixelStreams == 4 && added->material(4)->data->profile == cc::SurfaceProfile{},
          "Aliased materials with different optical properties");
    verify(*cc::Library::open(extended));
    auto index = f.root/"Profile.cindex";
    cc::StreamPack::saveNew(*added,f.pack,index);
    check(read(f.pack).at(7)==11 &&
          added->material(1)->data->native.maps[0].encoded.data()==
              added->material(3)->data->native.maps[0].encoded.data(),
          "Different optical profiles did not share the immutable source");
    verify(*cc::Library::open(f.pack));
    auto store = cc::StreamPack::open(f.pack,index,first->stats().payloadBytes);
    auto loaded = store.prepare(scene(1,{1,2}));
    verify(*loaded);
    check(store.activeBytes()==first->stats().payloadBytes,"Pack metadata charged as texture bytes");

    auto alternate = change(source,R"("model":"textile","transmission":0.44)",
                                   R"("model":"foliage","thickness":0.72)");
    alternate = change(alternate,R"("model":"glass","ior":1.41,"opticalDepth":0.18)",
                                 R"("model":"solid","wettable":0.15)");
    write(f.recipe,alternate);
    auto other = cc::Library::open(f.recipe,lib);
    check(other->material(1)->data->profile == cc::SurfaceProfile{cc::SurfaceModel::Foliage,.72f} &&
          other->material(2)->data->profile == cc::SurfaceProfile{cc::SurfaceModel::Solid,.15f},
          "Foliage or wettable material ignored");
    const auto lamp = change(alternate,R"("model":"solid","wettable":0.15)",R"("model":"emitter","nits":3000)");
    write(f.recipe,lamp);
    auto emitting=cc::Library::open(f.recipe,other);
    const auto lightPack=f.root/"Light.cpack",lightIndex=f.root/"Light.cindex";
    cc::StreamPack::saveNew(*emitting,lightPack,lightIndex);
    auto stream=cc::StreamPack::open(lightPack,lightIndex,first->stats().payloadBytes);
    auto lit=stream.prepare(scene(1,{2,2}));
    const auto& pixels=*lit->materials().front().data;
    check(pixels.profile==cc::SurfaceProfile{cc::SurfaceModel::Emitter,3000} &&
          pixels.profile==cc::Library::open(lightPack)->material(2)->data->profile,"Lost emitted luminance");
    const auto nits=pixels.profile.radiance(std::array<uint8_t,8>{0,255,255,255,255,0,255,255});
    check(nits==glm::vec3(1500,1500,3000),"Emission was not averaged in linear light");
    for (const auto& invalid : {change(source,"1.41","0.95"),change(source,"0.18","-0.1"),
            change(lamp,"3000","100001"),change(lamp,"3000","-1"),
            change(source,R"("model":"textile","transmission":0.44)",R"("model":"emitter")"),
            change(source,"0.44","1.1"),change(source,"transmission","unknown"),
            change(source,R"("model":"textile","transmission":0.44)",R"("model":"glass")"),
            change(source,"glass","invalid"),change(alternate,"0.72","3"),change(alternate,"0.15","-1")}) {
        write(f.recipe,invalid);
        reject([&] { (void)cc::Library::open(f.recipe,lib); });
    }
    write(f.recipe,recipe);
    auto original = cc::Library::open(f.recipe,lib);
    const auto oldPack=f.root/"Standard.cpack";
    original->saveNew(oldPack);
    check(read(oldPack).at(7)==10 && original->material(2)->data->profile==cc::SurfaceProfile{} &&
          original->material(2)->data->frontOnly,"Did not restore original material or sidedness");

    // Exercise older pack writers and readers with a working-only source
    // whose white untextured materials are exactly representable.
    Fixture legacy;
    auto doc=model();
    doc.replace(doc.find("\"materials\":["),doc.find("\"textures\":[")-doc.find("\"materials\":["),
                R"("materials":[{"name":"Tile","doubleSided":true,"alphaMode":"MASK","alphaCutoff":0.2},
                                {"name":"Gold","doubleSided":true}],)");
    write(legacy.original,doc);
    auto flat=legacy.create();
    flat->saveNew(legacy.pack);
    check(read(legacy.pack).at(7)==2 && cc::Library::open(legacy.pack)->digest()==flat->digest(),
          "Working-only v2 material compatibility");
    write(legacy.recipe,profiled(read(legacy.recipe)));
    auto optical=cc::Library::open(legacy.recipe);
    auto opticalPack=legacy.root/"Optical.cpack";
    optical->saveNew(opticalPack);
    check(read(opticalPack).at(7)==4 && cc::Library::open(opticalPack)->digest()==optical->digest(),
          "Working-only v4 profile compatibility");
}

void aliases() {
    Fixture f;
    const auto first=f.create();
    const fs::path extra="Source/Copy.gltf";
    write(f.directory/extra,change(model(),"Shape.bin","Extra.bin"));
    write(f.source/"Extra.bin",shape());
    auto shared=cc::Loader(2).addSource(f.recipe,extra,f.directory/"Paired.library.json",{},first);
    check(shared->stats().geometryStreams==1 && shared->stats().pixelStreams==2,"Missing shared fixture");
    const auto index=f.root/"Paired.cindex";
    cc::StreamPack::saveNew(*shared,f.pack,index);
    auto store=cc::StreamPack::open(f.pack,index,first->stats().payloadBytes);
    auto original=store.prepare(scene(1,{1,2}));
    auto alias=store.prepare(scene(2,{3,4}),original);
    check(!original->sameSelection(*alias) && alias->usage().bytesRead==0 &&
          alias->meshes()[0].id==2 && alias->materials()[0].id==3 &&
          alias->meshes()[0].data==original->meshes()[0].data &&
          alias->materials()[1].data==original->materials()[1].data,"Alias-only scene performed IO");
    auto both=scene(2,{3,4});
    const cc::SceneAssets onlyAlias({shared,both});
    check(onlyAlias.meshes().size()==1 && onlyAlias.meshes()[0].id==2 &&
          onlyAlias.meshes()[0].storage==cc::Storage{0,0} && onlyAlias.meshes()[0].materials==shared->mesh(2)->materials &&
          onlyAlias.meshes()[0].data==shared->mesh(1)->data && onlyAlias.meshes()[0].charts==shared->mesh(1)->charts &&
          onlyAlias.materials()[0].id==3 && onlyAlias.materials()[0].storage==cc::Storage{0,0} &&
          onlyAlias.materials()[1].storage==cc::Storage{1,1},"Editable alias kept its old global slots");
    both.objects.emplace_back().mesh=sc::Mesh{1,{1,2}};
    auto merged=store.prepare(both,alias);
    const cc::SceneAssets joined({shared,both});
    check(joined.meshes()[1].storage==cc::Storage{0,0} && joined.materials()[3].storage==cc::Storage{1,1} &&
          joined.usage().residentBytes==onlyAlias.usage().residentBytes,"Editable aliases duplicated physical pages");
    check(merged->meshes().size()==2 && merged->materials().size()==4 &&
          merged->meshes()[1].storage==cc::Storage{0,0} && merged->materials()[3].storage==cc::Storage{1,1} &&
          merged->usage().geometryStreams==1 && merged->usage().pixelStreams==2 && !merged->usage().bytesRead &&
          merged->usage().residentBytes==store.activeBytes(),"Local ID order or alias ownership was lost");
    std::ranges::reverse(both.objects);
    check(store.prepare(both,merged)->sameSelection(*merged),"Selection depends on object order");
}

template<class T> void put(std::string& bytes,size_t at,T value) {
    check(at<=bytes.size() && sizeof(T)<=bytes.size()-at,"Bad test offset");
    std::memcpy(bytes.data()+at,&value,sizeof(T));
}
void sign(std::string& index) {
    const auto digest=cc::Digest::compute(std::string_view(index).substr(0,index.size()-32));
    std::memcpy(index.data()+index.size()-32,digest.bytes.data(),32);
}

// Different material IDs, sampler states and image URIs can share one
// encoded payload. Add a second image used only on the other level.
void sharedSources(bool layered) {
    Fixture f;
    f.options.chartDensity=0;
    f.options.workers=4;
    write(f.root/"Second.png",image(blue));
    auto doc=change(model(),R"("normalTexture":{"index":2})",R"("normalTexture":{"index":0})");
    doc=change(doc,R"("metallicRoughnessTexture":{"index":1})",R"("metallicRoughnessTexture":{"index":0})");
    doc=change(doc,R"("textures":[{"source":0},{"source":1},{"source":2}])",
        R"("samplers":[{"wrapS":33071,"wrapT":33648,"magFilter":9728}],
           "textures":[{"source":0},{"source":1},{"source":2},{"source":3,"sampler":0}])");
    doc=change(doc,"],\n \"buffers\":[",",{\"uri\":\"Second.png\"}],\n \"buffers\":[");
    doc=change(doc,R"("name":"Gold",)",R"("name":"Gold","normalTexture":{"index":1},
        "emissiveFactor":[1,1,1],"emissiveTexture":{"index":3},"occlusionTexture":{"index":0},)");
    doc=change(doc,R"("baseColorFactor":[0.85,0.62,0.07,1])",R"("baseColorTexture":{"index":3})");
    if (layered) {
        doc=change(doc,R"("asset":)",R"("extensionsUsed":["KHR_materials_diffuse_transmission"],
            "extensionsRequired":["KHR_materials_diffuse_transmission"],"asset":)");
        doc=change(doc,R"("name":"Gold",)",R"("name":"Gold","extensions":{
            "KHR_materials_diffuse_transmission":{"diffuseTransmissionFactor":0.55,
                "diffuseTransmissionTexture":{"index":0},"diffuseTransmissionColorTexture":{"index":3}}},)");
    }
    write(f.original,doc);
    const auto source=f.create();
    const auto& left=*source->material(1)->data;
    const auto& right=*source->material(2)->data;
    const auto& common=left.native.maps[0].encoded;
    const auto& separate=right.native.maps[2].encoded;
    const auto shapeCost=source->mesh(1)->cookedBytes();
    const auto sharedCost=shapeCost+common.size();
    const auto leftCost=sharedCost+left.workingBytes();
    const auto rightCost=sharedCost+right.workingBytes()+separate.size();
    const auto full=leftCost+rightCost-sharedCost;
    auto verify=[&](const auto& assets) {
        const auto& a=*assets.materials()[0].data;
        const auto& b=*assets.materials()[1].data;
        check(a.sampling.color.bits==0 && b.sampling.color.nearestMag() &&
              b.sampling.color.s()==cosmic::TextureSampler::Edge::Clamp &&
              b.sampling.color.t()==cosmic::TextureSampler::Edge::Mirror &&
              b.sampling.emission==b.sampling.color && b.sampling.occlusion==a.sampling.color,
              "Shared bytes changed distinct source samplers");
        const auto* key=a.native.maps[0].encoded.data();
        for (auto k:{0,1,2}) check(a.native.maps[k].encoded.data()==key,"Duplicate same-layer image");
        for (auto k:{0,3,4}) check(b.native.maps[k].encoded.data()==key,"Duplicate cross-layer image");
        if (layered) check(b.native.maps[22].encoded.data()==key && b.native.maps[23].encoded.data()==key &&
              b.native.factors.physical.samplers[9]==b.sampling.color &&
              b.native.factors.physical.samplers[8]==a.sampling.color,"Physical map lost its stream");
        check(b.native.maps[2].encoded.data()!=key && image(a.native.maps[0].encoded)==image(blue) &&
              b.native.maps[2].encoded==separate && a.native==left.native && b.native==right.native,
              "Different source images merged or changed");
    };
    verify(*source);
    check(left.native.bytes()==common.size() && right.native.bytes()==common.size()+separate.size() &&
          source->stats().payloadBytes==full && source->stats().resourceBytes==full,
          "Incorrect physical byte accounting");
    const auto warm=cc::Library::open(f.recipe,source);
    verify(*warm);
    check(warm->stats().resourceBytes==full && warm->stats().imagesDecoded==0 &&
          warm->material(2)->data==source->material(2)->data,"Unchanged import duplicated a source");
    cc::Loader loader(4);
    const auto cache=f.root/"Cache";
    loader.openCached(f.recipe,cache);
    auto cached=loader.openCached(f.recipe,cache);
    verify(*cached);
    check(cached->stats().cache.state==cc::CacheState::Hit && cached->stats().resourceBytes==full,
          "Cannot restore shared image cache");
    auto a=sc::Document::load(f.scene),b=a;
    a.objects[1].mesh=sc::Mesh{1,{1,1}};
    b.objects[1].mesh=sc::Mesh{1,{2,2}};
    const std::array levels{f.root/"A.scene.json",f.root/"B.scene.json"};
    a.saveNew(levels[0]);
    b.saveNew(levels[1]);
    const auto index=f.root/"Game.cindex";
    cc::StreamPack::saveGame(*source,f.pack,index,levels);
    const auto cold=loader.open(f.pack);
    verify(*cold);
    check(cold->stats().payloadBytes==full && cold->stats().resourceBytes==full,"Incorrect pack accounting");
    const auto eager=f.root/"Eager.cpack";
    cold->saveNew(eager);
    const auto original=read(f.pack);
    check(original.at(7)==(layered ? 13 : 11) && read(eager)==original && original.find(image(blue))==original.rfind(image(blue)),
          "Repeated source bytes or nondeterministic shared pack");
    auto open=[&] { return cc::StreamPack::open(f.pack,index,full); };
    auto store=open();
    cc::StreamBudget budget(source);
    budget.add(a);
    budget.add(b);
    const auto plan=budget.plan();
    check(store.plan()==plan && store.together()==plan.together && plan.entry.payload==leftCost &&
          plan.largest.payload==std::max(leftCost,rightCost) && plan.overlap==full && plan.together.payload==full &&
          store.preloadedUsage(a).residentBytes==leftCost && store.preloadedUsage(b).residentBytes==rightCost,
          "Predicted and indexed shared image costs disagree");
    auto first=store.prepareLevel(0);
    auto second=store.prepareLevel(1,first);
    check(store.activeBytes()==full && second->usage().reusedBytes==sharedCost &&
          second->usage().residentBytes==rightCost && second->usage().reusedLayers==0 &&
          first->materials()[0].data->native.maps[0].encoded.data()==
              second->materials()[0].data->native.maps[3].encoded.data(),
          "Rebinding a shared image consumed a second reservation");
    first.reset();
    check(store.activeBytes()==rightCost,"An unrelated layer stayed alive through a shared image");
    second.reset();
    auto all=store.prepareTogether();
    verify(*all);
    auto lease=all->materials()[1].data->native.maps[0].encoded;
    all.reset();
    check(store.activeBytes()==common.size(),"A separately retained encoded image lost its lease");
    lease={};
    check(!store.activeBytes(),"A retained image did not release its lease");
    auto constrained=cc::StreamPack::open(f.pack,index,full-1);
    auto live=constrained.prepareLevel(0);
    reject([&] { constrained.prepareLevel(1,live); });
    check(constrained.activeBytes()==leftCost && !constrained.prepareLevel(0,live)->usage().bytesRead,
          "Failed image reservation displaced live data");

    // Recompute the ordinary file and index checksums so these exercise
    // the image table itself. A prefix cannot smuggle an invalid alias
    // past the independently checked layer rows.
    const auto directory=read(index);
    uint32_t catalogLength{};
    std::memcpy(&catalogLength,original.data()+16,4);
    const auto table=20+size_t(catalogLength);
    const auto refs=table+8+2*36;
    // The test above requires V13, whose wire directory is fixed at
    // 14 base and 10 physical images regardless of later extensions.
    const auto stride=layered ? 24u : cosmic::baseMapCount;
    const auto start=refs+2*4*stride;
    check(original.find(image(blue))==start && original.find(image(separate))==start+common.size(),
          "Unexpected shared image directory layout");
    auto malformed=[&](std::string value) {
        sign(value);
        auto rows=directory;
        const auto prefix=cc::Digest::compute(std::string_view(value).substr(0,start));
        std::memcpy(rows.data()+16,value.data()+value.size()-32,32);
        std::memcpy(rows.data()+48,prefix.bytes.data(),32);
        sign(rows);
        write(f.pack,value);
        write(index,rows);
        reject([&] { cc::Library::open(f.pack); });
        reject([&] { open().prepareTogether(); });
    };
    auto badNumber=[&](size_t field,uint32_t value) {
        auto changed=original;
        put(changed,field,value);
        malformed(changed);
    };
    badNumber(table,0);
    badNumber(table,2049);
    badNumber(table+4,0);
    badNumber(table+4,UINT32_MAX);
    badNumber(table+8,0);
    badNumber(table+8,UINT32_MAX);
    badNumber(refs,3);
    badNumber(refs,2);
    badNumber(refs,0);
    badNumber(refs+4*(stride+2),1);
    if (layered) badNumber(refs+4*(stride+23),3);
    auto duplicate=original;
    std::memcpy(duplicate.data()+table+12+36,duplicate.data()+table+12,32);
    malformed(duplicate);
    auto corrupt=original;
    corrupt[start+common.size()+4]^=1;
    malformed(corrupt);
    // Without a changed footer a single bad page must affect only levels
    // that requested it, then roll back all new reservations.
    write(f.pack,corrupt);
    write(index,directory);
    auto earlier=store.prepareLevel(0);
    reject([&] { store.prepareLevel(1,earlier); });
    check(store.activeBytes()==leftCost && !store.prepareLevel(0,earlier)->usage().bytesRead,
          "A damaged page affected an unrelated level");
    write(f.pack,original);
    check(store.prepareLevel(1,earlier)->usage().reusedBytes==sharedCost,
          "Corrected image could not reuse the original shared page");

    // An edit to one of two equal files must split only that reference.
    const auto changedFile=f.source/"Second.png";
    write(changedFile,image(maskPink));
    auto edited=loader.open(f.recipe,source);
    const auto& updated=edited->material(2)->data->native.maps;
    check(edited->material(1)->data==source->material(1)->data && image(updated[0].encoded)==image(maskPink) &&
          updated[0].encoded.data()==updated[3].encoded.data() && updated[4].encoded.data()==common.data() &&
          edited->stats().payloadBytes==full+maskPink.size() && edited->stats().resourceBytes==full+maskPink.size(),
          "Editing one equal file updated its unrelated alias");
    write(changedFile,"invalid PNG");
    reject([&] { loader.open(f.recipe,edited); });
    verify(*source);
    write(changedFile,image(blue));
    auto joined=loader.open(f.recipe,edited);
    verify(*joined);
    check(joined->stats().payloadBytes==full && joined->stats().resourceBytes==full &&
          joined->material(2)->data->native.maps[0].encoded.data()==common.data(),
          "Restoring equal files did not coalesce encoded storage");
    std::cout << "Physical image sharing passed cross-level reuse, cache, checksums and edit isolation.\n";
}

void sharedInline() {
    for (bool embedded:{false,true}) {
        Fixture f;
        f.options.chartDensity=0;
        auto doc=change(model(),R"("textures":[{"source":0},{"source":1},{"source":2}])",
            R"("textures":[{"source":1},{"source":1},{"source":1},{"source":2}])");
        doc=change(doc,R"("name":"Gold",)",R"("name":"Gold","emissiveFactor":[1,1,1],
            "emissiveTexture":{"index":1},"occlusionTexture":{"index":0},)");
        auto path=f.original;
        std::string bin;
        if (embedded) {
            path=f.root/"Panel.glb";
            bin=shape()+image(blue);
            bin.resize(148); // two alignment bytes inside an exporter-padded image view
            const auto first=doc.find(R"("images":[)");
            const auto last=doc.find(R"("bufferViews":[)");
            doc.replace(first,last-first,R"("images":[{"uri":"unused.png"},
                {"bufferView":2,"mimeType":"image/png"},{"bufferView":2,"mimeType":"image/jpeg"}],
                "buffers":[{"byteLength":148}],)");
            doc=change(doc,R"("byteLength":12}])",R"("byteLength":12},
                {"buffer":0,"byteOffset":76,"byteLength":72}])");
        }
        write(path,embedded ? glb(doc,bin) : doc);
        const auto src=cc::createProject(path,f.directory,f.options);
        const auto& base=src->material(1)->data->native;
        const auto& other=src->material(2)->data->native;
        const auto& source=base.maps[0].encoded;
        check(!source.empty() && base.maps[1].encoded.data()==source.data() &&
              base.maps[2].encoded.data()==source.data() && other.maps[3].encoded.data()==source.data() &&
              other.maps[4].encoded.data()==source.data() && source.digest()==cc::Digest::compute(image(source)),
              "Inline image lost its physical identity");
        check(src->stats().imagesDecoded==3 && src->stats().resourceBytes==src->stats().payloadBytes,
              "Repeated an identical working filter or image charge");
        const auto next=cc::Library::open(f.recipe,src);
        check(next->stats().imagesDecoded==0 && next->material(2)->data==src->material(2)->data,
              "Warm inline import lost immutable pixels");
        if (embedded) {
            check(image(source)==image(blue),"Embedded image included the padding bytes");
            const auto invalid=change(doc,R"("emissiveTexture":{"index":1})",R"("emissiveTexture":{"index":3})");
            write(f.source/path.filename(),glb(invalid,bin));
            reject([&] { cc::Library::open(f.recipe,src); });
            reject([&] { cc::Library::open(f.recipe); });
            check(image(source)==image(blue),"Invalid alias changed a live image");
        }
    }
}

void mixedTopology(bool sharedImage) {
    Fixture f;
    f.options.chartDensity=sharedImage ? 8.f : 0.f;
    auto doc=model();
    if (sharedImage) doc=change(doc,R"("baseColorFactor":[0.85,0.62,0.07,1])",
        R"("baseColorFactor":[0.85,0.62,0.07,1],"baseColorTexture":{"index":0})");
    write(f.original,doc);
    auto first=f.create();
    const auto mixed=change(doc,firstPart,
        R"({"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":2,"material":0,"mode":0})");
    write(f.source/"Mixed.gltf",mixed);
    write(f.source/"Copy.gltf",mixed);
    cc::Loader reader(2);
    const auto second=f.directory/"Two.json";
    const auto pair=reader.addSource(f.recipe,"Source/Mixed.gltf",second,{},first);
    const auto source=reader.addSource(second,"Source/Copy.gltf",f.directory/"Three.json",{},pair);
    check(source->mesh(1)->data->topologies.empty() && source->mesh(2)->data->topologies.size()==2 &&
          source->mesh(2)->data==source->mesh(3)->data,"Unexpected mixed primitive layout");
    auto regular=sc::Document::load(f.scene),points=regular,alias=regular;
    points.objects[1].mesh=sc::Mesh{2,{3,4}};
    alias.objects[1].mesh=sc::Mesh{3,{5,6}};
    const std::array files{f.scene,f.root/"Points.scene.json",f.root/"Alias.scene.json"};
    points.saveNew(files[1]);
    alias.saveNew(files[2]);
    cc::StreamBudget meter(source);
    meter.add(regular);
    meter.add(points);
    meter.add(alias);
    const auto index=f.root/"Mixed.cindex";
    cc::StreamPack::saveGame(*source,f.pack,index,files);
    check(read(f.pack).at(7)==(sharedImage ? 15 : 14),"Wrong topology pack version");
    const auto full=source->stats().payloadBytes;
    const auto store=cc::StreamPack::open(f.pack,index,full);
    const auto plan=store.plan();
    constexpr auto table=2*sizeof(cosmic::MeshRange),types=2*sizeof(cosmic::MeshTopology);
    check(plan==meter.plan() && !store.peakBytes() &&
          plan.entry.upload==plan.entry.payload-table &&
          plan.together==cc::StreamCosts{full,full-2*table-types},
          "A triangle-only page was charged for an unrelated mesh's topology");
    auto active=store.prepareLevel(0);
    check(active->uploadBytes()==plan.entry.upload,"Unexpected triangle staging bytes");
    active=store.prepareLevel(1,active);
    check(active->uploadBytes()==active->usage().residentBytes-table-types &&
          active->meshes().front().data->topologies==source->mesh(2)->data->topologies,
          "Mixed geometry lost its primitive types or charged section metadata");
    const auto shared=store.prepareLevel(2,active);
    check(!shared->usage().bytesRead && shared->uploadBytes()==active->uploadBytes(),
          "A primitive alias fetched or charged another topology table");
    const auto valid=read(index);
    constexpr auto flag=1u<<31;
    // The signature, length, two checksums and row count precede the first
    // owner tag. An owned range consumes 52 bytes, an alias only its tag.
    const auto damage=[&](size_t ordinal,uint32_t value) {
        auto broken=valid;
        put(broken,84+ordinal*52,value);
        sign(broken);
        write(index,broken);
    };
    damage(1,1);
    auto missing=cc::StreamPack::open(f.pack,index,full);
    reject([&] { (void)missing.prepareLevel(1); });
    check(!missing.activeBytes(),"A missing topology marker leaked payload");
    damage(2,flag|1);
    reject([&] { (void)cc::StreamPack::open(f.pack,index,full); });
    damage(0,flag);
    auto wrong=cc::StreamPack::open(f.pack,index,full);
    reject([&] { (void)wrong.prepareLevel(0); });
    check(!wrong.activeBytes(),"A forged topology marker leaked payload");
}

void variantSelection() {
    Fixture f;
    auto doc=change(model(),R"("scene":0,)",R"("scene":0,
        "extensionsUsed":["KHR_materials_variants"],
        "extensions":{"KHR_materials_variants":{"variants":[{"name":"Pine"},{"name":"Snow"}]}},)");
    doc=change(doc,firstPart,R"({"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":2,"material":0,
        "extensions":{"KHR_materials_variants":{"mappings":[{"material":2,"variants":[0]},
                                                               {"material":3,"variants":[1]}]}}})");
    doc=change(doc,R"("roughnessFactor":0.45}})",R"("roughnessFactor":0.45}},
        {"name":"Moss","pbrMetallicRoughness":{"baseColorTexture":{"index":0}}},{"name":"White"})");
    write(f.original,doc);
    auto first=f.create();
    write(f.source/"Copy.gltf",doc);
    const auto both=cc::Loader(2).addSource(f.recipe,"Source/Copy.gltf",f.directory/"Both.json",{},first);
    const auto full=first->stats().payloadBytes;
    check(both->stats().payloadBytes==full && both->materials().size()==8 &&
          both->mesh(1)->data==both->mesh(2)->data,"Unexpected variant aliases");
    auto original=sc::Document::load(f.scene),pine=original,snow=original,other=original;
    pine.objects[1].mesh=sc::Mesh{1,{3,2}};
    snow.objects[1].mesh=sc::Mesh{1,{4,2}};
    other.objects[1].mesh=sc::Mesh{2,{7,6}};
    const cc::SceneAssets editable({both,pine});
    check(editable.meshes().size()==1 && editable.materials().size()==4 &&
          editable.selection()==cc::SceneAssets::Selection(both,snow) &&
          editable.selection()==cc::SceneAssets::Selection(both,original) &&
          editable.selection()!=cc::SceneAssets::Selection(both,other),
          "Editable material variant changes lost original, alternate or model-specific bindings");
    const auto left=f.root/"Pine.scene.json",right=f.root/"Other.scene.json";
    pine.saveNew(left);
    other.saveNew(right);
    std::vector<fs::path> levels(cc::StreamBudget::maxLevels,left);
    for (auto i:{1u,64u,128u}) levels[i]=right;
    const auto index=f.root/"Game.cindex";
    cc::StreamPack::saveGame(*both,f.pack,index,levels);
    cc::StreamBudget meter(both);
    for (const auto& file:levels) meter.add(file==left ? pine : other);
    auto store=cc::StreamPack::open(f.pack,index,full);
    const auto entries=store.catalog().entries();
    check(std::ranges::equal(entries,both->catalog().entries()) && entries[0].variants.size()==2 &&
          entries[1].variants.at(0).choices.at(0).original==5,"Indexed variant declarations changed");
    auto renamed=entries[0];
    renamed.variants[0].name="Other";
    check(renamed!=entries[0] && renamed.sameDeclaration(entries[0]),"Variant identity lost");
    check(meter.plan()==store.plan() && store.plan().entry.payload==full &&
          store.preloadedUsage(original).residentBytes==full && !store.peakBytes(),
          "A streamed variant omitted its original or alternative materials");
    store.verifyLevel(0,original);
    store.verifyLevel(0,snow);
    store.verifyLevel(64,other);
    store.verifyLevel(128,other);
    reject([&] { store.verifyLevel(0,other); });
    auto selected=store.prepareLevel(0);
    check(selected->uploadBytes()==meter.plan().entry.upload,"Indexed rigid staging cost changed");
    reject([&] { (void)selected->uploadBytes(4097); });
    auto switched=store.prepare(snow,selected);
    auto restored=store.prepare(original,switched);
    check(selected->materials().size()==4 && selected->materials()[3].id==4 &&
          switched->sameSelection(*selected) && restored->sameSelection(*selected) &&
          !switched->usage().bytesRead && !restored->usage().bytesRead &&
          restored->usage().reusedBytes==full && store.activeBytes()==full,
          "Switching a named finish required another page read");
    auto alias=store.prepareLevel(1,restored);
    check(alias->materials().size()==4 && alias->materials()[0].id==5 && alias->materials()[3].id==8 &&
          !alias->usage().bytesRead && !alias->sameSelection(*restored),
          "A shared variant page lost its model-specific material IDs");
    const auto custom=store.prepare(scene(1,{3,3}),restored);
    check(custom->materials().size()==3 && custom->materials()[0].id==1 &&
          custom->materials()[1].id==3 && custom->materials()[2].id==4 && !custom->usage().bytesRead,
          "A slot outside every variant lost its authored override");
    auto constrained=cc::StreamPack::open(f.pack,index,full-1);
    reject([&] { constrained.prepare(pine); });
    check(!constrained.activeBytes(),"Failed variant load leaked payload");
    // Both models share one physical set. Omitting a logical dependency
    // in one level cannot be repaired by another level's aliases. Exercise
    // dependencies in all three words of the transposed level masks.
    const auto valid=read(index);
    for (const auto& [level,bit]:std::array{std::pair{0u,2u},std::pair{64u,8u},std::pair{128u,9u}}) {
        auto broken=valid;
        broken[valid.size()-32-(levels.size()-level)*sizeof(uint64_t)+bit/8]^=char(1<<(bit%8));
        sign(broken);
        write(index,broken);
        reject([&] { cc::StreamPack::open(f.pack,index,full); });
    }
}

void plans() {
    Fixture f;
    const auto first=f.create();
    const fs::path extra="Source/Copy.gltf";
    write(f.directory/extra,change(model(),"Shape.bin","Extra.bin"));
    write(f.source/"Extra.bin",shape());
    auto shared=cc::Loader(2).addSource(f.recipe,extra,f.directory/"Paired.library.json",{},first);
    auto a=sc::Document::load(f.scene), b=a, c=a;
    a.objects[1].mesh=sc::Mesh{1,{1,1}};
    b.objects[1].mesh=sc::Mesh{2,{3,3}};
    c.objects[1].mesh=sc::Mesh{1,{2,2}};
    const auto index=f.root/"Game.cindex";
    const std::array files{f.root/"A.scene.json",f.root/"B.scene.json",f.root/"C.scene.json"};
    a.saveNew(files[0]);
    b.saveNew(files[1]);
    c.saveNew(files[2]);
    std::stop_source cancelled;
    cancelled.request_stop();
    const auto stop=cancelled.get_token();
    reject([&] { cc::StreamPack::saveGame(*shared,f.pack,index,files,stop); });
    reject([&] { cc::StreamPack::saveGame(*shared,f.pack,index,{}); });
    std::vector<fs::path> excess(130,files[0]);
    reject([&] { cc::StreamPack::saveGame(*shared,f.pack,index,excess); });
    check(!fs::exists(f.pack) && !fs::exists(index),"Failed game check wrote files");
    cc::StreamPack::saveGame(*shared,f.pack,index,files);
    const auto full=first->stats().payloadBytes;
    const auto layer=first->material(2)->data->bytes();
    const auto metadata=sizeof(cosmic::MeshRange)*first->mesh(1)->data->sections.size();
    auto store=cc::StreamPack::open(f.pack,index,full);
    reject([&] { store.plan(stop); });
    reject([&] { store.prepareTogether(stop); });
    reject([&] { store.verifyLevel(0,b); });
    reject([&] { store.verifyLevel(3,b); });
    store.verifyLevel(0,a);
    store.verifyLevel(1,b);
    store.verifyLevel(2,c);
    reject([&] { store.preloadedUsage(scene(2,{4,4})); });
    reject([&] { store.preloadedUsage(a,stop); });
    const auto subsetUsage=store.preloadedUsage(a);
    check(subsetUsage.residentBytes==full-layer && !subsetUsage.bytesRead && !subsetUsage.addedBytes(),
          "Unloaded asset validation overcounted or read payload");
    const auto plan=store.plan();
    reject([&] { (void)cc::StreamBudget(nullptr); });
    cc::StreamBudget budget(shared);
    check(budget.plan()==cc::StreamPlan{},"An empty estimate should have no cost");
    budget.add(a);
    const auto single=budget.plan();
    reject([&] { budget.add(b,stop); });
    reject([&] { budget.add(scene(100,{1,2})); });
    reject([&] { budget.plan(stop); });
    check(budget.plan()==single && single.levels==1 && single.entry==single.together &&
          single.entry.payload==full-layer && !single.first && !single.second && !single.uploadLevel,
          "The estimate changed after a failed addition");
    budget.add(b);
    budget.add(c);
    check(budget.plan()==plan && plan.first==0 && plan.second==2 && !plan.uploadLevel &&
          plan.entry==single.entry,"Editor and pack costs differ");
    check(plan.levels==3 && store.levelCount()==3 && plan.overlap==full &&
          plan.largest==cc::StreamCosts{full-layer,full-layer-metadata} &&
          plan.together==cc::StreamCosts{full,full-metadata} && plan.together==store.together() &&
          !store.peakBytes(),"Logical aliases double charged or loaded during planning");
    // Restrict travel to one pair with shared pages. A reverse one-way
    // route to a distinct page must count exactly the same union.
    std::array<uint8_t,9> routes{0,1,0, 0,0,0, 0,0,0};
    const auto restricted=budget.plan({},routes);
    check(restricted==store.plan({},routes) && restricted.overlap==full-layer &&
          restricted.together==plan.together && !store.peakBytes(),"Charged an unreachable level pair");
    routes[6]=1;
    check(budget.plan({},routes)==plan && store.plan({},routes)==plan,"Missed a reverse one-way route");
    routes[6]=2;
    reject([&] { budget.plan({},routes); });
    reject([&] { store.plan({},std::span(routes).first(8)); });
    cc::StreamBudget hub(shared);
    hub.add({});
    hub.add(a);
    hub.add(c);
    routes={0,1,1, 1,0,0, 1,0,0};
    const auto menu=hub.plan({},routes);
    check(menu.entry.payload==0 && menu.overlap==full-layer && menu.together.payload==full &&
          hub.plan().overlap==full,"Empty hub must release departing pages before loading another spoke");
    reject([&] { store.prepareLevel(3); });
    reject([&] { store.prepareLevel(1,{},stop); });
    {
        auto firstRoom=store.prepareLevel(1);
        auto direct=store.prepare(b,firstRoom);
        check(firstRoom->sameSelection(*direct) && !direct->usage().bytesRead &&
              firstRoom->usage().residentBytes==full-layer && store.activeBytes()==full-layer,
              "Resume loaded another level first");
        auto other=store.prepareLevel(2,firstRoom);
        check(other->usage().addedBytes()==layer && store.activeBytes()==full,
              "Registered preparation did not reuse the previous geometry");
        auto foreign=cc::StreamPack::open(f.pack,index,full);
        reject([&] { foreign.prepareLevel(0,firstRoom); });
    }
    check(!store.activeBytes(),"A registered scene leaked its payload");
    auto resident=store.prepareTogether();
    check(resident->usage().residentBytes==full && resident->meshes().size()==2 &&
          resident->materials().size()==3,"Unreferenced material included or missing alias");
    for (const auto* doc : {&a,&b,&c}) {
        auto subset=store.prepare(*doc,resident);
        check(!subset->usage().bytesRead && resident->contains(*subset) &&
              !subset->contains(*resident),"Resident group missed a logical selection");
    }
    auto small=cc::StreamPack::open(f.pack,index,full-1);
    reject([&] { small.prepareTogether(); });
    check(!small.peakBytes() && !resident->contains(*small.prepare(a)),"Directory identity mismatch");
    const auto bytes=read(index);
    auto bad=[&](size_t offset,auto value) {
        auto damaged=bytes;
        put(damaged,offset,value);
        sign(damaged);
        write(index,damaged);
        reject([&] { cc::StreamPack::open(f.pack,index,full); });
    };
    bad(bytes.size()-32-24-4,0u);
    bad(bytes.size()-32-24-4,130u);
    bad(bytes.size()-32-8,UINT64_MAX);
    write(index,bytes);
    excess.pop_back();
    auto longPack=f.root/"Long.cpack", longIndex=f.root/"Long.cindex";
    cc::StreamPack::saveGame(*shared,longPack,longIndex,excess);
    auto maximum=cc::StreamPack::open(longPack,longIndex,full-layer);
    const auto costs=maximum.plan();
    cc::StreamBudget many(shared);
    for (unsigned i=0;i<cc::StreamBudget::maxLevels;++i) many.add(a);
    reject([&] { many.add(a); });
    check(many.plan()==costs,"The maximum number of levels changed the estimate");
    check(costs.levels==129 && costs.largest==costs.together && costs.overlap==full-layer &&
          maximum.prepareTogether()->usage().residentBytes==full-layer,
          "The same selection repeated 129 times changed the footprint");
}

void parallel() {
    Fixture f;
    f.options.textureSize=512;
    const auto source=f.create();
    const auto index=f.root/"Game.cindex";
    cc::StreamPack::saveNew(*source,f.pack,index);
    const auto size=source->stats().payloadBytes;
    auto store=cc::StreamPack::open(f.pack,index,size);
    const auto all=scene(1,{1,2});
    cosmic::WorkBatch workers(4);
    const auto original=read(f.pack);
    auto broken=original;
    broken[broken.size()-33]^=1;
    write(f.pack,broken);
    reject([&] { store.prepare(all,{},{},&workers); });
    check(!store.activeBytes() && store.peakBytes()==size,"A failed parallel load held a page");
    write(f.pack,original);

    // Request cancellation as soon as the reservation becomes observable.
    // Completion may legally win this race. Both outcomes must release all
    // charges and leave the same team usable for a fresh read.
    unsigned cancelled{};
    for (int i=0;i<8;++i) {
        std::stop_source stop;
        auto work=std::async(std::launch::async,[&] { return store.prepare(all,{},stop.get_token(),&workers); });
        while (!store.activeBytes() && work.wait_for(std::chrono::milliseconds(0))!=std::future_status::ready)
            std::this_thread::yield();
        stop.request_stop();
        try { check(work.get()->usage().residentBytes==size,"Short read during cancellation"); }
        catch (const std::runtime_error& issue) {
            check(std::string_view(issue.what())=="Content load cancelled","Wrong cancellation error");
            ++cancelled;
        }
        check(!store.activeBytes(),"Cancelling leaked a page");
    }
    const auto live=store.prepare(all,{},{},&workers);
    check(live->materials()[0].data->surface==source->material(1)->data->surface &&
          live->materials()[1].data->color==source->material(2)->data->color &&
          !store.prepare(all,live,{},&workers)->usage().bytesRead,"Parallel recovery changed pixels");
    std::cout << "Parallel cancellation won " << cancelled << " of 8 races. Full recovery passed.\n";

    // A speculative loader can overlap a foreground load without a second
    // helper team. Both keep independent page leases, including on failure.
    auto shared=cc::StreamPack::open(f.pack,index,2*size);
    cosmic::JobScheduler pool(4);
    cosmic::WorkBatch background(pool,cosmic::JobPriority::Background);
    cosmic::WorkBatch foreground(pool,cosmic::JobPriority::Normal);
    for (unsigned i=0;i<8;++i) {
        std::stop_source stop;
        auto loading=std::async(std::launch::async,[&] {
            return shared.prepare(all,{},stop.get_token(),&background);
        });
        if (i%2) stop.request_stop();
        const auto playing=shared.prepare(all,{},{},&foreground);
        try {
            auto next=loading.get();
            check(next->materials()[0].data->surface==live->materials()[0].data->surface &&
                  shared.activeBytes()==2*size,"Speculative load lost its lease or changed content");
        } catch (const std::runtime_error& issue) {
            check(stop.stop_requested() && std::string_view(issue.what())=="Content load cancelled",
                  "Unexpected speculative failure");
        }
        check(shared.activeBytes()==size && playing->materials()[1].data->color==live->materials()[1].data->color,
              "Concurrent cancellation corrupted the foreground lease");
    }
    check(!shared.activeBytes() && pool.stats().completed>=12 && pool.stats().peakHelpers<=3,
          "Page batches skipped the shared team or leaked leases");
}

void mappedImages(bool shared) {
    Fixture f;
    // Both inline pages and shared directory entries must retain the
    // bytes read from the pack independently of later edits to that file.
    if (shared) write(f.original,change(model(),R"("baseColorFactor":[0.85,0.62,0.07,1])",
        R"("baseColorFactor":[0.85,0.62,0.07,1],"baseColorTexture":{"index":0})"));
    const auto png=annotatedImage(blue,17);
    write(f.root/f.texture,png);
    const auto expected=cc::Digest::compute(png);
    const auto index=f.root/"Mapped.cindex";
    auto source=f.create();
    const auto payload=source->stats().payloadBytes;
    cc::StreamPack::saveNew(*source,f.pack,index);
    auto verify=[&](std::span<const cc::Material> materials) {
        const auto& encoded=materials[0].data->native.maps[0].encoded;
        check(encoded.digest()==expected && encoded.size()==png.size() &&
              std::string_view(reinterpret_cast<const char*>(encoded.data()),encoded.size())==png,
              "Mapped image or recorded digest differs from its source");
        const auto& other=materials[1].data->native.maps[0].encoded;
        check(shared ? encoded.data()==other.data() : other.empty(),"Mapped image alias changed");
    };
    verify(source->materials());
    source.reset();
    const auto full=cc::Library::open(f.pack);
    verify(full->materials());
    auto streamed=cc::StreamPack::open(f.pack,index,payload);
    const auto chosen=scene(1,{1,2});
    auto active=streamed.prepare(chosen);
    verify(active->materials());
    check(streamed.activeBytes()==payload,"Wrong mapped image charge");
    auto retained=active->materials()[0].data->native.maps[0].encoded;
    active.reset();
    check(streamed.activeBytes()==png.size(),"Detached mapped image lost its lease");
    retained={};
    check(!streamed.activeBytes(),"Detached mapped image leaked its lease");

    auto content=read(f.pack);
    const auto offset=content.find(png);
    check(offset!=std::string::npos,"Missing mapped image in pack");
    const auto corrupt=offset+png.size()-17;
    content[corrupt]^=1;
    write(f.pack,content);
    verify(full->materials());
    reject([&] { (void)streamed.prepare(chosen); });
    reject([&] { (void)cc::Library::open(f.pack); });
    check(!streamed.activeBytes(),"Corrupt mapped image left a reservation");
    content[corrupt]^=1;
    write(f.pack,content);
    active=streamed.prepare(chosen);
    fs::remove(f.pack);
    verify(active->materials());
    verify(full->materials());
    active.reset();
    check(!streamed.activeBytes(),"Recovered mapped image leaked its lease");
}

void faults() {
    Fixture f;
    const auto source=f.create();
    const auto path=f.root/"Faults.cindex";
    cc::StreamPack::saveNew(*source,f.pack,path);
    const auto pack=read(f.pack), index=read(path);
    auto open=[&] { return cc::StreamPack::open(f.pack,path,source->stats().payloadBytes); };
    auto store=open();
    const auto a=scene(1,{1,1}), b=scene(1,{2,2});
    auto active=store.prepare(a);
    const auto held=store.activeBytes();
    // Corruption of the unselected last material is detected on demand.
    auto damaged=pack;
    damaged[damaged.size()-33]^=1;
    write(f.pack,damaged);
    auto other=open();
    check(other.prepare(a)->usage().residentBytes==held,"Read an unrelated layer");
    reject([&] { store.prepare(b,active); });
    check(store.activeBytes()==held && !store.prepare(a,active)->usage().bytesRead,"Bad page displaced good data");
    reject([&] { other.prepare(b); });
    check(!other.activeBytes(),"Partially read pages escaped after failure");
    damaged=pack;
    damaged.back()^=1;
    write(f.pack,damaged);
    reject(open);
    reject([&] { store.prepare(b,active); });
    write(f.pack,std::string_view(pack).substr(0,pack.size()-1));
    reject(open);
    reject([&] { store.prepare(b,active); });
    damaged=pack;
    damaged[22]^=1;
    write(f.pack,damaged);
    reject(open);
    write(f.pack,pack);
    check(store.prepare(b,active)->usage().addedBytes()>0,"Cannot recover after a failed read");

    // Re-sign impossible directory rows to exercise structural checks
    // independently of the directory checksum. First record follows the
    // 80 byte prefix and 4 byte count. Non-aliased records are 52 bytes.
    auto rejectIndex=[&](size_t offset,auto value) {
        auto image=index;
        put(image,offset,value);
        sign(image);
        write(path,image);
        reject(open);
    };
    rejectIndex(80,UINT32_MAX);
    rejectIndex(84,1u);
    rejectIndex(88,UINT64_MAX);
    rejectIndex(96,uint64_t(1));
    rejectIndex(96,UINT64_MAX);
    rejectIndex(136,UINT32_MAX);
    rejectIndex(144,uint64_t(0));
    rejectIndex(152,uint64_t(20));
    auto changed=index;
    changed.back()^=1;
    write(path,changed);
    reject(open);
    write(path,std::string_view(index).substr(0,index.size()-1));
    reject(open);
    write(path,index);
    check(open().packDigest()==store.packDigest() && store.activeBytes()==held,"Original identity was lost");
}
// The generated 4 GiB case places the draw pages past the largest
// 32-bit file offset. Compare each mapped page to the independent source
// digest. Later preparations must keep image aliases and exact leases.
void largeIndex(const fs::path& project,const fs::path& destination) {
    const auto pack=destination/"Wide.cpack",index=destination/"Wide.cindex";
    const std::array scenes{project/"Game.scene.json"};
    cc::Loader loader(2);
    auto editable=loader.open(project/"Game.library.json");
    const auto payload=editable->stats().payloadBytes;
    check(payload>UINT32_MAX && editable->materials().size()==13,"Incomplete 4 GiB source");
    const auto digest=cc::StreamPack::saveGame(*editable,pack,index,scenes);
    editable.reset();
    check(fs::file_size(pack)>UINT32_MAX,"Pack did not cross the 32-bit offset boundary");
    std::ifstream input(pack,std::ios::binary);
    input.seekg(7);
    check(input.get()==13,"Missing indexed optical and shared image directory");
    const auto store=cc::StreamPack::open(pack,index,payload);
    check(store.packDigest()==digest && store.plan().entry.payload==payload &&
          store.openBytes()<16ull*1024*1024,"Wrong indexed payload accounting");
    const auto document=sc::Document::load(scenes.front());
    store.verifyLevel(0,document);
    auto constrained=cc::StreamPack::open(pack,index,payload-1);
    reject([&]{ constrained.prepareLevel(0); });
    check(!constrained.activeBytes(),"Failed reservation retained image pages");
    std::array<cc::Digest,12> source;
    for (size_t i=0;i<source.size();++i) {
        const auto file=project/"Source"/(i<4 ? "Tone-"+std::to_string(i)+".png" :
                                                    "Map"+std::to_string(i-4)+".png");
        source[i]=cc::Digest::readFile(file,fs::file_size(file));
    }
    auto verify=[&](std::span<const cc::Material> materials) {
        check(materials.size()==13,"A selected material disappeared");
        std::array<const uint8_t*,12> address{};
        for (size_t i=0;i<source.size();++i) {
            const auto& image=materials[i].data->native.maps[0];
            const auto& encoded=image.encoded;
            check(image.width==8192 && image.height==8192 && encoded.digest()==source[i] &&
                cc::Digest::compute({reinterpret_cast<const char*>(encoded.data()),encoded.size()})==source[i],
                "Page content changed between source and deployment");
            address[i]=encoded.data();
        }
        const auto& extra=*materials.back().data;
        check(extra.native.maps[0].encoded.data()==address[0] &&
              extra.native.maps[size_t(cosmic::MaterialMap::SpecularColor)].encoded.data()==address[11] &&
              extra.sampling.color!=materials[0].data->sampling.color,
              "Mixed-size image aliases lost their sampling or page identity");
    };
    {
        auto prepared=store.prepareLevel(0);
        verify(prepared->materials());
        auto warm=store.prepareLevel(0,prepared);
        check(warm->usage().reusedBytes==payload && !warm->usage().bytesRead &&
              store.activeBytes()==payload,"Reload failed to share an immutable snapshot");
        check(warm->materials()[0].data==prepared->materials()[0].data,"Reload replaced the original mapping");
    }
    check(!store.activeBytes() && store.peakBytes()==payload,"Mapped pages leaked indexed reservations");
    auto full=loader.open(pack);
    check(full->stats().payloadBytes==payload && full->stats().resourceBytes==payload,
          "Ordinary and streamed 64-bit counts differ");
    verify(full->materials());
    std::cout << "12 unique 8K images and 13 materials passed across " << payload
              << " payload bytes and " << fs::file_size(pack) << " pack bytes.\n";
}
} // namespace

int main(int argc,char** argv) {
    try {
        if ((argc==3 || argc==4) && std::string_view(argv[1])=="--large-index") {
            largeIndex(cosmic::pathFromUtf8(argv[2]),cosmic::pathFromUtf8(argv[argc-1]));
            return 0;
        }
        check(argc==1,"Unexpected indexed asset arguments");
        limits(0);
        limits(8);
        limits(8,true);
        limits(.125f,true); // Local chart rate falls below the world minimum.
        profiles();
        aliases();
        sharedSources(false);
        sharedSources(true);
        sharedInline();
        mixedTopology(false);
        mixedTopology(true);
        variantSelection();
        plans();
        parallel();
        mappedImages(false);
        mappedImages(true);
        faults();
        std::cout << "Indexed payloads passed eager byte equality, aliases, variants, cancellation, 128 racing reads, "
                     "exact budgets, damaged data, malformed indexes and recovery.\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
