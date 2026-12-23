#include "CharacterFixture.hpp"

#include <cmath>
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
    damage(40,3u);
    damage(44,UINT32_MAX);
    damage(48,4u);
    damage(52,UINT32_MAX);
    damage(56,7u);
    damage(60,0u);
    damage(64,UINT32_MAX);
    damage(71,2u);
    const auto first=before.size()-32-actor.influences().size_bytes();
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
    reject([&]{ load(exampleJson()); });
    reject([&]{ load(change(json,R"("Left","mesh":0)",R"("Left","mesh":1)")); });
    reject([&]{ load(change(json,R"("node":0,"path":"rotation")",R"("node":3,"path":"rotation")")); });
    reject([&]{ load(change(change(json,"[1,2,3]","[1,2]"),R"("children":[0])",R"("children":[0,3])")); });
    std::cout << "Scenery passed shared materials, repeated instances, immutable pair, four rejected imports and bad mesh ID\n";
}

void exercise() {
    Fixture f;
    scenery(f);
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
    reject([&] { (void)cc::createProject(path,f.directory,f.options); });
    check(!fs::exists(f.directory),"Rigid import published a skinned character");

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
    reject([&] { open(pair,bytes); });
    limits={};
    limits.node=3;
    check(open(pair,bytes,limits)->node()==3,"Explicit mesh node not selected");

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
    invalid("\"byteOffset\":220","\"byteStride\":4,\"byteOffset\":220");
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
