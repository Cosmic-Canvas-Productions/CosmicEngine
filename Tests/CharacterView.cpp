#include "CharacterFixture.hpp"
#include <Content/CharacterView.hpp>
#include <Content/CharacterScene.hpp>
#include "AllocationProbe.hpp"

#include <cmath>
#include <iostream>

namespace {
using namespace character_test;
namespace ca=cosmic::animation;

void close(glm::vec3 value,glm::vec3 expected) {
    check(glm::length(value-expected)<1.e-4f,"Unexpected skin deformation");
}

void binding(const cc::Character& asset) {
    namespace sc=cosmic::scene;
    const auto& mesh=asset.library()->meshes().front();
    auto make=[&](uint32_t count,bool rest) {
        sc::Document doc;
        doc.lastId=count;
        for (uint32_t i=0;i<count;++i) {
            sc::Object actor;
            actor.name="Courier";
            actor.transform.id=count-i;
            actor.mesh=sc::Mesh{mesh.id,mesh.materials};
            actor.scripts=rest && i==0 ? sc::AssetIds{40} : sc::AssetIds{40,70};
            doc.objects.push_back(std::move(actor));
        }
        return doc;
    };
    const std::array<sc::AssetId,2> types{70,80},bad{80,70};
    auto wrong=make(3,true);
    check(cc::CharacterScene::requiredSlots(wrong,types)==3,"Missing shared rest pose");
    reject([&] { (void)cc::CharacterScene::requiredSlots(wrong,bad); });
    wrong.objects[2].scripts={70,80};
    reject([&] { (void)cc::CharacterScene::requiredSlots(wrong,types); });
    wrong.objects[2].scripts={70};
    wrong.objects[2].mesh.reset();
    reject([&] { (void)cc::CharacterScene::requiredSlots(wrong,types); });

    sc::Session first(make(3,true)),second(make(2,false)),large(make(4,false)),empty(make(1,true));
    cc::CharacterScene cast(asset,first,types);
    check(cast.slots()==3 && cast.controllers()==2,"Wrong number of active controllers");
    cast.releaseUpload();
    std::array<cc::CharacterFrame,2> rows{{{1,70,120,0,0},{2,70}}};
    check(cast.sample(rows,120),"First character was frozen");
    auto& target=cast.target();
    auto checkVertex=[&](uint32_t slot,float x) {
        close(target.posedVertices()[slot*9+2].position,{x,2,0});
    };
    checkVertex(0,.5f);
    checkVertex(1,-.5f);
    checkVertex(2,.5f);
    const auto before=target.deformationRevision();
    reject([&] { cast.sample(rows,0); });
    reject([&] { cast.sample({},120); });
    auto swap=rows;
    std::swap(swap[0],swap[1]);
    reject([&] { cast.sample(swap,120); });
    for (unsigned i=0;i<5;++i) {
        auto invalid=rows;
        invalid[0].firstTick=0;
        if (i==0) invalid[1].object=9;
        if (i==1) invalid[1].script=80;
        if (i==2) invalid[1].loops=4;
        if (i==3) invalid[1].firstTick=1;
        if (i==4) invalid[1].mix=1.5f;
        reject([&] { cast.sample(invalid,120); });
    }
    check(!cast.sample(rows,120) && target.deformationRevision()==before,"Invalid row changed a visible pose");
    bool refused=false;
    try { cast.publish(large); }
    catch (const std::length_error&) { refused=true; }
    check(refused && cast.controllers()==2 && target.find({3,0}),"Over-capacity crossing changed bindings");
    cast.publish(second);
    check(cast.sample(rows,120) && !target.find({3,0}),"Rebinding kept an old instance");
    checkVertex(0,-.5f);
    checkVertex(1,.5f);
    cast.publish(empty);
    check(cast.controllers()==0 && cast.sample({},120),"Previous pose leaked to a vacant level");
    checkVertex(0,.5f);
    cast.publish(first);
    rows[0]={1,70,0,360,ca::none,0,2,1};
    check(cast.sample(rows,120),"Loop cursor was lost");
    checkVertex(1,-.5f);
}

void multiple(const cc::Character& asset) {
    namespace sc=cosmic::scene;
    using Override=sc::Publication::MeshOverride;
    constexpr uint32_t count=12;
    const auto budget=cc::CharacterView::required(asset,count);
    const auto& library=*asset.library();
    const auto& mesh=library.meshes().front();
    check(budget.solverBytes==asset.rig().poseBytes()*count &&
          budget.uploadBytes==library.stats().payloadBytes+mesh.cookedBytes()*(count-1),
          "Incorrect animation batch charge");
    reject([&] { (void)cc::CharacterView::required(asset,0); });
    reject([&] { (void)cc::CharacterView::required(asset,4097); });
    for (bool upload:{false,true}) {
        auto limit=budget;
        --(upload ? limit.uploadBytes : limit.solverBytes);
        bool refused=false;
        try { cc::CharacterView oversized(asset,count,limit); }
        catch (const std::length_error&) { refused=true; }
        check(refused,"Short animation budget accepted");
    }
    cc::CharacterView actors(asset,count,budget);
    auto& target=actors.target();
    check(actors.slots()==count && target.posedVertices().size()==count*9,"Unexpected private deformation ranges");
    sc::Document doc;
    std::vector<Override> slots;
    for (uint32_t i=0;i<count;++i) {
        sc::Object object;
        object.name="Actor";
        object.transform.id=count-i;
        object.mesh=sc::Mesh{mesh.id,mesh.materials};
        slots.push_back({object.transform.id,mesh.id,i});
        doc.objects.push_back(std::move(object));
    }
    doc.lastId=count;
    sc::Session scene(std::move(doc));
    const std::array meshes{mesh.id};
    std::vector<sc::AssetId> materials;
    for (const auto& layer:library.materials()) materials.push_back(layer.id);
    auto broken=slots;
    broken.back()=broken.front();
    reject([&] { sc::Publication duplicate(meshes,materials,{},broken); });
    broken.back()={1,0,0};
    reject([&] { sc::Publication missingAsset(meshes,materials,{},broken); });
    broken.back()={count+1,mesh.id,0};
    sc::Publication missingOwner(meshes,materials,{},broken);
    reject([&] { missingOwner.publish(scene,target); });
    check(target.records().empty(),"Invalid assignment modified the scene");
    sc::Publication bindings(meshes,materials,{},slots);
    check(bindings.publish(scene,target).added==count,"Missing characters");
    for (const auto& slot:slots) {
        const auto handle=target.find({slot.object,0});
        check(handle && target.instance(*handle).identity.z==slot.slot,"Pose slots followed document order");
    }
    std::array<cc::CharacterPose,count> requests{};
    cosmic::WorkBatch workers(4);
    reject([&] { actors.sample({}); });
    reject([&] { actors.sampleAll(std::span(requests).first(count-1)); });
    for (unsigned i=1;i<count;i+=2) requests[i].first={0,1};
    check(actors.sampleAll(requests,&workers),"Lost independent pose");
    const auto revision=target.deformationRevision();
    const auto applied=target.posedVertices();
    for (unsigned i=0;i<count;++i) {
        close(applied[i*9+2].position,{i%2 ? -.5f : .5f,2,0});
        check((target.poseRevision(i*2)==revision)==(i%2!=0),"Changed a stationary neighbour");
    }
    auto invalid=requests;
    invalid[0].first={0,1};
    invalid.back().second={9,1};
    reject([&] { actors.sampleAll(invalid,&workers); });
    check(revision==target.deformationRevision(),"A rejected pose changed the batch");
    close(target.posedVertices()[2].position,{.5f,2,0});
    check(!actors.sampleAll(requests,&workers),"Retry changed a visible pose");
    close(target.posedVertices()[2].position,{.5f,2,0});
    target.resetDeformation(2);
    check(actors.sampleAll(requests,&workers),"External edit was ignored");
    close(target.posedVertices()[11].position,{-.5f,2,0});
    auto run=[&](uint32_t cycles) {
        for (uint32_t t=0;t<cycles;++t) {
            for (size_t i=0;i<count;++i) {
                requests[i].first=actors.rig().atTick(0,t+i*5,120,ca::Wrap::Loop);
                requests[i].second={1,.45};
                requests[i].mix=float((i+t)%6)/8;
            }
            actors.sampleAll(requests,&workers);
            actors.sampleAll(requests,&workers);
        }
    };
    run(64);
    auto start=allocations.load();
    watching=true;
    run(512);
    watching=false;
    const auto heap=allocations.load()-start;
    std::cout << "12 independent slots, 6144 changes with repeats, allocations=" << heap << '\n';
#if !defined(_ITERATOR_DEBUG_LEVEL) || _ITERATOR_DEBUG_LEVEL==0
    check(!heap,"Steady animation batch allocated");
#endif
}

void mixed(bool gpu,bool rays,bool compute,const fs::path& output) {
    namespace sc=cosmic::scene;
    Fixture f;
    const auto path=f.root/"Studio.glb";
    write(path,glb(stageJson(),exampleBytes()));
    cc::CharacterOptions import;
    import.textureSize=32;
    import.withScenery=true;
    const auto stage=f.root/"World";
    cc::Character::open(path,import)->saveNew(stage);
    auto asset=cc::Character::openPacked(stage);
    auto doc=sc::Document::load(stage/"Scenery.scene.json");
    const auto& skin=asset->library()->meshes().front();
    const auto one=cc::CharacterView::required(*asset,1);
    const auto two=cc::CharacterView::required(*asset,2);
    check(two.uploadBytes-one.uploadBytes==skin.cookedBytes() &&
          two.solverBytes==2*one.solverBytes,"Duplicated scenery per actor");
    const std::array<sc::AssetId,1> types{14};
    for (int i=0;i<2;++i) {
        sc::Object actor;
        actor.name="Courier";
        actor.mesh=sc::Mesh{skin.id,skin.materials};
        actor.scripts={14};
        actor.transform.id=++doc.lastId;
        actor.transform.local[3].x=i ? .63f : -.63f;
        doc.objects.push_back(std::move(actor));
    }
    check(cc::CharacterScene::requiredSlots(doc,types)==2,"Scenery consumed a rest slot");
    auto wrong=doc;
    for (auto& obj:wrong.objects)
        if (obj.mesh && obj.mesh->asset!=skin.id) obj.scripts={14};
    reject([&]{ (void)cc::CharacterScene::requiredSlots(wrong,types); });
    sc::Session game(doc);
    cc::CharacterScene cast(*asset,game,types,2,two);
    auto& target=cast.target();
    const auto geometry=cast.geometry();
    const auto& layout=*geometry.deformation;
    check(geometry.surfaces && geometry.surfaces->ranges.size()==4 &&
          geometry.surfaces->bytes()==two.uploadBytes-geometry.vertices.size_bytes()-
              geometry.indices.size_bytes()-geometry.baseColor.rgba.size()-geometry.surface.rgba.size()-
              sizeof(cosmic::MeshRange)*4,"Mixed upload did not account for each bind-space chart");
    const auto& ranges=geometry.surfaces->ranges;
    check(ranges[2].mesh.firstIndex!=ranges[3].mesh.firstIndex && ranges[2].count &&
          ranges[2].count==ranges[3].count && ranges[2].samples!=ranges[3].samples,
          "Independent actors lost their relocated chart addresses");
    check(geometry.vertices.size()==22 && layout.firstVertex()==10 && layout.sections().size()==2 &&
          layout.sections().front().primitive==2 && layout.skinWeights().size()==12 &&
          target.posedVertices().size()==12,"Rigid vertices entered the pose buffer");
    check(target.records().size()==5 && target.draws().size()==5,"Missing scenery or actor");
    for (const auto& obj:doc.objects) {
        if (!obj.mesh) continue;
        const auto handle=target.find({obj.transform.id,0});
        const auto id=obj.mesh->asset;
        const auto slot=id==skin.id ? 2+obj.transform.id-5 : id-2;
        check(handle && target.instance(*handle).identity.z==slot &&
              target.materialBindings(*handle).front()==obj.mesh->materials.front()-1,
              "Scenery used another actor's mesh or material");
    }
    std::array<cc::CharacterFrame,2> frames{{{5,14,120,0,0},{6,14,120,0,1}}};
    check(cast.sample(frames,120),"Failed to pose a mixed scene");
    close(target.posedVertices()[2].position,{-.5f,2,0});
    close(target.posedVertices()[8].position,{.5f,4,0});
    const auto version=target.deformationRevision();
    frames[0].firstTick=0;
    check(cast.sample(frames,120) && target.poseRevision(3)==version && !target.poseRevision(0) &&
          !target.poseRevision(1) && target.poseRevision(2)>version,
          "The actor invalidated scenery or its neighbour");
    check(!cast.sample(frames,120),"Repeated mixed pose was dirty");
    sc::Session rejected(std::move(wrong));
    reject([&]{ cast.publish(rejected); });
    check(target.records().size()==5 && !cast.sample(frames,120),"Rejected owner mutated the active binding");
    {
        cc::CharacterView solo(*asset);
        const auto handle=solo.add();
        check(solo.target().instance(handle).identity.z==2,"add() used the first rigid mesh");
    }
    asset.reset();
    std::cout << "Scenery rendered as three instances of two rigid meshes with two independent clocks\n";
    if (!gpu) return;
    cosmic::RendererOptions options;
    options.validate=true;
    options.rays=rays ? cosmic::RayMode::Automatic : cosmic::RayMode::Off;
    options.gpuSkinning=compute;
    options.ambient=cosmic::AmbientMode::Off;
    options.antialiasing=cosmic::AntiAliasing::Off;
    options.optics=false;
    cosmic::Renderer renderer(cosmic::OffscreenTarget{480,270},geometry,cosmic::standard::shaders(geometry),options);
    const bool cached=renderer.info().surfaceCache;
    if (rays && renderer.info().rays==cosmic::RayMode::Hardware)
        check(cached,"Hardware-lit character lost the surface cache");
    if (!rays) check(!cached,"Raster-only character allocated surface lighting");
    cast.releaseUpload();
    cosmic::View view{{0,1.8f,6},{0,1.8f,0},.8f};
    view.lighting.daylight.direction=glm::normalize(glm::vec3(.3f,.6f,1));
    view.lighting.sunLux=2200;
    view.lighting.skyLux=900;
    view.lighting.ev100=9;
    view.cut=true;
    auto capture=[&](const char* name) {
        check(!target.poseRevision(0) && !target.poseRevision(1),"Scenery changed during render");
        const auto image=(output.empty() ? f.root : output)/name;
        auto snapshot=view;
        snapshot.resetTransport=true; // Compare independent seeks at equal GI sample counts.
        check(renderer.render(snapshot,target,cosmic::pathToUtf8(image).c_str()),"Mixed render failed");
        renderer.waitIdle();
        return read(image);
    };
    // Each frame slot lazily creates per-draw buffers. With rays enabled
    // both slots must also see a full pose change before this comparison.
    const auto initial=frames;
    for (unsigned k=0;k<6;++k) {
        frames[0].firstTick=k%2?0:120;
        frames[1].firstTick=k%2?120:0;
        cast.sample(frames,120);
        check(renderer.render(view,target),"Mixed staging failed");
        renderer.waitIdle();
        if (cached) {
            const auto stats=renderer.sceneStats();
            check(stats.surfaceIteration==k+1 && stats.movingReceivers &&
                  stats.surfaceTexels>stats.movingReceivers && stats.surfaceDemand==stats.surfaceTexels,
                  "Actor motion discarded rigid receivers or restarted lighting");
        }
        std::cout << "Scenery frame " << k << " allocated=" << renderer.memoryStats().allocatedBytes() << '\n';
    }
    frames=initial;
    check(!cast.sample(frames,120),"Warm-up did not restore both characters");
    const auto first=capture("Stage.png"); // Also allocates the capture readback buffer.
    const auto used=renderer.memoryStats().allocatedBytes();
    frames[0].firstTick=120;
    cast.sample(frames,120);
    const auto next=capture("StageTurn.png");
    frames[1].firstTick=0;
    cast.sample(frames,120);
    const auto last=capture("StageDown.png");
    check(first!=next && first!=last && next!=last,"One actor failed to change the frame");
    frames[0].firstTick=0;
    frames[1].firstTick=120;
    cast.sample(frames,120);
    check(first==capture("StageAgain.png"),"Mixed character seek drift");
    check(renderer.memoryStats().allocatedBytes()==used,"Mixed world grew GPU allocations");
    for (unsigned j=0;j<20;++j) {
        for (auto& pose:frames) pose.firstTick=120-pose.firstTick;
        check(cast.sample(frames,120),"Both actors should change");
        check(renderer.render(view,target),"Mixed pose loop render failed");
        check(renderer.memoryStats().allocatedBytes()==used,"Device memory grew during pose loop");
    }
    renderer.waitIdle();
    check(renderer.memoryStats().allocatedBytes()==used,"Device memory grew after pose loop");
}

void exercise(bool gpu,bool rays,bool compute,const fs::path& output) {
    mixed(gpu,rays,compute,output);
    Fixture f;
    const auto path=f.root/"Character.glb";
    const auto source=exampleJson();
    const auto begin=source.find("{\"attributes\":");
    const auto first=source.substr(begin,source.find("}]",begin)-begin+1);
    // One blended part, plus a triangle using only the root joint.
    auto data=exampleBytes();
    for (unsigned i=0;i<4;++i) {
        append(data,uint32_t(0x00000100));
        append(data,uint32_t(0xff));
    }
    auto second=change(first,"\"JOINTS_0\":2,\"WEIGHTS_0\":3","\"JOINTS_0\":11,\"WEIGHTS_0\":12");
    second=change(second,"\"indices\":1","\"indices\":13");
    auto json=change(source,first,first+","+second);
    json=change(json,"\"byteLength\":396","\"byteLength\":428");
    json=change(json,"\"byteLength\":12}]",
        R"("byteLength":12},{"buffer":0,"byteOffset":396,"byteLength":32,"byteStride":8}])");
    json=change(json,"\"bufferView\":10}}}]",
        R"("bufferView":10}}},{"bufferView":11,"componentType":5121,"type":"VEC4","count":4},
           {"bufferView":11,"byteOffset":4,"normalized":true,"componentType":5121,"type":"VEC4","count":4},
           {"bufferView":1,"componentType":5123,"type":"SCALAR","count":3}])");
    write(path,glb(json,data));
    cc::CharacterOptions import;
    import.textureSize=32;
    auto asset=cc::Character::open(path,import);
    std::stop_source stop;
    stop.request_stop();
    reject([&] { cc::CharacterView cancelled(*asset,stop.get_token()); });
    asset->saveNew(f.root/"Packed");
    asset=cc::Character::openPacked(f.root/"Packed");
    multiple(*asset);
    binding(*asset);
    cc::CharacterView actor(*asset);
    asset.reset();
    auto& target=actor.target();
    const auto handle=actor.add();
    const auto geometry=actor.geometry();
    const auto& layout=*geometry.deformation;
    check(target.contains(handle) && layout.sections().size()==2 &&
          layout.jointCount()==3 && target.materialBindings(handle).size()==2,"Wrong compact skin layout");
    check(target.posedVertices().size()==9,"Wrong vertex count");
    close(target.posedVertices()[2].position,{.5f,2,0});
    cosmic::WorkBatch workers(4);
    check(actor.sample({0,1},{},0,&workers),"First pose ignored");
    close(target.posedVertices()[2].position,{-.5f,2,0});
    close(target.posedVertices()[8].position,{1,2.5f,0});
    const auto revision=target.deformationRevision();
    check(!actor.sample({0,1}) && target.poseRevision(0)==revision &&
          target.poseRevision(1)==revision,"Non-atomic pose change");
    reject([&] { actor.sample({999,0}); });
    check(target.deformationRevision()==revision,"Bad sample changed skin");
    close(target.posedVertices()[2].position,{-.5f,2,0});
    // A worker rejects the second palette after the first was prepared.
    // Reuse the same storage and exercise an edit borrowing the old palette.
    cosmic::PoseWorkspace workspace;
    const auto palette=target.jointTransforms();
    const auto old0=palette[0], old1=palette[1], old2=palette[2];
    const std::array<cosmic::SkinTransform,2> rest{};
    const std::array<cosmic::PoseUpdate,2> malformed{{{0,cosmic::PoseUpdate::Joints(rest)},
                                                     {1,cosmic::PoseUpdate::Joints(rest)}}};
    reject([&] { target.setPose(malformed,workspace,&workers); });
    check(target.deformationRevision()==revision && palette[0]==old0 && palette[1]==old1 && palette[2]==old2,
          "Partial update after a failed job");
    const std::array<cosmic::PoseUpdate,2> borrowed{{{0,cosmic::PoseUpdate::Joints(rest)},
                                                    {1,palette.subspan(1,1)}}};
    target.setPose(borrowed,workspace,&workers);
    check(palette[0]==rest[0] && palette[1]==rest[1] && palette[2]==old1,"Borrowed palette overwritten");
    const std::array<cosmic::PoseUpdate,2> reset{{{0},{1}}};
    target.setPose(reset,workspace,&workers);
    check(palette[0]==rest[0] && palette[1]==rest[1] && palette[2]==rest[0],"Bad palette reset");
    check(actor.sample({0,1}),"Lost updated skin");
    const std::array<cosmic::PoseUpdate,2> duplicate{{{0},{0}}};
    reject([&] { target.setPose(duplicate,workspace); });
    check(palette[0]==old0 && palette[1]==old1 && palette[2]==old2,"Reapplied a rejected edit");
    target.resetDeformation(0);
    check(actor.sample({0,1}),"External pose change was ignored");
    close(target.posedVertices()[2].position,{-.5f,2,0});
    auto loop=[&](unsigned count) {
        for (unsigned t=0;t<count;++t)
            actor.sample(actor.rig().atTick(0,t,120,ca::Wrap::Loop),{1,.65},float(t%7)/8.f,&workers);
    };
    loop(64);
    const auto start=allocations.load(), used=bytes.load();
    watching=true;
    loop(4096);
    watching=false;
    const auto calls=allocations.load()-start, heap=bytes.load()-used;
    std::cout << "4096 pose updates, allocations=" << calls << " bytes=" << heap << '\n';
#if !defined(_ITERATOR_DEBUG_LEVEL) || _ITERATOR_DEBUG_LEVEL==0
    check(!calls && !heap,"Steady character updates allocated");
#endif
    actor.sample({});
    close(target.posedVertices()[2].position,{.5f,2,0});
    if (!gpu) return;

    cosmic::RendererOptions options;
    options.validate=true;
    options.rays=rays ? cosmic::RayMode::Automatic : cosmic::RayMode::Off;
    options.gpuSkinning=compute;
    options.ambient=cosmic::AmbientMode::Off;
    options.antialiasing=cosmic::AntiAliasing::Off;
    options.optics=false;
    cosmic::Renderer renderer(cosmic::OffscreenTarget{480,270},geometry,cosmic::standard::shaders(geometry),options);
    actor.releaseUpload();
    try { (void)actor.geometry(); throw std::runtime_error("Released upload still available"); }
    catch (const std::logic_error&) {}
    cosmic::View view{{0,1.3f,5},{0,1.3f,0},.8f};
    view.lighting.daylight.direction=glm::normalize(glm::vec3(.3f,.6f,1));
    view.lighting.sunLux=2200;
    view.lighting.skyLux=900;
    view.lighting.ev100=9;
    view.cut=true;
    auto capture=[&](const char* name) {
        const auto image=(output.empty() ? f.root : output)/name;
        auto snapshot=view;
        snapshot.resetTransport=true;
        check(renderer.render(snapshot,target,cosmic::pathToUtf8(image).c_str()),"Render failed");
        renderer.waitIdle();
        return read(image);
    };
    const auto initial=capture("Rest.png");
    actor.sample({0,1});
    const auto bend=capture("Bend.png");
    check(initial!=bend,"Frozen skinned image");
    const auto stable=renderer.memoryStats().allocatedBytes();
    actor.sample({0,.75},{1,.35},.35f);
    const auto blend=capture("Blend.png");
    check(initial!=blend && blend!=bend,"Missing visible crossfade");
    for (unsigned i=0;i<12;++i) {
        actor.sample({0,i*.083});
        check(renderer.render(view,target),"Missed animated frame");
    }
    actor.sample({0,1});
    check(capture("Repeated.png")==bend,"Animation seek changed image");
    actor.sample({});
    check(capture("Final.png")==initial,"Failed to return to the bind pose");
    check(renderer.memoryStats().allocatedBytes()==stable,"GPU allocation growth across pose updates");
    std::cout << "Character render passed with rays=" << rays << " compute=" << compute
              << " allocated=" << stable << '\n';
}
} // namespace

int main(int argc,char** argv) {
    try {
        bool gpu=true,rays=false,compute=true;
        fs::path output;
        for (int i=1;i<argc;++i) {
            const std::string_view flag=argv[i];
            if (flag=="--cpu") gpu=false;
            else if (flag=="--rays") rays=true;
            else if (flag=="--software-pose") compute=false;
            else if (flag=="--output" && i+1<argc) {
                output=cosmic::pathFromUtf8(argv[++i]);
                check(fs::create_directory(output),"Choose a fresh output directory");
            } else throw std::invalid_argument("Unknown character check option");
        }
        exercise(gpu,rays,compute,output);
        check(!cosmic::Renderer::validationErrors(),"GPU validation errors during animation");
        return 0;
    } catch (const std::exception& e) {
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
