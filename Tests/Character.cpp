#include "CharacterFixture.hpp"
#include <Animation/WeightCurves.hpp>
#include <Content/CharacterFrame.hpp>
#include <Content/LevelAssets.hpp>
#include <Interop/CollisionSource.hpp>

#include <cmath>
#include <complex>
#include <cstring>
#include <future>
#include <iostream>

namespace {
using namespace character_test;
namespace ca = cosmic::animation;

void close(glm::vec4 value,glm::vec4 expected) {
    check(glm::length(value-expected)<1.e-5f,"Unexpected animation result");
}

void verify(const cc::Character& actor,bool split) {
    const auto& rig=actor.rig();
    const auto& lib=*actor.library();
    const auto weights=actor.influences();
    check(actor.node()==1 && lib.meshes().size()==1 && lib.materials().size()==1 &&
          lib.meshes()[0].data->vertices.size()==weights.size() &&
          weights.size()==(split ? 6 : 4),"Misaligned skin");
    check(rig.nodes().size()==3 && rig.nodes()[0].parent==2 && rig.nodes()[1].name=="Leaf" &&
          rig.joints().size()==2 && rig.joints()[0].node==2 && rig.joints()[1].node==0 &&
          rig.clips().size()==2 && rig.clips()[0].name=="Bend Ω" &&
          rig.duration(0)==2 && rig.duration(1)==2,"Rig metadata changed");
    check(weights[0].joints==glm::uvec4(0,1,0,0) && weights[0].weights.x==1 &&
          weights[2].weights.y==1 && (!split || (weights[3].weights.x==1 && weights[4].weights.y==1)),
          "Wrong skin order");
    close(weights.back().weights,glm::vec4(127.f,128.f,0,0)/255.f);
    ca::Pose pose(rig);
    const glm::vec4 top(.5f,2,0,1);
    close(pose.palette()[1]*top,top);
    check(pose.sample(rig.atTick(0,120,120)),"Expected an animated pose");
    close(pose.palette()[0]*top,{1,2.5f,0,1});
    close(pose.palette()[1]*top,{-.5f,2,0,1});
    pose.sample({0,2});
    close(pose.palette()[1]*top,{-1,0,0,1});
    pose.sample({1,1});
    close(pose.palette()[1]*top,{.5f,4,0,1});
    pose.sample({0,1},{1,1},.5f);
    close(pose.palette()[0]*top,{.75f,3.25f,0,1});
    pose.sample({});
    close(pose.palette()[0]*top,top);
}

void roundTrip(const Fixture& f,const cc::Character& actor,const cc::Character& other) {
    const auto folder=f.root/"Character";
    const auto model=folder/"Model.cpack",motion=folder/"Motion.crig";
    std::stop_source cancelled;
    cancelled.request_stop();
    reject([&] { actor.saveNew(folder,cancelled.get_token()); });
    check(!fs::exists(folder),"Cancelled character cook published");
    actor.saveNew(folder);
    const auto before=read(motion),geometry=read(model);
    check(geometry==read(f.pack),"Motion cook changed the ordinary mesh pack");
    check(before.size()>160 && before.size()>=actor.influences().size_bytes()+32,"Incomplete packed character");
    reject([&] { other.saveNew(folder); });
    check(before==read(motion) && geometry==read(model),"Existing actor was overwritten");
    auto cooked=cc::Character::openPacked(folder,actor.motionBytes(),1);
    verify(*cooked,true);
    auto shared=cc::Character::openMotion(cooked->library(),motion,actor.motionBytes());
    verify(*shared,true);
    check(cooked->library()==shared->library(),"Shared character loaded the pack twice");
    reject([&] { cc::Character::openMotion({},motion); });
    reject([&] { cc::Character::openMotion(actor.library(),motion); });
    reject([&] { cc::Character::openMotion(shared->library(),motion,actor.motionBytes()-1); });
    reject([&] { cc::Character::openMotion(shared->library(),motion,actor.motionBytes(),cancelled.get_token()); });
    check(cooked->motionBytes()==actor.motionBytes() && cooked->library()->stats().packed,
          "Incorrect motion accounting after load");
    reject([&] { cc::Character::openPacked(folder,actor.motionBytes()-1,1); });
    reject([&] { cc::Character::openPacked(folder,actor.motionBytes(),1,cancelled.get_token()); });
    const auto copy=f.root/"Reopened";
    cooked->saveNew(copy);
    check(read(copy/"Motion.crig")==before && read(copy/"Model.cpack")==geometry,
          "Repacking a character changed its bytes");
    const auto match=[&] {
        ca::Pose a(actor.rig()),b(cooked->rig());
        for (uint32_t t=0;t<4096;++t) {
            const auto one=actor.rig().atTick(0,t*11,120,ca::Wrap::Loop,.25);
            const auto two=actor.rig().atTick(1,t*13,120,ca::Wrap::Loop,.625);
            const float blend=float(t%17)/16.f;
            const auto changed=a.sample(one,two,blend);
            check(changed==b.sample(one,two,blend) && a.revision()==b.revision() &&
                  !std::memcmp(a.palette().data(),b.palette().data(),a.palette().size_bytes()) &&
                  !std::memcmp(a.models().data(),b.models().data(),a.models().size_bytes()),"Motion pack pose drift");
        }
    };
    match();
    const auto fault=[&] { reject([&] { cc::Character::openPacked(folder); }); };
    const auto shortData=std::string_view(before);
    for (size_t n:std::array<size_t,6>{0,8,64,92,before.size()-33,before.size()-1}) {
        write(motion,shortData.substr(0,n));
        fault();
    }
    write(motion,before+"!");
    fault();
    auto checksum=before;
    checksum.back()^=1;
    write(motion,checksum);
    fault();
    // Give damaged payloads a valid checksum to exercise the parser.
    const auto damage=[&](size_t offset,auto replacement) {
        auto body=before.substr(0,before.size()-32);
        check(offset+sizeof(replacement)<=body.size(),"Bad character test offset");
        std::memcpy(body.data()+offset,&replacement,sizeof(replacement));
        const auto digest=cc::Digest::compute(body);
        body.append(reinterpret_cast<const char*>(digest.bytes.data()),digest.bytes.size());
        write(motion,body);
        fault();
    };
    damage(7,uint8_t(9));
    damage(7,uint8_t(10));
    damage(7,uint8_t(8)); // A legacy payload is not an animated morph pack.
    damage(40,3u);
    damage(44,UINT32_MAX);
    damage(48,4u);
    damage(52,UINT32_MAX);
    damage(56,7u);
    damage(60,0u);
    damage(64,UINT32_MAX);
    damage(71,2u);
    const auto first=before.size()-32-actor.influences().size_bytes();
    const auto& bind=actor.rig().joints()[0].inverseBind;
    auto matrix=before.find(std::string_view(reinterpret_cast<const char*>(&bind),sizeof(bind)));
    check(matrix!=before.npos && bind==glm::mat4(1),"Missing identity inverse bind in packed fixture");
    damage(matrix,0.f); // A collapsed pose is valid. A singular inverse bind is corrupt.
    damage(first-56,uint32_t(ca::Property::Weights));
    damage(first-52,uint32_t(ca::Interpolation::WeightCurves));
    damage(first-52,uint32_t(ca::Interpolation::TransformCurves));
    damage(first,2u);
    damage(first+12,2u);
    damage(first+16,std::numeric_limits<float>::quiet_NaN());
    damage(first+16,.99f);
    damage(first-4,2.f);
    damage(before.size()-32-sizeof(cc::Influence),1u);
    write(motion,before);
    const auto second=f.root/"Other";
    other.saveNew(second);
    write(model,read(second/"Model.cpack"));
    fault();
    reject([&] { cc::Character::openMotion(cc::Library::open(model),motion); });
    // The previously accepted immutable model remains valid after a file replacement.
    verify(*cc::Character::openMotion(shared->library(),motion),true);
    write(model,geometry);
    verify(*cc::Character::openPacked(folder),true);
    match();
    const auto simultaneous=f.root/"Simultaneous";
    auto publish=[&] {
        try { actor.saveNew(simultaneous); return true; }
        catch (const std::exception&) { return false; }
    };
    auto racing=std::async(std::launch::async,publish);
    const auto won=publish();
    check(won!=racing.get(),"Two simultaneous character publishers committed");
    verify(*cc::Character::openPacked(simultaneous),true);
    for (const auto& entry:fs::directory_iterator(f.root))
        check(!cosmic::pathToUtf8(entry.path().filename()).contains(".cooking-"),"Orphan character staging");
}

void scenery(const Fixture& f) {
    namespace sc=cosmic::scene;
    auto source=f.root/"Studio.glb";
    const auto json=stageJson();
    const auto bytes=exampleBytes();
    cc::CharacterOptions import;
    import.textureSize=16;
    import.workers=1;
    import.withScenery=true;
    auto load=[&](const std::string& model) {
        write(source,glb(model,bytes));
        return cc::Character::open(source,import);
    };
    auto mixed=load(json);
    check(mixed->library()->mesh(2)->chartDensity==16 &&
          mixed->library()->mesh(3)->chartDensity==16*1.2f,
          "Rigid scenery lost its world scale in a document with skeletons");
    check(mixed->library()->chartDensity()==16 && mixed->library()->stats().chartsBaked==3 &&
          mixed->library()->stats().chartBytes>0,"Missing mixed-scene lighting charts");
    auto single=import;
    single.withScenery=false;
    auto solo=cc::Character::open(source,single);
    const auto shapes=mixed->library()->meshes();
    const auto& rig=shapes.front();
    check(shapes.size()==3 && rig.id==1 && rig.materials==sc::AssetIds{1} &&
          shapes[1].id==2 && shapes[1].materials==rig.materials &&
          shapes[2].id==3 && shapes[2].materials==sc::AssetIds{2} &&
          mixed->library()->materials().size()==2,"Character and rigid material mapping");
    check(solo->library()->meshes().size()==1 && !solo->scenery() && mixed->scenery() &&
          mixed->motionBytes()==solo->motionBytes() && mixed->influences().size()==6 &&
          !std::memcmp(mixed->influences().data(),solo->influences().data(),mixed->influences().size_bytes()),
          "Rigid vertices entered skin data");
    check(mixed->bounds({1,1}).upper.y==4 && solo->bounds().lower==mixed->bounds().lower,
          "The stage changed actor bounds");
    const auto sceneFolder=f.root/"Mixed";
    mixed->saveNew(sceneFolder);
    const auto scenePath=sceneFolder/"Scenery.scene.json";
    const auto doc=sc::Document::load(scenePath);
    check(doc.lastId==4 && doc.objects.size()==4,"Incomplete scenery");
    auto find=[&](const char* name)->const sc::Object& {
        for (const auto& item:doc.objects) if (item.name==name) return item;
        throw std::runtime_error("Missing rigid object");
    };
    const auto& root=find("Frame");
    const auto& left=find("Left");
    const auto& right=find("Right");
    const auto& middle=find("Middle");
    check(!root.mesh && root.transform.parent==0 && root.transform.local[3].z==-.75f &&
          left.transform.parent==root.transform.id && right.transform.parent==root.transform.id &&
          middle.transform.parent==root.transform.id && left.mesh && right.mesh && middle.mesh &&
          left.mesh->asset==2 && right.mesh->asset==2 && middle.mesh->asset==3 &&
          left.transform.local[3].x==-1.6f && right.transform.local[3].x==1.6f &&
          middle.transform.local[0].x==1.2f,"Lost hierarchy, repeated placement, scale or material");
    auto loaded=cc::Character::openPacked(sceneFolder);
    check(loaded->library()->chartDensity()==16 && !loaded->library()->stats().chartsBaked &&
          loaded->library()->stats().chartBytes==mixed->library()->stats().chartBytes,
          "Packed character lost or rebaked its lighting charts");
    for (const auto& mesh:shapes) {
        const auto* copy=loaded->library()->mesh(mesh.id);
        check(copy && copy->charts && mesh.charts && copy->charts->words==mesh.charts->words,
              "Packed character chart data changed");
    }
    check(!loaded->scenery() && loaded->library()->meshes().size()==3 &&
          loaded->motionBytes()==mixed->motionBytes() && loaded->bounds({1,1}).upper.y==4,
          "The game runtime must keep scenery in the authored scene");
    import.workers=4;
    const auto alternate=f.root/"AlternateScene";
    load(json)->saveNew(alternate);
    for (auto file:{"Model.cpack","Motion.crig","Scenery.scene.json"})
        check(read(sceneFolder/file)==read(alternate/file),"Worker count affected the scene");
    const auto motion=sceneFolder/"Motion.crig";
    auto bad=read(motion);
    check(bad.size()>80 && bad[7]==2,"Missing the multi-mesh format marker");
    bad.resize(bad.size()-32);
    bad[44]=2;
    const auto checksum=cc::Digest::compute(bad);
    bad.append(reinterpret_cast<const char*>(checksum.bytes.data()),checksum.bytes.size());
    write(motion,bad);
    reject([&]{ cc::Character::openPacked(sceneFolder); });
    check(load(exampleJson())->scenery()->objects.empty(),"Empty optional scenery was not accepted");
    // Mesh 1 is valid. The Leaf node supplies a skin, Left binds the
    // same mesh rigidly and must not inherit that node's deformation.
    auto reuse=load(change(json,R"("Left","mesh":0)",R"("Left","mesh":1)"));
    const auto& placed=reuse->scenery()->objects;
    const auto prop=std::ranges::find(placed,"Left",&sc::Object::name);
    check(prop!=placed.end() && prop->mesh && prop->mesh->asset!=rig.id &&
          prop->transform.local[3].x==-1.6f && reuse->parts().size()==mixed->parts().size() &&
          reuse->influences().size()==mixed->influences().size() &&
          reuse->bounds({1,1}).upper==mixed->bounds({1,1}).upper,"Rigid reuse changed the animated placement");
    auto verifyChannels=[&](const cc::Library& library) {
        const auto& geometry=*library.mesh(prop->mesh->asset)->data;
        const auto joints=geometry.channels.find(0,"JOINTS_0").value();
        const auto weights=geometry.channels.find(0,"WEIGHTS_0").value();
        check(joints.component(0,1)==1 && weights.component(0,0)==1 && weights.component(2,1)==1 &&
              weights.raw(5)[0]==127 && weights.raw(5)[1]==128,"Rigid reuse lost the source skin channels");
    };
    verifyChannels(*reuse->library());
    const auto sharedScene=f.root/"RigidReuse";
    reuse->saveNew(sharedScene);
    verifyChannels(*cc::Character::openPacked(sharedScene)->library());
    reject([&]{ load(change(json,R"("Left","mesh":0)",R"("Left","mesh":3)")); });
    auto moving=load(change(json,R"("node":0,"path":"rotation")",R"("node":3,"path":"rotation")"));
    check(moving->parts().size()==4 && moving->scenery()->objects.empty(),
          "Animated scenery was baked as stationary geometry");
    auto mounted=load(change(change(json,"[1,2,3]","[1,2]"),R"("children":[0])",R"("children":[0,3])"));
    check(mounted->parts().size()==4 && mounted->parts()[1].parent==1 && mounted->scenery()->objects.empty(),
          "Joint descendants lost their owner");
    std::cout << "Scenery passed shared materials, repeated instances, moving ancestors and rejected a bad mesh ID\n";
}

void editable(const Fixture& f) {
    auto source=f.root/"Crowd.glb";
    const auto assets=f.root/"Actors",recipe=assets/"Game.library.json";
    write(source,glb(castJson(),exampleBytes()));
    cc::CharacterOptions options;
    options.textureSize=16;
    options.withScenery=true;
    options.firstMesh=71;
    std::stop_source cancelled;
    cancelled.request_stop();
    reject([&]{ cc::Character::createProject(source,assets,options,cancelled.get_token()); });
    check(!fs::exists(assets),"Cancelled creation published source files");
    const auto created=cc::Character::createProject(source,assets,options);
    const auto original=cc::Character::openEditable(recipe,created->motionBytes(),1);
    check(original->library()->digest()==created->library()->digest() &&
          !original->scenery() && original->parts().size()==4 &&
          read(assets/"Source"/source.filename())==read(source),
          "A copied character source changed across cold reopen");
    reject([&]{ cc::Character::openEditable(recipe,created->motionBytes()-1); });
    const auto automatic=cc::Character::fromLibrary(cc::Library::open(recipe));
    check(automatic && automatic->skeletonDigest()==original->skeletonDigest() &&
          automatic->sourceSkeletonDigest(0)==original->skeletonDigest(),
          "Ordinary library load lost an explicit character selection");
    const auto stage=f.root/"Prop";
    cc::Loader loader(2);
    cc::SourceSelection selection;
    auto& prefab=selection.model.emplace();
    prefab.id[0]=std::byte{1}; prefab.project[0]=std::byte{2}; prefab.name="Framed prop";
    auto addition=loader.stageSource(recipe,original->library(),f.original,stage,selection);
    const auto next=original->withAddition(addition.library);
    loader.verifyAddition(recipe,original->library(),addition.library,stage);
    check(next->influences().data()==original->influences().data() &&
          next->library()->mesh(77) && next->library()->models().size()==1,
          "Model addition rebuilt the unchanged actor or lost its placement");
    fs::rename(stage,assets/stage.filename());
    write(recipe,addition.recipe);
    auto reopened=cc::Character::openEditable(recipe,created->motionBytes(),4);
    check(reopened->library()->digest()==addition.library->digest() &&
          reopened->estimate(3).uploadBytes==next->estimate(3).uploadBytes &&
          reopened->estimate(3).remappedJoints==next->estimate(3).remappedJoints,
          "Joined source library or reserved pose ranges diverged across cold load");
    (void)loader.readModel(recipe,*reopened->library(),0);
    const auto revised=profiled(addition.recipe);
    auto edited=cc::Character::openEditable(recipe,created->motionBytes(),4,{},reopened->library(),revised);
    check(edited->library()->digest()!=reopened->library()->digest() &&
          edited->skeletonDigest()==reopened->skeletonDigest() &&
          std::ranges::equal(edited->parts(),reopened->parts()),"Material edit lost character bindings");
    const auto changed=change(castJson(),R"("name":"Sword")",R"("name":"Torch")");
    write(assets/"Source"/source.filename(),glb(changed,exampleBytes()));
    auto updated=cc::Character::openEditable(recipe,created->motionBytes(),4,{},reopened->library());
    check(updated->skeletonDigest()!=reopened->skeletonDigest() &&
          updated->library()->models().front()==reopened->library()->models().front(),
          "Reimport failed to replace the rig while preserving the prop");
    const auto packed=f.root/"Revised";
    updated->saveNew(packed);
    const auto motion=packed/"Motion.crig";
    const auto accepted=read(motion);
    const auto indexed=f.root/"Crowd.cpack",index=f.root/"Crowd.cindex";
    cc::StreamPack::saveNew(*updated->library(),indexed,index);
    auto stream=cc::StreamPack::open(indexed,index,64ull<<20);
    const auto expect=[&](size_t offset,char value,std::string_view message,bool both=true) {
        auto body=accepted.substr(0,accepted.size()-32);
        body.at(offset)=value;
        const auto digest=cc::Digest::compute(body);
        body.append(reinterpret_cast<const char*>(digest.bytes.data()),digest.bytes.size());
        write(motion,body);
        const auto fault=[&](auto load) {
            try { load(); }
            catch (const std::exception& e) {
                if (std::string_view(e.what()).contains(message)) return;
                throw;
            }
            throw std::runtime_error("Mismatched geometry escaped validation");
        };
        fault([&]{ cc::Character::openPacked(packed); });
        if (both) fault([&]{ cc::CharacterMotion::openIndexed(stream,motion,64ull<<20); });
    };
    expect(8,char(accepted[8]^1),"pack digest differs");
    expect(40,8,"wrong mesh count");
    expect(48+3*28,90,"wrong skin mesh ID");
    expect(72,7,"wrong skin vertex count",false);
    // Keep every index in range and recompute the integrity footer.
    // The compressed rig still has to be a one-to-one subsequence of
    // authored nodes, and attachment owners must be actor roots.
    expect(48+28+20,1,"Invalid actor node mapping"); // Two parts share one rig node.
    expect(48+28+16,8,"Invalid actor node order");   // Two parts claim one source node.
    expect(48+16,6,"Invalid actor node order");      // More rig nodes than source nodes between two parts.
    expect(48+3*28+8,72,"Invalid actor parent mesh"); // The tool points at another attachment.
    write(motion,accepted);
    check(cc::Character::openPacked(packed)->skeletonDigest()==updated->skeletonDigest(),"Export lost the updated rig");
    std::cout << "Editable ensemble passed staging, model append, material changes, rig reload and geometry diagnostics\n";
}

void skinStreamPlans(const Fixture& f) {
    // Both meshes use extended influences. The first is flat shaded
    // with six corners. The second keeps four vertices and tangents.
    // When selected together, both skins need a row in the tangent buffer.
    auto binary=extendedBytes(),doc=extendedJson();
    for (unsigned i=0;i<4;++i) for (auto v:{0.f,0.f,1.f}) append(binary,v);
    for (unsigned i=0;i<4;++i) for (auto v:{1.f,0.f,0.f,1.f}) append(binary,v);
    check(binary.size()==300,"Tangent fixture dimensions changed");
    const auto first=doc.find(R"({"name":"Fan")");
    const auto end=doc.find("]}",first);
    check(first!=doc.npos && end!=doc.npos,"Missing fan mesh");
    auto other=change(doc.substr(first,end+2-first),"Fan","Blade");
    other=change(other,R"("POSITION":0)",R"("POSITION":0,"NORMAL":10,"TANGENT":11)");
    doc.insert(end+2,","+other);
    doc=change(doc,R"("nodes":[0,1])",R"("nodes":[0,1,11])");
    doc=change(doc,R"([0.9,0,0]}])",R"([0.9,0,0]},{"mesh":1,"skin":0}])");
    doc=change(doc,R"("byteLength":188)",R"("byteLength":300)");
    doc=change(doc,R"("byteLength":24}])",R"("byteLength":24},
        {"buffer":0,"byteOffset":188,"byteLength":48},{"buffer":0,"byteOffset":236,"byteLength":64}])");
    doc=change(doc,R"("type":"VEC3","count":2}])",R"("type":"VEC3","count":2},
        {"bufferView":7,"componentType":5126,"type":"VEC3","count":4},
        {"bufferView":8,"componentType":5126,"type":"VEC4","count":4}])");
    const auto input=f.root/"Two skins.glb";
    write(input,glb(doc,binary));
    cc::CharacterOptions options;
    options.textureSize=16;
    options.chartDensity=0;
    auto actor=cc::Character::open(input,options);
    const auto saved=f.root/"TangentPack";
    actor->saveNew(saved);
    auto reopened=cc::Character::openPacked(saved);
    for (uint32_t mask=1;mask<=3;++mask) {
        const auto folder=f.root/("Tangent-"+std::to_string(mask));
        fs::create_directory(folder);
        const auto& source=mask==3 ? reopened : actor;
        const auto& library=source->library();
        const auto meshes=library->meshes();
        check(meshes.size()==2 && meshes[0].data->tangents.empty() && meshes[1].data->tangents.size()==4,
              "Unexpected mixed skin bindings");
        cosmic::scene::Document scene;
        uint64_t skinBytes{};
        for (size_t i=0;i<meshes.size();++i) if (mask&(1u<<i)) {
            auto& item=scene.objects.emplace_back();
            item.transform.id=++scene.lastId;
            item.name="Part"+std::to_string(i);
            item.mesh=cosmic::scene::Mesh{meshes[i].id,meshes[i].materials};
            skinBytes+=meshes[i].cookedBytes();
        }
        cc::StreamBudget editable(library);
        editable.add(scene);
        const std::array scenes{folder/"Skin.scene.json"};
        scene.saveNew(scenes[0]);
        const auto pack=folder/"Skin.cpack",index=folder/"Skin.cindex",rig=folder/"Skin.crig";
        source->stageIndexed(pack,rig,index,scenes);
        const auto store=cc::StreamPack::open(pack,index,64ull<<20);
        const auto indexed=cc::CharacterMotion::openIndexed(store,rig,64ull<<20);
        constexpr uint32_t slots=5;
        const auto projected=store.plan({},{},slots,indexed.get());
        check(projected==editable.plan({},{},slots,source.get()) && !store.peakBytes(),
              "Per-level skin costs changed between source and index");
        check(!library->motion() || projected==editable.plan({},{},slots),
              "Source planning ignored the library's own animation bindings");
        check(projected==store.plan({},{},slots) && projected.together==store.together({},slots),
              "The level index needs an external rig to identify animated parts");
        const auto loaded=store.prepareLevel(0);
        const auto payload=loaded->usage().residentBytes;
        const auto expanded=(mask&1 ? 13u : 0u)+(mask&2 ? 8u : 0u);
        const auto tangentRows=mask==3 ? 10u : mask==2 ? 4u : 0u;
        const auto expected=payload+skinBytes*(slots-1)+(expanded+tangentRows)*16*slots;
        check(projected.entry.upload==expected && loaded->uploadBytes(slots)==expected &&
              loaded->uploadBytes(slots,indexed.get())==expected &&
              indexed->estimate(loaded->meshes(),payload,slots).uploadBytes==expected,
              "A level charged the wrong skin tangent or extended weight count");
        const auto header=read(index);
        check(header.size()>60 && header[7]==3,"Missing indexed skin metadata");
        auto broken=header.substr(0,header.size()-32);
        // The last 12 bytes describe one registered level and its mask.
        // Two skin cost rows precede it. A full-size impossible row must
        // fail structural validation even with a matching file checksum.
        std::fill_n(broken.end()-28,4,'\xff');
        const auto digest=cc::Digest::compute(broken);
        broken.append(reinterpret_cast<const char*>(digest.bytes.data()),digest.bytes.size());
        write(index,broken);
        reject([&]{(void)cc::StreamPack::open(pack,index,64ull<<20);});
    }
}

void animatedPrimitives(const Fixture& f) {
    for (auto mode:{0,1}) {
        const auto stage=f.root/("Primitive-"+std::to_string(mode));
        fs::create_directory(stage);
        const auto file=stage/"Pose.glb";
        const auto json=change(extendedJson(),R"("indices":1,)",R"("indices":1,"mode":)"+std::to_string(mode)+",");
        write(file,glb(json,extendedBytes()));
        cc::CharacterOptions options;
        options.textureSize=16;
        options.chartDensity=0;
        options.firstMesh=71;
        const auto actor=cc::Character::open(file,options);
        const auto& mesh=actor->library()->meshes().front();
        check(mesh.id==71 && mesh.data->topologies.size()==1 &&
              cosmic::elementWidth(mesh.data->topology(0))==uint32_t(mode+1),"Wrong animated primitive type");
        cosmic::scene::Document scene;
        auto& node=scene.objects.emplace_back();
        node.transform.id=scene.lastId=1;
        node.name="Independent part";
        node.mesh=cosmic::scene::Mesh{mesh.id,mesh.materials};
        const std::array levels{stage/"Part.scene.json"};
        scene.saveNew(levels[0]);
        const auto pack=stage/"Model.cpack",index=stage/"Game.cindex",rig=stage/"Motion.crig";
        actor->stageIndexed(pack,rig,index,levels);
        const auto store=cc::StreamPack::open(pack,index,64ull<<20);
        const auto motion=cc::CharacterMotion::openIndexed(store,rig,64ull<<20);
        cc::StreamBudget meter(actor->library());
        meter.add(scene);
        const auto plan=store.plan({},{},3);
        check(plan==meter.plan({},{},3) && plan==store.plan({},{},3,motion.get()) && !store.peakBytes(),
              "An animated primitive lost its non-default mesh binding");
        const auto active=store.prepareLevel(0);
        uint64_t pairs{};
        for (size_t i=0;i<mesh.data->vertices.size();++i) {
            const auto extra=actor->influenceTable().additional(i);
            if (!extra.empty()) pairs+=4+extra.size();
        }
        const auto expected=active->usage().residentBytes+2*mesh.cookedBytes()+3*16*((pairs+1)/2);
        check(plan.entry.upload==expected && active->uploadBytes(3)==expected &&
              active->uploadBytes(3,motion.get())==expected && actor->estimate(3).uploadBytes==expected,
              "Animated primitive topology changed pose or influence charges");
    }
}

// For screw motions about one common axis the projected position is a
// complex number. This yields a closed-form independent reference for
// ten overlapping influences, including DQ restarts and additive order.
void coaxialProducts(cc::InfluenceTable table) {
    using Mode=cc::OrderedSkin::Mode;
    using Number=std::complex<double>;
    std::array<glm::mat4,11> palette;
    std::array<glm::dmat3,11> bases;
    std::array<ca::PoseOrigin,11> origins;
    const auto set=[&](size_t i,const glm::dmat4& m) {
        palette[i]=glm::mat4(m);
        bases[i]=glm::dmat3(m);
        origins[i].position=m[3];
    };
    glm::dmat4 frame(1.);
    frame[0].x=-2.;
    frame[1].y=.5;
    frame[2].z=1.5;
    frame[3]={2.5,-1.25,1.125,1.};
    set(10,frame);
    const Number p{.25,-.75};
    constexpr double z=.5;
    constexpr std::array angles{2.71,-2.62,1.95,-.46,-2.94,1.38,1.17,-2.1,2.52,-2.48};
    for (auto mode:{Mode::Normalize,Mode::TotalOne,Mode::Additive}) for (double mass:{.25,1.,2.}) {
        const bool additive=mode==Mode::Additive;
        for (const int start:{0,4,9}) {
            if (additive && start!=9) continue;
            Number linear=additive ? p : Number{},sum{},weightedHeight{};
            double height=additive ? z : 0.;
            for (size_t i=0;i<angles.size();++i) {
                const auto angle=angles[i];
                const auto step=std::polar(1.,angle);
                const auto shift=double(i)*.27-.57;
                glm::dmat4 m(1.);
                m[0]={step.real(),step.imag(),0.,0.};
                m[1]={-step.imag(),step.real(),0.,0.};
                m[3].z=shift;
                set(i,frame*m);
                const auto w=mass*(i==9 ? 111. : 16.)/255.;
                table.rawWeights[i]=w;
                if (additive) {
                    linear*=1.+w*(step-1.);
                    height+=w*shift;
                } else {
                    linear+=p*step*w;
                    height+=(z+shift)*w;
                }
                if (i>=size_t(start)) {
                    const auto half=std::polar(w,.5*angle);
                    const auto aligned=(std::conj(sum)*half).real()<0 ? -half : half;
                    sum+=aligned;
                    weightedHeight+=aligned*shift;
                }
            }
            auto rigid=p*sum/std::conj(sum);
            auto lift=z+(weightedHeight/sum).real();
            if (mode==Mode::Normalize) {
                linear/=mass;
                height/=mass;
                rigid/=mass;
                lift/=mass;
            } else if (mode==Mode::TotalOne) {
                linear+=p*(1.-mass);
                height+=z*(1.-mass);
                rigid+=p*(1.-mass);
                lift+=z*(1.-mass);
            }
            for (const float mix:{0.f,.375f,1.f}) {
                table.ordered[0]={0,10,10,uint16_t(mix ? start : 0),mode};
                table.dual[0]=mix;
                const double amount=mix;
                const auto xy=linear*(1.-amount)+rigid*amount;
                const auto h=height*(1.-amount)+lift*amount;
                const auto expected=glm::vec3(frame*glm::dvec4(xy.real(),xy.imag(),h,1.));
                glm::vec3 input(.25f,-.75f,.5f);
                table.transform(0,palette,input,bases,origins);
                check(glm::length(input-expected)<2.e-6f,"Coaxial skin disagrees with complex reference");
            }
        }
    }
}

void orderedSkinning() {
    Fixture f;
    const auto source=f.root/"Ordered.glb";
    const auto [json,bytes]=orderedFixture();
    write(source,glb(json,bytes));
    cc::CharacterOptions options;
    options.textureSize=16;
    options.chartDensity=0;
    const auto asset=cc::Character::open(source,options);
    const auto& mesh=asset->library()->meshes().front();
    const auto& weights=asset->influenceTable();
    coaxialProducts(weights);
    check(!asset->hasMorphs(mesh.id) && asset->usesPosedVertices(mesh.id) &&
          weights.ordered.size()==6 && weights.rawWeights.size()==27 &&
          weights.ordered[3].first==16 && weights.ordered[3].firstDual==4 &&
          weights.ordered[4].mode==cc::OrderedSkin::Mode::Additive && !weights.ordered[5].count,
          "Ordered influences lost their source ranges after corner expansion");
    cosmic::scene::Document scene;
    auto& node=scene.objects.emplace_back();
    node.transform.id=scene.lastId=1;
    node.name="Ordered";
    node.mesh=cosmic::scene::Mesh{mesh.id,mesh.materials};
    const std::array levels{f.root/"Ordered.scene.json"};
    scene.saveNew(levels[0]);
    const auto pack=f.root/"Mesh.cpack",index=f.root/"Rig.cindex",rig=f.root/"Skin.crig";
    asset->stageIndexed(pack,rig,index,levels);
    const auto store=cc::StreamPack::open(pack,index,64ull<<20);
    const auto budget=asset->motionBytes();
    const auto indexed=cc::CharacterMotion::openIndexed(store,rig,budget);
    const auto folder=f.root/"Packed";
    asset->saveNew(folder);
    const auto actor=cc::Character::openPacked(folder,budget);
    for (const cc::CharacterMotion* target:std::array<const cc::CharacterMotion*,3>{
            asset.get(),actor.get(),indexed.get()}) {
        check(target->motionBytes()==budget && target->influenceTable().ordered==weights.ordered &&
              target->influenceTable().rawWeights==weights.rawWeights,
              "Ordered operation or raw weight changed during reload");
        ca::Pose pose(target->rig());
        pose.sample({0,1.});
        const auto point=[&](uint32_t i) {
            return target->skinPosition(i,pose.palette(),mesh.data->vertices[i].position,pose.jointBases(),
                                        pose.jointOrigins());
        };
        const auto verify=[](glm::vec3 a,glm::vec3 b){close(glm::vec4(a,1),glm::vec4(b,1));};
        // At point 1, total mass is 0.5. The linear branch translates
        // by half the normalized amount, and the DQ branch translates
        // fully before adding half the original point.
        verify(point(1),{.5f*1.1875f+.6875f*76.4f/255.f,0,0});
        // At point 2 a 90 degree rotation and 1.9 translation contribute
        // three quarters of the position, the untransformed point one quarter.
        verify(point(2),{.05f,.875f,0});
        verify(point(3),point(0));
        verify(point(4),point(2));
        verify(point(5),{-.5f,2,0});
        check(pose.jointOrigins().size()==pose.palette().size(),"Ordered pose lost precise joint origins");
        reject([&]{
            (void)target->skinPosition(0,pose.palette(),{},pose.jointBases(),pose.jointOrigins().first(1));
        });
    }
    // A duplicate mesh-frame joint may use a private identity child.
    // Once that child can move, it no longer describes the mesh frame.
    auto alias=change(json,R"({"mesh":0,"skin":0})",R"({"mesh":0,"skin":0,"children":[11]})");
    alias=change(alias,R"("joints":[1,2,3,4,5,6,7,8,9,10,0])",R"("joints":[1,2,3,4,5,6,7,8,9,10,11])");
    alias=change(alias,R"(0.70710678]}])",R"(0.70710678]},{"matrix":[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]}])");
    write(source,glb(alias,bytes));
    const auto fixed=cc::Character::open(source,options);
    check(fixed->influenceTable().ordered==weights.ordered,"Unanimated frame alias changed ordered operations");
    auto moving=change(alias,R"("extensionsUsed":[)",R"("extensionsUsed":["KHR_animation_pointer",)");
    moving=change(moving,R"({"node":10,"path":"translation"})",
        R"({"path":"pointer","extensions":{"KHR_animation_pointer":{"pointer":"/nodes/11/translation"}}})");
    write(source,glb(moving,bytes));
    reject([&]{(void)cc::Character::open(source,options);});
    // A sub-float rest scale may look like identity in the fallback
    // transform but change a full-precision product or hemisphere.
    auto precise=change(alias,R"("matrix":[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1])",
                        R"("extensions":{"COSMIC_dual_quaternion":{"bufferView":10}})");
    precise=change(precise,R"("byteLength":460)",R"("byteLength":516)");
    precise=change(precise,R"("byteOffset":268,"byteLength":192}])",
                   R"("byteOffset":268,"byteLength":192},{"buffer":0,"byteOffset":460,"byteLength":56}])");
    auto data=bytes;
    for (double v:{0.,0.,0.,1.,1.,1.,1.}) append(data,v);
    write(source,glb(precise,data));
    check(cc::Character::open(source,options)->rig().restBases().size()==1,"Exact frame alias lost its rest transform");
    const double scale=1.+1.e-8;
    std::memcpy(data.data()+460+4*sizeof(double),&scale,sizeof(scale));
    write(source,glb(precise,data));
    reject([&]{(void)cc::Character::open(source,options);});
    write(source,glb(json,bytes));
    options.motionLimitBytes=budget-1;
    reject([&]{(void)cc::Character::open(source,options);});
    reject([&]{(void)cc::Character::openPacked(folder,budget-1);});
    options.motionLimitBytes=budget;
    check(cc::Character::open(source,options)->motionBytes()==budget,"Exact ordered skin budget failed");

    const auto motion=folder/"Motion.crig";
    auto body=read(motion);
    check(body[7]==13,"Expected the ordered skin motion format");
    body.resize(body.size()-32);
    const auto raw=body.size()-weights.rawWeights.size()*sizeof(double);
    const auto rows=raw-4-weights.ordered.size()*sizeof(cc::OrderedSkin);
    const auto corrupt=[&](size_t original,size_t packed,const auto value) {
        auto bad=bytes;
        std::memcpy(bad.data()+original,&value,sizeof(value));
        write(source,glb(json,bad));
        reject([&]{(void)cc::Character::open(source,options);});
        auto payload=body;
        std::memcpy(payload.data()+packed,&value,sizeof(value));
        const auto digest=cc::Digest::compute(payload);
        payload.append(reinterpret_cast<const char*>(digest.bytes.data()),digest.bytes.size());
        write(motion,payload);
        reject([&]{(void)cc::Character::openPacked(folder,budget);});
    };
    corrupt(268,rows,5u);          // Noncontiguous raw offset.
    corrupt(272,rows+4,11u);       // More weights than active joints.
    corrupt(276,rows+8,0u);        // Mesh frame reused as a pose influence.
    corrupt(280,rows+12,uint16_t(10));
    corrupt(282,rows+14,uint16_t(4));
    corrupt(332,raw,-.5);
    corrupt(332,raw,1.);
    corrupt(332,raw,std::numeric_limits<double>::quiet_NaN());
    std::cout<<"Ordered skin products, raw mass, corner ranges and packed validation passed\n";
}

void associateSkinning() {
    Fixture f;
    auto [json,bytes]=orderedFixture();
    addAssociate(json,bytes);
    const auto source=f.root/"Relative.glb";
    write(source,glb(json,bytes));
    cc::CharacterOptions options;
    options.textureSize=16;
    options.chartDensity=0;
    const auto asset=cc::Character::open(source,options);
    const auto& mesh=asset->library()->meshes().front();
    const auto& table=asset->influenceTable();
    check(table.associates.size()==1 && table.associates[0].joint==9 && table.associates[0].reference==11,
          "Lost sparse relative frame");
    cosmic::scene::Document scene;
    auto& object=scene.objects.emplace_back();
    object.transform.id=scene.lastId=1;
    object.name="Relative";
    object.mesh=cosmic::scene::Mesh{mesh.id,mesh.materials};
    const std::array levels{f.root/"Relative.scene.json"};
    scene.saveNew(levels[0]);
    const auto folder=f.root/"Relative",pack=f.root/"Data.cpack",index=f.root/"Data.cindex",rig=f.root/"Data.crig";
    asset->stageIndexed(pack,rig,index,levels);
    const auto store=cc::StreamPack::open(pack,index,64ull<<20);
    const auto budget=asset->motionBytes();
    const auto indexed=cc::CharacterMotion::openIndexed(store,rig,budget);
    asset->saveNew(folder);
    const auto actor=cc::Character::openPacked(folder,budget);
    for (const cc::CharacterMotion* target:std::array<const cc::CharacterMotion*,3>{
            asset.get(),actor.get(),indexed.get()}) {
        check(target->influenceTable().associates==table.associates && target->motionBytes()==budget &&
              target->skeletonDigest()==asset->skeletonDigest(),"Changed relative frame during reload");
        ca::Pose pose(target->rig());
        const auto point=[&](uint32_t i) {
            return glm::vec4(target->skinPosition(i,pose.palette(),mesh.data->vertices[i].position,pose.jointBases(),
                                                  pose.jointOrigins()),1);
        };
        // At bind the two non-identity frames cancel. The last active
        // additive term controls a full DQ vertex. The partial linear
        // vertex advances by three quarters of its displacement.
        for (const auto i:{0u,2u,3u,4u}) close(point(i),glm::vec4(mesh.data->vertices[i].position,1));
        for (const auto t:{1.,.375,0.,.75}) {
            pose.sample({0,t});
            close(point(0),{-.5f+float(t),0,0,1});
            close(point(2),{.5f+.75f*float(t),2,0,1});
            close(point(3),point(0));
            close(point(4),point(2));
        }
        // Move only the independent reference, reflect its X axis, then
        // collapse it. Verify the singular affine inverse convention.
        ca::LocalEdit edit;
        edit.node=target->rig().joints()[11].node;
        edit.value.translation={.25f,.25f,0};
        edit.value.scale={-2,.25f,1};
        ca::PoseLayers layers{};
        layers.edits=std::span(&edit,1);
        pose.sample({0,1.},{},0,layers);
        close(point(2),{.125f-.75f*1.5f,.5f+.75f*3.75f,0,1});
        edit.value.scale.x=0;
        pose.sample({0,1.},{},0,layers);
        close(point(2),{.125f-.75f*.25f,.5f+.75f*.25f,0,1});
    }
    options.motionLimitBytes=budget-1;
    reject([&]{(void)cc::Character::open(source,options);});
    reject([&]{(void)cc::Character::openPacked(folder,budget-1);});
    reject([&]{(void)cc::CharacterMotion::openIndexed(store,rig,budget-1);});
    options.motionLimitBytes=budget;
    auto changed=bytes;
    const double tweak=2.+1.e-10;
    std::memcpy(changed.data()+460+8,&tweak,sizeof(tweak));
    write(source,glb(json,changed));
    check(cc::Character::open(source,options)->skeletonDigest()!=asset->skeletonDigest(),
          "Relative bind precision missing from the skeleton identity");
    const auto motion=folder/"Motion.crig";
    auto body=read(motion);
    check(body[7]==15,"Expected relative additive motion format");
    body.resize(body.size()-32);
    const auto corrupt=[&](size_t offset,const auto value) {
        auto bad=bytes;
        std::memcpy(bad.data()+460+offset,&value,sizeof(value));
        write(source,glb(json,bad));
        reject([&]{(void)cc::Character::open(source,options);});
        auto payload=body;
        std::memcpy(payload.data()+body.size()-sizeof(cc::AssociateFrame)+offset,&value,sizeof(value));
        const auto digest=cc::Digest::compute(payload);
        payload.append(reinterpret_cast<const char*>(digest.bytes.data()),digest.bytes.size());
        write(motion,payload);
        reject([&]{(void)cc::Character::openPacked(folder,budget);});
    };
    corrupt(0,10u);
    corrupt(0,1u);
    corrupt(4,9u);
    corrupt(4,12u);
    corrupt(8,std::numeric_limits<double>::quiet_NaN());
    corrupt(192,std::numeric_limits<double>::infinity());
    addPreciseOrigins(json,bytes);
    write(source,glb(json,bytes));
    options.motionLimitBytes=budget+4096;
    const auto exact=cc::Character::open(source,options);
    const auto exactBudget=exact->motionBytes();
    const auto exactPack=f.root/"Origins.cpack",exactRig=f.root/"Origins.crig",exactIndex=f.root/"Origins.cindex";
    exact->stageIndexed(exactPack,exactRig,exactIndex,levels);
    const auto exactStore=cc::StreamPack::open(exactPack,exactIndex,64ull<<20);
    const auto exactIndexed=cc::CharacterMotion::openIndexed(exactStore,exactRig,exactBudget);
    const auto other=f.root/"Origins";
    exact->saveNew(other);
    const auto exactPackaged=cc::Character::openPacked(other,exactBudget);
    for (const cc::CharacterMotion* target:std::array<const cc::CharacterMotion*,3>{
            exact.get(),exactIndexed.get(),exactPackaged.get()}) {
        const auto& origins=target->rig().sourceOrigins();
        check(target->motionBytes()==exactBudget && target->skeletonDigest()==exact->skeletonDigest() &&
              origins.nodes.size()==1 && origins.joints.size()==1 && origins.nodes[0].value.x==32.0000014 &&
              origins.joints[0].value.x==32.0000014,"Missing precise origins");
        ca::Pose sample(target->rig());
        sample.sample({0,1.});
        check(sample.jointOrigins()[11].position.x==32.0000014 &&
              sample.jointOrigins()[2].position.x==32.0000014+double(.2f),"Rounded rest or bind translation");
        const auto p=target->skinPosition(2,sample.palette(),{.5f,2,0},sample.jointBases(),sample.jointOrigins());
        check(p==glm::vec3(1.25f,2,0),"Nonzero displacement after bind cancellation");
    }
    const auto originFile=other/"Motion.crig";
    auto damaged=read(originFile);
    damaged.resize(damaged.size()-32);
    constexpr double mismatch=33.;
    std::memcpy(damaged.data()+damaged.size()-sizeof(glm::dvec3),&mismatch,sizeof(mismatch));
    const auto digest=cc::Digest::compute(damaged);
    damaged.append(reinterpret_cast<const char*>(digest.bytes.data()),digest.bytes.size());
    write(originFile,damaged);
    reject([&]{(void)cc::Character::openPacked(other,exactBudget);});
    std::cout<<"Relative additive identity, signed scales, precise origins and indexed playback passed\n";
}

void dualQuaternions(bool wide) {
    Fixture f;
    const auto source=f.root/"Twist.glb";
    const auto [json,bytes]=dualFixture(wide);
    write(source,glb(json,bytes));
    cc::CharacterOptions options;
    options.textureSize=16;
    options.chartDensity=0;
    const auto asset=cc::Character::open(source,options);
    const auto& mesh=asset->library()->meshes().front();
    const auto& weights=asset->influenceTable();
    const std::vector<float> expected{1,.375f,0,1,0,1};
    check(weights.dual==expected,"Lost DQ fractions during flat corner expansion");

    cosmic::scene::Document scene;
    auto& node=scene.objects.emplace_back();
    node.transform.id=scene.lastId=1;
    node.name="Twist";
    node.mesh=cosmic::scene::Mesh{mesh.id,mesh.materials};
    const std::array levels{f.root/"Twist.scene.json"};
    scene.saveNew(levels[0]);
    const auto pack=f.root/"Mesh.cpack",index=f.root/"Rig.cindex",rig=f.root/"Skin.crig";
    asset->stageIndexed(pack,rig,index,levels);
    const auto store=cc::StreamPack::open(pack,index,64ull<<20);
    const auto budget=asset->motionBytes();
    const auto indexed=cc::CharacterMotion::openIndexed(store,rig,budget);
    const auto folder=f.root/"Packed";
    asset->saveNew(folder);
    const auto actor=cc::Character::openPacked(folder,budget);
    check(actor->motionBytes()==budget && indexed->motionBytes()==budget &&
          actor->influenceTable().dual==expected && indexed->influenceTable().dual==expected,
          "DQ weights or budget changed in cooked or indexed motion");
    if (!wide) {
        const auto bases=asset->rig().inverseBindBases();
        check(bases.size()==2 && bases.front()[0].x==1.+1.e-8 &&
              std::ranges::equal(bases,indexed->rig().inverseBindBases()) &&
              std::ranges::equal(bases,actor->rig().inverseBindBases()),
              "Precise DQ inverse binds were rounded in transit");
        ca::Pose sample(indexed->rig());
        for (const auto* rigData:{&asset->rig(),&indexed->rig(),&actor->rig()}) {
            const auto rest=rigData->restBases();
            check(rest.size()==1 && rest.front().node==rigData->joints().front().node &&
                  rest.front().scale.x==1.+2.e-8,"Precise rest basis changed");
        }
        check(sample.jointBases()[0][0].x==(1.+1.e-8)*(1.+2.e-8),
              "Pose lost the source inverse bind or local basis");
    }
    for (uint32_t slots:{1,4,50}) {
        const auto estimate=asset->estimate(slots);
        check(store.plan({},{},slots,indexed.get()).entry.upload==estimate.uploadBytes,
              "Incorrect indexed DQ stream upload budget");
        check(estimate.solverBytes==asset->rig().poseBytes()*slots+
              2*estimate.remappedJoints*sizeof(glm::dmat3),"DQ remapped bases escaped the solver budget");
    }
    reject([&]{(void)cc::Character::openPacked(folder,budget-1);});
    reject([&]{(void)cc::CharacterMotion::openIndexed(store,rig,budget-1);});
    cosmic::scene::Session game(scene);
    ca::Pose pose(asset->rig());
    pose.sample({0,1});
    const auto bounds=actor->bounds({0,1});
    std::array<CosmicVector3,6> vertices{};
    std::array<uint32_t,6> indices{};
    CosmicCollisionRange range{};
    CosmicCollisionStream output{vertices.data(),indices.data(),&range,6,6,1};
    cosmic::managed::collisionGeometry(game,game.world().find(1),false,*asset->library(),indexed.get(),
                                      glm::mat4(1),{0,1},output);
    bool different=false;
    for (uint32_t i=0;i<6;++i) {
        const auto row=mesh.data->indices[i];
        const auto p=mesh.data->vertices[row].position;
        const auto current=asset->skinPosition(row,pose.palette(),p);
        const auto linear=cc::skinPosition(weights.rows[row],pose.palette(),p,weights.additional(row));
        different|=glm::length(linear-current)>.01f;
        const auto point=vertices[indices[i]];
        close({point.x,point.y,point.z,1},glm::vec4(current,1));
        close(glm::vec4(actor->skinPosition(row,pose.palette(),p),1),glm::vec4(current,1));
        check(glm::all(glm::greaterThanEqual(current,bounds.lower-glm::vec3(1.e-5f))) &&
              glm::all(glm::lessThanEqual(current,bounds.upper+glm::vec3(1.e-5f))),
              "Dual quaternion vertex escaped actor bounds");
    }
    check(different,"The DQ regression fixture did not distinguish linear skinning");

    options.motionLimitBytes=budget-1;
    reject([&]{(void)cc::Character::open(source,options);});
    options.motionLimitBytes=budget;
    check(cc::Character::open(source,options)->influenceTable().dual==expected,"Exact DQ budget failed");
    write(source,glb(change(json,R"("extensionsRequired":["COSMIC_dual_quaternion"],)",""),bytes));
    reject([&]{(void)cc::Character::open(source,options);});
    write(source,glb(change(json,R"("byteLength":16}])",R"("byteLength":12}])"),bytes));
    reject([&]{(void)cc::Character::open(source,options);});

    const auto motion=folder/"Motion.crig";
    auto body=read(motion);
    check(body[7]==10,"Expected the DQ motion format");
    body.resize(body.size()-32);
    if (!wide) {
        check((body[48]&96)==96,"Missing precise DQ markers");
        for (const auto [offset,size]:{std::pair{396u,144u},std::pair{540u,56u}}) {
            const auto block=bytes.substr(offset,size);
            const auto start=body.find(block);
            check(start!=std::string::npos,"Missing binary64 bind or local basis");
            for (const double invalid:{1.25,std::numeric_limits<double>::quiet_NaN()}) {
                auto bad=bytes;
                std::memcpy(bad.data()+offset,&invalid,8);
                write(source,glb(json,bad));
                reject([&]{(void)cc::Character::open(source,options);});
                auto payload=body;
                std::memcpy(payload.data()+start,&invalid,8);
                const auto digest=cc::Digest::compute(payload);
                payload.append(reinterpret_cast<const char*>(digest.bytes.data()),digest.bytes.size());
                write(motion,payload);
                reject([&]{(void)cc::Character::openPacked(folder,budget);});
            }
        }
    }
    for (const float invalid:{-1.f,1.01f,std::numeric_limits<float>::quiet_NaN()}) {
        auto bad=bytes;
        std::memcpy(bad.data()+bad.size()-4,&invalid,4);
        write(source,glb(json,bad));
        reject([&]{(void)cc::Character::open(source,options);});
        auto payload=body;
        std::memcpy(payload.data()+payload.size()-4,&invalid,4);
        const auto digest=cc::Digest::compute(payload);
        payload.append(reinterpret_cast<const char*>(digest.bytes.data()),digest.bytes.size());
        write(motion,payload);
        reject([&]{(void)cc::Character::openPacked(folder,budget);});
    }
    std::cout<<"Dual quaternion pose, collision, indexed upload and invalid fractions passed\n";
}

void extendedWeights(const Fixture& f) {
    skinStreamPlans(f);
    animatedPrimitives(f);
    const auto source=f.root/"Extended.glb";
    const auto bytes=extendedBytes(),json=extendedJson();
    write(source,glb(json,bytes));
    cc::CharacterOptions options;
    options.textureSize=16;
    options.chartDensity=0;
    auto asset=cc::Character::open(source,options);
    const auto& table=asset->influenceTable();
    check(table.rows.size()==6 && table.ends==std::vector<uint32_t>{6,7,7,13,13,13} &&
          table.extra.size()==13 && table.rows[2].joints.x==9 && table.rows[2].weights.x==1,
          "Additional weights lost at corner expansion");
    auto verifyPose=[](const cc::Character& actor) {
        ca::Pose pose(actor.rig());
        pose.sample({0,1});
        const auto& vertices=actor.library()->mesh(1)->data->vertices;
        const float delta[]{(157.5f+111)/255,76.4f/255,1.9f,(157.5f+111)/255,1.9f,0};
        for (uint32_t i=0;i<6;++i) {
            const auto v=vertices[i].position;
            close(glm::vec4(actor.skinPosition(i,pose.palette(),v)-v,1),{delta[i],0,0,1});
        }
        check(std::abs(actor.bounds({0,1}).upper.x-2.4f)<1e-5f,"Bounds omitted later joint sets");
    };
    verifyPose(*asset);
    {
        cosmic::scene::Document scene;
        auto& node=scene.objects.emplace_back();
        node.transform.id=scene.lastId=1;
        node.name="Weighted";
        const auto& mesh=asset->library()->meshes().front();
        node.mesh=cosmic::scene::Mesh{mesh.id,mesh.materials};
        const std::array scenes{f.root/"Weighted.scene.json"};
        scene.saveNew(scenes[0]);
        const auto packed=f.root/"Weighted.cpack",index=f.root/"Weighted.cindex",rig=f.root/"Weighted.crig";
        asset->stageIndexed(packed,rig,index,scenes);
        const auto store=cc::StreamPack::open(packed,index,64ull<<20);
        const auto indexed=cc::CharacterMotion::openIndexed(store,rig,64ull<<20);
        cc::StreamBudget budget(asset->library());
        budget.add(scene);
        for (auto slots : {1u,3u,4096u}) {
            const auto measured=asset->estimate(slots).uploadBytes;
            const auto authored=budget.plan({},{},slots,asset.get());
            const auto streamed=store.plan({},{},slots,indexed.get());
            if (authored.entry.upload!=measured || streamed.entry.upload!=measured)
                throw std::runtime_error("Extended skin upload expected "+std::to_string(measured)+
                    " bytes, source planned "+std::to_string(authored.entry.upload)+
                    ", indexed planned "+std::to_string(streamed.entry.upload));
            check(authored==streamed && authored.entry==authored.together &&
                  authored.entry==authored.largest && store.together({},slots,indexed.get())==authored.entry &&
                  !store.activeBytes() && !store.peakBytes(),"Skin plan loaded pages or disagreed with the uploader");
        }
        bool overflow{};
        try { (void)indexed->estimate(asset->library()->meshes(),UINT64_MAX,2); }
        catch (const std::length_error&) { overflow=true; }
        check(overflow,"An unrepresentable upload wrapped to a small capacity");
        std::cout << "Exact skin stream budgets passed mixed tangents, extended weights, pose limits and damaged metadata\n";
    }
    const auto folder=f.root/"ExtendedPack";
    asset->saveNew(folder);
    const auto exact=asset->motionBytes();
    const auto packed=cc::Character::openPacked(folder,exact);
    verifyPose(*packed);
    check(packed->motionBytes()==exact && packed->influenceTable().extra==table.extra &&
          packed->influenceTable().ends==table.ends,"Packed extended weights changed");
    const auto indexed=f.root/"Extended.cpack",index=f.root/"Extended.cindex";
    cc::StreamPack::saveNew(*asset->library(),indexed,index);
    auto stream=cc::StreamPack::open(indexed,index,64ull<<20);
    const auto motion=cc::CharacterMotion::openIndexed(stream,folder/"Motion.crig",exact);
    check(motion->influenceTable().extra==table.extra && motion->influenceTable().ends==table.ends,
          "Indexed motion lost extended weights");
    reject([&]{(void)cc::Character::openPacked(folder,exact-1);});
    options.motionLimitBytes=exact-1;
    reject([&]{(void)cc::Character::open(source,options);});
    options.motionLimitBytes=exact;
    verifyPose(*cc::Character::open(source,options));
    auto pair=change(json,R"("nodes":[0,1])",R"("nodes":[0,1,11])");
    pair=change(pair,R"([0.9,0,0]}])",R"([0.9,0,0]},{"mesh":0,"skin":0}])");
    write(source,glb(pair,bytes));
    const auto joined=cc::Character::open(source);
    check(joined->parts().size()==2 && joined->influenceTable().extra.size()==2*table.extra.size() &&
          std::ranges::equal(joined->influenceTable().additional(6),table.additional(0)) &&
          joined->influenceTable().additional(11).empty(),"Extended section offsets crossed meshes");
    auto invalid=[&](const std::string& model,const std::string& data) {
        write(source,glb(model,data));
        reject([&]{(void)cc::Character::open(source,options);});
    };
    invalid(change(json,"JOINTS_1","JOINTS_3"),bytes);
    invalid(change(json,"WEIGHTS_2","WEIGHTS_3"),bytes);
    auto broken=bytes;
    broken[124]=0; // Duplicate in a different group.
    invalid(json,broken);
    broken=bytes;
    broken[125]=10;
    invalid(json,broken);
    broken=bytes;
    broken[129]=110;
    invalid(json,broken);
    // Recompute the digest so malformed data reaches structural validation.
    const auto file=folder/"Motion.crig";
    auto body=read(file);
    check(body[7]==6,"Unexpected extended skin version");
    body.resize(body.size()-32);
    auto corrupt=[&](size_t offset,uint32_t replacement) {
        auto copy=body;
        std::memcpy(copy.data()+offset,&replacement,4);
        const auto digest=cc::Digest::compute(copy);
        copy.append(reinterpret_cast<const char*>(digest.bytes.data()),digest.bytes.size());
        write(file,copy);
        reject([&]{(void)cc::Character::openPacked(folder,exact);});
    };
    const auto tail=body.size()-table.extra.size()*sizeof(cc::JointWeight);
    const auto ends=tail-4-table.ends.size()*4;
    corrupt(ends,UINT32_MAX);
    corrupt(ends+4,0);
    corrupt(tail,0);
    corrupt(tail+4,0x7fc00000);
    std::cout<<"Extended skin joint groups, bounds, pack round trip, budgets and invalid rows passed\n";
}

// Rigid TRS clips need no skin or weights. A moving parent drives both
// placed meshes, including a child with its own rotation channel.
std::string pivotModel() {
    auto json=change(exampleJson(),R"("nodes":[1,2])",R"("nodes":[2])");
    json=change(json,R"("name":"Tip")",R"("name":"Tip","mesh":0)");
    json=change(json,R"("skin":0,"translation":[51,0,0])",R"("translation":[3,0,0])");
    json=change(json,R"("children":[0])",R"("children":[0,1])");
    json=change(json,R"(,"JOINTS_0":2,"WEIGHTS_0":3)","");
    return change(json,R"("skins":[{"skeleton":2,"joints":[2,0],"inverseBindMatrices":4}],)","");
}

std::pair<std::string,std::string> morphModel(bool pointerSamplers=false);

// A single rigid placement with translation discontinuities. The optional
// weight channel targets that same node alongside its joint TRS evaluator.
std::pair<std::string,std::string> transformModel(bool morph,double middle=1.5) {
    ca::TransformClip authored{2,4,24000};
    auto& track=authored.tracks.emplace_back();
    track.property=ca::TransformProperty::Translation;
    track.layers.emplace_back().axes[1].keys={{2,0,ca::CurveMode::Next},{3,middle,ca::CurveMode::Hold},{4,4}};
    const auto curves=ca::encodeTransformCurves(authored);
    auto binary=exampleBytes();
    binary.append(reinterpret_cast<const char*>(curves.data()),curves.size());
    auto json=change(exampleJson(),R"("asset":)",R"("extensionsRequired":["COSMIC_transform_curves"],
              "extensionsUsed":["COSMIC_transform_curves"],"asset":)");
    json=change(json,R"("nodes":[1,2])",R"("nodes":[1])");
    json=change(json,R"("skin":0,"translation":[51,0,0])",R"("translation":[0,0,0])");
    json=change(json,R"(,"JOINTS_0":2,"WEIGHTS_0":3)","");
    json=change(json,R"("skins":[{"skeleton":2,"joints":[2,0],"inverseBindMatrices":4}],)","");
    json=change(json,R"("byteLength":396)",R"("byteLength":)"+std::to_string(binary.size()));
    json=change(json,R"("byteOffset":384,"byteLength":12}])",R"("byteOffset":384,"byteLength":12},
               {"buffer":0,"byteOffset":396,"byteLength":)"+std::to_string(curves.size())+"}]");
    json=change(json,R"("node":2,"path":"translation"}}]}],)",
                     R"("node":1,"path":"translation"},"extensions":{"COSMIC_transform_curves":{"bufferView":11}}}]}],)");
    if (morph) {
        json=change(json,R"("indices":1,"material":0)",R"("targets":[{"POSITION":8}],"indices":1,"material":0)");
        json=change(json,R"({"input":5,"output":10})",R"({"input":5,"output":10},{"input":5,"output":5})");
        json=change(json,R"("bufferView":11}}}])",R"("bufferView":11}}},
                  {"sampler":1,"target":{"node":1,"path":"weights"}}])");
    }
    return {std::move(json),std::move(binary)};
}

void composition() {
    Fixture f;
    cc::Loader loader(2);
    auto library=f.create();
    check(!cc::Character::fromLibrary(library),"A static project unexpectedly has a rig");
    const auto playerCache=f.root/"PlayerCache";
    library->saveCacheNew(f.recipe,playerCache);
    const auto staticEntry=read(playerCache/"Content.cosmiccache");
    const auto actor=f.root/"Moving leaf.gltf",pivot=f.root/"Pivot.glb",fan=f.root/"Fan.glb";
    const auto binary=exampleBytes();
    write(actor,change(exampleJson(),R"("byteLength":396)",R"("uri":"Keys.bin","byteLength":396)"));
    write(f.root/"Keys.bin",binary);
    write(pivot,glb(pivotModel(),binary));
    write(fan,glb(extendedJson(),extendedBytes()));
    cc::CharacterOptions options;
    options.textureSize=16;
    const auto solo=cc::Character::open(actor,options);
    const auto wide=cc::Character::open(fan,options);
    const auto pivotAsset=cc::Character::fromLibrary(cc::createProject(pivot,f.root/"Pivot",f.options));
    check(pivotAsset && pivotAsset->parts().size()==2 && pivotAsset->parts()[1].parent==1,
          "The ordinary import path failed to keep a moving rigid assembly");
    const auto dedicated=cc::Character::open(pivot,options);
    check(dedicated->skeletonDigest()==pivotAsset->skeletonDigest() &&
          dedicated->clipDigest(1)==pivotAsset->clipDigest(1),
          "Dedicated rigid import disagreed with ordinary model drop");
    const auto dedicatedFolder=f.root/"PivotCooked";
    dedicated->saveNew(dedicatedFolder);
    const auto dedicatedCooked=cc::Character::openPacked(dedicatedFolder,dedicated->motionBytes());
    close(glm::vec4(dedicatedCooked->bounds({1,1},{},2).lower,1),{2.5f,2,0,1});
    check(solo->sources().empty() && solo->sourceSkeletonDigest(0)==solo->skeletonDigest(),
          "The legacy single-source skeleton identity changed");
    reject([&]{ solo->sourceSkeletonDigest(1); });

    cc::SourceSelection selection;
    auto& prefab=selection.model.emplace();
    prefab.project[0]=std::byte{1};
    auto appendModel=[&](const fs::path& path) {
        const auto index=uint32_t(library->models().size());
        prefab.id[0]=std::byte(index+10);
        prefab.name="Animated "+std::to_string(index);
        const auto stage=f.root/("Draft "+std::to_string(index));
        auto added=loader.stageSource(f.recipe,library,path,stage,selection);
        loader.verifyAddition(f.recipe,library,added.library,stage);
        auto result=cc::Character::fromLibrary(added.library);
        check(bool(result),"Model addition did not retain the imported motion");
        if (const auto previous=cc::Character::fromLibrary(library)) {
            const auto prior=previous->withAddition(added.library);
            check(prior->skeletonDigest()==result->skeletonDigest() &&
                  std::ranges::equal(previous->parts(),result->parts().first(previous->parts().size())),
                  "Model addition renumbered a previous actor");
            for (uint32_t i=0;i<previous->rig().clips().size();++i)
                check(result->clipDigest(i)==previous->clipDigest(i),"Model addition changed an existing clip");
        }
        const auto staged=cosmic::scene::Prefab::fromModel(prefab,std::move(added.scene)).encode();
        fs::rename(stage,f.directory/stage.filename());
        write(f.recipe,added.recipe);
        library=added.library;
        const auto cold=cc::Character::openEditable(f.recipe,result->motionBytes(),1);
        check(cold->skeletonDigest()==result->skeletonDigest() && cold->motionBytes()==result->motionBytes() &&
              cold->library()->digest()==library->digest() && std::ranges::equal(cold->parts(),result->parts()) &&
              std::ranges::equal(cold->sources(),result->sources()) &&
              loader.readModel(f.recipe,*cold->library(),index).encode()==staged,
              "The rig or placement changed after reopening an ordinary model");
        reject([&]{ cc::Character::openEditable(f.recipe,result->motionBytes()-1,1); });
        return result;
    };
    const auto first=appendModel(actor);
    check(first->parts().size()==1 && first->parts()[0].mesh==2 && first->sourceSkeletonDigest(0)==solo->skeletonDigest(),
          "The first rig after a static source did not receive independent IDs");
    const auto pair=appendModel(actor);
    check(pair->sources().size()==2 && pair->sources()[0]==cc::CharacterSource{} &&
          pair->sources()[1]==cc::CharacterSource{4,2,2,1} &&
          pair->parts()[1].node==1 && pair->parts()[1].rigNode==5 && pair->parts()[1].mesh==3 &&
          pair->sourceSkeletonDigest(0)==solo->skeletonDigest() && pair->sourceSkeletonDigest(1)==solo->skeletonDigest() &&
          pair->sourceClipDigest(0)==solo->clipDigest(0) && pair->sourceClipDigest(2)==solo->clipDigest(0) &&
          pair->clipDigest(0)!=pair->clipDigest(2),"Duplicated names or node IDs aliased two actor sources");
    const auto simple=f.root/"Pair";
    pair->saveNew(simple);
    auto simpleRead=cc::Character::openPacked(simple,pair->motionBytes());
    check(simpleRead->skeletonDigest()==pair->skeletonDigest() &&
          simpleRead->sourceSkeletonDigest(1)==solo->skeletonDigest() &&
          simpleRead->sourceClipDigest(3)==solo->clipDigest(1) &&
          std::ranges::equal(simpleRead->parts(),pair->parts()),"Packed source ranges lost repeated local IDs");
    const auto rigid=appendModel(pivot);
    check(rigid->parts()[2].mesh==4 && rigid->parts()[3].parent==4 &&
          rigid->sourceSkeletonDigest(2)==pivotAsset->skeletonDigest(),"Rigid animation did not survive a model drop");
    const auto before=rigid->bounds({}, {},5);
    const auto lifted=rigid->bounds({5,1}, {},5);
    close(glm::vec4(lifted.upper-before.upper,1),{0,2,0,1});
    close(glm::vec4(before.lower,1),{2.5f,0,0,1});
    const auto extended=appendModel(fan);
    check(extended->sourceSkeletonDigest(3)==wide->skeletonDigest() && extended->parts().back().mesh==6,
          "Extended skin hierarchy changed across a model drop");
    const auto joined=appendModel(actor);
    check(joined->sources().size()==5 && joined->parts().size()==6 &&
          joined->sources()[4].firstClip==7 && joined->parts().back().mesh==7 &&
          joined->sourceSkeletonDigest(4)==solo->skeletonDigest() &&
          joined->estimate(3).slots==3,"The mixed assembly changed earlier source offsets");
    const auto& table=joined->influenceTable();
    const auto& widePart=joined->parts()[4];
    check(table.rows.size()==36 && table.ends.size()==table.rows.size() &&
          table.extra.size()==13 && table.additional(widePart.firstVertex).size()==6 &&
          table.additional(23).empty() && table.additional(35).empty() &&
          table.additional(24).front().joint==joined->sources()[3].firstJoint+4,
          "Additional weights crossed source or palette boundaries");
    reject([&]{ joined->sourceSkeletonDigest(5); });
    // The independently authored models intentionally repeat node IDs,
    // clip names and even source bytes. Only one should move for any key.
    auto checkPoses=[&](const cc::Character& value) {
        for (auto mesh:{2u,3u,7u}) {
            const auto clip=mesh==2 ? 1u : mesh==3 ? 3u : 8u;
            for (auto test:{2u,3u,7u}) {
                const auto box=value.bounds({clip,1},{},test);
                close(glm::vec4(box.upper,1),{.5f,mesh==test ? 4.f : 2.f,0,1});
            }
            close(glm::vec4(value.bounds({clip,1},{},5).lower,1),{2.5f,0,0,1});
        }
        check(std::abs(value.bounds({6,1},{},6).upper.x-2.4f)<1e-5f,
              "Later weight sets were not mapped into the combined joint palette");
    };
    checkPoses(*joined);
    const auto folder=f.root/"MixedModels";
    joined->saveNew(folder);
    const auto exact=joined->motionBytes();
    const auto cooked=cc::Character::openPacked(folder,exact);
    checkPoses(*cooked);
    check(cooked->motionBytes()==exact && std::ranges::equal(cooked->sources(),joined->sources()) &&
          cooked->skeletonDigest()==joined->skeletonDigest() && cooked->influenceTable().ends==table.ends &&
          cooked->influenceTable().extra==table.extra,"Reopening the combined motion pack lost data");
    reject([&]{ cc::Character::openPacked(folder,exact-1); });
    const auto motion=folder/"Motion.crig";
    const auto model=f.root/"MixedModels.cpack",index=f.root/"MixedModels.cindex";
    cc::StreamPack::saveNew(*library,model,index);
    auto stream=cc::StreamPack::open(model,index,64ull<<20);
    const auto indexed=cc::CharacterMotion::openIndexed(stream,motion,exact);
    check(std::ranges::equal(indexed->sources(),joined->sources()) && indexed->sourceSkeletonDigest(2)==pivotAsset->skeletonDigest(),
          "The indexed pack lost source-local animation ranges");
    reject([&]{ cc::CharacterMotion::openIndexed(stream,motion,exact-1); });
    const auto reopened=cc::Character::fromLibrary(loader.openCached(f.recipe,f.root/"Cache"));
    check(reopened && reopened->library()->stats().cache.state==cc::CacheState::Disabled,
          "Geometry cache was mistaken for a complete rigged project");
    checkPoses(*reopened);
    const auto player=cc::Character::fromLibrary(loader.openCachedReadOnly(f.recipe,playerCache));
    check(player && player->library()->stats().cache.state==cc::CacheState::Disabled &&
          player->library()->digest()==joined->library()->digest() &&
          read(playerCache/"Content.cosmiccache")==staticEntry,
          "Player reused a stale static conversion after importing animated models");
    checkPoses(*player);
    const auto another=f.root/"MixedCold";
    reopened->saveNew(another);
    check(read(motion)==read(another/"Motion.crig") && read(folder/"Model.cpack")==read(another/"Model.cpack"),
          "A fresh compile changed the model or motion bytes");
    auto body=read(motion);
    check(body[7]==7,"Expected composed motion format");
    body.resize(body.size()-32);
    // Keep valid checksums and in-range global IDs. Cross-model links
    // must still fail, including on an indexed load without geometry.
    auto invalid=[&](size_t offset,uint32_t replacement) {
        auto wrong=body;
        check(offset+4<=wrong.size(),"Invalid source range test offset");
        std::memcpy(wrong.data()+offset,&replacement,4);
        const auto digest=cc::Digest::compute(wrong);
        wrong.append(reinterpret_cast<const char*>(digest.bytes.data()),digest.bytes.size());
        write(motion,wrong);
        reject([&]{ cc::Character::openPacked(folder,exact); });
        reject([&]{ cc::CharacterMotion::openIndexed(stream,motion,exact); });
    };
    invalid(48,2);                            // Unknown flags.
    invalid(52,1);                            // No second source.
    invalid(56,1);                            // First rig skipping a node.
    invalid(56+16,0);                         // Underflow in shared-root arithmetic.
    invalid(56+16+4,1);                       // Another model's joint.
    invalid(56+16+8,1);                       // Another model's channel.
    invalid(56+16+12,UINT32_MAX);             // Invalid part span.
    const auto parts=56+joined->sources().size()*16;
    invalid(parts+28+8,2);                    // Cross-model parent.
    invalid(parts+28+20,1);                   // Cross-model part binding.
    const auto tail=body.size()-table.extra.size()*sizeof(cc::JointWeight);
    invalid(tail,0);                          // Extended weight reads another model's bone.
    invalid(tail-8-4*table.ends.size()-sizeof(cc::Influence)*table.rows.size(),2);
    write(motion,read(another/"Motion.crig"));
    // Introduce weights only after several joint-only sources. Interleave
    // another skin, then repeat the exact same moving shape and clip names.
    const auto fold=f.root/"Shape clips.glb";
    const auto [descriptor,shapeBytes]=morphModel();
    write(fold,glb(descriptor,shapeBytes));
    const auto individual=cc::Character::open(fold,options);
    const auto firstFold=appendModel(fold);
    check(firstFold->sourceSkeletonDigest(5)==individual->skeletonDigest() &&
          firstFold->sourceSkeletonDigest(1)==solo->skeletonDigest(),
          "Adding weight channels changed an overlapping skeleton identity");
    appendModel(fan);
    const auto together=appendModel(fold);
    const auto checkSources=[&](const cc::Character& value) {
        check(value.sources().size()==8 && value.rig().morphs().rest.size()==20 &&
              value.sourceSkeletonDigest(7)==individual->skeletonDigest() &&
              value.sourceSkeletonDigest(6)==wide->skeletonDigest(),
              "Combined morph and non-morph sources lost local layouts");
        for (auto indexOfSource:{5u,7u}) {
            const auto& range=value.sources()[indexOfSource];
            const auto mesh=value.parts()[range.firstPart].mesh;
            check(value.sourceClipDigest(range.firstClip)==individual->clipDigest(0),
                  "Source-local morph clip identity changed");
            for (auto drive:{5u,7u}) {
                const auto posed=value.bounds({value.sources()[drive].firstClip,1},{},mesh);
                close(glm::vec4(posed.upper,1),{3.5f,2,drive==indexOfSource ? 1.5f : 0.f,1});
            }
        }
        checkPoses(value);
    };
    checkSources(*together);
    const auto hybrid=f.root/"WeightClips";
    together->saveNew(hybrid);
    const auto hybridRead=cc::Character::openPacked(hybrid,together->motionBytes());
    check(hybridRead->motionBytes()==together->motionBytes(),"Combined shape payload accounting drift");
    checkSources(*hybridRead);
    reject([&]{ cc::Character::openPacked(hybrid,together->motionBytes()-1); });
    const auto transforms=f.root/"Weighted pivot.glb";
    const auto [trs,channels]=transformModel(false);
    write(transforms,glb(trs,channels));
    const auto soloTransform=cc::Character::open(transforms,options);
    const auto animated=appendModel(transforms);
    const auto& lastSource=animated->sources().back();
    check(animated->sourceClipDigest(lastSource.firstClip)==soloTransform->clipDigest(0),
          "An authored TRS track changed source-local identity after composition");
    const auto composite=f.root/"AllAnimation";
    animated->saveNew(composite);
    const auto payload=read(composite/"Motion.crig");
    check(payload[7]==9 && payload[48]==7,"A combined actor lost extended joints, weight tracks or authored TRS");
    const auto finalActor=cc::Character::openPacked(composite,animated->motionBytes());
    checkPoses(*finalActor);
    const auto range=finalActor->bounds({lastSource.firstClip,.25},{},finalActor->parts()[lastSource.firstPart].mesh);
    close(glm::vec4(range.upper,1),{.5f,3.5f,0,1});
    const auto twist=f.root/"Twist.glb";
    const auto [dualModel,dualData]=dualFixture(false);
    write(twist,glb(dualModel,dualData));
    const auto withDual=appendModel(twist);
    const auto all=appendModel(actor);
    const auto jointFolder=f.root/"AllDeformations";
    all->saveNew(jointFolder);
    const auto readAll=cc::Character::openPacked(jointFolder,all->motionBytes());
    const auto& fractions=readAll->influenceTable().dual;
    const auto firstDual=animated->influences().size();
    const std::array expected{1.f,.375f,0.f,1.f,0.f,1.f};
    check(withDual->influenceTable().dual.size()==firstDual+expected.size() &&
          fractions.size()==all->influences().size() && fractions==all->influenceTable().dual &&
          std::ranges::equal(std::span(fractions).subspan(firstDual,expected.size()),expected) &&
          std::ranges::count_if(fractions,[](float w){return w>0;})==4 &&
          readAll->motionBytes()==all->motionBytes(),
          "Dual quaternion fractions leaked across source boundaries");
    const auto bases=readAll->rig().inverseBindBases();
    const auto rest=readAll->rig().restBases();
    check(rest.size()==1 && rest.front().node==readAll->rig().joints()[animated->rig().joints().size()].node &&
          rest.front().scale.x==1.+2.e-8,"Precise rest bases leaked across source boundaries");
    check(bases.size()==readAll->rig().joints().size() &&
          bases[animated->rig().joints().size()][0].x==1.+1.e-8 &&
          std::ranges::equal(bases,all->rig().inverseBindBases()),
          "Precise inverse binds leaked across source boundaries");
    checkPoses(*readAll);

    const auto orderedSource=f.root/"Ordered operations.glb";
    const auto [operationModel,operationData]=orderedFixture();
    write(orderedSource,glb(operationModel,operationData));
    const auto firstOrder=appendModel(orderedSource);
    const auto between=appendModel(actor);
    const auto secondOrder=appendModel(orderedSource);
    const auto operations=f.root/"ComposedOrdered";
    secondOrder->saveNew(operations);
    const auto orderedReload=cc::Character::openPacked(operations,secondOrder->motionBytes());
    const auto& combined=orderedReload->influenceTable();
    check(combined.rawWeights.size()==54 && combined.ordered.size()==combined.rows.size() &&
          !combined.ordered[firstOrder->influences().size()].count &&
          combined.ordered==secondOrder->influenceTable().ordered &&
          combined.rawWeights==secondOrder->influenceTable().rawWeights &&
          orderedReload->motionBytes()==secondOrder->motionBytes(),"Ordered skin data changed during composition");
    for (const auto& source:{firstOrder,secondOrder}) {
        const auto& origin=source->sources().back();
        const auto& part=orderedReload->parts()[origin.firstPart];
        const auto& record=combined.ordered[part.firstVertex];
        check(record.frame==origin.firstJoint+10 && record.first==(source==firstOrder ? 0u : 27u) &&
              orderedReload->usesPosedVertices(part.mesh) && !orderedReload->usesPosedVertices(between->parts().back().mesh),
              "Ordered operation crossed source or palette boundaries");
        ca::Pose sample(orderedReload->rig());
        sample.sample({origin.firstClip,1});
        const auto p=orderedReload->skinPosition(part.firstVertex+2,sample.palette(),{.5f,2,0},sample.jointBases());
        close(glm::vec4(p,1),{.05f,.875f,0,1});
    }
    checkPoses(*orderedReload);

    auto [associateModel,associateData]=orderedFixture();
    addAssociate(associateModel,associateData);
    addPreciseOrigins(associateModel,associateData);
    const auto relative=f.root/"Relative operations.glb";
    write(relative,glb(associateModel,associateData));
    const auto firstRelative=appendModel(relative);
    appendModel(orderedSource);
    const auto after=appendModel(relative);
    const auto composed=f.root/"ComposedRelative";
    after->saveNew(composed);
    const auto restored=cc::Character::openPacked(composed,after->motionBytes());
    const auto& frames=restored->influenceTable().associates;
    check(frames.size()==2 && frames==after->influenceTable().associates,
          "Relative joint table changed across composed reload");
    const auto firstId=uint32_t(firstRelative->sources().size()-1),lastId=uint32_t(after->sources().size()-1);
    check(restored->sourceSkeletonDigest(firstId)==restored->sourceSkeletonDigest(lastId),
          "Relative bind identity depends on palette offset");
    for (const auto id:{firstId,lastId}) {
        const auto& origin=restored->sources()[id];
        const auto& frame=frames[id==firstId ? 0 : 1];
        check(frame.joint==origin.firstJoint+9 && frame.reference==origin.firstJoint+11,
              "Relative frame crossed source boundaries");
        const auto& part=restored->parts()[origin.firstPart];
        ca::Pose sample(restored->rig());
        sample.sample({origin.firstClip,1});
        const auto p=restored->skinPosition(part.firstVertex+2,sample.palette(),{.5f,2,0},
                                            sample.jointBases(),sample.jointOrigins());
        close(glm::vec4(p,1),{1.25f,2,0,1});
    }
    std::cout<<"Ordinary model drops retained independent rigs, rigid TRS, extended weights, poses and pack boundaries\n";
}

void skinMorphs() {
    Fixture f;
    const auto source=f.root/"Shape and rig.glb";
    const auto bytes=exampleBytes();
    // Two displacement streams. The first is proportional to the base
    // positions, the second is a constant unit Z displacement. Three
    // placements share the source mesh but choose different rest weights.
    auto json=change(exampleJson(),R"("nodes":[1,2])",R"("nodes":[1,2,3,4])");
    json=change(json,R"("name":"Leaf")",R"("name":"Leaf","weights":[-0.5,0.75])");
    json=change(json,R"("children":[0]}])",R"("children":[0]},{"mesh":0,"skin":0},
          {"mesh":0,"skin":0,"weights":[0,0]}])");
    json=change(json,R"("name":"Banner")",R"("name":"Banner","weights":[0.25,0.5])");
    json=change(json,R"("indices":1,"material":0)",R"("targets":[{"POSITION":0},{"POSITION":8}],"indices":1,"material":0)");
    write(source,glb(json,bytes));
    const auto checkPose=[&](const cc::Character& actor) {
        check(actor.parts().size()==3 && actor.rig().clips().size()==2 &&
              actor.parts()[1].parent==1 && actor.parts()[2].parent==1,
              "The rig or a repeated morph placement went missing");
        ca::Pose pose(actor.rig());
        pose.sample({0,2});
        const glm::vec3 expected[]{{.25f,1,.75f},{.625f,2.5f,.5f},{.5f,2,0}};
        for (size_t i=0;i<3;++i) {
            const auto& binding=actor.parts()[i];
            const auto& geometry=*actor.library()->mesh(binding.mesh)->data;
            const auto& corner=geometry.vertices[2];
            const auto position=expected[i];
            close(glm::vec4(corner.position,1),glm::vec4(position,1));
            close(glm::vec4(corner.normal,0),{0,0,1,0});
            close(glm::vec4(actor.bounds({}, {},binding.mesh).upper,1),glm::vec4(position,1));
            // The corner has full weight on the tip. It rotates 180
            // degrees and doubles in size about the translated joint.
            const auto moved=actor.skinPosition(binding.firstVertex+2,pose.palette(),corner.position);
            close(glm::vec4(moved,1),{-2*position.x,4-2*position.y,2*position.z,1});
        }
    };
    const auto actor=cc::Character::fromLibrary(cc::createProject(source,f.directory,f.options));
    check(bool(actor),"A skinned mesh with morph targets lost its rig");
    checkPose(*actor);
    checkPose(*cc::Character::openEditable(f.recipe,actor->motionBytes()));
    actor->saveNew(f.root/"Cooked");
    checkPose(*cc::Character::openPacked(f.root/"Cooked",actor->motionBytes()));
    cc::CharacterOptions options;
    options.textureSize=16;
    checkPose(*cc::Character::open(source,options));
    // A real weights channel must never be accepted as a stationary pose.
    auto animated=change(json,R"("values":{"bufferView":10}}}])",R"("values":{"bufferView":10}}},
              {"bufferView":0,"componentType":5126,"type":"SCALAR","count":4}])");
    animated=change(animated,R"({"input":5,"output":10})",R"({"input":5,"output":11})");
    animated=change(animated,R"("node":2,"path":"translation"}}]}],)",R"("node":1,"path":"weights"}}]}],)");
    write(source,glb(animated,bytes));
    const auto dynamic=f.root/"Animated";
    const auto moving=cc::Character::fromLibrary(cc::createProject(source,dynamic,f.options));
    const auto sample=[](const cc::Character& value) {
        check(value.hasMorphs(1) && !value.hasMorphs(2) && !value.hasMorphs(3) &&
              value.rig().morphs().rest==std::vector<float>{-.5f,.75f},
              "Per-placement weight controls leaked between shared meshes");
        const auto expected=[](float x,float y,float z){return glm::vec4(x,y,z,1);};
        close(glm::vec4(value.bounds({}, {},1).upper,1),expected(.25f,1,.75f));
        close(glm::vec4(value.bounds({1,0}, {},1).upper,1),expected(.25f,1,0));
        close(glm::vec4(value.bounds({1,1}, {},1).upper,1),expected(.375f,1.5f,.25f));
        close(glm::vec4(value.bounds({1,2}, {},1).upper,1),expected(.5f,2,.5f));
        close(glm::vec4(value.bounds({1,1}, {},2).upper,1),expected(.625f,2.5f,.5f));
        ca::Pose pose(value.rig());
        pose.sample({0,2});
        std::vector<glm::vec3> points(6);
        const auto& mesh=*value.library()->mesh(1);
        value.morphPositions(mesh,std::array{.5f,-.5f},points);
        close(glm::vec4(value.skinPosition(2,pose.palette(),points[2]),1),{-1.5f,-2,-1,1});
        check(mesh.data->vertices[2].position==glm::vec3(.25f,1,.75f),"Playback mutated the bind mesh");
        reject([&]{value.morphPositions(mesh,std::array{.5f},points);});
    };
    check(bool(moving),"Animated weight channel lost its actor");
    sample(*moving);
    sample(*cc::Character::openEditable(dynamic/"Game.library.json",moving->motionBytes()));
    moving->saveNew(f.root/"AnimatedCooked");
    sample(*cc::Character::openPacked(f.root/"AnimatedCooked",moving->motionBytes()));
    reject([&]{cc::Character::openPacked(f.root/"AnimatedCooked",moving->motionBytes()-1);});
    {
        const auto pack=f.root/"Mixed.cpack",index=f.root/"Mixed.cindex";
        const std::array levels{dynamic/"Game.scene.json"};
        cc::StreamPack::saveGame(*moving->library(),pack,index,levels);
        const auto stream=cc::StreamPack::open(pack,index,64ull<<20);
        cc::StreamBudget editable(moving->library());
        editable.add(cosmic::scene::Document::load(levels[0]));
        const auto projected=stream.plan({},{},3);
        check(projected==editable.plan({},{},3) && projected==stream.plan({},{},3,moving.get()) &&
              !stream.peakBytes(),"A morph or GPU skin lost its implicit animation binding");
        const auto level=stream.prepareLevel(0);
        const auto actual=moving->library()->motion()->estimate(level->meshes(),level->usage().residentBytes,3);
        check(projected.entry.upload==actual.uploadBytes && level->uploadBytes(3)==actual.uploadBytes &&
              level->uploadBytes(3,moving.get())==actual.uploadBytes && level->meshes().size()==3,
              "Per-level costs did not account for both CPU and GPU deformation");
    }
    checkPose(*cc::Character::openEditable(f.recipe,actor->motionBytes()));
    std::cout<<"Skinned morphs passed node overrides, repeated placements, pose sampling, skinning and packed reload\n";
}

// Three primitives share five logical morph slots. The first omits the
// array entirely. The next has authored normals and three texture frames.
// The last needs flat corner expansion of a sparse displacement.
std::pair<std::string,std::string> morphModel(bool pointerSamplers) {
    std::string binary,views,accessors;
    uint32_t count{};
    const auto view=[&](std::string_view bytes) {
        while (binary.size()%4) binary+='\0';
        if (!views.empty()) views+=',';
        views+=R"({"buffer":0,"byteOffset":)"+std::to_string(binary.size())+
               R"(,"byteLength":)"+std::to_string(bytes.size())+"}";
        binary+=bytes;
        return std::to_string(count++);
    };
    const auto add=[&](std::string_view bytes,uint32_t entries,std::string_view type,
                       std::string_view extra="",uint32_t component=5126) {
        if (!accessors.empty()) accessors+=',';
        accessors+=R"({"bufferView":)"+view(bytes)+R"(,"componentType":)"+std::to_string(component)+
            R"(,"type":")"+std::string(type)+R"(","count":)"+std::to_string(entries)+std::string(extra)+"}";
    };
    const auto values=[&](std::initializer_list<float> row,std::string_view type,uint32_t rows=4,
                          std::string_view extra="") {
        std::string data;
        for (auto v:row) append(data,v);
        const auto entries=rows ? rows : uint32_t(row.size());
        if (rows) {
            const auto one=data;
            for (uint32_t i=1;i<rows;++i) data+=one;
        }
        add(data,entries,type,extra);
    };
    const auto base=exampleBytes();
    add(base.substr(0,48),4,"VEC3",R"(,"min":[-0.5,0,0],"max":[0.5,2,0])"); // 0
    add(base.substr(48,12),6,"SCALAR","",5123);
    values({0,0,1},"VEC3"); // 2, normal and constant positional offset
    values({1,0,0,-1},"VEC4");
    values({.5f,.5f,.5f,.75f},"VEC4");
    values({.125f,.25f},"VEC2");
    values({0,1,0},"VEC3"); // 6, normal displacement
    values({0,0,1},"VEC3");
    values({1,-1,.25f},"VEC3");
    values({.125f,.75f},"VEC2");
    values({-.125f,.25f},"VEC2");
    values({.5f,.25f},"VEC2");
    values({0,2},"SCALAR",0,R"(,"min":[0],"max":[2])"); // 12
    values({0,5,0,0,0, 2,3,2,2,-1},"SCALAR",0);
    values({0,0,0,0,0, 0,0,0,0,0, 2,0,0,0,0,
            0,0,0,0,0, 0,0,0,0,0, 0,0,0,0,0},"SCALAR",0);
    std::string discrete(10,'\0');
    discrete[0]=char(-127);
    discrete[5]=char(127);
    add(discrete,10,"SCALAR",R"(,"normalized":true)",5120);
    view(std::string(1,'\2'));
    std::string displacement;
    for (float v:{0.f,0.f,2.f}) append(displacement,v);
    view(displacement);
    accessors+=R"(,{"componentType":5126,"type":"VEC3","count":4,"min":[0,0,0],"max":[0,0,2],
        "sparse":{"count":1,"indices":{"bufferView":16,"componentType":5121},"values":{"bufferView":17}}})";
    std::string translations;
    for (float v:{-4.f,0.f,0.f,-4.f,4.f,0.f}) append(translations,v);
    add(translations,2,"VEC3");
    if (pointerSamplers) {
        add(std::string{"\3\7",2},2,"SCALAR","",5121);
        values({0,0,0, 0,1,0},"SCALAR",0);
        add(std::string{"\0\2\0\4\2\2",6},2,"VEC3","",5121);
    }
    auto json=R"({
      "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1]}],
      "nodes":[{"name":"Copy","mesh":0,"weights":[-0.5,0,0.5,-1,0],
                "matrix":[1,0,0,0,0,1,0,0,0,0,1,0,3,0,0,1]},
               {"name":"Copy","mesh":0,"translation":[-4,0,0]}],
      "meshes":[{"name":"Fold","weights":[0.25,1,0,0,1],
        "extras":{"targetNames":["Corner","Empty","Frame","Tint","Height"]},
        "primitives":[
          {"attributes":{"POSITION":0},"indices":1,"material":1},
          {"attributes":{"POSITION":0,"NORMAL":2,"TANGENT":3,"COLOR_0":4,
                         "TEXCOORD_0":5,"TEXCOORD_1":5,"TEXCOORD_2":5},"indices":1,"material":0,
           "targets":[{"POSITION":16},{},{"NORMAL":6,"TANGENT":7},
                      {"COLOR_0":8,"TEXCOORD_0":9,"TEXCOORD_1":10,"TEXCOORD_2":11},{"POSITION":2}]},
          {"attributes":{"POSITION":0},"indices":1,"material":1,
           "targets":[{"POSITION":16},{},{},{},{"POSITION":2}]}
        ]}],
      "extensionsUsed":["KHR_texture_transform"],
      "materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0},
                    "metallicRoughnessTexture":{"index":0,"texCoord":1}},
                    "emissiveFactor":[1,1,1],"emissiveTexture":{"index":0,"texCoord":2,
                    "extensions":{"KHR_texture_transform":{"offset":[0.5,0],"scale":[2,1]}}}},{}],
      "textures":[{"source":0}],"images":[{"uri":"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGPwOan7HwAE6QJCMnM4KwAAAABJRU5ErkJggg=="}],
      "animations":[
        {"name":"Pose","samplers":[{"input":12,"output":13},{"input":12,"output":17}],
        "channels":[{"sampler":0,"target":{"node":0,"path":"weights"}},
                    {"sampler":1,"target":{"node":1,"path":"translation"}}]},
        {"name":"Pose","samplers":[{"input":12,"output":14,"interpolation":"CUBICSPLINE"}],
        "channels":[{"sampler":0,"target":{"node":0,"path":"weights"}}]},
        {"name":"Hold","samplers":[{"input":12,"output":15,"interpolation":"STEP"}],
        "channels":[{"sampler":0,"target":{"node":1,"path":"weights"}}]}
      ],
      "buffers":[{"byteLength":)"+std::to_string(binary.size())+R"(}],"bufferViews":[)"+views+
      R"(],"accessors":[)"+accessors+"]}";
    return {std::move(json),std::move(binary)};
}

void checkMorphModel(const cc::CharacterMotion& motion,const cc::Library& assets) {
    const auto& rig=motion.rig();
    check(motion.hasMorphs(1) && motion.hasMorphs(2) && !motion.hasMorphs(3) && motion.parts().size()==2 &&
          rig.clips().size()==3 && rig.nodes()[0].matrix.has_value() &&
          rig.morphs().rest==std::vector<float>{-.5f,0,.5f,-1,0, .25f,1,0,0,1},
          "Animated placements lost distinct rest weights");
    const auto& mesh=*assets.mesh(1);
    auto posed=*mesh.data;
    check(posed.vertices.size()==16 && posed.colors.size()==16 && posed.tangents.size()==16 &&
          posed.additionalUV.size()==16 && posed.sections.size()==3,"Missing dynamic attributes");
    const cc::MorphStreams outputs{posed.vertices,posed.tangents,posed.colors,posed.additionalUV};
    motion.morph(mesh,{},outputs);
    const auto point=[&](size_t i){return glm::vec4(posed.vertices[i].position,1);};
    close(point(8),{.5f,2,-1,1});
    close(posed.colors[8],{0,1,.25f,.75f});
    ca::Pose pose(rig);
    pose.sample({0,1});
    check(std::ranges::equal(pose.weights(),std::array{1.f,4.f,1.f,1.f,-.5f,.25f,1.f,0.f,0.f,1.f}),
          "A five-wide weight key straddled a padded vector group");
    motion.morph(mesh,pose.weights(),outputs);
    close(point(2),{.5f,2,0,1}); // No targets in the first primitive.
    close(point(6),{-.5f,0,-.5f,1});
    close(point(8),{.5f,2,1.5f,1});
    close(point(12),point(8));
    close(point(14),point(8));
    close(glm::vec4(posed.vertices[8].normal,0),glm::normalize(glm::vec4(0,1,1,0)));
    close(glm::vec4(posed.vertices[12].normal,0),glm::normalize(glm::vec4(0,-1,1,0)));
    close(glm::vec4(posed.vertices[14].normal,0),glm::normalize(glm::vec4(-2,0,1,0)));
    close(posed.tangents[8],{1,0,1,-1});
    close(posed.colors[8],{1,0,.75f,.75f});
    close(glm::vec4(posed.vertices[8].uv,posed.vertices[8].uv1),{.25f,1,0,.5f});
    close(glm::vec4(posed.additionalUV[8],0,0),{1.75f,.5f,0,0});
    std::vector<glm::vec3> positions(16);
    motion.morphPositions(mesh,pose.weights(),positions);
    for (size_t i=0;i<positions.size();++i)
        check(positions[i]==posed.vertices[i].position,"Narrow and full morph sampling diverged");
    const auto bounds=[&](size_t ordinal) {
        const auto& part=motion.parts()[ordinal];
        return motion.partBounds(*assets.mesh(part.mesh),part,pose.palette(),{},pose.weights());
    };
    close(glm::vec4(bounds(0).upper,1),{3.5f,2,1.5f,1});
    close(glm::vec4(bounds(1).upper,1),{-3.5f,4,1.5f,1});
    pose.sample({1,1});
    close(glm::vec4(bounds(0).upper,1),{3.5f,2,1,1});
    pose.sample({0,1},{1,1},.5f);
    close(glm::vec4(bounds(0).upper,1),{3.5f,2,1.25f,1});
    pose.sample({2,1.5f});
    close(glm::vec4(bounds(1).lower,1),{-4.5f,0,-2,1});
    pose.sample({2,2});
    close(glm::vec4(bounds(1).upper,1),{-3.5f,2,2,1});
    pose.sample({0,2});
    close(glm::vec4(bounds(0).upper,1),{3.5f,2,3,1});
    check(mesh.data->vertices[8].position==glm::vec3(.5f,2,-1),"Bind mesh drift after repeated playback");
    auto small=outputs;
    small.colors=small.colors.first(15);
    reject([&]{motion.morph(mesh,pose.weights(),small);});
    reject([&]{motion.morph(mesh,pose.weights().first(9),outputs);});
    auto other=mesh;
    other.origin.inputs.bytes.front()^=1;
    reject([&]{motion.morph(other,pose.weights(),outputs);});
    auto stale=std::make_shared<cc::Geometry>(*mesh.data);
    stale->sections[1].indexCount-=3;
    stale->sections[2].firstIndex-=3;
    stale->sections[2].indexCount+=3;
    other=mesh;
    other.data=std::move(stale);
    reject([&]{motion.morph(other,pose.weights(),outputs);});
    auto invalid=rig.morphs().rest;
    invalid[3]=std::numeric_limits<float>::quiet_NaN();
    reject([&]{motion.morph(mesh,invalid,outputs);});
    std::stop_source cancelled;
    cancelled.request_stop();
    reject([&]{motion.morph(mesh,pose.weights(),outputs,cancelled.get_token());});
    const auto estimate=motion.estimate(assets.meshes(),assets.stats().payloadBytes,3);
    check(estimate.vertices==96 && estimate.sections==18,"Wrong number of replicated morph sections");
    check(!estimate.remappedJoints,"CPU morph sections retained GPU joint remap rows");
    check(estimate.solverBytes==3*rig.poseBytes()+96*(sizeof(cosmic::Vertex)+3*(2*sizeof(glm::vec4)+sizeof(glm::vec2))),
          "Animated pose estimate lost optional attributes");
}

void animationPointers() {
    Fixture f;
    auto [doc,bytes]=morphModel(true);
    doc=change(doc,R"("extensionsUsed":["KHR_texture_transform"])",
        R"("extensionsRequired":["KHR_animation_pointer"],"extensionsUsed":["KHR_texture_transform","KHR_animation_pointer"])");
    const auto address=[](std::string member) {
        return R"({"path":"pointer","extensions":{"KHR_animation_pointer":{"pointer":"/nodes/)"+member+R"("}}})";
    };
    doc=change(doc,R"({"node":0,"path":"weights"})",address("0/weights"));
    doc=change(doc,R"({"node":1,"path":"translation"})",address("1/translation"));
    const auto start=doc.find(R"("animations":[)");
    const auto end=doc.rfind(']',doc.find(R"("buffers":[)",start));
    doc.insert(end,R"(,{"name":"Individual","samplers":[
        {"input":12,"output":12},{"input":12,"output":18,"interpolation":"STEP"},
        {"input":12,"output":19,"interpolation":"CUBICSPLINE"},{"input":12,"output":20}],
        "channels":[{"sampler":0,"target":)"+address("0/weights/4")+R"(},
                    {"sampler":1,"target":)"+address("0/weights/0")+R"(},
                    {"sampler":2,"target":)"+address("0/weights/3")+R"(},
                    {"sampler":3,"target":)"+address("1/translation")+"}]}");
    const auto file=f.root/"Pointers.glb";
    write(file,glb(doc,bytes));
    cc::CharacterOptions options;
    options.textureSize=16;
    options.chartDensity=0;
    const auto direct=cc::Character::open(file,options);
    const auto reference=direct->clipDigest(3);
    const auto verifyPose=[&](const cc::CharacterMotion& motion) {
        const auto& rig=motion.rig();
        check(rig.clips().size()==4 && motion.clipDigest(3)==reference,"Pointer clip identity changed");
        ca::Pose pose(rig);
        pose.sample({0,1});
        close(pose.models()[1][3],{-4,2,0,1});
        check(pose.weights()[0]==1 && pose.weights()[4]==-.5f,"Whole-array pointer changed the weights");
        pose.sample({3,1});
        close(pose.models()[1][3],{2,2,1,1});
        check(std::ranges::equal(pose.weights(),std::array{3.f,0.f,.5f,.5f,1.f,.25f,1.f,0.f,0.f,1.f}),
              "Independent morph sampler changed a sibling weight, node or interpolation mode");
        pose.sample({3,2});
        check(pose.weights()[0]==7 && pose.weights()[3]==1 && pose.weights()[4]==2,
              "Independent morph endpoints were lost");
        pose.sample({3,1},{0,1},.5f);
        check(pose.weights()[0]==2 && pose.weights()[4]==.25f,"A single weight failed to blend with an array");
    };
    verifyPose(*direct);
    const auto dropped=cc::Character::fromLibrary(cc::createProject(file,f.directory,f.options));
    check(bool(dropped),"Pointer animation did not activate an actor");
    verifyPose(*dropped);
    const auto packed=f.root/"Packed";
    direct->saveNew(packed);
    verifyPose(*cc::Character::openPacked(packed,direct->motionBytes()));
    const auto model=f.root/"Stream.cpack",index=f.root/"Stream.cindex";
    cc::StreamPack::saveNew(*direct->library(),model,index);
    auto stream=cc::StreamPack::open(model,index,64ull<<20);
    verifyPose(*cc::CharacterMotion::openIndexed(stream,packed/"Motion.crig",direct->motionBytes()));
    const auto invalid=[&](std::string json) {
        write(file,glb(json,bytes));
        reject([&]{(void)cc::Character::open(file,options);});
    };
    for (const auto* path:{"0/weights/5","0/weights/0","0/weights/01","0/weights/-","0/weights/1/","0/weights",
                           "1/translation","2/weights/0","0/scale"})
        invalid(change(doc,address("0/weights/4"),address(path)));
    invalid(change(doc,R"("path":"pointer")",R"("node":0,"path":"pointer")"));
    invalid(change(doc,R"("path":"pointer")",R"("path":"weights")"));
    auto mixed=change(doc,address("0/weights/4"),R"({"node":0,"path":"weights"})");
    mixed=change(mixed,R"("output":12)",R"("output":13)");
    invalid(mixed);
    // TRS pointers must use the same timeline and quaternion interpolation
    // as standard targets, including the absent default scale.
    auto trio=change(exampleJson(),R"("scene":0,)",R"("scene":0,"extensionsUsed":["KHR_animation_pointer"],)");
    for (const auto& [node,property]:std::array<std::pair<std::string,std::string>,3>{
            {{"0","rotation"},{"2","translation"},{"0","scale"}}})
        trio=change(trio,R"({"node":)"+node+R"(,"path":")"+property+R"("})",address(node+"/"+property));
    write(file,glb(trio,exampleBytes()));
    verify(*cc::Character::open(file,options),true);
}

void animatedMorphs() {
    Fixture f;
    auto [json,bytes]=morphModel();
    const auto file=f.root/"Animated shape.glb";
    write(file,glb(json,bytes));
    cc::CharacterOptions options;
    options.textureSize=16;
    options.chartDensity=0;
    const auto direct=cc::Character::open(file,options);
    checkMorphModel(*direct,*direct->library());
    const auto exact=direct->motionBytes();
    options.motionLimitBytes=exact;
    const auto staged=cc::Character::createProject(file,f.root/"Dedicated",options);
    checkMorphModel(*staged,*staged->library());
    const auto cold=cc::Character::openEditable(f.root/"Dedicated"/"Game.library.json",exact);
    checkMorphModel(*cold,*cold->library());
    options.motionLimitBytes=exact-1;
    reject([&]{cc::Character::open(file,options);});
    const auto dropped=cc::Character::fromLibrary(cc::createProject(file,f.directory,f.options));
    check(dropped && dropped->skeletonDigest()==direct->skeletonDigest() && dropped->motionBytes()==exact,
          "Dedicated and ordinary morph import differ");
    checkMorphModel(*dropped,*dropped->library());
    {
        cosmic::scene::Session session(cosmic::scene::Document::load(f.scene));
        const auto& objects=session.document().objects;
        const auto object=std::ranges::find_if(objects,[](const auto& item) {
            return item.mesh && item.mesh->asset==1;
        });
        check(object!=objects.end(),"Missing animated object in collision test");
        const auto root=session.world().find(object->transform.id);
        const auto frame=session.world().matrices()[root.slot];
        CosmicCollisionStream output{};
        const auto bake=[&](ca::Time time) {
            cosmic::managed::collisionGeometry(session,root,false,*dropped->library(),dropped.get(),frame,time,output);
        };
        bake({0,1});
        check(output.verticesWritten==16 && output.indicesWritten==18 && output.rangesWritten==1,
              "Wrong shape collision sizing pass");
        std::array<CosmicVector3,16> vertices{};
        std::array<uint32_t,18> indices{};
        CosmicCollisionRange range{};
        output={vertices.data(),indices.data(),&range,16,18,1};
        const auto corner=[&] {
            const auto v=vertices[indices[8]];
            return glm::vec4(v.x,v.y,v.z,1);
        };
        bake({0,1});
        close(corner(),{3.5f,2,1.5f,1});
        bake({});
        close(corner(),{3.5f,2,-1,1});
    }
    const auto folder=f.root/"Packed";
    direct->saveNew(folder);
    const auto packed=cc::Character::openPacked(folder,exact);
    checkMorphModel(*packed,*packed->library());
    const auto motion=folder/"Motion.crig";
    const auto model=f.root/"Stream.cpack",index=f.root/"Stream.cindex";
    cc::StreamPack::saveNew(*direct->library(),model,index);
    auto stream=cc::StreamPack::open(model,index,64ull<<20);
    const auto indexed=cc::CharacterMotion::openIndexed(stream,motion,exact);
    checkMorphModel(*indexed,*packed->library());
    {
        const auto level=stream.prepare(cosmic::scene::Document::load(f.scene));
        const auto selected=level->meshes();
        check(selected.size()==2 && selected.front().id==1 &&
              indexed->estimate(selected,level->usage().residentBytes,2).vertices==64,
              "Indexed animation selection lost shape geometry");
        const auto page=indexed->bindMorph(selected.front());
        check(page.data==selected.front().data && page.origin.inputs==packed->library()->mesh(1)->origin.inputs,
              "Retained animation binding lost the immutable indexed page");
        ca::Pose sample(indexed->rig());
        sample.sample({0,1});
        for (auto* mesh:{&page,&selected.front()}) {
            const auto box=indexed->partBounds(*mesh,indexed->parts().front(),sample.palette(),{},sample.weights());
            close(glm::vec4(box.upper,1),{3.5f,2,1.5f,1});
        }
        auto stale=selected.front();
        auto changed=std::make_shared<cc::Geometry>(*stale.data);
        changed->vertices[1].position.x+=1;
        stale.data=std::move(changed);
        reject([&]{indexed->bindMorph(stale);});
        reject([&]{indexed->partBounds(stale,indexed->parts().front(),sample.palette());});
        std::vector<glm::vec3> coordinates(16);
        reject([&]{indexed->morphPositions(stale,{},coordinates);});
    }
    reject([&]{cc::CharacterMotion::openIndexed(stream,motion,exact-1);});
    check(packed->motionBytes()==exact && indexed->motionBytes()==exact &&
          indexed->skeletonDigest()==direct->skeletonDigest() && packed->clipDigest(0)==direct->clipDigest(0) &&
          indexed->sourceClipDigest(1)==direct->clipDigest(1),"Motion identity or budget drift on reload");
    packed->saveNew(f.root/"Repacked");
    check(read(motion)==read(f.root/"Repacked"/"Motion.crig"),"Morph pack changed during a round trip");
    const auto body=read(motion);
    check(body[7]==8,"Animated morphs did not opt into their versioned motion format");
    const auto invalid=[&](size_t offset,uint32_t expected,uint32_t replacement) {
        std::string wrong=body.substr(0,body.size()-32);
        check(offset+4<=wrong.size() && !std::memcmp(wrong.data()+offset,&expected,4),
              "Incorrect morph pack test offset");
        std::memcpy(wrong.data()+offset,&replacement,4);
        const auto digest=cc::Digest::compute(wrong);
        wrong.append(reinterpret_cast<const char*>(digest.bytes.data()),digest.bytes.size());
        write(motion,wrong);
        reject([&]{ cc::Character::openPacked(folder); });
        reject([&]{ cc::CharacterMotion::openIndexed(stream,motion,64ull<<20); });
    };
    // Both readers must reject malformed ranges even with a valid file
    // checksum. Calculate offsets from the dimensions of this fixture.
    const auto offsets=56+28*direct->parts().size()+16;
    const auto rest=offsets+4+4*direct->rig().morphs().offsets.size();
    const auto order=rest+4+4*direct->rig().morphs().rest.size();
    const auto shape=order+4+4*direct->rig().morphs().targetOrder.size()+4;
    const auto sections=shape+148;
    const auto attr=sections+32; // First section empty. Second has position deltas first.
    const auto delta=attr+32+4*3*sizeof(float);
    invalid(52,0,1);                      // A single group has no composition root.
    invalid(offsets+4,0,1);               // Omitted initial target.
    invalid(offsets+8,5,11);              // Decreasing weight offsets.
    invalid(rest,10,9);                   // Incorrect rest width.
    invalid(rest+4,0xbf000000,0x7fc00000);// Non-finite rest weight.
    invalid(rest+4,0xbf000000,0);         // Finite but stale default pose.
    invalid(48,4,0);                      // Missing order-map flag.
    invalid(order,10,9);                  // Wrong number of slots.
    invalid(order+4,0,1);                 // Duplicate target.
    invalid(order+4,0,5);                 // Target belongs to another node.
    invalid(order+16,4,3);                // Reordered target data.
    invalid(shape,1,2);                   // Wrong mesh.
    invalid(shape+8,1,UINT32_MAX);        // Invalid UV stride.
    invalid(shape+12,3,8);                // Unknown flags.
    invalid(sections,6,3);                // Section gap.
    invalid(sections+4,6,3);              // Stale section indices.
    invalid(sections+8,1,2);              // Invalid flat-shading flag.
    invalid(attr,0,7);                    // Unknown attribute.
    invalid(attr+24,12,UINT32_MAX);       // Invalid base length.
    invalid(attr+28,0xbf000000,0x7f800000);
    invalid(delta,0,5);                   // Unknown target slot.
    invalid(delta+4,1,4);                 // Non-canonical sparse encoding.
    invalid(delta+8,2,4);                 // Sparse index outside this section.
    invalid(delta+12,3,2);                // Missing component.
    invalid(delta+24,0x40000000,0x7fc00000);
    invalid(delta+24,0x40000000,0x3f800000); // Valid finite displacement for a different object.
    invalid(delta+28,4,0);                // Duplicate target.
    write(motion,body);

    options.motionLimitBytes=64ull<<20;
    options.node=1;
    const auto selected=cc::Character::open(file,options);
    check(selected->parts().size()==1 && selected->node()==1 && selected->rigNode()==0 &&
          selected->rig().morphs().rest.size()==5 && selected->rig().clips().size()==2,
          "Explicit rigid extraction retained another placement's channels");
    close(glm::vec4(selected->bounds({1,2}).upper,1),{-3.5f,2,2,1});
    options.node.reset();
    const auto altered=[&](std::string descriptor,std::string binary) {
        write(file,glb(descriptor,binary));
        return cc::Character::open(file,options);
    };
    for (const auto& descriptor:{
             change(json,R"("normalized":true)",R"("normalized":false)"),
             change(json,R"("count":10)",R"("count":9)"),
             change(json,R"("targets":[{"POSITION":16},{},{},{},)",R"("targets":[{"POSITION":16},{},{},)"),
             change(json,R"("weights":[-0.5,0,0.5,-1,0])",R"("weights":[-0.5,0,0.5,-1])")})
        reject([&]{altered(descriptor,bytes);});
    const auto renamed=altered(change(json,"Corner","Different"),bytes);
    const auto replaced=altered(change(json,"-0.5,0,0.5,-1,0","-0.5,1,0.5,-1,0"),bytes);
    for (const auto& candidate:{renamed,replaced}) {
        check(candidate->skeletonDigest()!=direct->skeletonDigest(),"Changed target identity was not detected");
        reject([&]{direct->requirePlaybackLayout(*candidate);});
        std::vector<glm::vec3> coordinates(16);
        reject([&]{indexed->morphPositions(*candidate->library()->mesh(1),{},coordinates);});
    }
    std::string sequence;
    for (auto v:{0.f,5.f,0.f,0.f,0.f,2.f,3.f}) append(sequence,v);
    auto revised=sequence;
    const float updated=6.f;
    std::memcpy(revised.data()+4,&updated,4);
    const auto rekeyed=altered(json,change(bytes,sequence,revised));
    check(direct->skeletonDigest()==rekeyed->skeletonDigest() && direct->clipDigest(0)!=rekeyed->clipDigest(0),
          "Changing only a morph key did not update its clip identity");
    reject([&]{direct->requirePlaybackLayout(*rekeyed);});
    const float nan=std::numeric_limits<float>::quiet_NaN();
    std::memcpy(revised.data()+4,&nan,4);
    reject([&]{altered(json,change(bytes,sequence,revised));});
    write(file,glb(json,bytes));
    std::cout<<"Animated morphs retained sparse curves, flat and authored frames, UVs, colors and full/indexed packs\n";
}

// Two quads share a smoothing group across a material seam. Their
// triangulation diagonals cannot supply the source face normals.
void polygonMorphs() {
    Fixture f;
    std::string binary=exampleBytes().substr(0,60);
    for (auto active:{4u,2u,3u})
        for (uint32_t i=0;i<4;++i) {
            append(binary,0.f);
            append(binary,0.f);
            append(binary,active==4 ? 1.f : active==i ? (i==2 ? 1.f : -1.f) : 0.f);
        }
    for (auto v:{0.f,2.f,0.f,2.f}) append(binary,v);
    for (uint32_t i=0;i<8;++i) {
        append(binary,i|(i%4==3 ? 0x80000000u : 0u));
        append(binary,i==4 ? 0u : i);
    }
    check(binary.size()==284,"Unexpected smoothing fixture dimensions");
    const std::string motion=R"("animations":[{"name":"Shape","samplers":[{"input":5,"output":6}],
      "channels":[{"sampler":0,"target":{"node":0,"path":"weights"}}]}],)";
    const std::string first=R"({"material":0,"indices":1,"attributes":{"POSITION":0,"NORMAL":2},"targets":[{"POSITION":3}]})";
    const std::string second=R"({"material":1,"indices":1,"attributes":{"POSITION":0,"NORMAL":2},"targets":[{"POSITION":4}]})";
    const auto json=R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],
      "extensionsRequired":["COSMIC_morph_normals"],"extensionsUsed":["COSMIC_morph_normals"],
      "nodes":[{"mesh":0}],"meshes":[{"name":"Folds","weights":[0.5],
        "extensions":{"COSMIC_morph_normals":{"bufferView":7}},"primitives":[)"+first+","+second+R"(]}],
      "materials":[{"name":"Front"},{"name":"Back"}],)"+motion+R"(
      "buffers":[{"byteLength":284}],
      "bufferViews":[{"buffer":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":12},
         {"buffer":0,"byteOffset":60,"byteLength":48},{"buffer":0,"byteOffset":108,"byteLength":48},
         {"buffer":0,"byteOffset":156,"byteLength":48},{"buffer":0,"byteOffset":204,"byteLength":8},
         {"buffer":0,"byteOffset":212,"byteLength":8},{"buffer":0,"byteOffset":220,"byteLength":64}],
      "accessors":[{"bufferView":0,"componentType":5126,"type":"VEC3","count":4,"min":[-0.5,0,0],"max":[0.5,2,0]},
         {"bufferView":1,"componentType":5123,"type":"SCALAR","count":6},
         {"bufferView":2,"componentType":5126,"type":"VEC3","count":4},
         {"bufferView":3,"componentType":5126,"type":"VEC3","count":4,"min":[0,0,0],"max":[0,0,1]},
         {"bufferView":4,"componentType":5126,"type":"VEC3","count":4,"min":[0,0,-1],"max":[0,0,0]},
         {"bufferView":5,"componentType":5126,"type":"SCALAR","count":2,"min":[0],"max":[2]},
         {"bufferView":6,"componentType":5126,"type":"SCALAR","count":2}]})";
    const auto file=f.root/"Polygon.glb";
    const auto checkPose=[](std::span<const cosmic::Vertex> v,float w) {
        const auto shape=[&](size_t i,float y) {
            close(glm::vec4(v[i].normal,0),glm::normalize(glm::vec4(-2*w,y,4,0)));
        };
        shape(0,0); shape(4,0);
        for (size_t i=1;i<=3;++i) { shape(i,-w); shape(i+4,w); }
    };
    write(file,glb(change(json,motion,""),binary));
    const auto still=cc::createProject(file,f.root/"Static",f.options);
    checkPose(still->mesh(1)->data->vertices,.5f);
    write(file,glb(json,binary));
    const auto live=cc::Character::fromLibrary(cc::createProject(file,f.directory,f.options));
    check(bool(live),"Smoothing metadata lost animated controls");
    const auto test=[&](const cc::CharacterMotion& animation,const cc::Mesh& mesh) {
        check(animation.morphNormalCount(1)==7,"Missing smoothing group");
        checkPose(mesh.data->vertices,.5f);
        ca::Pose sample(animation.rig());
        std::array<cosmic::Vertex,8> vertices;
        std::array<glm::dvec3,7> sums;
        for (auto time:{.125f,.75f,1.f,1.8f,2.f}) {
            sample.sample({0,time});
            animation.morph(mesh,sample.weights(),{vertices,{},{},{},sums});
            checkPose(vertices,time);
        }
        reject([&]{ animation.morph(mesh,sample.weights(),{vertices,{},{},{},std::span(sums).first(6)}); });
    };
    test(*live,*live->library()->mesh(1));
    const auto folder=f.root/"Packed";
    live->saveNew(folder);
    const auto exact=live->motionBytes();
    const auto cooked=cc::Character::openPacked(folder,exact);
    test(*cooked,*cooked->library()->mesh(1));
    reject([&]{cc::Character::openPacked(folder,exact-1);});
    const auto model=f.root/"Stream.cpack",index=f.root/"Stream.cindex";
    cc::StreamPack::saveNew(*live->library(),model,index);
    auto stream=cc::StreamPack::open(model,index,64ull<<20);
    auto indexed=cc::CharacterMotion::openIndexed(stream,folder/"Motion.crig",exact);
    const auto level=stream.prepare(cosmic::scene::Document::load(f.scene));
    test(*indexed,indexed->bindMorph(level->meshes().front()));
    write(f.source/file.filename(),glb(change(json,first+","+second,second+","+first),binary));
    const auto reordered=cc::Character::openEditable(f.recipe,exact);
    test(*reordered,*reordered->library()->mesh(1));
    const auto invalid=[&](size_t entry,uint32_t value) {
        auto wrong=binary;
        std::memcpy(wrong.data()+220+4*entry,&value,4);
        write(file,glb(json,wrong));
        reject([&]{ cc::Character::open(file); });
    };
    invalid(1,1);       // Forward group owner.
    invalid(2,0);       // Duplicate source vertex.
    invalid(3,8);       // Out-of-range normal owner.
    invalid(11,4);      // Owner points at an alias.
    invalid(14,7);      // Unterminated final face.
    auto crossed=binary;
    for (size_t j=0;j<8;++j) std::swap(crossed[220+2*8+j],crossed[220+5*8+j]);
    write(file,glb(json,crossed));
    reject([&]{ cc::Character::open(file); });
    for (const auto& descriptor:{
             change(json,R"("extensionsRequired":["COSMIC_morph_normals"],)",""),
             change(json,R"("byteLength":64)",R"("byteLength":56)"),
             change(json,R"("POSITION":3)",R"("POSITION":3,"NORMAL":2)"),
             change(json,R"(,"NORMAL":2)","")}) {
        write(file,glb(descriptor,binary));
        reject([&]{ cc::Character::open(file); });
    }
    std::cout<<"Cross-material polygon normals survived authored rest, animation, reordered sections and packs\n";
}

// The private intermediate used for weighted FBX curves carries exact
// evaluation data in addition to the two scalar boundary samples. A Next
// segment cannot be reconstructed by linearly blending the endpoints.
void authoredMorphCurves() {
    Fixture f;
    ca::WeightClip clip{.start=2,.end=4,.ticksPerSecond=24};
    auto& driver=clip.drivers.emplace_back();
    driver.thresholds={1};
    auto& layer=driver.layers.emplace_back();
    layer.value.keys={{2,0,ca::CurveMode::Next},{3,1.5},{4,-.5}};
    const auto curves=ca::encodeWeightCurves(clip);
    auto binary=exampleBytes();
    append(binary,0.f);
    append(binary,-.5f);
    const auto encoded=[](const auto& blob) {
        return std::string(reinterpret_cast<const char*>(blob.data()),blob.size());
    };
    const auto payload=encoded(curves);
    binary+=payload;
    auto json=change(pivotModel(),R"("asset":)",R"("extensionsRequired":["COSMIC_morph_curves"],
              "extensionsUsed":["COSMIC_morph_curves"],"asset":)");
    json=change(json,R"("indices":1,"material":0)",R"("targets":[{"POSITION":8}],"indices":1,"material":0)");
    json=change(json,R"("byteLength":396)",R"("byteLength":)"+std::to_string(binary.size()));
    json=change(json,R"("byteOffset":384,"byteLength":12}])",R"("byteOffset":384,"byteLength":12},
               {"buffer":0,"byteOffset":396,"byteLength":8},
               {"buffer":0,"byteOffset":404,"byteLength":)"+std::to_string(curves.size())+"}]");
    json=change(json,R"("values":{"bufferView":10}}}])",R"("values":{"bufferView":10}}},
               {"bufferView":11,"componentType":5126,"type":"SCALAR","count":2}])");
    json=change(json,R"({"input":5,"output":10})",R"({"input":5,"output":11})");
    json=change(json,R"("node":2,"path":"translation"}}]}],)",
                     R"("node":0,"path":"weights"},"extensions":{"COSMIC_morph_curves":{"bufferView":12}}}]}],)");
    const auto source=f.root/"Weighted.glb";
    write(source,glb(json,binary));
    const auto imported=cc::Character::fromLibrary(cc::createProject(source,f.directory,f.options));
    check(bool(imported),"Weight curves lost actor identity");
    const auto sample=[&](const cc::CharacterMotion& motion) {
        const auto& channel=motion.rig().clips()[1].channels[0];
        check(channel.interpolation==ca::Interpolation::WeightCurves && channel.curves==curves &&
              channel.values.empty() && channel.times==std::vector<float>{0,2},
              "Imported curves were resampled or dropped");
        ca::Pose pose(motion.rig());
        pose.sample({1,.25});
        check(pose.weights().size()==1 && pose.weights()[0]==1.5f,"Held-next FBX curve became linear");
        pose.sample({1,1.5});
        check(pose.weights()[0]==.5f,"Authored linear interval was not preserved");
    };
    sample(*imported);
    const auto exact=imported->motionBytes();
    sample(*cc::Character::openEditable(f.recipe,exact));
    reject([&]{cc::Character::openEditable(f.recipe,exact-1);});
    const auto folder=f.root/"Packed";
    imported->saveNew(folder);
    const auto packed=cc::Character::openPacked(folder,exact);
    sample(*packed);
    const auto motion=folder/"Motion.crig";
    const auto model=f.root/"Stream.cpack",index=f.root/"Stream.cindex";
    cc::StreamPack::saveNew(*imported->library(),model,index);
    auto stream=cc::StreamPack::open(model,index,64ull<<20);
    const auto indexed=cc::CharacterMotion::openIndexed(stream,motion,exact);
    sample(*indexed);
    check(indexed->motionBytes()==exact && packed->motionBytes()==exact &&
          imported->clipDigest(1)==indexed->clipDigest(1),"Packed curve identity or memory accounting changed");
    reject([&]{cc::CharacterMotion::openIndexed(stream,motion,exact-1);});
    auto wrong=read(motion);
    const auto offset=wrong.find(payload);
    check(offset!=std::string::npos,"Curve metadata absent in pack");
    wrong[offset]^=1;
    wrong.resize(wrong.size()-32);
    const auto checksum=cc::Digest::compute(wrong);
    wrong.append(reinterpret_cast<const char*>(checksum.bytes.data()),checksum.bytes.size());
    write(motion,wrong);
    reject([&]{cc::Character::openPacked(folder,exact);});
    reject([&]{cc::CharacterMotion::openIndexed(stream,motion,exact);});
    for (const auto& descriptor:{
             change(json,R"("extensionsUsed":["COSMIC_morph_curves"],)",""),
             change(json,R"("extensionsRequired":["COSMIC_morph_curves"],)",""),
             change(json,R"("extensionsUsed":["COSMIC_morph_curves"])",
                         R"("extensionsUsed":["COSMIC_morph_curves","COSMIC_morph_curves"])"),
             change(json,R"("bufferView":12)",R"("bufferView":11)"),
             change(json,R"("bufferView":12)",R"("bufferView":13)"),
             change(json,R"("bufferView":12)",R"("bufferView":12,"extra":1)"),
             change(json,R"("output":11)",R"("output":11,"interpolation":"STEP")")}) {
        write(source,glb(descriptor,binary));
        reject([&]{cc::Character::open(source);});
    }
    auto mismatched=binary;
    const float bad=1;
    std::memcpy(mismatched.data()+396,&bad,4);
    write(source,glb(json,mismatched));
    reject([&]{cc::Character::open(source);});
    layer.value.keys[1].value=.75;
    write(source,glb(json,change(binary,payload,encoded(ca::encodeWeightCurves(clip)))));
    const auto revised=cc::Character::open(source);
    check(revised->skeletonDigest()==imported->skeletonDigest() && revised->clipDigest(1)!=imported->clipDigest(1),
          "A curve edit with the same boundary keys did not change clip identity");
    reject([&]{imported->requirePlaybackLayout(*revised);});
    // Two FBX drivers in either declaration order. The first one has a
    // genuine intermediate pose, so hashing only its boundary keys or one
    // driver per target would identify different motion.
    const auto grouped=[&](bool reverse,bool retarget) {
        auto animation=clip;
        animation.drivers[0].thresholds={.25,1};
        auto& other=animation.drivers.emplace_back();
        other.thresholds={1};
        other.layers.emplace_back().value.keys={{2,.2},{3,-.25},{4,1}};
        if (reverse) std::ranges::reverse(animation.drivers);
        const auto blob=ca::encodeWeightCurves(animation);
        auto data=exampleBytes();
        for (auto time:{0.,2.}) {
            std::array<float,3> weights{};
            ca::sampleWeightCurves(blob,time,weights);
            for (float v:weights) append(data,v);
        }
        data+=encoded(blob);
        const bool flip=reverse!=retarget;
        auto descriptor=change(json,R"("name":"Banner")",flip ?
            R"("name":"Banner","extras":{"targetNames":["Z","A","B"]})" :
            R"("name":"Banner","extras":{"targetNames":["A","B","Z"]})");
        descriptor=change(descriptor,R"("targets":[{"POSITION":8}])",flip ?
            R"("targets":[{},{"POSITION":8},{"POSITION":0}])" :
            R"("targets":[{"POSITION":8},{"POSITION":0},{}])");
        descriptor=change(descriptor,R"("byteLength":)"+std::to_string(binary.size()),
                                         R"("byteLength":)"+std::to_string(data.size()));
        descriptor=change(descriptor,R"("byteOffset":396,"byteLength":8)",R"("byteOffset":396,"byteLength":24)");
        descriptor=change(descriptor,R"("byteOffset":404,"byteLength":)"+std::to_string(curves.size()),
                                         R"("byteOffset":420,"byteLength":)"+std::to_string(blob.size()));
        descriptor=change(descriptor,R"("bufferView":11,"componentType":5126,"type":"SCALAR","count":2)",
                                         R"("bufferView":11,"componentType":5126,"type":"SCALAR","count":6)");
        write(source,glb(descriptor,data));
        return cc::Character::open(source);
    };
    const auto abc=grouped(false,false),cab=grouped(true,false),wrongNames=grouped(false,true);
    check(abc->skeletonDigest()==cab->skeletonDigest() && abc->clipDigest(1)==cab->clipDigest(1) &&
          abc->clipDigest(1)!=wrongNames->clipDigest(1),"Driver order or target binding changed action identity");
    // Hot replacement cannot redirect an existing in-memory pose. The
    // save path uses name order, while sampling still uses authored slots.
    reject([&]{abc->requirePlaybackLayout(*cab);});
    const auto reordered=f.root/"Named";
    cab->saveNew(reordered);
    const auto cold=cc::Character::openPacked(reordered);
    check(cold->skeletonDigest()==abc->skeletonDigest() && cold->clipDigest(1)==abc->clipDigest(1),
          "A reordered named driver changed identity after cooking");
    ca::Pose a(abc->rig()),b(cold->rig());
    for (uint32_t t=0;t<=240;++t) {
        a.sample({1,t/120.});
        b.sample({1,t/120.});
        for (size_t i=0;i<3;++i)
            check(a.weights()[i]==b.weights()[(i+1)%3],"An in-between weight moved to the wrong target");
    }
    std::cout<<"Authored weight curves retained discontinuities, identity, exact budgets and full/indexed packs\n";
}

void interruptedTransform(const cc::CharacterMotion& motion) {
    // Managed CharacterFrame and FrozenMorphPose have these exact field
    // offsets. A frozen mixed transform and weight track must borrow both
    // arrays, even when the actor came from an indexed page.
    static_assert(offsetof(cc::CharacterFrame,flags)==40 && offsetof(cc::CharacterFrame,frozen)==48 &&
                  offsetof(cc::CharacterFrame,edits)==56 && offsetof(cc::CharacterFrame,frozenCount)==64 &&
                  offsetof(cc::CharacterFrame,editCount)==68 && offsetof(cc::FrozenMorphPose,weights)==8 &&
                  offsetof(cc::FrozenMorphPose,nodes)==16 && offsetof(cc::FrozenMorphPose,count)==20);
    const auto& rig=motion.rig();
    ca::Pose pose(rig);
    std::vector<ca::Local> locals(rig.nodes().size());
    std::vector<float> weights(rig.morphs().rest.size());
    pose.sample({0,.125},{0,.5},.5f,{},locals,weights);
    const auto initial=std::vector<glm::mat4>(pose.models().begin(),pose.models().end());
    const auto sampled=weights;
    cc::CharacterFrame frame{};
    frame.frozenCount=uint32_t(locals.size());
    frame.frozen=locals.data();
    cc::FrozenMorphPose snapshot{locals.data(),weights.data(),frame.frozenCount,uint32_t(weights.size())};
    if (!weights.empty()) {
        frame.flags=4;
        frame.frozen=&snapshot;
    }
    pose.sample({0,2});
    pose.sample({},{0,2},0,frame.layers(rig));
    check(std::ranges::equal(pose.models(),initial) && std::ranges::equal(pose.weights(),sampled),
          "Frozen shape and transform were not restored together");
    // A second interruption uses the same pinned arrays for input and
    // capture. No borrowed component may be overwritten during sampling.
    pose.sample({},{0,2},.5f,frame.layers(rig),locals,weights);
    check(weights.empty() || (weights.size()==1 && weights[0]==1.15625f),
          "Retargeting a frozen shape changed its scalar weights");
    auto invalid=[&](auto change) {
        auto wrong=frame;
        auto detail=snapshot;
        if (!weights.empty()) wrong.frozen=&detail;
        change(wrong,detail);
        reject([&]{(void)wrong.layers(rig);});
    };
    invalid([](auto& item,auto&){item.flags^=4;});
    invalid([](auto& item,auto&){item.flags|=8;});
    invalid([](auto& item,auto&){item.frozen=nullptr;});
    invalid([](auto& item,auto&){++item.frozenCount;});
    invalid([](auto& item,auto&){++item.editCount;});
    if (!weights.empty()) {
        invalid([](auto&,auto& detail){detail.locals=nullptr;});
        invalid([](auto&,auto& detail){detail.weights=nullptr;});
        invalid([](auto&,auto& detail){++detail.nodes;});
        invalid([](auto&,auto& detail){++detail.count;});
    }
}

void authoredTransforms() {
    for (bool morph:{false,true}) {
        Fixture f;
        const auto [json,binary]=transformModel(morph);
        const auto source=f.root/"Pivot curves.glb";
        write(source,glb(json,binary));
        const auto actor=cc::Character::fromLibrary(cc::createProject(source,f.directory,f.options));
        check(actor && actor->hasMorphs(1)==morph,"Wrong transform actor shape selection");
        const auto sample=[&](const cc::CharacterMotion& motion,const cc::Mesh& mesh) {
            interruptedTransform(motion);
            check(motion.rig().clips().size()==1 && motion.rig().clips()[0].channels.size()==(morph ? 2 : 1),
                  "Unexpected authored transform track count");
            const auto& channel=motion.rig().clips()[0].channels[0];
            check(channel.interpolation==ca::Interpolation::TransformCurves && channel.values.empty() &&
                  !channel.curves.empty() && channel.times==std::vector<float>{0,2},
                  "Transform curve became an ordinary translation channel");
            ca::Pose pose(motion.rig());
            for (float time:{0.f,.125f,.75f,1.f,1.99f,2.f}) {
                pose.sample({0,time});
                const auto box=motion.partBounds(mesh,motion.parts()[0],pose.palette(),{},pose.weights());
                const float y=time==0 ? 0.f : time==2.f ? 4.f : 1.5f;
                close(glm::vec4(box.upper,1),{.5f,2+y,morph ? time : 0.f,1});
            }
        };
        sample(*actor,*actor->library()->mesh(1));
        const auto exact=actor->motionBytes();
        const auto fresh=cc::Character::openEditable(f.recipe,exact);
        sample(*fresh,*fresh->library()->mesh(1));
        reject([&]{cc::Character::openEditable(f.recipe,exact-1);});
        const auto folder=f.root/"Packed";
        actor->saveNew(folder);
        const auto packed=cc::Character::openPacked(folder,exact);
        sample(*packed,*packed->library()->mesh(1));
        reject([&]{cc::Character::openPacked(folder,exact-1);});
        const auto motion=folder/"Motion.crig";
        const auto model=f.root/"Stream.cpack",index=f.root/"Stream.cindex";
        cc::StreamPack::saveNew(*actor->library(),model,index);
        const auto stream=cc::StreamPack::open(model,index,64ull<<20);
        const auto indexed=cc::CharacterMotion::openIndexed(stream,motion,exact);
        const auto pages=stream.prepare(cosmic::scene::Document::load(f.scene));
        sample(*indexed,pages->meshes().front());
        check(indexed->motionBytes()==exact && packed->motionBytes()==exact &&
              indexed->clipDigest(0)==actor->clipDigest(0),"Transform curve identity or charge drift");
        const auto before=read(motion);
        check(before[7]==9 && before[48]==(morph ? 6 : 0),"Wrong transform pack marker or flags");
        const auto damaged=[&](size_t byte,char value,bool legacy=false) {
            auto body=before.substr(0,before.size()-32);
            check(byte<body.size(),"Bad transform damage offset");
            body[byte]=value;
            if (legacy) body[48]=0;
            const auto checksum=cc::Digest::compute(body);
            body.append(reinterpret_cast<const char*>(checksum.bytes.data()),checksum.bytes.size());
            write(motion,body);
            reject([&]{cc::Character::openPacked(folder);});
            reject([&]{cc::CharacterMotion::openIndexed(stream,motion,64ull<<20);});
        };
        damaged(7,morph ? 8 : 7,true);
        damaged(48,morph ? 0 : 2);
        damaged(48,4);
        const auto offset=before.find(binary.substr(396));
        check(offset!=std::string::npos,"Transform curve body lost");
        damaged(offset,char(before[offset]^1));
        damaged(offset-20,char(ca::Interpolation::WeightCurves));
        damaged(offset-24,char(ca::Property::Rotation));
        write(motion,before);
        const auto [updated,bytes]=transformModel(morph,2.25);
        write(source,glb(updated,bytes));
        const auto edited=cc::Character::open(source);
        check(edited->skeletonDigest()==actor->skeletonDigest() && edited->clipDigest(0)!=actor->clipDigest(0),
              "Changing an interior transform key did not update clip identity");
        reject([&]{actor->requirePlaybackLayout(*edited);});
        if (!morph) {
            auto conflict=change(json,R"({"input":5,"output":10})",R"({"input":5,"output":10},{"input":5,"output":6})");
            conflict=change(conflict,R"("bufferView":11}}}])",R"("bufferView":11}}},
                  {"sampler":1,"target":{"node":1,"path":"rotation"}}])");
            write(source,glb(conflict,binary));
            reject([&]{cc::Character::open(source);});
        }
        auto wrong=binary;
        const float mismatch=1;
        std::memcpy(wrong.data()+384,&mismatch,4);
        write(source,glb(json,wrong));
        reject([&]{cc::Character::open(source);});
        write(source,glb(change(json,R"("extensionsRequired":["COSMIC_transform_curves"],)",""),binary));
        reject([&]{cc::Character::open(source);});
    }
    std::cout<<"Authored TRS curves passed standalone, shared-weight, version, clip and budget checks\n";
}

// A dormant target is part of the selected model, even when its streams
// live outside a GLB. Turning on that pose later must work from the copy.
void dormantMorphs() {
    Fixture f;
    const auto source=f.root/"Shape.glb";
    const auto bytes=exampleBytes();
    auto json=change(exampleJson(),R"("indices":1,"material":0)",
        R"("targets":[{"POSITION":11}],"indices":1,"material":0)");
    json=change(json,R"("byteLength":396}])",R"("byteLength":396},
        {"uri":"Base.bin","byteLength":48},{"uri":"Corners.bin","byteLength":1},
        {"uri":"Deltas.bin","byteLength":12}])");
    json=change(json,R"("byteOffset":384,"byteLength":12}])",R"("byteOffset":384,"byteLength":12},
        {"buffer":1,"byteLength":48},{"buffer":2,"byteLength":1},{"buffer":3,"byteLength":12}])");
    json=change(json,R"("values":{"bufferView":10}}}])",R"("values":{"bufferView":10}}},
        {"bufferView":11,"componentType":5126,"type":"VEC3","count":4,"min":[0,0,1],"max":[0,0,2],
         "sparse":{"count":1,"indices":{"bufferView":12,"componentType":5121},"values":{"bufferView":13}}}])");
    write(source,glb(json,bytes));
    const auto base=bytes.substr(308,48);
    const std::string indices(1,'\2');
    std::string delta;
    for (float v:{0.f,0.f,2.f}) append(delta,v);
    write(f.root/"Base.bin",base);
    write(f.root/"Corners.bin",indices);
    write(f.root/"Deltas.bin",delta);
    const auto dormant=cc::Character::fromLibrary(cc::createProject(source,f.directory,f.options));
    check(dormant && dormant->bounds().upper.z==0 && fs::exists(f.source/"Base.bin") &&
          fs::exists(f.source/"Corners.bin") && fs::exists(f.source/"Deltas.bin"),
          "Omitted morph weights dropped a selected target's external buffers");
    check(read(f.source/"Base.bin")==base && read(f.source/"Corners.bin")==indices &&
          read(f.source/"Deltas.bin")==delta,"A dormant target changed during project creation");
    const auto cold=cc::Character::openEditable(f.recipe,dormant->motionBytes());
    check(cold->library()->digest()==dormant->library()->digest(),"Dormant morph dependencies changed on reopen");
    json=change(json,R"("name":"Banner")",R"("name":"Banner","weights":[0.5])");
    const auto zero=change(json,R"("name":"Leaf")",R"("name":"Leaf","weights":[0])");
    write(source,glb(zero,bytes));
    const auto standalone=f.root/"Actor";
    const auto actor=cc::Character::createProject(source,standalone);
    check(actor->bounds().upper.z==0 && read(standalone/"Source"/"Deltas.bin")==delta,
          "A zero node override discarded external target data");
    write(f.source/source.filename(),glb(json,bytes));
    const auto changed=cc::Character::openEditable(f.recipe,cold->motionBytes(),2,{},cold->library());
    check(changed->bounds().lower.z==.5f && changed->bounds().upper.z==1 &&
          changed->bounds({0,2}).upper.z==2,"A copied dormant target failed to activate in bind space");
    cold->requirePlaybackLayout(*changed);
    std::cout<<"Omitted and zero-weight targets preserved external base, sparse index and value data\n";
}

// The same rigid mesh is placed under a moving hand and four different
// static nodes. Each node owns its weights, even when two poses coincide.
void rigidMorphs() {
    Fixture f;
    const auto source=f.root/"Ensemble.glb";
    const auto bytes=exampleBytes();
    auto json=change(castJson(),R"("name":"Post",)",R"("name":"Post","weights":[0.25],)");
    json=change(json,R"("NORMAL":8},"indices":1)",R"("NORMAL":8},"targets":[{"POSITION":0}],"indices":1)");
    json=change(json,R"("name":"Sword",)",R"("name":"Sword","weights":[0.125],)");
    json=change(json,R"("name":"Left",)",R"("name":"Left","weights":[-0.5],)");
    json=change(json,R"("children":[4,5,6])",R"("children":[4,5,6,12,13])");
    json=change(json,R"("name":"Other hand","translation":[0,1,0]}])",
        R"("name":"Other hand","translation":[0,1,0]},
           {"name":"Fixture","mesh":0,"weights":[0]},
           {"name":"Fixture","mesh":0,"weights":[0.25]}])");
    write(source,glb(json,bytes));
    auto& prefab=f.options.selection.model.emplace();
    prefab.id[0]=std::byte{1};
    prefab.project[0]=std::byte{2};
    prefab.name="Stage";
    const auto initial=cc::createProject(source,f.directory,f.options);
    const auto verify=[&](const cc::Library& value,float left) {
        check(value.meshes().size()==9 && value.mesh(4)->bounds.upper.y==2.25f &&
              value.mesh(5)->bounds.upper.y==left && value.mesh(6)->bounds.upper.y==2.5f &&
              value.mesh(7)->bounds.upper.y==2 && value.mesh(8)->bounds.upper.y==2.5f &&
              value.mesh(6)->data==value.mesh(8)->data && value.mesh(4)->data!=value.mesh(8)->data,
              "Per-instance rest poses lost overrides, defaults, aliasing or hand isolation");
    };
    verify(*initial,1);
    const auto cold=cc::Library::open(f.recipe);
    verify(*cold,1);
    cc::Loader loader(2);
    const auto model=loader.readModel(f.recipe,*cold,0);
    std::vector<uint64_t> ids;
    for (const auto& entry:model.objects()) if (entry.mesh) ids.push_back(entry.mesh->asset);
    // Prefabs enumerate the root actors before their children.
    check(ids==std::vector<uint64_t>({1,3,5,6,9,7,8,2,4}),
          "A repeated rest pose changed mesh assignment on model insertion");
    const auto reposed=change(json,R"("weights":[-0.5])",R"("weights":[0.25])");
    write(f.source/source.filename(),glb(reposed,bytes));
    const auto edited=cc::Library::open(f.recipe,cold);
    verify(*edited,2.5f);
    check(edited->mesh(5)->data==edited->mesh(6)->data,"Equivalent rigid poses failed to share geometry");
    const auto actor=cc::Character::fromLibrary(edited);
    cc::Character::fromLibrary(cold)->requirePlaybackLayout(*actor);
    actor->saveNew(f.root/"Poses");
    verify(*cc::Character::openPacked(f.root/"Poses")->library(),2.5f);
    std::cout<<"Rigid pose variants retained individual IDs, edited weights, shared geometry and a moving prop\n";
}

// A skeleton can declare a non-palette node above its joints. A tool
// parented to that pivot still has to inherit both playback and edits.
void skeletonAttachments() {
    namespace sc=cosmic::scene;
    Fixture f;
    const auto source=f.root/"Pivot.glb";
    const auto bytes=exampleBytes();
    auto json=change(stageJson(),"[1,2,3]","[1,3,7]");
    json=change(json,R"("scale":[1.2,0.65,1]}])",R"("scale":[1.2,0.65,1]},
           {"name":"Assembly","translation":[3,0,0],"children":[2,8]},
           {"name":"Tool","mesh":0,"translation":[0,1,0]}])");
    json=change(json,R"("skeleton":2)",R"("skeleton":7)");
    json=change(json,R"("node":2,"path":"translation"}}]}],)",R"("node":7,"path":"translation"}}]}],)");
    write(source,glb(json,bytes));
    const auto verify=[](const cc::Character& value) {
        check(value.parts().size()==2 && value.parts()[1].node==8 && value.parts()[1].parent==1,
              "A prop on an authored skeleton pivot lost its actor");
        close(glm::vec4(value.bounds({},{},2).upper,1),{3.5f,3,0,1});
        close(glm::vec4(value.bounds({1,1},{},2).upper,1),{.5f,5,0,1});
    };
    cc::CharacterOptions standalone;
    standalone.textureSize=16;
    verify(*cc::Character::open(source,standalone));
    const auto actor=cc::Character::fromLibrary(cc::createProject(source,f.directory,f.options));
    verify(*actor);
    auto doc=sc::Document::load(f.scene);
    const auto owner=std::ranges::find(doc.objects,"Leaf",&sc::Object::name);
    const auto tool=std::ranges::find(doc.objects,"Tool",&sc::Object::name);
    check(owner!=doc.objects.end() && tool!=doc.objects.end(),"Missing owner or prop in the scene");
    owner->scripts.push_back(90);
    check(tool->transform.parent==owner->transform.id &&
          cc::Character::requiredSlots(doc,owner->scripts,0,nullptr,actor->parts())==1,
          "A prop escaped its actor transform or started a separate pose");
    verify(*cc::Character::openEditable(f.recipe,actor->motionBytes()));
    actor->saveNew(f.root/"Pivot");
    verify(*cc::Character::openPacked(f.root/"Pivot",actor->motionBytes()));
    // Two independent actors sharing a broad scene root provide no
    // evidence that other children should follow either one's controller.
    auto shared=change(castJson(),"[1,2,3,7,8,9]","[1,7,8,12]");
    shared=change(shared,R"("name":"Other hand","translation":[0,1,0]}])",
        R"("name":"Other hand","translation":[0,1,0]},{"children":[2,3,9]}])");
    shared=change(shared,R"("skeleton":2)",R"("skeleton":12)");
    shared=change(shared,R"("skeleton":9)",R"("skeleton":12)");
    write(source,glb(shared,bytes));
    standalone.withScenery=true;
    const auto independent=cc::Character::open(source,standalone);
    check(independent->parts().size()==4 && !independent->parts()[2].parent &&
          independent->scenery()->objects.size()==5,"An ambiguous root joined actors or swallowed their scenery");
    std::cout<<"Explicit skeleton attachments retained motion, controller inheritance and independent scenery\n";
}

// Start with an ordinary one-part actor. Its original pack needs no part
// table. Appending a second source must charge that first row as well.
void mixedSources() {
    Fixture f;
    const auto actor=f.root/"First.glb",ensemble=f.root/"Second.glb";
    const auto bytes=exampleBytes();
    write(actor,glb(exampleJson(),bytes));
    auto still=castJson();
    const auto animations=still.find(R"("animations":)");
    const auto buffers=still.find(R"("buffers":)");
    check(animations<buffers && buffers!=std::string::npos,"Invalid still ensemble fixture");
    still.erase(animations,buffers-animations);
    write(ensemble,glb(still,bytes));
    const auto initial=cc::Character::fromLibrary(cc::createProject(actor,f.directory,f.options));
    check(initial && initial->parts().size()==1 && initial->parts()[0].mesh==1,
          "The first animated source lost its implicit part");
    cc::CharacterOptions options;
    options.withScenery=true;
    options.textureSize=16;
    const auto untimed=cc::Character::open(ensemble,options);
    check(untimed->rig().clips().empty() && untimed->parts().size()==4,"Invalid stationary cast");
    cc::Loader loader(2);
    cc::SourceSelection selection;
    auto& prefab=selection.model.emplace();
    prefab.id[0]=std::byte{1};
    prefab.project[0]=std::byte{2};
    prefab.name="Resting actors";
    const auto mount=f.root/"Cast";
    auto staged=loader.stageSource(f.recipe,initial->library(),ensemble,mount,selection);
    const auto composed=initial->withAddition(staged.library);
    const auto expected=initial->motionBytes()+untimed->motionBytes()+sizeof(cc::CharacterPart)+
                        sizeof(ca::Node)+2*sizeof(cc::CharacterSource);
    check(composed->motionBytes()==expected && composed->sources().size()==2 &&
          composed->parts().size()==5 && composed->sources()[1].firstClip==2 &&
          composed->sourceSkeletonDigest(1)==untimed->skeletonDigest(),
          "The assembly skipped an implicit part or assigned keys to the stationary source");
    check(staged.scene.objects.size()==8 && staged.scene.objects.back().mesh &&
          staged.scene.objects.back().mesh->asset==5,"The mixed assembly lost stationary scenery or a rigid attachment");
    const auto tooSmall=f.root/"Too small";
    reject([&]{ cc::Loader(1,expected-1).stageSource(f.recipe,initial->library(),ensemble,tooSmall,selection); });
    check(!fs::exists(tooSmall),"A rejected combination left source files staged");
    loader.verifyAddition(f.recipe,initial->library(),staged.library,mount);
    fs::rename(mount,f.directory/mount.filename());
    write(f.recipe,staged.recipe);
    auto reopened=cc::Character::openEditable(f.recipe,expected);
    check(reopened->motionBytes()==expected && loader.readModel(f.recipe,*reopened->library(),0).objects().size()==9,
          "The mixed placement changed across a cold reopen");
    reopened->saveNew(f.root/"Still");
    const auto packed=cc::Character::openPacked(f.root/"Still",expected);
    check(packed->sources()[1].firstClip==packed->rig().clips().size() &&
          packed->sourceSkeletonDigest(1)==untimed->skeletonDigest(),"A clipless skin lost its source boundary");
    const auto moved=change(still,R"("name":"Sword")",R"("name":"Lantern")");
    write(f.directory/mount.filename()/ensemble.filename(),glb(moved,bytes));
    const auto revised=cc::Character::openEditable(f.recipe,expected+128,2,{},reopened->library());
    check(revised->sourceSkeletonDigest(1)!=untimed->skeletonDigest() &&
          revised->sourceSkeletonDigest(0)==initial->skeletonDigest() &&
          revised->clipDigest(1)==initial->clipDigest(1) &&
          std::ranges::equal(revised->parts(),reopened->parts()),
          "A later source edit invalidated a different actor's bindings");
    reject([&]{ reopened->requirePlaybackLayout(*revised); });
    check(read(ensemble)==glb(still,bytes),"The original file was modified during a model edit");
    std::cout<<"Clipless cast retained repeated geometry, stable identities, edited bindings and exact motion budgets\n";
}

void zeroScale(const Fixture& f,bool rigid) {
    const auto file=f.root/(rigid ? "Rigid.glb" : "Skinned.glb");
    const auto folder=f.root/(rigid ? "Rigid" : "Skinned");
    write(file,zeroScaleGlb(rigid));
    cc::CharacterOptions options;
    options.textureSize=16;
    const auto asset=cc::Character::open(file,options);
    const auto verifyPose=[&](const cc::Character& actor) {
        ca::Pose pose(actor.rig());
        const auto& source=*actor.library()->meshes()[0].data;
        const glm::vec3 origin(3,4,0);
        const auto sample=[&](ca::Time time,glm::vec3 scale) {
            pose.sample(time);
            for (const auto& matrix:pose.palette())
                for (int i=0;i<3;++i)
                    if (scale[i]==0) check(matrix[i]==glm::vec4(0),"Zero scale was approximated");
            for (auto i:source.indices) {
                const auto rest=source.vertices[i].position;
                const auto p=actor.skinPosition(i,pose.palette(),rest);
                close(glm::vec4(p,1),glm::vec4(origin+rest*scale,1));
            }
            const auto box=actor.bounds(time);
            close(glm::vec4(box.lower,1),glm::vec4(origin+glm::vec3(-.5f,0,0)*glm::abs(scale),1));
            close(glm::vec4(box.upper,1),glm::vec4(origin+glm::vec3(.5f,2,0)*glm::abs(scale),1));
        };
        sample({},glm::vec3(0));
        sample({0,1},{0,1,1});
        sample({0,2},{-1,1,1});
        sample({1,0},glm::vec3(0));
        sample({1,1},{.5f,.5f,0});
        sample({1,2},{1,1,0});
        sample({2,std::nextafter(2.,0.)},glm::vec3(1));
        sample({2,2},{-1,1,1});
        sample({},glm::vec3(0));
    };
    verifyPose(*asset);
    asset->saveNew(folder);
    const auto reopened=cc::Character::openPacked(folder);
    check(reopened->skeletonDigest()==asset->skeletonDigest(),"Zero rest changed the packed skeleton");
    for (unsigned i=0;i<3;++i)
        check(reopened->clipDigest(i)==asset->clipDigest(i),"Zero scale changed the packed motion");
    verifyPose(*reopened);
}

void instanceMotion(bool rigid) {
    namespace sc=cosmic::scene;
    Fixture f;
    const auto source=f.root/"Instances.glb";
    write(source,instancedCharacter(rigid));
    auto assets=cc::createProject(source,f.directory,f.options);
    auto actor=cc::Character::fromLibrary(assets);
    check(actor && actor->parts().size()==1 && assets->meshes().size()==1,
          "Animated instances must share their source mesh and pose");
    const auto inspect=[&](const sc::Document& doc) {
        check(doc.objects.size()==4 && doc.objects.back().camera &&
              doc.objects.front().transform.parent==0,"Incomplete animated instance layout");
        const auto id=doc.objects.front().transform.id;
        constexpr uint32_t ids[]{51u,0xdeadbeefu,65537u};
        for (size_t i=0;i<3;++i) {
            const auto& object=doc.objects[i];
            check(object.mesh && object.mesh->asset==1 && (!i || object.transform.parent==id),
                  "Instance disconnected from its controller");
            const auto& fields=object.mesh->attributes;
            const auto* key=fields.find("_IDENTITY");
            check(key && key->component(0)==ids[i] && fields.pose() && fields.pose()->followNode==rigid,
                  "Instance attributes or pose changed");
        }
    };
    const auto doc=sc::Document::load(f.scene);
    inspect(doc);
    inspect(sc::Document::decode(doc.encode()));
    reject([&]{sc::Document::decode(change(doc.encode(),R"("cosmicScene":10)",R"("cosmicScene":9)"));});
    const auto folder=f.root/"Cooked";
    actor->saveNew(folder);
    const auto packed=cc::Character::openPacked(folder,actor->motionBytes());
    const auto editable=cc::Character::openEditable(f.recipe,actor->motionBytes(),2);
    check(editable->skeletonDigest()==packed->skeletonDigest() &&
          actor->skeletonDigest()==packed->skeletonDigest(),"Animated instance binding changed on reload");
    const auto single=f.root/"Standalone";
    const auto direct=cc::Character::createProject(source,single,{});
    check(direct->scenery()!=nullptr,"Standalone character lost its instances");
    inspect(sc::Document::load(single/"Actors.scene.json"));
    sc::Session game(doc);
    for (const auto& model:{actor,editable,packed}) {
        for (size_t i=0;i<3;++i) {
            const auto& item=doc.objects[i];
            const auto root=game.world().find(item.transform.id);
            const auto offset=glm::vec3(item.mesh->attributes.pose()->local[3]);
            for (float time:{0.f,.5f,1.f,1.5f,2.f}) {
                std::array<CosmicVector3,6> vertices{};
                std::array<uint32_t,6> indices{};
                CosmicCollisionRange range{};
                CosmicCollisionStream output{vertices.data(),indices.data(),&range,6,6,1};
                cosmic::managed::collisionGeometry(game,root,false,*model->library(),model.get(),
                                                  glm::mat4(1),{0,time},output);
                const auto p=vertices[0];
                const auto x=3+(1-time)*(-.5f)+(rigid ? (1-time)*offset.x : offset.x);
                close({p.x,p.y,p.z,1},{x,4+offset.y,offset.z,1});
                check(output.indicesWritten==6 && output.rangesWritten==1,
                      "Incomplete collision for an animated instance");
            }
        }
    }
    std::cout<<"Shared animated instances preserved placement, channels, conversion and collisions\n";
}

// A joint origin moves the top row away from the bottom. Every palette
// matrix has unit scale, yet the world-space surface is three times as tall.
void chartSkinStretch() {
    Fixture f;
    const auto source=f.root/"Stretch.glb";
    auto json=change(exampleJson(),R"("translation":[0,1,0])",R"("translation":[0,5,0])");
    auto data=exampleBytes();
    const uint32_t top=0xff00;
    std::memcpy(data.data()+88,&top,sizeof(top));
    write(source,glb(json,data));
    cc::CharacterOptions options;
    options.textureSize=16;
    auto asset=cc::Character::open(source,options);
    const auto& mesh=*asset->library()->mesh(1);
    check(asset->bounds().upper.y==6 && mesh.chartDensity>=48 && mesh.chartDensity<48.0001f &&
          mesh.charts->texels,"A joint translation stretched the surface without increasing chart density");
}

// The root stretches X, and each placement changes X back into scene
// units. Multiplying two scalar maxima loses that cancellation entirely.
void chartSkinInstances() {
    Fixture f;
    auto json=change(exampleJson(),R"("name":"Root")",R"("name":"Root","scale":[1024,1,1])");
    json=change(json,R"("asset":)",R"("extensionsUsed":["EXT_mesh_gpu_instancing"],"asset":)");
    json=change(json,R"("name":"Leaf")",
        R"("name":"Leaf","extensions":{"EXT_mesh_gpu_instancing":{"attributes":{"SCALE":9}}})");
    auto data=exampleBytes();
    constexpr float scales[]{1.f/1024,1,1, -2.f/1024,1,1};
    std::memcpy(data.data()+356,scales,sizeof(scales));
    const auto source=f.root/"Instances.glb";
    write(source,glb(json,data));
    cc::CharacterOptions options;
    options.textureSize=16;
    auto actor=cc::Character::open(source,options);
    const auto& mesh=*actor->library()->mesh(1);
    check(mesh.chartDensity==32 && mesh.charts->texels && mesh.chartTests,
          "Opposing joint and instance scales erased indirect lighting or oversampled the mesh");
}

// Both boundary keys are zero. Size the dormant skin at its signed
// interior peak without changing the actual rest pose or its clip.
void dormantSkinCharts() {
    Fixture f;
    const auto source=f.root/"Reveal.glb";
    auto json=change(exampleJson(),R"("name":"Root")",R"("name":"Root","scale":[0,0,0])");
    json=change(json,R"("sampler":1,"target":{"node":2,"path":"translation")",
                     R"("sampler":1,"target":{"node":2,"path":"scale")");
    auto data=exampleBytes();
    const float keys[]{0,0,0, 0,0,0, -4,2,-2, 4,-2,2, 0,0,0, 0,0,0};
    std::memcpy(data.data()+236,keys,sizeof(keys));
    // Keep the tip at a fixed scale to isolate root stretch.
    std::memcpy(data.data()+368,data.data()+356,12);
    write(source,glb(json,data));
    cc::CharacterOptions options;
    options.textureSize=16;
    const auto actor=cc::Character::open(source,options);
    const auto* mesh=actor->library()->mesh(1);
    check(mesh->chartDensity==32 && mesh->charts->texels && actor->rig().nodes()[2].rest.scale==glm::vec3(0),
          "An opening skin changed rest pose or ignored a scale peak");
    actor->saveNew(f.root/"Packed");
    auto packed=cc::Character::openPacked(f.root/"Packed");
    ca::Pose pose(packed->rig());
    pose.sample({0,1.});
    check(packed->library()->mesh(1)->charts->words==mesh->charts->words &&
          pose.components()[2].scale==glm::vec3(-2,1,-1),"A signed scale peak changed during packing");
    write(source,glb(change(json,"[0,0,0]","[0,4096,1]"),data));
    const auto line=cc::Character::open(source,options);
    check(line->library()->mesh(1)->charts->words==mesh->charts->words,
          "The dormant edge of a skin dictated its open surface chart");
    write(source,glb(change(json,"[0,0,0]","[1,4,0]"),data));
    const auto flat=cc::Character::open(source,options);
    check(flat->library()->mesh(1)->chartDensity==64,
          "A zero normal scale hid an actually visible rest surface");
    // The unit conversion lives on a separately animated child. Its
    // unscaled rest transform is never visible while the parent is open.
    auto linked=change(json,R"("nodes":[1,2])",R"("nodes":[2])");
    linked=change(linked,R"("children":[0])",R"("children":[0,1])");
    linked=change(linked,R"(,"skin":0,"translation":[51,0,0])","");
    linked=change(linked,R"(,"JOINTS_0":2,"WEIGHTS_0":3)","");
    linked=change(linked,R"("skins":[{"skeleton":2,"joints":[2,0],"inverseBindMatrices":4}],)","");
    linked=change(linked,R"("node":0,"path":"scale")",R"("node":1,"path":"scale")");
    auto units=data;
    constexpr float scale=1.f/4096;
    for (unsigned i=0;i<6;++i) std::memcpy(units.data()+356+4*i,&scale,sizeof(scale));
    write(source,glb(linked,units));
    const auto converted=cc::Character::open(source,options);
    check(converted->library()->mesh(1)->chartDensity==32*scale,"Activation ignored a linked unit conversion");
    std::memset(data.data()+236,0,sizeof(keys));
    write(source,glb(json,data));
    const auto hidden=cc::Character::open(source,options);
    const auto* collapsed=hidden->library()->mesh(1);
    check(collapsed->chartDensity>0 && collapsed->chartDensity<1.e-6f && collapsed->charts->texels &&
          collapsed->charts->texels<mesh->charts->texels,"A constant zero scale acquired an open chart");
}

void nativeScaleReference() {
    ca::TransformClip authored{2,4,24000};
    authored.preScale=.25;
    auto& track=authored.tracks.emplace_back();
    track.property=ca::TransformProperty::Scaling;
    auto& layer=track.layers.emplace_back();
    layer.axes[0].keys={{2,0},{2.25,-2,ca::CurveMode::Hold},{3,0},{4,0}};
    layer.axes[1].keys={{2,0,ca::CurveMode::Bezier,{}, {.25,4}},{4,0,ca::CurveMode::Hold,{.5,-4}}};
    auto& factor=authored.tracks.emplace_back();
    factor.property=ca::TransformProperty::ScaleFactor;
    factor.rest={2,-1,3};
    ca::Channel channel;
    channel.interpolation=ca::Interpolation::TransformCurves;
    channel.times={0,2};
    const auto measure=[&] {
        channel.curves=ca::encodeTransformCurves(authored);
        return ca::scaleReference(channel);
    };
    check(measure()==glm::vec3(-1,-.75f,0),"Native weighted peak, signed factor or zero axis changed");
    auto& added=authored.tracks[0].layers.emplace_back();
    added.op=ca::CurveOperation::Add;
    added.axes[0].constant=-4;
    added.weight.constant=.5;
    check(measure()==glm::vec3(-2,-.75f,0),"Native additive scale lost its layer weight");
    added.compose=true;
    added.axes[1].constant=added.axes[2].constant=1;
    check(measure()==glm::vec3(2,-.75f,0),"Composed native scale changed signs or power");
    added.weight.constant=0;
    check(measure()==glm::vec3(-1,-.75f,0),"A disabled layer affected the reference");
    authored.tracks[0].layers.resize(1);
    authored.tracks[0].layers[0].axes={};
    check(measure()==glm::vec3(0),"Zero native curves acquired a scale");
    auto& x=authored.tracks[0].layers[0].axes[0];
    x.keys={{0,0,ca::CurveMode::Bezier,{}, {1,4}},{3,0,ca::CurveMode::Hold,{1,-4}}};
    check(std::abs(measure().x-4.f/3)<1.e-6f,"A peak outside the native clip inflated its scale");
    x.keys={{2,0},{3,4}};
    x.after={ca::CurveOutside::Slope};
    x.keys.back().left={.25,1};
    check(measure().x==4,"Native extrapolation at the clip boundary was skipped");
}

void actorChartRates(bool skinned) {
    Fixture f;
    const auto source=f.root/"Scaled.glb";
    cc::CharacterOptions options;
    options.textureSize=16;
    write(source,chartActor(skinned,false));
    const auto metres=cc::Character::open(source,options);
    const auto& reference=*metres->library()->mesh(1);
    check(reference.chartDensity==16 && reference.charts->texels,"Missing world reference charts");
    write(source,chartActor(skinned,true));
    const auto actor=cc::Character::createProject(source,f.directory,options);
    const auto compressed=actor->library()->mesh(1);
    constexpr float local=16.f/4096;
    check(compressed->chartDensity==local && compressed->charts->words==reference.charts->words &&
          compressed->bounds.upper.y==8192 && actor->library()->chartDensity()==16,
          "Position encoding changed the lighting chart or source coordinates");
    for (double t:{0.,.5,1.25,2.}) {
        const auto a=metres->bounds({0,t}), b=actor->bounds({0,t});
        check(glm::length(a.lower-b.lower)<.00001f && glm::length(a.upper-b.upper)<.00001f,
              "Position quantization changed the sampled pose");
    }
    const auto cold=cc::Library::open(f.recipe);
    check(cold->mesh(1)->charts->words==reference.charts->words,
          "The editable actor changed chart coordinates");
    actor->saveNew(f.root/"Packed");
    const auto packed=cc::Character::openPacked(f.root/"Packed");
    check(packed->library()->mesh(1)->chartDensity==local &&
          packed->library()->mesh(1)->charts->words==reference.charts->words,
          "An actor lost its local chart rate while packing");
    write(f.source/source.filename(),chartActor(skinned,true,true));
    const auto edited=cc::Library::open(f.recipe,cold);
    check(edited->mesh(1)->chartDensity==local*.5f && edited->mesh(1)->charts->texels &&
          edited->mesh(1)->charts->texels<compressed->charts->texels &&
          compressed->charts->words==reference.charts->words,
          "An animated scale edit retained stale charts or modified the previous import");
}

void exercise() {
    actorChartRates(false);
    actorChartRates(true);
    chartSkinStretch();
    chartSkinInstances();
    dormantSkinCharts();
    nativeScaleReference();
    instanceMotion(false);
    instanceMotion(true);
    dormantMorphs();
    rigidMorphs();
    skeletonAttachments();
    skinMorphs();
    animationPointers();
    animatedMorphs();
    polygonMorphs();
    authoredMorphCurves();
    authoredTransforms();
    mixedSources();
    composition();
    Fixture f;
    zeroScale(f,false);
    zeroScale(f,true);
    dualQuaternions(false);
    dualQuaternions(true);
    orderedSkinning();
    associateSkinning();
    extendedWeights(f);
    scenery(f);
    editable(f);
    const auto path=f.root/"Banner.glb";
    const auto bytes=exampleBytes();
    const auto json=exampleJson();
    auto open=[&](const std::string& model,const std::string& data,cc::CharacterOptions options={}) {
        write(path,glb(model,data));
        options.textureSize=16;
        return cc::Character::open(path,options);
    };
    auto example=open(json,bytes);
    verify(*example,true);
    {
        cc::CharacterOptions options;
        options.withScenery=true;
        options.firstMesh=71;
        auto cast=open(castJson(),bytes,options);
        const auto parts=cast->parts();
        check(parts.size()==4 && parts[0].mesh==71 && !parts[0].parent && parts[1].parent==71 &&
              parts[2].mesh==73 && !parts[2].parent && parts[3].parent==71 &&
              cast->library()->meshes().size()==6 && cast->scenery()->objects.size()==4,
              "Incorrect assembly of two actors, a jacket, a sword and a stage");
        check(cast->rig().nodes()[parts[3].rigNode].name=="Sword" &&
              cast->influences()[parts[3].firstVertex].weights.x==1 &&
              cast->bounds({}, {},73).lower.x>3 &&
              cast->bounds({}, {},74).lower!=cast->bounds({0,1},{},74).lower,
              "An independent skeleton or rigid attachment failed");
        const auto where=f.root/"Ensemble";
        cast->saveNew(where);
        auto read=cc::Character::openPacked(where,cast->motionBytes());
        check(std::ranges::equal(parts,read->parts()) && read->skeletonDigest()==cast->skeletonDigest() &&
              read->bounds({1,1}).upper==cast->bounds({1,1}).upper,"Multi-actor roundtrip changed the rig");
        reject([&]{ cc::Character::openPacked(where,cast->motionBytes()-1); });
    }
    // A separate scene has a morphable mesh, its own clip and a channel
    // sharing an actor clip. Neither the inventory nor the motion budget
    // may include those unrelated weights.
    auto unrelated=change(json,R"("nodes":[1,2]}])",R"("nodes":[1,2]},{"nodes":[3]}])");
    unrelated=change(unrelated,R"("children":[0]}])",R"("children":[0]},{"mesh":1}])");
    unrelated=change(unrelated,R"("indices":1,"material":0}]}])",R"("indices":1,"material":0}]},
        {"primitives":[{"attributes":{"POSITION":0},"indices":1,"targets":[{"POSITION":8}]}]}])");
    unrelated=change(unrelated,R"("animations":[)",R"("animations":[
        {"name":"Morph","samplers":[{"input":5,"output":5}],
         "channels":[{"sampler":0,"target":{"node":3,"path":"weights"}}]},)");
    unrelated=change(unrelated,R"("input":5,"output":10}])",R"("input":5,"output":10},{"input":5,"output":5}])");
    unrelated=change(unrelated,R"("sampler":0,"target":{"node":2,"path":"translation"})",
        R"("sampler":1,"target":{"node":3,"path":"weights"}},{"sampler":0,"target":{"node":2,"path":"translation"})");
    cc::CharacterOptions actorSelection;
    actorSelection.scene=0;
    actorSelection.node=1;
    actorSelection.motionLimitBytes=example->motionBytes();
    const auto isolated=open(unrelated,bytes,actorSelection);
    verify(*isolated,true);
    check(isolated->motionBytes()==example->motionBytes() && isolated->clipDigest(1)==example->clipDigest(1),
          "A different scene changed the selected actor's clip inventory");
    reject([&]{open(change(unrelated,R"("node":3,"path":"weights")",R"("node":1,"path":"weights")"),bytes);});
    cc::CharacterOptions uncharted;
    uncharted.chartDensity=0;
    auto legacy=open(json,bytes,uncharted);
    legacy->saveNew(f.root/"NoCharts");
    auto restoredLegacy=cc::Character::openPacked(f.root/"NoCharts");
    check(!restoredLegacy->library()->mesh(1)->charts && !restoredLegacy->library()->stats().chartBytes,
          "Legacy chart-free character acquired a lighting atlas");
    verify(*restoredLegacy,true);
    uncharted.chartDensity=.01f;
    reject([&]{ open(json,bytes,uncharted); });
    auto smooth=open(change(json,"\"POSITION\":0","\"POSITION\":0,\"NORMAL\":8"),bytes);
    verify(*smooth,false);
    const auto text=change(json,"\"byteLength\":396","\"uri\":\"Skin.bin\",\"byteLength\":396");
    write(f.root/"Actor.gltf",text);
    write(f.root/"Skin.bin",bytes);
    cc::CharacterOptions limits;
    limits.textureSize=16;
    limits.workers=1;
    auto external=cc::Character::open(f.root/"Actor.gltf",limits);
    verify(*external,true);
    check(external->library()->files().size()==3 && example->library()->files().size()==2 &&
          external->motionBytes()==example->motionBytes(),"Wrong character dependencies");
    const auto dropped=cc::Character::fromLibrary(cc::createProject(path,f.directory,f.options));
    check(dropped && dropped->skeletonDigest()==smooth->skeletonDigest() &&
          dropped->motionBytes()==smooth->motionBytes(),"Ordinary model import lost the rig");
    verify(*dropped,false);
    const auto reopened=cc::Character::fromLibrary(cc::Library::open(f.recipe));
    check(reopened && reopened->library()->digest()==dropped->library()->digest(),
          "Ordinary model reopen changed the rigged source");
    verify(*reopened,false);
    const auto scene=cosmic::scene::Document::load(f.scene);
    check(scene.objects.size()==2 && scene.objects.front().mesh &&
          scene.objects.front().mesh->asset==1 && scene.objects.front().transform.local==glm::mat4(1),
          "Ordinary scene import applied a mesh transform twice");

    example->library()->saveNew(f.pack);
    auto restored=cc::Library::open(f.pack);
    check(restored->digest()==example->library()->digest() && restored->mesh(1)->data->vertices.size()==6,
          "Geometry pack changed");
    limits.node=1;
    limits.motionLimitBytes=example->motionBytes();
    auto exact=open(json,bytes,limits);
    exact->library()->saveNew(f.root/"Again.cpack");
    check(read(f.pack)==read(f.root/"Again.cpack"),"Worker count changed the cooked bytes");
    roundTrip(f,*example,*smooth);
    --limits.motionLimitBytes;
    reject([&] { open(json,bytes,limits); });
    limits={};
    limits.node=0;
    reject([&] { open(json,bytes,limits); });
    limits={};
    limits.scene=1;
    reject([&] { open(json,bytes,limits); });
    std::stop_source stop;
    stop.request_stop();
    reject([&] { cc::Character::open(path,{},stop.get_token()); });

    const auto pair=change(change(json,"[1,2]","[1,2,3]"),"\"children\":[0]}",
                           "\"children\":[0]},{\"mesh\":0,\"skin\":0}");
    auto both=open(pair,bytes);
    check(both->parts().size()==2 && both->parts()[1].parent==both->parts()[0].mesh &&
          both->rig().joints().size()==2,"Shared skin placement lost its joint binding");
    limits={};
    limits.node=3;
    const auto compact=open(pair,bytes,limits);
    check(compact->node()==3 && compact->rigNode()==2 && compact->rig().nodes().size()==3 &&
          compact->rig().joints()[0].node==1 && compact->rig().nodes()[0].parent==1,
          "Explicit mesh node or compact joint mapping failed");
    const auto relocated=f.root/"Compact";
    compact->saveNew(relocated);
    const auto roundtrip=cc::Character::openPacked(relocated,compact->motionBytes());
    check(roundtrip->node()==3 && roundtrip->rigNode()==2 && roundtrip->clipDigest(0)==compact->clipDigest(0) &&
          roundtrip->bounds({1,1}).upper==example->bounds({1,1}).upper,
          "Packed actor lost its source selection or remapped node targets");

    // Exercise the unsigned-short joint and full float weight paths.
    auto wide=bytes;
    for (unsigned i=0;i<4;++i) {
        append(wide,0x00010000u); append(wide,0u);
        for (auto v:std::array{float(uint8_t(bytes[64+8*i]))/255,
                               float(uint8_t(bytes[65+8*i]))/255,0.f,0.f}) append(wide,v);
    }
    auto wideJson=change(json,"\"byteLength\":396","\"byteLength\":492");
    wideJson=change(wideJson,"60,\"byteLength\":32,\"byteStride\":8","396,\"byteLength\":96,\"byteStride\":24");
    wideJson=change(wideJson,"\"byteOffset\":4,\"normalized\":true,\"componentType\":5121",
                    "\"byteOffset\":8,\"componentType\":5126");
    wideJson=change(wideJson,"\"componentType\":5121","\"componentType\":5123");
    verify(*open(wideJson,wide),true);
    // Decimal-rounded authored keys remain distinct from malformed
    // rotations. Cook normalized unit vectors into the stricter rig.
    auto rotations=change(json,R"("byteLength":396)",R"("byteLength":428)");
    rotations=change(rotations,R"("byteOffset":228,"byteLength":8)",R"("byteOffset":396,"byteLength":32)");
    rotations=change(rotations,R"("normalized":true,"componentType":5120)",R"("componentType":5126)");
    auto rounded=bytes;
    for (float v:std::array{0.f,0.f,.383f,.924f,0.f,0.f,.707f,.707f}) append(rounded,v);
    auto decimal=open(rotations,rounded);
    ca::Pose decimalPose(decimal->rig());
    decimalPose.sample({0,1.});
    float damaged=1.5f;
    std::memcpy(rounded.data()+408,&damaged,sizeof(damaged));
    reject([&] { open(rotations,rounded); });
    {
        auto relative=wide;
        const std::array<float,2> relativeWeights{.1f,.3f};
        std::memcpy(relative.data()+404,relativeWeights.data(),sizeof(relativeWeights));
        const auto normalized=open(wideJson,relative);
        close(normalized->influences()[0].weights,glm::vec4(.25f,.75f,0,0));
        check(std::ranges::any_of(normalized->library()->warnings(),[](const auto& text) {
            return text.contains("floating-point skin weights");
        }),"Float weight normalization was silent");
        for (auto bad:{-1.f,1.1f,std::numeric_limits<float>::quiet_NaN()}) {
            std::memcpy(relative.data()+404,&bad,sizeof(bad));
            reject([&]{open(wideJson,relative);});
        }
        cc::CharacterOptions compatibility;
        compatibility.approximate=true;
        auto redundant=change(json,R"("byteOffset":220)",R"("byteStride":4,"byteOffset":220)");
        redundant=change(redundant,R"("byteOffset":92)",R"("byteStride":64,"byteOffset":92)");
        const auto same=open(redundant,bytes);
        const auto tolerant=open(redundant,bytes,compatibility);
        check(same->clipDigest(1)==tolerant->clipDigest(1) && same->skeletonDigest()==tolerant->skeletonDigest() &&
              same->motionBytes()==tolerant->motionBytes(),"A compatibility option changed tight motion data");
        check(same->clipDigest(0)==example->clipDigest(0) && same->skeletonDigest()==example->skeletonDigest() &&
              std::ranges::any_of(same->library()->warnings(),[](const auto& text) {
                  return text.contains("redundant byteStride");
              }),"The redundant tight stride changed the imported motion or went unreported");
        const auto padded=change(redundant,R"("byteStride":64)",R"("byteStride":68)");
        reject([&]{open(padded,bytes);});
        reject([&]{open(padded,bytes,compatibility);});
    }
    auto invalid=[&](std::string_view from,std::string_view to) {
        auto changed=change(json,from,to);
        reject([&] { open(changed,bytes); });
    };
    invalid("JOINTS_0","JOINTS_1");
    invalid("WEIGHTS_0","WEIGHTS_1");
    invalid("\"POSITION\":0","\"POSITION\":0,\"JOINTS_1\":2");
    invalid("\"joints\":[2,0]","\"joints\":[0,0]");
    invalid("\"joints\":[2,0]","\"joints\":[2,1]");
    invalid("\"skeleton\":2","\"skeleton\":0");
    invalid("\"inverseBindMatrices\":4","\"inverseBindMatrices\":6");
    invalid("\"normalized\":true","\"normalized\":false");
    invalid("\"normalized\":true","\"normalized\":1");
    invalid("\"MAT4\"","\"VEC4\"");
    invalid("\"rotation\"","\"weights\"");
    invalid("\"CUBICSPLINE\"","\"UNKNOWN\"");
    invalid("\"STEP\"","false");
    invalid("\"sampler\":2","\"sampler\":null");
    invalid("\"node\":0","\"node\":9");
    invalid("\"scale\"","\"rotation\"");
    invalid("\"byteOffset\":220","\"byteStride\":8,\"byteOffset\":220");
    invalid("\"byteOffset\":220","\"target\":34962,\"byteStride\":4,\"byteOffset\":220");
    invalid("\"node\":0,","");
    invalid("\"target\":","\"target\":false,\"unused\":");
    auto patch=[&](size_t offset,auto value) {
        auto input=bytes;
        std::memcpy(input.data()+offset,&value,sizeof(value));
        reject([&] { open(json,input); });
    };
    patch(60,uint8_t(2));
    patch(62,uint8_t(2)); // Unused lanes also need valid joint indices
    patch(64,uint8_t(254));
    patch(85,uint8_t(0));
    patch(92,0.f);
    patch(104,1.f);
    patch(220,2.f);
    patch(224,std::numeric_limits<float>::quiet_NaN());
    patch(228,0u);
    patch(236,std::numeric_limits<float>::infinity());
    patch(356,std::numeric_limits<float>::quiet_NaN());
    patch(380,uint8_t(2));
    wide.replace(404,4,std::string(4,'\0'));
    reject([&] { open(wideJson,wide); });
    write(path,glb(json,bytes));
    auto other=std::async(std::launch::async,[&] { verify(*cc::Character::open(path),true); });
    verify(*cc::Character::open(path),true);
    other.get();
    verify(*example,true);
    check(read(path)==glb(json,bytes),"Source file changed");
}
} // namespace

int main() {
    try {
        exercise();
        std::cout<<"Skinned GLB and external glTF, split vertices, three interpolation modes, sparse keys, limits and negative cases passed.\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
