#include "CharacterFixture.hpp"
#include "ComponentCurves.hpp"
#include "MaterialCurves.hpp"
#include "NodeSwitches.hpp"
#include "LinearCapture.hpp"
#include <Content/CharacterView.hpp>
#include <Content/CharacterScene.hpp>
#include <Scene/CameraRig.hpp>
#include <Scene/Prefab.hpp>
#include <Content/LevelView.hpp>
#include "AllocationProbe.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <tuple>

namespace {
using namespace character_test;
namespace ca=cosmic::animation;

void close(glm::vec3 value,glm::vec3 expected) {
    check(glm::length(value-expected)<1.e-4f,"Unexpected skin deformation");
}

// Six independent channels cross a packed weight boundary. The same
// geometry drives a non-uniform reflected matrix node or a ten-joint
// skin paired with an ordinary skin on the same skeleton.
std::string morphSource(bool skinned) {
    auto binary=extendedBytes(), json=extendedJson();
    std::string views, accessors;
    unsigned next=10;
    const auto stream=[&](std::span<const float> values,unsigned copies) {
        const auto count=copies==1 ? values.size() : copies;
        const auto type=copies==1 ? "SCALAR" : "VEC"+std::to_string(values.size());
        const auto start=binary.size();
        for (unsigned i=0;i<copies;++i) for (auto v:values) append(binary,v);
        views+=R"(,{"buffer":0,"byteOffset":)"+std::to_string(start)+
               R"(,"byteLength":)"+std::to_string(binary.size()-start)+"}";
        accessors+=R"(,{"bufferView":)"+std::to_string(next-3)+R"(,"componentType":5126,"type":")"+
                   type+R"(","count":)"+std::to_string(count)+"}";
        return std::to_string(next++);
    };
    const auto constant=[&](std::initializer_list<float> row) { return stream(row,4); };
    const auto normal=constant({0,0,1}), tangent=constant({1,0,0,-1});
    const auto color=constant({.375f,.625f,.375f,1}), uv=constant({.03125f,.03125f});
    const auto positionDelta=constant({.125f,.25f,.375f});
    const auto normalDelta=constant({0,.75f,0}), tangentDelta=constant({-1,1,0});
    const auto colorDelta=constant({.5f,-.5f,.25f,0}), uvDelta=constant({.0625f,0});
    const std::string weights=skinned ? R"(,"JOINTS_0":2,"WEIGHTS_0":3,"JOINTS_1":4,"WEIGHTS_1":5,"JOINTS_2":6,"WEIGHTS_2":7)" : "";
    const auto base=R"({"attributes":{"POSITION":0,"NORMAL":)"+normal+R"(,"TANGENT":)"+tangent+weights;
    const auto attributes=base+R"(,"COLOR_0":)"+color+R"(,"TEXCOORD_0":)"+uv+
                          R"(,"TEXCOORD_1":)"+uv+R"(,"TEXCOORD_2":)"+uv+R"(},"material":0,"indices":1)";
    const auto primitive=attributes+R"(,"targets":[{"POSITION":)"+positionDelta+R"(},{"NORMAL":)"+normalDelta+
        R"(},{"TANGENT":)"+tangentDelta+R"(},{"COLOR_0":)"+colorDelta+R"(},{"TEXCOORD_0":)"+uvDelta+
        R"(,"TEXCOORD_1":)"+uvDelta+R"(},{"TEXCOORD_2":)"+uvDelta+"}]}";
    std::string meshes=R"("meshes":[{"weights":[0.5,0,0,0,0,0],"primitives":[)"+primitive+"]}";
    if (skinned) {
        json=change(json,R"("nodes":[0,1])",R"("nodes":[0,1,11])");
        json=change(json,R"([0.9,0,0]}])",R"([0.9,0,0]},{"mesh":1,"skin":0}])");
        meshes+=R"(,{"primitives":[)"+base+R"(},"material":1,"indices":1}]})";
    } else {
        const auto start=json.find(R"("scenes")");
        json.replace(start,json.find(R"("meshes")")-start,R"("scenes":[{"nodes":[0]}],
            "nodes":[{"mesh":0,"matrix":[-1,0,0,0,0,2,0,0,0,0,0.5,0,1,0,0,1]}],)");
    }
    meshes+=R"(],"materials":[{"doubleSided":true,"pbrMetallicRoughness":{
        "baseColorTexture":{"index":0},"metallicRoughnessTexture":{"index":0,"texCoord":1}},
        "normalTexture":{"index":0,"texCoord":2}},{"doubleSided":true}],
        "textures":[{"source":0}],"images":[{"uri":"Pattern.png"}],)";
    if (skinned) meshes+=R"("skins":[{"skeleton":1,"joints":[1,2,3,4,5,6,7,8,9,10]}],)";
    meshes+=R"("animations":[)";
    for (unsigned clip=0;clip<=7;++clip) {
        std::array<float,36> keys{};
        if (!clip) {
            std::array combined{-2.f,1.5f,1.f,1.5f,-1.f,1.f};
            std::ranges::copy(combined,keys.begin()+6);
        } else if (clip==7) keys[24]=3.f;
        else keys[5+clip]=1.f;
        const auto output=stream(std::span(keys).first(clip==7 ? 36 : 12),1);
        const auto interpolation=clip==7 ? "CUBICSPLINE" : clip==1 ? "STEP" : "LINEAR";
        const bool slide=skinned && !clip;
        if (clip) meshes+=",";
        meshes+=R"({"name":"Track)"+std::to_string(clip)+R"(","samplers":[{"input":8,"output":)"+
            output+R"(,"interpolation":")"+interpolation+R"("})";
        if (slide) meshes+=R"(,{"input":8,"output":9})";
        meshes+=R"(],"channels":[{"sampler":0,"target":{"node":0,"path":"weights"}})";
        if (slide) meshes+=R"(,{"sampler":1,"target":{"node":10,"path":"translation"}})";
        meshes+="]}";
    }
    const auto start=json.find(R"("meshes")");
    json.replace(start,json.find(R"("buffers")")-start,meshes+"],");
    json=change(json,R"("byteLength":188)",R"("byteLength":)"+std::to_string(binary.size()));
    json.insert(json.find("]",json.find(R"("bufferViews")")),views);
    json.insert(json.rfind("]"),accessors);
    return glb(json,binary);
}

void sectionMorphs(bool gpu) {
    // Two placements of a shared mesh. The first animates only color
    // with no tangent buffer. The second bends a single sparse corner
    // shared by both flat-shaded sections, on an independent channel.
    Fixture fixture;
    auto binary=exampleBytes().substr(0,60);
    for (unsigned i=0;i<4;++i) for (float v:{.25f,.5f,.75f,1.f}) append(binary,v);
    for (unsigned i=0;i<4;++i) for (float v:{.5f,-.5f,-.25f,0.f}) append(binary,v);
    append(binary,2u);
    for (float v:{0.f,0.f,1.f, 0.f,1.f, 0.f,0.f,0.f,1.f, 0.f,0.f,-1.f,0.f}) append(binary,v);
    const auto source=fixture.root/"Sections.glb";
    write(source,glb(R"({
        "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1]}],
        "nodes":[{"mesh":0},{"mesh":0,"translation":[2,0,0],"weights":[-0.5,0]}],
        "meshes":[{"weights":[0.5,0],"primitives":[
           {"attributes":{"POSITION":0,"COLOR_0":3},"indices":1,"material":0,"targets":[{"POSITION":5},{"COLOR_0":4}]},
           {"attributes":{"POSITION":0,"COLOR_0":3},"indices":2,"material":0,"targets":[{"POSITION":5},{"COLOR_0":4}]}]}],
        "materials":[{"doubleSided":true}],
        "animations":[{"samplers":[{"input":6,"output":7},{"input":6,"output":8}],"channels":[
           {"sampler":0,"target":{"node":0,"path":"weights"}},{"sampler":1,"target":{"node":1,"path":"weights"}}]}],
        "buffers":[{"byteLength":244}],
        "bufferViews":[{"buffer":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":12},
           {"buffer":0,"byteOffset":60,"byteLength":64},{"buffer":0,"byteOffset":124,"byteLength":64},
           {"buffer":0,"byteOffset":188,"byteLength":1},{"buffer":0,"byteOffset":192,"byteLength":12},
           {"buffer":0,"byteOffset":204,"byteLength":8},{"buffer":0,"byteOffset":212,"byteLength":16},
           {"buffer":0,"byteOffset":228,"byteLength":16}],
        "accessors":[{"bufferView":0,"componentType":5126,"type":"VEC3","count":4,"min":[-0.5,0,0],"max":[0.5,2,0]},
           {"bufferView":1,"componentType":5123,"type":"SCALAR","count":3},
           {"bufferView":1,"byteOffset":6,"componentType":5123,"type":"SCALAR","count":3},
           {"bufferView":2,"componentType":5126,"type":"VEC4","count":4},
           {"bufferView":3,"componentType":5126,"type":"VEC4","count":4},
           {"componentType":5126,"type":"VEC3","count":4,"min":[0,0,0],"max":[0,0,1],"sparse":{"count":1,
              "indices":{"bufferView":4,"componentType":5121},"values":{"bufferView":5}}},
           {"bufferView":6,"componentType":5126,"type":"SCALAR","count":2,"min":[0],"max":[1]},
           {"bufferView":7,"componentType":5126,"type":"SCALAR","count":4},
           {"bufferView":8,"componentType":5126,"type":"SCALAR","count":4}]
    })",binary));
    cc::CharacterOptions import;
    import.textureSize=16;
    import.chartDensity=0;
    auto character=cc::Character::open(source,import);
    check(character->parts().size()==2,"Shared mesh placements lost individual weight channels");
    cc::CharacterView view(*character);
    auto& scene=view.target();
    view.add();
    const auto second=view.addPart(character->parts().back().mesh);
    scene.setVisible(second,false);
    character.reset();
    std::unique_ptr<cosmic::Renderer> renderer;
    if (gpu) {
        cosmic::RendererOptions options;
        options.validate=true;
        options.path=cosmic::RenderPath::Visibility;
        options.debug=cosmic::DebugView::Base;
        options.rays=cosmic::RayMode::Off;
        options.antialiasing=cosmic::AntiAliasing::Off;
        options.optics=false;
        const auto geometry=view.geometry();
        renderer=std::make_unique<cosmic::Renderer>(cosmic::OffscreenTarget{256,144},geometry,
                                                   cosmic::standard::shaders(geometry),options);
    }
    view.releaseUpload();
    const auto capture=[&] {
        const auto image=fixture.root/"Sections.png";
        cosmic::View camera{{0,1,5},{0,1,0},.8f};
        check(renderer->render(camera,scene,cosmic::pathToUtf8(image).c_str()),"Color-only morph failed");
        renderer->waitIdle();
        return read(image);
    };
    view.sample({0,0});
    const auto before=gpu ? capture() : std::string{};
    view.sample({0,1});
    for (auto i:{0u,1u}) {
        const auto first=scene.morphAttributes(i);
        check(first.tangents.empty() && first.colors.size()==3 && first.colors[2]==glm::vec4(.75f,0,.5f,1) &&
              scene.morphAttributes(i+2).colors[2]==glm::vec4(.25f,.5f,.75f,1),
              "A flat-shaded color morph escaped its material section");
    }
    close(scene.posedSection(2)[2].position,{2.5f,2,-1});
    close(scene.posedSection(3)[1].position,{2.5f,2,-1});
    close(scene.posedSection(2)[0].normal,glm::normalize(glm::vec3(0,1,2)));
    close(scene.posedSection(3)[0].normal,glm::normalize(glm::vec3(1,0,1)));
    check(scene.instance(second).lower.z==-1,"Hidden sparse morph lost its world bounds");
    if (gpu) {
        check(before!=capture(),"A tint-only pose without authored tangents stayed at rest");
        const auto stats=renderer->sceneStats();
        check(stats.poseVertices==6 && stats.poseUploadBytes==6*(sizeof(cosmic::Vertex)+sizeof(glm::vec4)),
              "Hidden morph sections consumed an upload");
    }
}

void animatedMorph(bool skinned,bool gpu,bool rays,bool compute,const fs::path& output) {
    Fixture f;
    write(f.root/"Pattern.png",image(maskPink));
    const auto path=f.root/"Morph.glb";
    write(path,morphSource(skinned));
    cc::CharacterOptions import;
    import.textureSize=16;
    import.chartDensity=rays ? 8.f : 0.f;
    auto character=cc::Character::open(path,import);
    check(character->parts().size()==(skinned ? 2u : 1u) &&
          character->hasMorphs(character->parts().front().mesh),"Lost animated placement");
    const auto mesh=character->parts().front().mesh;
    const auto bound=character->bounds({0,1},{},mesh);
    const auto charge=cc::CharacterView::required(*character,2);
    character->saveNew(f.root/"PackedMorph");
    character=cc::Character::openPacked(f.root/"PackedMorph");
    if (!gpu) {
        namespace sc=cosmic::scene;
        const auto pack=f.root/"Level.cpack",index=f.root/"Level.cindex",motion=f.root/"Level.crig";
        cc::StreamPack::saveNew(*character->library(),pack,index);
        character->stageNew(f.root/"Pair.cpack",motion);
        auto stream=cc::StreamPack::open(pack,index,64ull<<20);
        auto rig=cc::CharacterMotion::openIndexed(stream,motion,64ull<<20);
        sc::Document document;
        const std::array<sc::AssetId,1> controllers{71};
        sc::Object object;
        object.name="Solo";
        object.scripts={controllers.front()};
        object.transform.id=++document.lastId;
        object.mesh=sc::Mesh{mesh,character->library()->mesh(mesh)->materials};
        document.objects.push_back(std::move(object));
        auto level=stream.prepare(document,{});
        check(level->meshes().size()==1,"Indexed morph loaded unused geometry");
        if (skinned) {
            auto both=document;
            const auto other=character->parts().back().mesh;
            auto sibling=both.objects.front();
            sibling.name="Sibling";
            sibling.transform.id=++both.lastId;
            sibling.mesh=sc::Mesh{other,character->library()->mesh(other)->materials};
            both.objects.push_back(std::move(sibling));
            const auto full=stream.prepare(both,{});
            const auto required=cc::LevelUpload::requiredBytes(*full,2,rig.get());
            const auto total=rig->estimate(full->meshes(),full->usage().residentBytes,2);
            check(required==total.uploadBytes,"Indexed pose underestimated the mixed skin and morph upload");
            // Either live appearance fits alone. Retaining the other
            // skin after a scripted swap would reject a valid scene.
            auto alternate=document;
            alternate.objects.front().mesh=both.objects.back().mesh;
            const cc::SceneAssets a({character->library(),document}),b({character->library(),alternate});
            auto changedSkin=b.selection();
            changedSkin.retain(a.selection(),{.solverBytes=total.solverBytes});
            check(changedSkin==b.selection(),"Solver-limited swap retained a different skin");
            const auto cap=std::max(cc::CharacterView(*character,a,2,{}).uploadBytes(),
                                    cc::CharacterView(*character,b,2,{}).uploadBytes());
            const cc::CharacterBudget budget{cap,UINT64_MAX};
            try {
                const cc::SceneAssets pair({character->library(),both});
                cc::CharacterView rejected(*character,pair,2,budget);
                throw std::runtime_error("Combined character bindings unexpectedly fit the single-appearance budget");
            } catch (const std::length_error&) {}
            auto active=a.selection();
            for (const auto* target:{&b,&a}) {
                auto next=target->selection();
                next.retain(active,{.uploadBytes=cap});
                const cc::SceneAssets live(next);
                const cc::CharacterView accepted(*character,live,2,budget);
                check(accepted.uploadBytes()<=cap && next==target->selection(),
                      "Live swap kept the previous skin under an upload cap");
                active=std::move(next);
            }
            const cc::IndexedMotion indexed{rig,{controllers.front()},total.solverBytes,2};
            cc::LevelUpload installed(full,required,{},&indexed);
            sc::Session world(std::move(both));
            world.setCatalog(world.revision(),full->catalog());
            installed.checkScene(world);
            check(installed.uploadBytes()==required,"Indexed pose changed its advertised upload size");
            try {
                cc::LevelUpload limited(full,required-1,{},&indexed);
                throw std::runtime_error("A short indexed upload budget was accepted");
            } catch (const std::length_error&) {}
        }
        sc::Session game(std::move(document));
        const cc::SceneAssets selectedArt({character->library(),game.document()});
        cc::CharacterScene editable(*character,selectedArt,1,{});
        editable.publishWithControllers(game,controllers);
        const cc::SceneAssets emptyArt({character->library(),sc::Document{}});
        cc::CharacterScene unused(*character,emptyArt,1,{});
        check(unused.geometry().backgroundOnly && unused.geometry().vertices.empty() &&
              selectedArt.meshes().size()==1,"An unused character was uploaded in an editable view");
        cc::CharacterScene subset(*rig,*level,1,{});
        subset.publishWithControllers(game,controllers);
        auto& target=subset.target();
        const auto handle=target.find({1,0}).value();
        subset.releaseUpload();
        rig.reset();
        level.reset();
        const std::array<cc::CharacterFrame,1> frames{{{1,controllers.front(),120,0,0}}};
        check(editable.uploadBytes()==subset.uploadBytes() && editable.sample(frames,120) &&
              editable.target().morphAttributes(0).additionalUV[2]==glm::vec2(.09375f,.03125f),
              "Editable character selection lost its pose or used another mesh's streams");
        check(subset.sample(frames,120) && target.jointTransforms().empty() &&
              target.morphAttributes(0).additionalUV[2]==glm::vec2(.09375f,.03125f),
              "Indexed morph lost its pose or mesh-local stream");
        close(glm::vec3(target.instance(handle).lower),bound.lower);
        close(glm::vec3(target.instance(handle).upper),bound.upper);
    }
    auto shortBudget=charge;
    --shortBudget.solverBytes;
    try {
        cc::CharacterView shortView(*character,2,shortBudget);
        throw std::runtime_error("Morph accepted a short solver budget");
    } catch (const std::length_error&) {}
    cc::CharacterView view(*character,2,charge);
    auto& scene=view.target();
    const auto geometry=view.geometry();
    const auto& layout=*geometry.deformation;
    const auto count=uint32_t(layout.sections().size()/2);
    check(layout.sections().front().morph && count==(skinned ? 2u : 1u) &&
          layout.jointCount()==(skinned ? 20u : 0u) && layout.skinWeights().size()==(skinned ? 8u : 0u) &&
          layout.jointCount()==character->estimate(2).remappedJoints,"Incorrect mixed-pose section packing");
    const auto handle=view.add();
    const auto parked=view.add(glm::translate(glm::mat4(1),{3,0,0}),1);
    scene.setVisible(parked,false);
    if (skinned) view.addPart(character->parts().back().mesh,glm::translate(glm::mat4(1),{-2,0,0}));
    character.reset();
    if (!gpu) view.releaseUpload();
    cosmic::WorkBatch workers(3);
    std::array<cc::CharacterPose,2> poses{};
    const auto sample=[&](ca::Time first,ca::Time second={},float mix=0.f) {
        poses[0]={first,second,mix};
        return view.sampleAll(poses,&workers);
    };
    const auto rest=scene.posedSection(count)[2];
    check(sample({0,1}),"Signed animated weights produced no edit");
    const auto expected=skinned ? glm::vec3(2.15f,1.5f,-.75f) : glm::vec3(.75f,3,-.375f);
    const auto live=scene.posedSection(0);
    const auto attributes=scene.morphAttributes(0);
    close(live[2].position,expected);
    close(glm::vec3(scene.instance(handle).lower),bound.lower);
    close(glm::vec3(scene.instance(handle).upper),bound.upper);
    check(live[1].uv==glm::vec2(-.03125f,.03125f) && live[1].uv1==live[1].uv &&
          attributes.additionalUV.size()==4 && attributes.additionalUV[2]==glm::vec2(.09375f,.03125f) &&
          attributes.colors[3]==glm::vec4(1,0,.75f,1),"Animated vertex color or UV stream was lost");
    check(!sample({0,1}) && scene.posedSection(count)[2].position==rest.position &&
          scene.morphAttributes(count).additionalUV[2]==glm::vec2(.03125f),"Pose slots overlapped or churned");
    if (skinned) {
        close(scene.posedSection(1)[2].position,{2.4f,2,0});
        const auto normal=live[2].normal;
        const std::array<ca::LocalEdit,1> edits{{{1,{{3,4,0},{0,0,0,1},{0,0,0}}}}};
        poses[0].layers.edits=edits;
        check(view.sampleAll(poses,&workers),"Zero joint scale did not deform the morph or skin");
        close(live[2].position,{3,4,0});
        close(live[2].normal,normal);
        close(scene.posedSection(1)[2].position,{3,4,0});
        check(sample({0,1}),"Mixed morph and skin stayed collapsed");
        close(live[2].position,expected);
        close(scene.posedSection(1)[2].position,{2.4f,2,0});
    }
    const auto revision=scene.deformationRevision();
    auto invalid=poses;
    invalid[0].first={3,1};
    invalid[1].first={888,0};
    reject([&] { view.sampleAll(invalid,&workers); });
    check(scene.deformationRevision()==revision && !view.sampleAll(poses,&workers),"Partial multi-slot morph edit");
    close(live[2].position,expected);
    scene.resetDeformation(0);
    check(sample({0,1}),"External morph reset was ignored");
    close(live[2].position,expected);
    sample({1,.999});
    const auto zero=live[2].position;
    sample({1,1});
    const auto unit=live[2].position-zero;
    close(unit,skinned ? glm::vec3(.125f,.25f,.375f) : glm::vec3(-.125f,.5f,.1875f));
    sample({7,.25});
    close(live[2].position,zero+unit*.46875f);
    sample({1,1},{7,1},.25f);
    close(live[2].position,zero+unit*1.5f);
    sample({3,1});
    check(attributes.tangents[0]==glm::vec4(0,1,0,skinned ? -1 : 1),"Posed tangent lost handedness");
    sample({2,1});
    close(live[0].normal,glm::normalize(skinned ? glm::vec3(0,.75f,1) : glm::vec3(0,.375f,2)));
    const auto loop=[&] {
        for (unsigned i=0;i<128;++i) {
            poses[1].first={unsigned(1+i%7),double(127-i)/127};
            sample({0,double(i)/127});
        }
    };
    loop();
    const auto start=allocations.load();
    watching=true;
    loop();
    watching=false;
#if !defined(_ITERATOR_DEBUG_LEVEL) || _ITERATOR_DEBUG_LEVEL==0
    check(allocations.load()==start,"Steady mixed morph updates allocated");
#else
    (void)start;
#endif
    poses={};
    sample({});
    std::cout << "Animated morph pose, skinned=" << skinned << " solver=" << charge.solverBytes << '\n';
    if (!gpu) return;
    using cosmic::DebugView;
    using cosmic::RenderPath;
    using cosmic::RayMode;
    cosmic::RendererOptions options;
    options.validate=true;
    options.rays=rays ? (skinned ? RayMode::Automatic : RayMode::Software) : RayMode::Off;
    options.gpuSkinning=compute;
    options.ambient=cosmic::AmbientMode::Off;
    options.antialiasing=cosmic::AntiAliasing::Off;
    options.optics=false;
    cosmic::View camera{{0,1.8f,7},{0,1.8f,0},.8f};
    if (skinned && !rays) {
        // Check the previous position of a morph beside an untouched
        // skinned sibling, then retire it on a held or color-only frame.
        auto motion=options;
        motion.debug=DebugView::Velocity;
        motion.path=compute ? RenderPath::Visibility : RenderPath::GBuffer;
        cosmic::Renderer velocity(cosmic::OffscreenTarget{320,180},geometry,cosmic::standard::shaders(geometry),motion);
        sample({1,0});
        check(velocity.render(camera,scene),"Missing initial morph velocity frame");
        const auto measure=[&](ca::Time time,bool moving) {
            sample(time);
            const auto file=f.root/"Velocity.exr";
            check(velocity.render(camera,scene,cosmic::pathToUtf8(file).c_str()),"Morph velocity frame failed");
            velocity.waitIdle();
            const LinearCapture image(file,320,180);
            const auto speed=[&](size_t x) {
                const auto pixel=image.rgb[110*320+x];
                return std::abs(pixel.r-.5f)+std::abs(pixel.g-.5f);
            };
            check(speed(114)<.001f && (moving ? speed(178)>.02f : speed(178)<.001f),
                  "Morph motion history was lost, stale or leaked to another section");
        };
        measure({1,1},true);
        measure({1,1},false);
        measure({1,0},true);
        measure({4,1},false);
        measure({6,1},false);
        sample({});
    }
    if (!rays) {
        options.path=!skinned ? RenderPath::Visibility : compute ? RenderPath::GBuffer : RenderPath::Forward;
        options.debug=!skinned ? DebugView::Base : compute ? DebugView::Normal : DebugView::Lit;
    }
    cosmic::Renderer renderer(cosmic::OffscreenTarget{320,180},geometry,cosmic::standard::shaders(geometry),options);
    view.releaseUpload();
    camera.lighting.daylight.direction=glm::normalize(glm::vec3(.3f,.6f,1));
    camera.lighting.sunLux=2200;
    camera.lighting.skyLux=900;
    camera.lighting.ev100=9;
    camera.cut=true;
    const auto capture=[&](ca::Time time,const char* name) {
        sample(time);
        const auto file=std::string(skinned ? "Mixed" : "Matrix")+name+".png";
        const auto image=(output.empty() ? f.root : output)/file;
        auto frame=camera;
        frame.resetTransport=true;
        check(renderer.render(frame,scene,cosmic::pathToUtf8(image).c_str()),"Morph capture failed");
        renderer.waitIdle();
        return read(image);
    };
    const auto still=capture({1,0},"Zero");
    const auto color=capture({4,1},"Color");
    const auto stats=renderer.sceneStats();
    check(stats.poseVertices==4 && !stats.skinnedVertices && stats.poseUploadBytes==4*(sizeof(cosmic::Vertex)+48),
          "Morph upload lost an attribute or rewrote an untouched skin");
    const auto tangent=capture({3,1},"Tangent");
    const auto base=capture({5,1},"BaseUV");
    const auto extra=capture({6,1},"NormalUV");
    if (options.debug==DebugView::Base)
        check(still!=color && still!=base && still==tangent && still==extra,
              "Visibility shading mixed, dropped or reused stale color and UV streams");
    if (options.debug==DebugView::Normal)
        check(still!=tangent && still!=extra && still==color && still==base,
              "G-buffer ignored the authored tangent or the third texture coordinate");
    check(still!=capture({0,1},"Extended"),"The animated shape did not reach rasterization");
    if (renderer.info().rays==RayMode::Hardware)
        check(renderer.sceneStats().geometryRefits!=0,"A moving morph did not refit ray geometry");
    check(still==capture({1,0},"Seek"),"Morph seek did not restore the original image");
    poses[1].first={0,1};
    view.sampleAll(poses,&workers);
    check(still==capture({1,0},"Parked"),"A hidden morph changed another slot's image");
    scene.setVisible(parked,true);
    check(still!=capture({1,0},"Revealed"),"A revealed morph reused stale geometry");
    scene.setVisible(parked,false);
    check(still==capture({1,0},"Hidden"),"Morph visibility changed the remaining pose");
    const auto stable=renderer.memoryStats().allocatedBytes();
    for (unsigned i=0;i<16;++i) {
        sample({0,double(i)/15});
        check(renderer.render(camera,scene),"Mixed morph frame failed");
    }
    renderer.waitIdle();
    check(renderer.memoryStats().allocatedBytes()==stable,"Morph frames grew GPU memory");
}

void mountedComponents() {
    namespace sc=cosmic::scene;
    Fixture fixture;
    auto json=change(exampleJson(),R"("name":"Tip")",R"("name":"Tip","children":[3])");
    json=change(json,R"("name":"Leaf")",
        R"("name":"Leaf","extensions":{"KHR_lights_punctual":{"light":1}})");
    json=change(json,R"("name":"Root","children":[0]}])",
        R"("name":"Root","children":[0]},
           {"name":"Boom","camera":0,"translation":[0,3,5],"extensions":{"KHR_lights_punctual":{"light":0}}}],
           "cameras":[{"type":"perspective","perspective":{"yfov":0.72,"znear":0.1}}],
           "extensionsUsed":["KHR_lights_punctual"],"extensionsRequired":["KHR_lights_punctual"],
           "extensions":{"KHR_lights_punctual":{"lights":[
                {"type":"spot","spot":{"innerConeAngle":0.1,"outerConeAngle":0.4},"intensity":5},
                {"type":"point","intensity":8}]}})");
    const auto source=fixture.root/"Mounted.glb";
    write(source,glb(json,exampleBytes()));
    const auto library=cc::createProject(source,fixture.directory,fixture.options);
    const auto character=cc::Character::fromLibrary(library);
    const auto doc=sc::Document::load(fixture.scene);
    check(character && character->rig().nodes().size()==4 && doc.objects.size()==3,
          "Omitted a light or camera on an actor or a joint");
    const auto verify=[&](const cc::Character& actor) {
        auto edited=doc;
        auto& root=edited.objects.front();
        check(root.mesh && !root.light && !root.camera && root.mesh->asset==1,"Unexpected controller");
        const auto id=root.transform.id;
        root.scripts={170};
        sc::Session game(edited);
        const std::array<sc::AssetId,1> scripts{170};
        cc::CharacterScene cast(actor,game,scripts);
        check(cast.lights().size()==2 && cast.bindings().mounts().size()==2,
              "Incomplete actor components");
        sc::CameraRig cameras;
        std::array<cc::CharacterFrame,1> frames{{{id,170,0,0,1}}};
        const auto inspect=[&](float x,float y) {
            cameras.capture(game);
            cameras.sample(cast.bindings());
            close(cameras.pose().eye,{x,4+y,5});
            close(cameras.pose().target,{x,4+y,4});
            close(cast.lights()[0].position,{x+51,0,0});
            close(cast.lights()[1].position,{x,4+y,5});
            close(cast.lights()[1].spot.direction,{0,0,-1});
        };
        float x=0;
        for (auto tick:{0u,60u,240u,120u,15u}) {
            frames[0].firstTick=tick;
            cast.sample(frames,120);
            inspect(x,float(tick)/60);
            const auto move=sc::Transform{id,0,glm::translate(glm::mat4(1),glm::vec3(++x,0,0))};
            game.transform(game.revision(),std::span(&move,1));
            cast.publish(game);
            inspect(x,float(tick)/60);
            check(!cast.sample(frames,120),"Unchanged actor mount caused a spurious update");
        }
    };
    verify(*character);
    verify(*cc::Character::openEditable(fixture.recipe,character->motionBytes(),1));
    const auto pack=fixture.root/"MountedCooked";
    character->saveNew(pack);
    verify(*cc::Character::openPacked(pack));
    cc::CharacterOptions options;
    options.withScenery=true;
    options.textureSize=16;
    const auto solo=cc::Character::createProject(source,fixture.root/"Separate",options);
    check(solo->scenery() && sc::Document::load(fixture.root/"Separate"/"Actors.scene.json").objects.size()==3,
          "The dedicated character workflow lost actor components");
    auto& prefab=fixture.options.selection.model.emplace();
    prefab.id[0]=std::byte{1};
    prefab.project[0]=std::byte{2};
    prefab.name="Equipment";
    const auto placed=cc::createProject(source,fixture.root/"Drop",fixture.options);
    const auto grouped=cc::Loader(1).readModel(fixture.root/"Drop"/"Game.library.json",*placed,0);
    const auto rows=grouped.objects();
    check(rows.size()==4 && rows.back().camera && rows.back().camera->output==sc::CameraOutput::Disabled &&
          rows.back().mount && rows.back().mount->offset==2 && rows.back().transform.parent==rows[1].transform.id,
          "Dropping an animated camera lost its controller or took over the game view");
    sc::Session transfer(doc);
    std::vector<sc::PrefabAssetMap> maps{{sc::AssetKind::Mesh,rows[1].mesh->asset,901}};
    for (auto material:rows[1].mesh->materials)
        if (std::ranges::none_of(maps,[&](auto map){return map.kind==sc::AssetKind::Material && map.source==material;}))
            maps.push_back({sc::AssetKind::Material,material,material+500});
    const auto copy=transfer.remapPrefab(transfer.revision(),grouped,prefab.project,prefab.id,maps,{},{});
    check(copy.objects()[1].mesh->asset==901 && copy.objects()[2].mount->asset==901 &&
          copy.objects()[3].mount->asset==901 && rows[2].mount->asset==1 && rows[3].mount->asset==1,
          "Prefab transfer did not remap all mounted components with their controller");
    std::cout<<"Actor lights, camera and placement passed live playback, editing and packed reload\n";
}

void sharedActorInstances(bool rigid,bool gpu=false,cosmic::RayMode mode=cosmic::RayMode::Off,bool compute=true) {
    namespace sc=cosmic::scene;
    Fixture fixture;
    const auto source=fixture.root/"Moving group.glb";
    // A mirrored node on an instanced rigid mesh has already been
    // applied to its placement. Keep its material single-sided. Joints
    // can deform a skin through itself, so exercise both sides there.
    write(source,instancedCharacter(rigid,false,!rigid && gpu));
    auto assets=cc::createProject(source,fixture.directory,fixture.options);
    auto character=cc::Character::fromLibrary(assets);
    auto doc=sc::Document::load(fixture.scene);
    check(doc.objects.size()==4 && character->parts().size()==1,"Lost instance layout");
    doc.objects.front().scripts={170};
    const auto root=doc.objects.front().transform.id;
    sc::Session game(doc);
    const std::array<sc::AssetId,1> scripts{170};
    cc::CharacterScene cast(*character,game,scripts);
    auto& target=cast.target();
    check(cast.controllers()==1 && cast.slots()==1 && target.records().size()==3 &&
          target.posedVertices().size()==character->influences().size(),
          "Animation instances duplicated mesh storage or playback state");
    const auto inspect=[&](float x,float translation) {
        for (size_t i=0;i<3;++i) {
            const auto& row=doc.objects[i];
            const auto& instance=target.instance(*target.find({row.transform.id,0}));
            const auto offset=glm::vec3(row.mesh->attributes.pose()->local[3]);
            const auto point=glm::vec3(instance.world*glm::vec4(target.posedVertices().front().position,1));
            if (rigid) check(instance.lower.w==0 && (glm::determinant(glm::mat3(instance.world))<0)==(x<0),
                             "An instanced reflection was applied twice");
            close(point,{translation+3-.5f*x+(rigid ? x*offset.x : offset.x),4+offset.y,offset.z});
        }
    };
    std::array<cc::CharacterFrame,1> frames{{{root,170,0,0,0}}};
    float translation=0;
    for (unsigned tick:{0u,60u,120u,180u,240u,180u,120u,33u}) {
        frames.front().firstTick=tick;
        cast.sample(frames,120);
        const float scale=1.f-float(tick)/120.f;
        inspect(scale,translation);
        auto moved=doc.objects.front().transform;
        moved.local[3].x=++translation;
        game.transform(game.revision(),std::span(&moved,1));
        cast.publish(game);
        inspect(scale,translation);
        const auto revision=target.instanceRevision();
        check(!cast.sample(frames,120) && target.instanceRevision()==revision,
              "Stationary animated instance dirtied its draw packet");
    }
    const auto revision=target.instanceRevision();
    frames.front().firstClip=999;
    try {
        cast.sample(frames,120);
        throw std::runtime_error("Accepted an invalid clip on a shared placement");
    } catch (const std::out_of_range&) {}
    check(revision==target.instanceRevision(),"An invalid playback cursor changed instance transforms");
    if (gpu) {
        using namespace cosmic;
        constexpr uint32_t side=128;
        const auto geometry=cast.geometry();
        RendererOptions settings;
        settings.validate=true;
        const bool rays=mode!=RayMode::Off;
        settings.rays=mode;
        settings.gi=GlobalIllumination::Environment;
        settings.pathTrace=rays;
        settings.reference={1,0,17};
        settings.multisample=false;
        settings.gpuSkinning=compute;
        settings.antialiasing=AntiAliasing::Off;
        settings.ambient=AmbientMode::Off;
        settings.optics=false;
        Renderer renderer(OffscreenTarget{side,side},geometry,standard::shaders(geometry),settings);
        cast.releaseUpload();
        check(renderer.info().pickingAvailable && renderer.info().pathTracingActive==rays,
              "Missing renderer support for animated instance checks");
        std::vector<uint32_t> image(side*side);
        uint64_t counter=0;
        frames.front().firstClip=0;
        for (auto tick:{60u,120u,180u,0u}) {
            frames.front().firstTick=tick;
            cast.sample(frames,120);
            const auto scale=1.f-float(tick)/120.f;
            for (size_t i=0;i<3;++i) {
                const auto& row=doc.objects[i];
                const auto offset=glm::vec3(row.mesh->attributes.pose()->local[3]);
                const glm::vec3 center{translation+3+offset.x*(rigid ? scale : 1.f),5+offset.y,offset.z};
                View view{center+glm::vec3(0,0,4),center,.8f};
                view.cut=true;
                view.resetTransport=true;
                view.pick=PickRequest{{.51f,.49f},++counter};
                renderer.renderDisplay(view,target,image);
                const auto result=renderer.pollPick();
                check(result && result->id==counter && bool(result->hit)==(tick!=120) &&
                      (!result->hit || (result->hit->instance==target.find({row.transform.id,0}).value() &&
                                        glm::distance(result->hit->world,center)<.1f)),
                      "Visible GPU instance disagrees with its authored position or collapsed pose");
            }
        }
        std::cout<<"Animated instance GPU picking passed with rigid="<<rigid<<" backend="<<int(renderer.info().rays)<<'\n';
    }
    std::cout<<"Shared animated placement and actor edits passed\n";
}

// A copied assembly has its own cursor. Reparenting another copy's
// child must move playback as well as the editable transform. During
// play the live graph can disagree with the immutable source document.
void controllerTransfer(bool grouped) {
    namespace sc=cosmic::scene;
    Fixture fixture;
    const auto source=fixture.root/"Mounted group.glb";
    write(source,instancedCharacter(true,true));
    const auto library=cc::createProject(source,fixture.directory,fixture.options);
    const auto character=cc::Character::fromLibrary(library);
    auto doc=sc::Document::load(fixture.scene);
    check(character && doc.objects.size()==4 && doc.objects.back().mount,"Lost an animated camera mount");
    const auto first=doc.objects.front().transform.id;
    auto copy=doc.objects[1].transform;
    auto branch=doc.objects.back().transform;
    const auto lamp=branch.id;
    if (grouped) {
        // A user-created organizational group may be inserted after
        // the attachment in storage order, with or without siblings.
        branch.id=++doc.lastId;
        doc.objects.back().transform.parent=branch.id;
        auto& group=doc.objects.emplace_back();
        group.name="Lighting";
        group.transform=branch;
    }
    doc.objects.front().scripts={170};
    sc::Session game(std::move(doc));
    const auto second=game.duplicate(game.revision(),game.world().find(first));
    const sc::Transform move{second,0,glm::translate(glm::mat4(1),{16,0,0})};
    game.transform(game.revision(),std::span(&move,1));
    const std::array<sc::AssetId,1> scripts{170};
    const auto verify=[&](const cc::Character& actor,sc::Session& scene) {
        cc::CharacterScene cast(actor,scene,scripts);
        check(cast.controllers()==2 && cast.slots()==2,"Copies did not retain independent controllers");
        const std::array<cc::CharacterFrame,2> frames{{{first,170,0,0,0},{second,170,180,0,0}}};
        const auto inspect=[&](bool transferred) {
            cast.publish(scene);
            cast.sample(frames,120);
            const auto& target=cast.target();
            const auto& instance=target.instance(*target.find({copy.id,0}));
            const auto* mount=cast.bindings().mount(lamp);
            check(mount && mount->camera,"Missing copied camera");
            check(cast.lights().size()==2,"Missing copied light");
            const glm::vec3 expected(transferred ? 18.f : 5.f,5,3);
            check(mount->owner==(transferred ? second : first),"A reparented light retained its previous owner");
            close(glm::vec3(mount->world()[3]),expected);
            close(cast.lights()[0].position,expected);
            close(cast.lights()[1].position,{18,5,3});
            close(glm::vec3(instance.world[3]),{transferred ? 23.f : -5.f,5,0});
            check(instance.identity.z==uint32_t(transferred),"Mesh copy retained its previous pose slot");
        };
        inspect(false);
        copy.parent=branch.parent=second;
        scene.transform(scene.revision(),std::array{copy,branch});
        inspect(true);
        scene.undo(scene.revision());
        inspect(false);
        scene.redo(scene.revision());
        inspect(true);
        scene.undo(scene.revision());
        scene.enterPlay(scene.revision());
        inspect(false);
        const auto& graph=scene.world();
        const auto play=[&](sc::ObjectId parent) {
            const auto update=[&](sc::ObjectId id) {
                return sc::TransformEdit{graph.find(id),{},graph.find(parent)};
            };
            scene.simulate(std::array{update(copy.id),update(branch.id)});
        };
        play(second);
        inspect(true);
        play(first);
        inspect(false);
        scene.leavePlay(scene.revision());
        inspect(false);
    };
    verify(*character,game);
    const auto pack=fixture.root/"Transferred";
    character->saveNew(pack);
    auto reopened=sc::Session(sc::Document::decode(game.document().encode()));
    verify(*cc::Character::openPacked(pack),reopened);
    std::cout<<"Independent controllers, edit and simulated attachment transfers passed\n";
}

// Camera and spot share a boom. A separately keyed point has its own
// playback clock. An optional mesh can be stationary or independently
// animated. The source positions are deliberately asymmetric.
std::string equipmentSource(bool mesh,bool moving=false) {
    std::string data;
    for (float value:{0.f,2.f, 0.f,0.f,3.f, 4.f,0.f,3.f, 1.f,1.f,0.f, 1.f,7.f,0.f}) append(data,value);
    std::string json=R"({
      "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,3]}],
      "nodes":[{"name":"Boom","children":[1,2],"translation":[0,0,3]},
               {"name":"Shot","translation":[1,0,2],"camera":0},
               {"name":"Beam","translation":[-2,1,-1],"extensions":{"KHR_lights_punctual":{"light":0}}},
               {"name":"Ball","translation":[1,1,0],"extensions":{"KHR_lights_punctual":{"light":1}}}],
      "cameras":[{"type":"perspective","perspective":{"yfov":0.76,"znear":0.12}}],
      "extensionsUsed":["KHR_lights_punctual"],"extensionsRequired":["KHR_lights_punctual"],
      "extensions":{"KHR_lights_punctual":{"lights":[
          {"type":"spot","spot":{"innerConeAngle":0.1,"outerConeAngle":0.4},"intensity":3},
          {"type":"point","intensity":7}]}},
      "buffers":[{"byteLength":56}],
      "bufferViews":[{"buffer":0,"byteLength":8},{"buffer":0,"byteOffset":8,"byteLength":24},
                     {"buffer":0,"byteOffset":32,"byteLength":24}],

      "accessors":[{"bufferView":0,"componentType":5126,"type":"SCALAR","count":2,"min":[0],"max":[2]},
                   {"bufferView":1,"componentType":5126,"type":"VEC3","count":2},
                   {"bufferView":2,"componentType":5126,"type":"VEC3","count":2}],
      "animations":[{"name":"Sweep","samplers":[{"input":0,"output":1},{"input":0,"output":2}],
                     "channels":[{"sampler":0,"target":{"node":0,"path":"translation"}},
                                 {"sampler":1,"target":{"node":3,"path":"translation"}}]}]
    })";
    if (mesh) {
        for (float value:{2.f,1.f,1.f, 4.f,1.f,1.f, 2.f,3.f,1.f}) append(data,value);
        json=change(json,R"("nodes":[0,3])",R"("nodes":[0,3,4])");
        json=change(json,R"("light":1}}}])",R"("light":1}}},
            {"name":"Panel","mesh":0}],"meshes":[{"primitives":[{"attributes":{"POSITION":3}}]}])");
        json=change(json,R"("byteLength":56)",R"("byteLength":92)");
        json=change(json,R"("byteOffset":32,"byteLength":24}])",R"("byteOffset":32,"byteLength":24},
                      {"buffer":0,"byteOffset":56,"byteLength":36}])");
        json=change(json,R"("bufferView":2,"componentType":5126,"type":"VEC3","count":2}])",
            R"("bufferView":2,"componentType":5126,"type":"VEC3","count":2},
               {"bufferView":3,"componentType":5126,"type":"VEC3","count":3,"min":[2,1,1],"max":[4,3,1]}])");
        if (moving) json=change(json,R"("node":3,"path":"translation"}}])",
            R"("node":3,"path":"translation"}},
                {"sampler":0,"target":{"node":4,"path":"translation"}}])");
    }
    return glb(json,data);
}

// No authored model owns the identity node that joins separate rigs.
// A valid footer must not allow a single hidden bit on that node to
// disable every unrelated mesh, camera attachment and lamp in the pack.
void sharedRootSwitches(bool precise) {
    Fixture fixture;
    const auto source=fixture.root/"Source.glb";
    const auto [json,payload]=switchDocument(true);
    write(source,glb(json,payload));
    const auto first=cc::createProject(source,fixture.directory,fixture.options);
    cc::SourceSelection selection;
    auto& prefab=selection.model.emplace();
    prefab.id[0]=std::byte{1};
    prefab.project[0]=std::byte{2};
    prefab.name="Second";
    cc::Loader loader(1);
    auto nextSource=source;
    if (precise) {
        auto [modelData,geometry]=orderedFixture();
        addAssociate(modelData,geometry);
        addPreciseOrigins(modelData,geometry);
        nextSource=fixture.root/"Precision.glb";
        write(nextSource,glb(modelData,geometry));
    }
    auto added=loader.stageSource(fixture.recipe,first,nextSource,fixture.root/"Second",selection);
    const auto combined=cc::Character::fromLibrary(added.library);
    check(combined && combined->sources().size()==2,"Missing independent node switches");
    const auto packed=fixture.root/"Combined";
    combined->saveNew(packed);
    const auto file=packed/"Motion.crig",model=fixture.root/"Together.cpack",index=fixture.root/"Together.cindex";
    cc::StreamPack::saveNew(*added.library,model,index);
    auto stream=cc::StreamPack::open(model,index,64ull<<20);
    const auto good=read(file);
    const auto complete=cc::Character::openPacked(packed);
    const auto active=cc::CharacterMotion::openIndexed(stream,file,64ull<<20);
    check(complete->sources().size()==2 && active->sources().size()==2 &&
          complete->skeletonDigest()==active->skeletonDigest(),"Valid combined switches changed on reopen");
    const auto doc=cosmic::scene::Document::load(fixture.scene);
    {
        // Keep the first source's lamp after replacing its parent with a
        // different asset. The indexed page need not load the old geometry.
        auto changed=doc;
        auto found=std::ranges::find_if(changed.objects,[](const auto& entry){return entry.mesh && entry.name=="Front";});
        check(found!=changed.objects.end(),"Missing source actor");
        const auto initial=found->mesh->asset;
        const auto& replacement=combined->parts()[combined->sources()[1].firstPart];
        const auto* mesh=added.library->mesh(replacement.mesh);
        check(mesh!=nullptr,"Missing second-source mesh");
        found->mesh=cosmic::scene::Mesh{mesh->id,mesh->materials};
        auto page=stream.prepare(changed,{});
        check(std::ranges::none_of(page->meshes(),[&](const auto& item){return item.id==initial;}),
              "The level retained a replaced mesh");
        cosmic::scene::Session session(changed);
        cc::CharacterScene cast(*active,*page,1,{});
        cast.publishWithControllers(session,{});
        check(cast.lights().size()==1,"An unselected owner changed its detached lamp's visibility");
    }
    const auto next=combined->sources()[1].firstNode;
    for (auto node:{next-1,next}) for (bool detach:{false,true}) {
        auto wrong=doc;
        const auto mounted=std::ranges::find_if(wrong.objects,[](const auto& entry){return bool(entry.mount);});
        check(mounted!=wrong.objects.end(),"Missing camera attachment");
        auto& row=*mounted;
        auto link=*row.mount;
        const auto* part=combined->part(link.asset);
        check(part!=nullptr,"Missing actor attachment source");
        link.offset=int32_t(node)-int32_t(part->rigNode);
        row.mount=cosmic::scene::ActorMount(link);
        if (detach) row.transform.parent=0;
        cosmic::scene::Session session(wrong);
        reject([&]{ cc::CharacterScene cast(*combined,session,{}); });
    }
    std::string pivot;
    append(pivot,ca::none);
    append(pivot,uint32_t(0));
    append(pivot,uint32_t(1));
    for (int i=0;i<16;++i) append(pivot,i%5 ? 0.f : 1.f);
    const auto offset=good.find(pivot);
    check(good.at(7)==(precise ? 15 : 14) && offset!=std::string::npos && good.find(pivot,offset+1)==std::string::npos,
          "Expected a unique shared identity node");
    for (unsigned bit:{1u,2u,4u,8u}) {
        auto wrong=good.substr(0,good.size()-32);
        wrong.at(offset+8)=char(1+2*bit);
        const auto digest=cc::Digest::compute(wrong);
        wrong.append(reinterpret_cast<const char*>(digest.bytes.data()),digest.bytes.size());
        write(file,wrong);
        reject([&]{ cc::Character::openPacked(packed); });
        reject([&]{ cc::CharacterMotion::openIndexed(stream,file,64ull<<20); });
    }
    write(file,good);
    std::cout<<"Cross-source switch validation passed packed and indexed checks\n";
}

void detachedActor() {
    namespace sc=cosmic::scene;
    Fixture fixture;
    const auto source=fixture.root/"Parts.glb";
    write(source,instancedCharacter(true,true));
    const auto library=cc::createProject(source,fixture.directory,fixture.options);
    const auto actor=cc::Character::fromLibrary(library);
    auto doc=sc::Document::load(fixture.scene);
    check(actor && doc.objects.size()==4 && doc.objects[1].mesh,"Missing grouped actor");
    doc.objects.front().scripts={170};
    const auto owner=doc.objects.front().transform.id;
    auto child=doc.objects[1].transform;
    const auto offset=glm::vec3(doc.objects[1].mesh->attributes.pose()->local[3]);
    const std::array<sc::AssetId,1> scripts{170};
    const std::array<cc::CharacterFrame,1> frames{{{owner,170,180,0,0}}};
    sc::Session scene(doc);
    cc::CharacterScene cast(*actor,scene,scripts,2);
    const auto inspect=[&](bool detached) {
        cast.publish(scene);
        cast.sample(frames,120);
        const auto& world=cast.target();
        const auto& root=world.instance(world.find({owner,0}).value());
        const auto& part=world.instance(world.find({child.id,0}).value());
        check(root.identity.z==uint32_t(detached) && part.identity.z==0,"A detached mesh shared a live pose");
        close(glm::vec3(part.world[3]),{3+(detached ? 1.f : -.5f)*offset.x,4+offset.y,offset.z});
    };
    inspect(false);
    child.parent=0;
    scene.transform(scene.revision(),std::array{child});
    inspect(true);
    scene.undo(scene.revision());
    inspect(false);
    scene.enterPlay(scene.revision());
    const auto& graph=scene.world();
    scene.simulate(std::array{sc::TransformEdit{graph.find(child.id),{},sc::Entity{}}});
    inspect(true);
    scene.simulate(std::array{sc::TransformEdit{graph.find(child.id),{},graph.find(owner)}});
    inspect(false);
    scene.leavePlay(scene.revision());
    inspect(false);
}

// An animated source hides its branch at rest. A lamp detached from the
// controller returns to those authored values until it is attached again.
void detachedSwitches(bool hiddenLeaf) {
    namespace sc=cosmic::scene;
    Fixture fixture;
    const auto source=fixture.root/"Detached.glb";
    auto [json,payload]=switchDocument(true);
    if (hiddenLeaf)
        json=change(json,R"("name":"Front","mesh":0,"camera":0,"extensions":{)",
                    R"("name":"Front","mesh":0,"camera":0,"extensions":{"KHR_node_visibility":{"visible":false},)");
    write(source,glb(json,payload));
    const auto library=cc::createProject(source,fixture.directory,fixture.options);
    const auto actor=cc::Character::fromLibrary(library);
    auto doc=sc::Document::load(fixture.scene);
    sc::ObjectId front{},rear{};
    sc::Transform lamp{};
    for (auto& row:doc.objects) {
        if (row.mesh && row.name=="Front") {
            front=row.transform.id;
            row.scripts={170};
        } else if (row.mesh) rear=row.transform.id;
        else if (row.mount && row.camera) lamp=row.transform;
    }
    check(actor && front && rear && lamp.id && lamp.parent==front,"Missing authored switch attachment");
    const std::array<sc::AssetId,1> scripts{170};
    const std::array<cc::CharacterFrame,1> frames{{{front,170,120,0,0}}};
    const auto exercise=[&](cc::CharacterScene& cast,sc::Session& scene) {
        auto checkParent=[&](sc::ObjectId owner) {
            cast.publishWithControllers(scene,scripts);
            cast.sample(frames,120);
            const auto* mount=cast.bindings().mount(lamp.id);
            check(mount && mount->owner==owner && mount->camera,"Detached camera/lamp retained an old parent");
            const auto visible=owner==front && !hiddenLeaf;
            check(bool(mount->sample.nodeFlags&sc::Object::hidden)!=visible &&
                  cast.lights().size()==(visible ? 2u : 1u),"Detached lamp lost its authored visibility");
            check(!cast.sample(frames,120),"Stable mount changed a renderer revision");
        };
        checkParent(front);
        auto place=lamp;
        place.parent=rear;
        scene.transform(scene.revision(),std::array{place});
        checkParent(rear);
        scene.undo(scene.revision());
        checkParent(front);
        scene.redo(scene.revision());
        checkParent(rear);
        scene.undo(scene.revision());
        scene.enterPlay(scene.revision());
        checkParent(front);
        const auto move=[&](sc::ObjectId parent) {
            const auto& graph=scene.world();
            scene.simulate(std::array{sc::TransformEdit{graph.find(lamp.id),{},
                                                       parent ? graph.find(parent) : sc::Entity{}}});
            checkParent(parent);
        };
        move(0);
        move(rear);
        move(front);
        scene.leavePlay(scene.revision());
        checkParent(front);
    };
    {
        sc::Session scene(doc);
        cc::CharacterScene cast(*actor,scene,scripts);
        exercise(cast,scene);
    }
    const auto packed=fixture.root/"Curves";
    actor->saveNew(packed);
    const auto pack=fixture.root/"Curves.cpack",index=fixture.root/"Curves.cindex";
    cc::StreamPack::saveNew(*library,pack,index);
    auto stream=cc::StreamPack::open(pack,index,64ull<<20);
    const auto motion=cc::CharacterMotion::openIndexed(stream,packed/"Motion.crig",64ull<<20);
    const auto selection=stream.prepare(doc,{});
    sc::Session scene(sc::Document::decode(doc.encode()));
    cc::CharacterScene cast(*motion,*selection,1,{});
    exercise(cast,scene);
}

void independentComponents(bool mesh,bool moving) {
    namespace sc=cosmic::scene;
    Fixture fixture;
    const auto source=fixture.root/"Equipment.glb";
    write(source,equipmentSource(mesh,moving));
    const auto library=cc::createProject(source,fixture.directory,fixture.options);
    const auto actor=cc::Character::fromLibrary(library);
    check(actor && actor->parts().size()==size_t(moving) && actor->nodeTracks().size()==2 &&
          library->meshes().size()==size_t(mesh),"Unexpected geometry or controllers in the camera rig");
    auto doc=sc::Document::load(fixture.scene);
    std::vector<sc::ObjectId> anchors;
    for (auto& item:doc.objects) if (item.mount && item.mount->controller()) {
        check(!item.mesh && !item.camera && !item.light,"Unexpected transform root payload");
        anchors.push_back(item.transform.id);
        item.scripts={170};
    }
    check(anchors.size()==2 && doc.objects.size()==anchors.size()+3+size_t(mesh),
          "Independent branches adopted unrelated animation owners");
    const std::array<sc::AssetId,1> scripts{170};
    const auto verify=[&](cc::CharacterScene& cast,sc::Session& scene) {
        check(cast.controllers()==2 && cast.bindings().mounts().size()==3 && cast.lights().size()==2,
              "Incomplete independent controller set");
        std::array<cc::CharacterFrame,2> frames{{{anchors[0],170,60,0,0},{anchors[1],170,180,0,0}}};
        const auto inspect=[&](float x,float y) {
            cast.sample(frames,120);
            sc::CameraRig cameras;
            cameras.capture(scene);
            cameras.sample(cast.bindings());
            close(cameras.pose().eye,{x+1,0,5});
            close(cameras.pose().target,{x+1,0,4});
            close(cast.lights()[0].position,{x-2,1,2});
            close(cast.lights()[0].spot.direction,{0,0,-1});
            close(cast.lights()[1].position,{1,y,0});
            check(cast.target().records().size()==size_t(mesh),"Animation created a phantom mesh");
        };
        inspect(1,5.5f);
        const sc::Transform move{anchors[0],0,glm::translate(glm::mat4(1),{16,0,0})};
        scene.transform(scene.revision(),std::span(&move,1));
        cast.publish(scene);
        inspect(17,5.5f);
        frames[0].firstTick=0;
        frames[1].firstTick=30;
        inspect(16,1.75f);
    };
    const auto checkLibrary=[&](const cc::Character& asset) {
        sc::Session game(sc::Document::decode(doc.encode()));
        cc::CharacterScene cast(asset,game,scripts);
        verify(cast,game);
    };
    checkLibrary(*actor);
    checkLibrary(*cc::Character::openEditable(fixture.recipe,actor->motionBytes(),1));
    const auto packed=fixture.root/"Equipment";
    actor->saveNew(packed);
    checkLibrary(*cc::Character::openPacked(packed));
    const auto pack=fixture.root/"Equipment.cpack",index=fixture.root/"Equipment.cindex";
    const auto motion=fixture.root/"Equipment.crig";
    cc::StreamPack::saveNew(*library,pack,index);
    actor->stageNew(fixture.root/"Pair.cpack",motion);
    auto stream=cc::StreamPack::open(pack,index,64ull<<20);
    const auto rig=cc::CharacterMotion::openIndexed(stream,motion,64ull<<20);
    // Recompute the integrity footer to exercise the directory and
    // ownership checks in both decoders, not just file integrity.
    const auto file=packed/"Motion.crig";
    const auto good=read(file);
    check(good.size()>=124 && good[7]==11 && good[56]==2,"Unexpected tracked motion layout");
    check(cc::CharacterMotion::openIndexed(stream,file,64ull<<20)->nodeTracks().size()==2,
          "The packed controller file disagreed with the indexed scene");
    const auto damaged=[&](size_t offset,char value) {
        auto body=good.substr(0,good.size()-32);
        body.at(offset)=value;
        const auto digest=cc::Digest::compute(body);
        body.append(reinterpret_cast<const char*>(digest.bytes.data()),digest.bytes.size());
        write(file,body);
        reject([&]{ cc::Character::openPacked(packed); });
        reject([&]{ cc::CharacterMotion::openIndexed(stream,file,64ull<<20); });
    };
    damaged(56,0); // Controller count
    damaged(60,0); // Zero ID
    damaged(76,good[60]); // Duplicate ID
    damaged(88,good[72]); // Aliased rig node
    damaged(88,127); // Node beyond this source
    if (mesh) damaged(60,char(library->meshes().front().id)); // Mesh ID collision
    write(file,good);
    const auto selected=stream.prepare(doc,{});
    sc::Session game(doc);
    cc::CharacterScene cast(*rig,*selected,moving ? 3 : 2,{});
    cast.publishWithControllers(game,scripts);
    verify(cast,game);
    auto& prefab=fixture.options.selection.model.emplace();
    prefab.id[0]=std::byte{1};
    prefab.project[0]=std::byte{2};
    prefab.name="Equipment";
    const auto placed=cc::createProject(source,fixture.root/"Drop",fixture.options);
    const auto grouped=cc::Loader(1).readModel(fixture.root/"Drop"/"Game.library.json",*placed,0);
    const auto rows=grouped.objects();
    check(rows.size()==doc.objects.size()+1 &&
          std::ranges::count_if(rows,[](const auto& row){return row.mount && row.mount->controller();})==2 &&
          std::ranges::count_if(rows,[](const auto& row){return row.camera &&
              row.camera->output==sc::CameraOutput::Disabled && row.mount &&
              row.mount->kind==sc::ActorNode::Kind::Track;})==1,
          "Prefab lost independent motion or took over the game camera");
    std::cout<<"Independent cameras and lights passed editable, packed, indexed and prefab reloads\n";
}

void assembled() {
    namespace sc=cosmic::scene;
    Fixture fixture;
    const auto path=fixture.root/"Ensemble.glb";
    write(path,glb(castJson(),exampleBytes()));
    cc::CharacterOptions import;
    import.withScenery=true;
    import.firstMesh=71;
    import.textureSize=16;
    auto character=cc::Character::open(path,import);
    auto doc=*character->scenery();
    const auto parts=character->parts();
    {
        cc::CharacterView direct(*character,2,{});
        for (uint32_t i=0;i<parts.size();++i) {
            const auto handle=direct.addPart(parts[i].mesh,glm::mat4(1),1);
            check(direct.target().instance(handle).identity.z==2+parts.size()+i,
                  "Direct SDK assembly selected the wrong mesh");
        }
        reject([&]{ direct.addPart(1); });
    }
    std::array<sc::AssetId,1> types{14};
    for (const auto& part:parts) {
        sc::Object actor;
        actor.name=character->rig().nodes()[part.rigNode].name;
        const auto* mesh=character->library()->mesh(part.mesh);
        actor.mesh=sc::Mesh{mesh->id,mesh->materials};
        actor.transform.id=++doc.lastId;
        if (part.parent) actor.transform.parent=5;
        else actor.scripts={14};
        doc.objects.push_back(std::move(actor));
    }
    sc::Session game(doc);
    const auto estimate=character->estimate(2);
    cc::CharacterScene cast(*character,game,types,2,{estimate.uploadBytes,estimate.solverBytes});
    check(cast.controllers()==2 && cast.slots()==2 &&
          cast.geometry().deformation->jointCount()==estimate.remappedJoints,
          "Jacket or prop consumed a separate slot or remap estimate");
    cast.releaseUpload();
    auto& target=cast.target();
    const auto posed=character->influences().size();
    check(target.posedVertices().size()==2*posed,"Wrong dynamic vertex count");
    const auto slot=[&](uint64_t object) {
        return target.instance(*target.find({object,0})).identity.z;
    };
    check(slot(5)==2 && slot(6)==3 && slot(7)==8 && slot(8)==5,
          "An attached mesh inherited a different controller's slot");
    std::array<cc::CharacterFrame,2> frames{{{5,14},{7,14}}};
    const auto first=target.posedVertices()[0].position;
    const auto jacket=target.posedVertices()[parts[1].firstVertex].position;
    const auto sword=target.posedVertices()[parts[3].firstVertex].position;
    const auto other=target.posedVertices()[posed+parts[2].firstVertex].position;
    ca::LocalEdit shift{2,{{3,0,0}}};
    frames[0].edits=&shift;
    frames[0].editCount=1;
    check(cast.sample(frames,120),"Actor edit did not reach the renderer");
    const glm::vec3 offset(3,0,0);
    close(target.posedVertices()[0].position,first+offset);
    close(target.posedVertices()[parts[1].firstVertex].position,jacket+offset);
    close(target.posedVertices()[parts[3].firstVertex].position,sword+offset);
    close(target.posedVertices()[posed+parts[2].firstVertex].position,other);
    const auto pack=fixture.root/"Combined.cpack",index=fixture.root/"Combined.cindex";
    const auto motion=fixture.root/"Combined.crig";
    cc::StreamPack::saveNew(*character->library(),pack,index);
    character->stageNew(fixture.root/"Pair.cpack",motion);
    auto stream=cc::StreamPack::open(pack,index,64ull<<20);
    auto rig=cc::CharacterMotion::openIndexed(stream,motion,64ull<<20);
    sc::Document single;
    single.objects.push_back(doc.objects[6]);
    single.lastId=7;
    auto selected=stream.prepare(single,{});
    check(selected->meshes().size()==1 && selected->meshes().front().id==73,"Wrong indexed skin subset");
    sc::Session second(std::move(single));
    const auto uploadBytes=cc::LevelUpload::requiredBytes(*selected,2,rig.get());
    check(uploadBytes==selected->usage().residentBytes+selected->meshes().front().cookedBytes(),
          "Second actor was omitted from upload estimates");
    cc::CharacterScene subset(*rig,*selected,2,{uploadBytes,estimate.solverBytes});
    subset.publishWithControllers(second,types);
    close(subset.target().posedVertices()[0].position,other);
    const std::array<cc::CharacterFrame,1> play{{{7,14,120,0,1}}};
    check(subset.sample(play,120),"Second actor lost its independent animation after indexed loading");
    std::cout << "Multiple skeletons, attached clothing and a hand prop survived full and selective uploads\n";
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
    ca::LocalEdit shift{2,{{3,0,0}}};
    rows[1].edits=&shift;
    rows[1].editCount=1;
    check(cast.sample(rows,120),"Ignored gameplay bone override");
    checkVertex(1,-.5f);
    checkVertex(2,3.5f);
    shift.value.translation.x=6;
    check(cast.sample(rows,120),"Reused a stale gameplay override");
    checkVertex(2,6.5f);
    rows[1].edits=nullptr;
    reject([&]{ cast.sample(rows,120); });
    rows[1].editCount=0;
    check(cast.sample(rows,120),"Removing a gameplay override left a stale pose");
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
        if (i==2) invalid[1].flags=4;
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

void mixed(bool gpu,bool rays,bool compute,const fs::path& output,bool projection=false) {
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
    // Changing only a material should settle after its first publication,
    // even under the rig's exact solver cap. Check a static and a skinned
    // object against the same mixed library.
    for (const auto& shape:asset->library()->meshes().first(2)) {
        sc::Document single;
        auto& item=single.objects.emplace_back();
        item.transform.id=++single.lastId;
        item.name="Switch";
        item.mesh=sc::Mesh{shape.id,{1}};
        sc::Session world(std::move(single));
        world.setCatalog(world.revision(),asset->library()->catalog());
        const auto initial=cc::SceneAssets::Selection(asset->library(),world.document());
        const cc::SceneAssets::Limits limits{.solverBytes=one.solverBytes};
        const auto select=[&](sc::AssetId material) {
            world.setComponents(world.revision(),world.world().find(1),sc::Mesh{shape.id,{material}},{},{});
            return cc::SceneAssets::Selection(asset->library(),world.document());
        };
        auto second=select(2);
        second.retain(initial,limits);
        const cc::SceneAssets both(second);
        cc::CharacterScene editable(*asset,both,1,{UINT64_MAX,one.solverBytes});
        for (sc::AssetId material:{2u,1u,2u}) {
            auto current=select(material);
            current.retain(second,limits);
            check(current==second,"Alternating material IDs rebuilt a mixed-rig binding");
            editable.publishWithControllers(world,{});
            const auto& target=editable.target();
            const auto handle=target.find({1,0});
            check(handle && target.materialBindings(*handle).front()==material-1,
                  "Retained material binding displayed the wrong appearance");
        }
    }
    {
        const cc::SceneAssets scenery({asset->library(),doc});
        sc::Session world(doc);
        cc::CharacterScene editable(*asset,scenery,1,{});
        editable.publishWithControllers(world,{});
        check(!editable.geometry().deformation && !editable.geometry().backgroundOnly && !editable.controllers(),
              "Unplaced rig changed the static scenery");
        if (asset->nodeTracks().empty())
            reject([&] { (void)static_cast<const cc::CharacterMotion&>(*asset).estimate(
                scenery.meshes(),scenery.usage().residentBytes,1); });
    }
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
    if (projection) {
        const auto frame=std::ranges::find(doc.objects,"Frame",&sc::Object::name);
        check(frame!=doc.objects.end(),"Missing scenery parent");
        const auto apply=[&](glm::vec3 scale) {
            auto transform=frame->transform;
            transform.local=glm::scale(transform.local,scale);
            game.transform(game.revision(),std::array{transform});
            cast.publish(game);
            cast.sample(frames,120);
            check(renderer.render(view,target),"Failed to update charted projection");
            renderer.waitIdle();
            const auto stats=renderer.sceneStats();
            if (cached) {
                check(stats.movingReceivers && (scale.z==0 ? stats.surfaceTexels==stats.movingReceivers :
                      stats.surfaceTexels==stats.surfaceDemand && stats.surfaceTexels>stats.movingReceivers),
                      "Projected scenery reserved inverse-dependent lighting tasks or lost restored charts");
            }
        };
        const auto before=capture("ProjectionFull.png");
        apply({1,1,0});
        const auto flat=capture("ProjectionPlane.png");
        apply({0,0,0});
        check(flat!=capture("ProjectionPoint.png"),"Retained scenery did not cover any pixels");
        apply({-1,2,0});
        apply({1,1,1});
        check(before==capture("ProjectionRecovered.png"),"Restored charted scenery changed appearance");
        return;
    }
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

void extendedWeights(bool gpu,bool compute,const fs::path& output,bool dual=false,bool ordered=false,bool associate=false) {
    Fixture f;
    const auto source=f.root/"Extended.glb";
    auto json=change(extendedJson(),R"("byteLength":188)",R"("byteLength":252)");
    json=change(json,R"("byteOffset":164,"byteLength":24}])",
        R"("byteOffset":164,"byteLength":24},{"buffer":0,"byteOffset":188,"byteLength":64}])");
    json=change(json,R"("bufferView":6,"componentType":5126,"type":"VEC3","count":2}])",
        R"("bufferView":6,"componentType":5126,"type":"VEC3","count":2},
           {"bufferView":7,"componentType":5126,"type":"VEC4","count":4}])");
    json=change(json,R"("POSITION":0)",R"("POSITION":0,"TANGENT":10)");
    auto sourceBytes=extendedBytes();
    for (unsigned i=0;i<4;++i)
        for (auto v:{.6f,.8f,0.f,-1.f}) append(sourceBytes,v);
    if (ordered) {
        std::tie(json,sourceBytes)=orderedFixture();
        // Ordered deformation uses direct vertices even without morphs.
        // Keep authored attributes beyond the fixed vertex channels.
        write(f.root/"Pattern.png",image(maskPink));
        json=change(json,R"("byteLength":460)",R"("byteLength":556)");
        json=change(json,R"("byteOffset":268,"byteLength":192}])",
            R"("byteOffset":268,"byteLength":192},{"buffer":0,"byteOffset":460,"byteLength":64},
               {"buffer":0,"byteOffset":524,"byteLength":32}])");
        json=change(json,R"("bufferView":7,"componentType":5126,"type":"VEC4","count":4}])",
            R"("bufferView":7,"componentType":5126,"type":"VEC4","count":4},
               {"bufferView":10,"componentType":5126,"type":"VEC4","count":4},
               {"bufferView":11,"componentType":5126,"type":"VEC2","count":4}])");
        json=change(json,R"("POSITION":0)",
            R"("POSITION":0,"COLOR_0":11,"TEXCOORD_0":12,"TEXCOORD_1":12,"TEXCOORD_2":12)");
        json=change(json,R"("materials":[{"doubleSided":true}])",
            R"("materials":[{"doubleSided":true,"pbrMetallicRoughness":{
               "baseColorTexture":{"index":0},"metallicRoughnessTexture":{"index":0,"texCoord":1}},
               "normalTexture":{"index":0,"texCoord":2}}],
               "textures":[{"source":0}],"images":[{"uri":"Pattern.png"}])");
        for (int i=0;i<4;++i)
            for (float v:{.125f*(i+1),.375f,.875f,1.f}) append(sourceBytes,v);
        for (int i=0;i<4;++i)
            for (float v:{.125f*(i+1),.25f}) append(sourceBytes,v);
        if (associate) addAssociate(json,sourceBytes,12);
    } else if (dual) std::tie(json,sourceBytes)=dualFixture(true);
    write(source,glb(json,sourceBytes));
    cc::CharacterOptions import;
    import.textureSize=16;
    import.chartDensity=0;
    auto asset=cc::Character::open(source,import);
    asset->saveNew(f.root/"Extended");
    asset=cc::Character::openPacked(f.root/"Extended");
    const auto budget=cc::CharacterView::required(*asset,1);
    // Two ten-weight rows and one five-weight row after corner splitting.
    // The single DQ influence fits in the unused half of the last word.
    if (ordered) check(budget.uploadBytes==asset->library()->stats().payloadBytes,
                       "Ordered skin allocated unused joint streams");
    else check(budget.uploadBytes==asset->library()->stats().payloadBytes+(13+6)*16,
               "The extended GPU stream escaped the upload budget");
    auto limit=budget;
    --limit.uploadBytes;
    try {
        cc::CharacterView insufficient(*asset,1,limit);
        throw std::runtime_error("A short extended skin budget was accepted");
    } catch (const std::length_error&) {}
    cc::CharacterView actor(*asset,1,budget);
    const auto handle=actor.add();
    const auto geometry=actor.geometry();
    const auto& layout=*geometry.deformation;
    auto& target=actor.target();
    if (ordered) check(target.contains(handle) && !layout.jointCount() && layout.skinWeights().empty() &&
                       layout.sections().front().morph,"Ordered pose used the normalized joint stream");
    else check(target.contains(handle) && layout.jointCount()==10 && layout.skinWeights().size()==6 &&
          layout.sections().front().skin.elements.size()==(dual ? 26u : 25u) && layout.skinWeights()[0].extended() &&
          layout.skinWeights()[1].dualWeight()==(dual ? .375f : 0.f) &&
          !layout.skinWeights()[2].extended() && geometry.tangentRanges.size()==1 &&
          geometry.vertexTangents.size()==6 && geometry.vertexTangents[0]==glm::vec4(.6f,.8f,0,-1),
          "Incorrect extended skin or tangent upload");
    check(actor.sample({0,1}),"Extended skin seek did not reach the renderer");
    const auto posed=target.posedVertices();
    if (dual) {
        ca::Pose pose(asset->rig());
        pose.sample({0,1});
        const auto& rest=asset->library()->meshes().front().data->vertices;
        for (uint32_t i=0;i<rest.size();++i)
            close(posed[i].position,asset->skinPosition(i,pose.palette(),rest[i].position,pose.jointBases(),
                                                         pose.jointOrigins()));
        if (associate) close(posed[0].position,{.5f,0,0});
        else check(std::abs(posed[0].position.y)>.01f,"Dual quaternion pose did not rotate");
        if (ordered) {
            close(posed[2].position,associate ? glm::vec3(1.25f,2,0) : glm::vec3(.05f,.875f,0));
            const auto attributes=target.morphAttributes(0);
            const auto& base=*asset->library()->meshes().front().data;
            check(!base.colors.empty() && !base.additionalUV.empty() &&
                  std::ranges::equal(attributes.colors,base.colors) &&
                  std::ranges::equal(attributes.additionalUV,base.additionalUV),
                  "Ordered pose lost vertex colors or additional texture coordinates");
            if (associate) {
                ca::LocalEdit edit;
                edit.node=asset->rig().joints()[11].node;
                edit.value.translation={.25f,.25f,0};
                edit.value.scale={-2,.25f,1};
                cc::CharacterPose request;
                request.first={0,1.};
                request.layers.edits=std::span(&edit,1);
                const auto changed=[&] {
                    check(actor.sampleAll(std::span(&request,1)),"Missed a relative reference edit");
                    const auto streams=target.morphAttributes(0);
                    check(std::ranges::equal(streams.colors,base.colors) &&
                          std::ranges::equal(streams.additionalUV,base.additionalUV),
                          "Relative reference edit damaged a non-position stream");
                    return streams.tangents[2];
                };
                // The linear branch blends one quarter identity with
                // three quarters diag(-1,2,1). Its tangent must change
                // direction and its handedness must flip exactly once.
                const auto reflected=changed();
                close(target.posedVertices()[2].position,{-1.f,3.3125f,0});
                close(target.posedVertices()[2].normal,{0,0,1});
                close(glm::vec3(reflected),glm::normalize(glm::vec3(-.3f,1.4f,0)));
                check(reflected.w==1.f,"Lost tangent handedness on a reflected relative frame");
                edit.value.scale.x=0;
                const auto collapsed=changed();
                close(target.posedVertices()[2].position,{-.0625f,.6875f,0});
                close(glm::vec3(collapsed),{.6f,.8f,0});
                check(collapsed.w==-1.f,"Stale tangent handedness after a collapsed reference");
                actor.sample({0,1});
            }
        }
    } else {
        close(posed[0].position,{-.5f+(157.5f+111)/255,0,0});
        close(posed[1].position,{.5f+76.4f/255,0,0});
        close(posed[2].position,{2.4f,2,0});
    }
    close(posed[3].position,posed[0].position);
    close(posed[4].position,posed[2].position);
    actor.sample({});
    if (!gpu) return;
    cosmic::RendererOptions options;
    options.validate=true;
    options.rays=cosmic::RayMode::Off;
    options.gpuSkinning=compute;
    options.ambient=cosmic::AmbientMode::Off;
    options.antialiasing=cosmic::AntiAliasing::Off;
    options.optics=false;
    cosmic::Renderer renderer(cosmic::OffscreenTarget{320,180},geometry,cosmic::standard::shaders(geometry),options);
    actor.releaseUpload();
    cosmic::View view{{1,1,5},{1,1,0},.8f};
    view.lighting.daylight.direction=glm::normalize(glm::vec3(.3f,.6f,1));
    view.lighting.sunLux=2200;
    view.lighting.skyLux=900;
    view.lighting.ev100=9;
    view.cut=true;
    auto capture=[&](const char* name) {
        const auto image=(output.empty() ? f.root : output)/name;
        auto frame=view;
        frame.resetTransport=true;
        check(renderer.render(frame,target,cosmic::pathToUtf8(image).c_str()),"Extended skin render failed");
        renderer.waitIdle();
        return read(image);
    };
    const auto rest=capture(associate ? "AssociateRest.png" : ordered ? "OrderedRest.png" : dual ? "DualRest.png" : "ExtendedRest.png");
    actor.sample({0,1});
    const auto slide=capture(associate ? "AssociateSlide.png" : ordered ? "OrderedSlide.png" : dual ? "DualSlide.png" : "ExtendedSlide.png");
    check(rest!=slide,"A joint in a later weight set failed to animate");
    const auto stable=renderer.memoryStats().allocatedBytes();
    for (unsigned i=0;i<12;++i) {
        actor.sample({0,i/12.});
        check(renderer.render(view,target),"Missed extended skin frame");
    }
    actor.sample({});
    check(capture(associate ? "AssociateFinal.png" : ordered ? "OrderedFinal.png" : dual ? "DualFinal.png" : "ExtendedFinal.png")==rest &&
          renderer.memoryStats().allocatedBytes()==stable,
          "Extended animation seek changed the image or increased GPU allocation");
    if (dual && !ordered) {
        // A procedural FBX clock can cross a hemisphere boundary within
        // a single representable float matrix. Only the exact basis moves.
        const auto& part=layout.sections().front();
        const auto& row=layout.skinWeights().front();
        const auto moving=part.skin.elements[row.firstElement()+row.elementCount()-1].joint;
        auto frame=[](double degrees) {
            auto m=glm::rotate(glm::dmat4(1),glm::radians(degrees),glm::dvec3(0,0,1));
            m[3]={1,1,0,1};
            return m;
        };
        const auto fixed=frame(-135.),a=frame(45.-1.e-7),b=frame(45.+1.e-7);
        std::vector<cosmic::SkinTransform> joints(part.skin.jointCount,cosmic::SkinTransform(glm::mat4(fixed)));
        std::vector<glm::dmat3> bases(part.skin.jointCount,glm::dmat3(fixed));
        joints[moving]=cosmic::SkinTransform(glm::mat4(a));
        check(joints[moving]==cosmic::SkinTransform(glm::mat4(b)),"Expected equal rounded palettes");
        const cosmic::PoseUpdate edits[]{{part.primitive,cosmic::PoseUpdate::OrientedJoints{joints,bases}}};
        bases[moving]=glm::dmat3(a);
        target.setPose(edits);
        const auto left=capture("DualBefore.png");
        bases[moving]=glm::dmat3(b);
        target.setPose(edits);
        check(capture("DualAfter.png")!=left && renderer.memoryStats().allocatedBytes()==stable,
              "Dual quaternion hemisphere transition was lost or reallocated the renderer");
    }
}

void zeroScale(bool rigid) {
    Fixture f;
    const auto file=f.root/"Visibility.glb";
    write(file,zeroScaleGlb(rigid));
    cc::CharacterOptions options;
    options.textureSize=16;
    cc::Character::open(file,options)->saveNew(f.root/"Packed");
    cc::CharacterView view(*cc::Character::openPacked(f.root/"Packed"));
    auto& scene=view.target();
    const auto handle=view.add();
    const auto rest=scene.deformation()->rest();
    const auto checkPose=[&](ca::Time time,glm::vec3 scale,bool visible=true) {
        view.sample(time);
        const auto live=scene.posedVertices();
        check(scene.instance(handle).visible()==visible && live.size()==rest.size() && !rest.empty(),
              "Scale animation changed visibility or lost the mesh");
        for (size_t i=0;i<live.size();++i) {
            close(live[i].position,glm::vec3(3,4,0)+rest[i].position*scale);
            close(live[i].normal,{0,0,1});
        }
        check(!view.sample(time),"Repeated scale sample invalidated the pose");
    };
    checkPose({},glm::vec3(0));
    checkPose({0,1},{0,1,1});
    checkPose({0,2},{-1,1,1});
    scene.setVisible(handle,false);
    checkPose({1,0},glm::vec3(0),false);
    checkPose({1,2},{1,1,0},false);
    scene.setVisible(handle,true);
    checkPose({2,std::nextafter(2.,0.)},glm::vec3(1));
    checkPose({2,2},{-1,1,1});
    checkPose({},glm::vec3(0));
}

void flatHierarchy() {
    namespace sc=cosmic::scene;
    Fixture f;
    const auto source=f.root/"Mixed.glb",folder=f.root/"Stage";
    auto json=change(stageJson(),R"("name":"Frame")",R"("name":"Frame","scale":[0,0,0])");
    json=change(json,R"("name":"Right")",R"("name":"Right","scale":[0,0,0])");
    write(source,glb(json,exampleBytes()));
    cc::CharacterOptions options;
    options.withScenery=true;
    options.textureSize=16;
    cc::Character::open(source,options)->saveNew(folder);
    const auto asset=cc::Character::openPacked(folder);
    auto doc=sc::Document::load(folder/"Scenery.scene.json");
    const auto& skin=asset->library()->meshes().front();
    auto& actor=doc.objects.emplace_back();
    actor.transform.id=++doc.lastId;
    actor.name="Animated";
    actor.mesh=sc::Mesh{skin.id,skin.materials};
    auto named=[&](std::string_view name) {
        for (const auto& item:doc.objects) if (item.name==name) return item.transform;
        throw std::runtime_error("Missing collapsed object");
    };
    auto parent=named("Frame"),left=named("Left"),right=named("Right");
    check(glm::mat3(parent.local)==glm::mat3(0) && glm::mat3(right.local)==glm::mat3(0),
          "Cooked scenery replaced a zero rest scale");
    sc::Session scene(doc);
    cc::CharacterScene cast(*asset,scene,{});
    auto& target=cast.target();
    const auto entry=[&](sc::ObjectId id)->const cosmic::InstanceData& {
        return target.instance(target.find({id,0}).value());
    };
    const auto collapsed=[&] {
        check(!entry(left.id).hasArea() && !entry(right.id).hasArea() &&
              entry(left.id).visible() && !entry(actor.transform.id).projected(),
              "A collapsed parent changed visibility or another instance");
    };
    collapsed();
    const auto apply=[&](sc::Transform transform) {
        scene.transform(scene.revision(),std::array{transform});
        cast.publish(scene);
    };
    left.local[3].x=-4;
    apply(left);
    collapsed();
    const auto rotated=glm::rotate(glm::translate(glm::mat4(1),{3,4,0}),.61f,{0,0,1});
    parent.local=glm::scale(rotated,{-2,.5f,0});
    apply(parent);
    const auto checkPlane=[&] {
        check(entry(left.id).projected() && entry(left.id).hasArea() && !entry(right.id).hasArea(),
              "Projected parent did not retain the child's own collapse");
        close(glm::vec3(entry(left.id).world[3]),glm::vec3(parent.local*left.local[3]));
    };
    checkPlane();
    scene.undo(scene.revision());
    cast.publish(scene);
    collapsed();
    scene.redo(scene.revision());
    cast.publish(scene);
    checkPlane();
    parent.local=glm::scale(rotated,{-2,.5f,1});
    apply(parent);
    check(!entry(left.id).projected() && !entry(right.id).hasArea(),"Restoring the parent rewrote a child");
    right.local=glm::mat4(1);
    apply(right);
    check(!entry(right.id).projected() && entry(right.id).world==parent.local,
          "Restored child did not use the edited parent");
}

cosmic::RendererOptions chartSettings(cosmic::RayMode mode,bool compute,bool coverage) {
    using namespace cosmic;
    RendererOptions settings;
    settings.validate=true;
    settings.rays=mode;
    settings.gpuSkinning=compute;
    settings.gi=mode==RayMode::Off ? GlobalIllumination::Environment : GlobalIllumination::SurfaceCache;
    if (coverage) settings.debug=DebugView::CacheCoverage;
    settings.antialiasing=AntiAliasing::Off;
    settings.ambient=AmbientMode::Off;
    settings.multisample=false;
    settings.optics=false;
    return settings;
}

// CacheCoverage uses green for resolved hits and magenta for misses.
std::pair<size_t,size_t> chartPixels(std::span<const uint32_t> image) {
    size_t covered{},missed{};
    for (uint32_t color:image) {
        const auto r=(color>>16)&255,g=(color>>8)&255,b=color&255;
        covered+=g>r && g>b;
        missed+=g<r && g<b;
    }
    return {covered,missed};
}

// One mirrored node is evaluated by the pose solver. Another reflection
// can come from its parent or from the instance in the scene. None of
// these should change which authored side survives back-face culling.
void chartWinding(cosmic::RayMode mode,bool compute,bool render) {
    using namespace cosmic;
    constexpr uint32_t side=144;
    for (bool morph:{false,true}) for (bool both:{false,true}) {
        Fixture fixture;
        auto json=exampleJson(),payload=exampleBytes();
        const auto start=json.find(R"("scenes":)");
        json.replace(start,json.find(R"("buffers":)")-start,R"("scenes":[{"nodes":[0]}],
            "nodes":[{"children":[1]},{"mesh":0,"scale":[-1,1,1]}],
            "meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1,"material":0}]}],
            "materials":[{"doubleSided":false,"pbrMetallicRoughness":{
                "baseColorFactor":[0.25,0.25,0.25,1],"metallicFactor":0}}],
            "animations":[{"samplers":[{"input":5,"output":9}],
                "channels":[{"sampler":0,"target":{"node":0,"path":"scale"}}]}],
            )");
        if (both) json=change(json,R"("doubleSided":false)",R"("doubleSided":true)");
        if (morph) {
            json=change(json,R"("material":0)",R"("material":0,"targets":[{"POSITION":8}])");
            json=change(json,R"("path":"scale"}}]}])",R"("path":"scale"}}]},
                {"samplers":[{"input":5,"output":5}],
                 "channels":[{"sampler":0,"target":{"node":1,"path":"weights"}}]}])");
            json=change(json,R"("bufferView":7,)",R"("bufferView":7,"min":[0,0,1],"max":[0,0,1],)");
        }
        constexpr float endpoint[]{-1,1,1};
        std::memcpy(payload.data()+368,endpoint,sizeof(endpoint));
        const auto path=fixture.root/"Winding.glb";
        write(path,glb(json,payload));
        cc::CharacterOptions import;
        import.textureSize=16;
        cc::Character::open(path,import)->saveNew(fixture.root/"Packed");
        auto asset=cc::Character::openPacked(fixture.root/"Packed");
        cc::CharacterView actor(*asset,2,cc::CharacterView::required(*asset,2));
        auto& scene=actor.target();
        const auto handle=actor.add(), parked=actor.add(glm::mat4(1),1);
        scene.setVisible(parked,false);
        const auto geometry=actor.geometry();
        check(bool(geometry.deformation->sections().front().morph)==morph,"Wrong pose evaluation path");
        check(scene.instance(handle).lower.w<0,"Lost the reflected bind pose");
        const auto copy=scene.duplicate(handle,glm::mat4(1));
        check(scene.instance(copy).lower.w<0,"A duplicate lost the current local winding");
        scene.remove(copy);
        std::array<cc::CharacterPose,2> poses{};
        poses[1].first={0,2};
        actor.sampleAll(poses);
        check(scene.instance(handle).lower.w<0 && scene.instance(parked).lower.w==0,
              "Two reflected nodes failed to cancel on a parked actor");
        ca::LocalEdit edit;
        edit.node=asset->rigNode();
        if (morph) poses[0].first={1,.125};
        poses[0].layers.edits=std::span(&edit,1);
        const auto set=[&](glm::vec3 scale,bool mirror) {
            edit.value.scale=scale;
            edit.value.translation={0,1-scale.y,0};
            actor.sampleAll(poses);
            scene.setTransform(handle,glm::scale(glm::mat4(1),{mirror ? -1.f : 1.f,1,1}));
            check((scene.instance(handle).lower.w<0)==(scale.x*scale.y*scale.z<0) &&
                  scene.instance(parked).lower.w==0,"A placement change overwrote local winding");
        };
        std::unique_ptr<Renderer> renderer;
        std::vector<uint32_t> image(side*side);
        uint64_t counter{},covered{};
        if (render) {
            const auto settings=chartSettings(mode,compute,true);
            renderer=std::make_unique<Renderer>(OffscreenTarget{side,side},geometry,standard::shaders(geometry),settings);
            check(renderer->info().pickingAvailable,"Missing mirrored geometry picking");
        }
        const uint64_t expected=(both ? 2ull : 1ull)*geometry.surfaces->ranges.front().count;
        for (float x:{1.f,-1.f}) for (float y:{1.f,-1.f}) for (float z:{1.f,-1.f})
            for (bool mirror:{false,true}) {
                set({x,y,z},mirror);
                if (!renderer) continue;
                for (float eye:{1.15f,-1.15f}) {
                    const float plane=morph ? .125f*z : 0.f;
                    View camera{{0,1,plane+eye},{0,1,plane},1.15f};
                    camera.pick=PickRequest{{.52f,.49f},++counter};
                    camera.cut=true;
                    camera.resetTransport=true;
                    renderer->renderDisplay(camera,scene,image);
                    const bool visible=both || eye*z>0;
                    const auto pick=renderer->pollPick();
                    check(pick && pick->id==counter && bool(pick->hit)==visible &&
                          (!visible || pick->hit->instance==handle),"Raster picking disagrees with local winding");
                    const auto [hit,miss]=chartPixels(image);
                    check(!miss && (visible ? hit>side*side/2 : !hit),"Incorrect mirrored ray coverage");
                    covered+=hit;
                    const auto stats=renderer->sceneStats();
                    // The hidden slot keeps its address, but contributes
                    // no active receivers until it is visible again.
                    check(stats.surfaceDemand==2*expected && stats.surfaceTexels==expected &&
                          stats.movingReceivers==expected,"A signed scale changed receiver residency");
                }
            }
        std::cout<<"Winding morph="<<morph<<" doubleSided="<<both<<" frames="<<counter<<" hits="<<covered<<'\n';

        // The second panel sees the test panel along a shadow ray,
        // outside the eye frustum. For indirect light place a wider
        // blocker behind the eye, facing the receiver or the sky.
        if (!renderer || both || morph) continue;
        renderer.reset();
        auto settings=chartSettings(mode,compute,false);
        settings.gi=GlobalIllumination::Environment;
        settings.debug=DebugView::SunVisibility;
        settings.denoise=false;
        scene.setVisible(parked,true);
        renderer=std::make_unique<Renderer>(OffscreenTarget{side,side},geometry,standard::shaders(geometry),settings);
        const auto probe=[&](glm::vec3 scale,bool mirror,bool indirect) {
            set(scale,mirror);
            const auto origin=indirect ? glm::vec3(0,-2,.55f) : glm::vec3(.8f,.1f,.8f);
            const auto size=indirect ? glm::vec3(6,3,1) : glm::vec3(1);
            scene.setTransform(handle,glm::scale(glm::translate(glm::mat4(1),origin),
                size*glm::vec3(mirror ? -1.f : 1.f,1,1)));
            View view{{0,1,indirect ? .5f : 1.15f},{0,1,0},1.15f};
            view.cut=true;
            view.resetTransport=true;
            view.lighting.daylight.direction=glm::normalize(glm::vec3(.8f,.1f,.8f));
            view.lighting.sunLux=indirect ? 0.f : 2200.f;
            view.lighting.skyLux=1800;
            view.lighting.ev100=9;
            double sum=0;
            const int passes=indirect ? 8 : 1;
            for (int pass=0;pass<passes;++pass) {
                renderer->renderDisplay(view,scene,image);
                view.cut=false;
                view.resetTransport=false;
                for (uint32_t y=side/4;y<side*3/4;++y) for (uint32_t x=side/4;x<side*3/4;++x)
                    sum+=float((image[y*side+x]>>8)&255);
            }
            const double level=sum/(passes*side*side/4);
            std::cout<<"Transport indirect="<<indirect<<" x="<<scale.x<<" z="<<scale.z
                     <<" mirror="<<mirror<<" level="<<level<<'\n';
            return level;
        };
        for (bool indirect:{false,true}) {
            if (indirect) {
                renderer.reset();
                settings=chartSettings(mode,compute,false);
                settings.debug=DebugView::CacheIndirect;
                renderer=std::make_unique<Renderer>(OffscreenTarget{side,side},geometry,standard::shaders(geometry),settings);
            }
            for (float x:{1.f,-1.f}) for (bool mirror:{false,true}) {
                const auto open=probe({x,1,1},mirror,indirect);
                const auto blocked=probe({x,1,-1},mirror,indirect);
                check(open-blocked>(indirect ? 20. : 170.),
                      "A reflected panel blocked light on the wrong side");
            }
        }
    }
}

// Exercise alpha cutouts and diffuse transmission in both winding
// directions. The opacity gradient leaves exactly half the sheet visible.
void chartSides(cosmic::RayMode mode,bool compute,bool render) {
    chartWinding(mode,compute,render);
    using namespace cosmic;
    constexpr uint32_t side=144;
    enum class Kind { Opaque, Cutout, Transmission };
    for (auto kind:{Kind::Opaque,Kind::Cutout,Kind::Transmission}) for (bool both:{false,true}) {
        const bool transmission=kind==Kind::Transmission;
        const bool cutout=kind==Kind::Cutout;
        Fixture f;
        auto json=exampleJson(),payload=exampleBytes();
        json=change(json,R"("name":"Copper")",both ?
            R"("name":"Copper","doubleSided":true)" : R"("name":"Copper","doubleSided":false)");
        if (transmission) {
            json=change(json,R"("asset":)",R"("extensionsUsed":["KHR_materials_diffuse_transmission"],"asset":)");
            json=change(json,R"("pbrMetallicRoughness":{)",R"("extensions":{"KHR_materials_diffuse_transmission":{
                "diffuseTransmissionFactor":0.65}},"pbrMetallicRoughness":{"metallicFactor":0,)");
        } else if (cutout) {
            json=change(json,R"("name":"Copper")",R"("name":"Copper","alphaMode":"MASK","alphaCutoff":0.5)");
            json=change(json,R"("POSITION":0)",R"("POSITION":0,"COLOR_0":11)");
            json=change(json,R"("byteLength":396)",R"("byteLength":412)");
            json=change(json,R"("byteOffset":384,"byteLength":12}])",R"("byteOffset":384,"byteLength":12},
                {"buffer":0,"byteOffset":396,"byteLength":16}])");
            json=change(json,R"("values":{"bufferView":10}}}])",R"("values":{"bufferView":10}}},
                {"bufferView":11,"normalized":true,"componentType":5121,"type":"VEC4","count":4}])");
            for (unsigned i=0;i<4;++i) append(payload,i==0 || i==3 ? 0x00ffffffu : 0xffffffffu);
        }
        const auto source=f.root/"Sides.glb";
        write(source,glb(json,payload));
        cc::CharacterOptions import;
        import.textureSize=16;
        cc::Character::open(source,import)->saveNew(f.root/"Packed");
        auto asset=cc::Character::openPacked(f.root/"Packed");
        cc::CharacterView actor(*asset);
        auto& scene=actor.target();
        const auto handle=actor.add();
        const auto geometry=actor.geometry();
        check(geometry.surfaces && geometry.surfaces->texels,"A chart fixture has no samples");
        const uint64_t expected=(both || cutout || transmission ? 2ull : 1ull)*geometry.surfaces->texels;
        check(expected && scene.draws().size()==1,"Missing surface side control");
        const auto& layer=scene.materials()[scene.draws().front().materialIndex];
        check(layer.frontOnly!=both && layer.pairedLighting()==transmission &&
              layer.alphaCutoff==(cutout ? .5f : 0.f),"Imported material sidedness, cutoff or transmission changed");
        if (!render) continue;
        const auto settings=chartSettings(mode,compute,true);
        Renderer renderer(OffscreenTarget{side,side},geometry,standard::shaders(geometry),settings);
        actor.releaseUpload();
        actor.sample({0,0});
        for (bool mirror:{false,true}) for (bool reverse:{false,true}) {
            scene.setTransform(handle,glm::scale(glm::mat4(1),{mirror ? -1.f : 1.f,1,1}));
            View view{{0,1,reverse ? -1.15f : 1.15f},{0,1,0},1.15f};
            view.cut=true;
            view.resetTransport=true;
            std::vector<uint32_t> image(side*side);
            renderer.renderDisplay(view,scene,image);
            const auto [covered,missed]=chartPixels(image);
            const auto stats=renderer.sceneStats();
            std::cout<<"Sides transmission="<<transmission<<" cutout="<<cutout<<" doubleSided="<<both<<" mirror="<<mirror
                     <<" reverse="<<reverse<<" hit="<<covered<<" miss="<<missed<<" demand="<<stats.surfaceDemand
                     <<" resident="<<stats.surfaceTexels<<" expected="<<expected<<'\n';
            check(stats.surfaceDemand==expected && stats.surfaceTexels==expected,
                  "A solid, sheet or alpha cutout changed its receiver count");
            if (reverse && !both) check(!covered && !missed,"Culled back face remained visible to rays");
            else if (!cutout) check(covered>side*side/2 && !missed,"Missing sheet or solid coverage");
            else check(covered>side*side/4 && covered<side*side/2 && !missed,"Wrong cutout coverage");
        }
    }
}

// The chart sees three repeats of a 16-pixel checkerboard across
// one metre. Losing the mip derivatives aliases every other sample.
// A sloped face also exposes overflow in the original winding test.
void chartMaterialUnits(cosmic::RayMode mode,bool compute,bool render) {
    using namespace cosmic;
    constexpr uint32_t side=144;
    std::array<std::vector<uint32_t>,2> reference, volume;
    uint64_t count{};
    enum class Material { Checker, Clear, Tinted };
    for (bool wide:{false,true}) for (auto material:{Material::Checker,Material::Clear,Material::Tinted}) {
        Fixture fixture;
        auto json=exampleJson(),payload=exampleBytes();
        const auto first=json.find(R"("scenes":)");
        json.replace(first,json.find(R"("buffers":)")-first,R"("scenes":[{"nodes":[0]}],
            "nodes":[{"mesh":0}],
            "meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":8,"TEXCOORD_0":11},
                                       "indices":1,"material":0}]}],
            "materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0},"metallicFactor":0}}],
            "textures":[{"source":0}],"images":[{"uri":"Pattern.png"}],
            "animations":[{"samplers":[{"input":5,"output":9}],
                "channels":[{"sampler":0,"target":{"node":0,"path":"scale"}}]}],
            )");
        json=change(json,R"("byteLength":396)",R"("byteLength":428)");
        json.insert(json.find("]",json.find(R"("bufferViews")")),
                    R"(,{"buffer":0,"byteOffset":396,"byteLength":32})");
        json.insert(json.rfind("]"),R"(,{"bufferView":11,"componentType":5126,"type":"VEC2","count":4})");
        for (float v:{0.f,0.f,0.f,3.f,3.f,3.f,3.f,0.f}) append(payload,v);
        const float unit=wide ? 0x1p-70f : 1.f;
        if (wide)
            json=change(json,R"("mesh":0)",R"("mesh":0,"scale":[8.470329472543003e-22,8.470329472543003e-22,8.470329472543003e-22])");
        json=change(json,R"("min":[-0.5,0,0],"max":[0.5,2,0])",wide ?
            R"("min":[-5.9029581035870565e20,0,-5.9029581035870565e20],"max":[5.9029581035870565e20,2.3611832414348226e21,2.9514790517935283e21])" :
            R"("min":[-0.5,0,-0.5],"max":[0.5,2,2.5])");
        for (size_t i=0;i<48;i+=12) {
            float point[3];
            std::memcpy(point,payload.data()+i,sizeof(point));
            point[2]=point[0]+point[1];
            for (float& v:point) v/=unit;
            std::memcpy(payload.data()+i,point,sizeof(point));
        }
        if (material!=Material::Checker) {
            // Half a metre of absorbing material in the source units.
            json=change(json,R"("scenes":)",R"("extensionsUsed":["KHR_materials_volume",
                "KHR_materials_diffuse_transmission"],"scenes":)");
            json=change(json,R"("baseColorTexture":{"index":0},"metallicFactor":0}})",R"("metallicFactor":0},
                "doubleSided":true,"extensions":{"KHR_materials_volume":{"thicknessFactor":0.5,
                "attenuationDistance":0.5,"attenuationColor":[1,1,1]},
                "KHR_materials_diffuse_transmission":{"diffuseTransmissionFactor":0.85}}})");
            if (wide) json=change(json,R"("thicknessFactor":0.5)",R"("thicknessFactor":5.9029581035870565e20)");
            if (material==Material::Tinted)
                json=change(json,R"("attenuationColor":[1,1,1])",R"("attenuationColor":[0.05,0.18,1])");
        }
        const float keys[]{unit,unit,unit,-unit,unit,unit};
        std::memcpy(payload.data()+356,keys,sizeof(keys));
        const auto source=fixture.root/"Checker.glb";
        write(source,glb(json,payload));
        write(fixture.root/"Pattern.png",image(maskPink));
        cc::CharacterOptions import;
        import.textureSize=16;
        cc::ModelUpload model;
        model.build(cc::Character::open(source,import)->library());
        auto& scene=*model.bound.target;
        const auto handle=scene.add(0,glm::scale(glm::mat4(1),glm::vec3(unit)),std::array{0u});
        const auto& instance=scene.instance(handle);
        close(glm::vec3(instance.upper-instance.lower),{1,2,3});
        const auto geometry=model.geometry();
        check(geometry.surfaces && geometry.surfaces->texels,"Missing checkerboard chart");
        if (!wide) count=geometry.surfaces->texels;
        check(count==geometry.surfaces->texels,"Local units changed checkerboard chart size");
        if (!render) continue;
        auto settings=chartSettings(mode,compute,true);
        const bool checker=material==Material::Checker;
        settings.debug=checker ? DebugView::CacheAlbedo : DebugView::Lit;
        if (!checker) settings.gi=GlobalIllumination::Environment;
        Renderer renderer(OffscreenTarget{side,side},geometry,standard::shaders(geometry),settings);
        const glm::vec3 center{0,1,1};
        const auto axis=glm::normalize(glm::vec3(.2f,-1,1));
        if (!checker) {
            View view{center+axis,center,.1f};
            view.lighting.daylight.direction=glm::normalize(glm::vec3(.2f,.25f,-1));
            view.lighting.sunLux=2200;
            view.lighting.skyLux=900;
            view.lighting.ev100=9;
            std::vector<uint32_t> pixels(side*side);
            renderer.renderDisplay(view,scene,pixels);
            auto& target=volume[material==Material::Tinted ? 1 : 0];
            if (!wide) target=std::move(pixels);
            else check(target==pixels,"Local units changed attenuation through a volume");
            continue;
        }
        for (unsigned i:{0u,1u}) {
            View view{center+(i ? -axis : axis),center,.1f};
            view.cut=true;
            view.resetTransport=true;
            std::vector<uint32_t> pixels(side*side);
            renderer.renderDisplay(view,scene,pixels);
            check(renderer.sceneStats().surfaceTexels==count,"Checkerboard did not reach the surface cache");
            if (!wide) reference[i]=std::move(pixels);
            else check(reference[i]==pixels,"Local units changed chart mips or ray winding");
        }
        check(reference[0]!=reference[1],"Checkerboard faces were indistinguishable");
    }
    check(!render || volume[0]!=volume[1],"The volume did not absorb incident light");
}

// Keep the sheet one metre wide as a placement cancels its dynamic
// X and Y scale. The underflowed world determinant still has an inverse.
// A truly collapsed Z then exercises the uncached-to-cached transition.
void chartUnits(cosmic::RayMode mode,bool compute,bool render) {
    chartMaterialUnits(mode,compute,render);
    using namespace cosmic;
    Fixture fixture;
    const auto source=fixture.root/"Placement.glb";
    write(source,chartActor(false,false));
    cc::CharacterOptions import;
    import.textureSize=16;
    const auto asset=cc::Character::open(source,import);
    cc::CharacterView actor(*asset);
    auto& scene=actor.target();
    const auto handle=actor.add();
    const auto geometry=actor.geometry();
    const auto demand=geometry.surfaces->texels;
    constexpr uint32_t side=144;
    std::unique_ptr<Renderer> cache;
    if (render)
        cache=std::make_unique<Renderer>(OffscreenTarget{side,side},geometry,standard::shaders(geometry),
                                         chartSettings(mode,compute,true));
    View view{{0,1,1.15f},{0,1,0},1.15f};
    ca::LocalEdit edit;
    edit.node=asset->rigNode();
    cc::CharacterPose pose;
    pose.layers.edits=std::span(&edit,1);
    size_t expected{};
    const auto sample=[&](float unit,float sign,bool flat) {
        edit.value.scale={1/unit,1/unit,1};
        actor.sampleAll(std::span(&pose,1));
        scene.setTransform(handle,glm::scale(glm::mat4(1),{sign*unit,unit,flat ? 0.f : unit}));
        const auto& instance=scene.instance(handle);
        check(instance.projected()==(unit!=1 || flat) && instance.hasInverse()!=flat && instance.hasArea(),
              "A unit conversion was mistaken for a collapsed chart");
        glm::vec3 lo(10),hi(-10);
        for (const auto& vertex:scene.posedSection(0)) {
            const auto p=glm::vec3(instance.world*glm::vec4(vertex.position,1));
            lo=glm::min(lo,p);
            hi=glm::max(hi,p);
        }
        close(hi-lo,{1,2,0});
        if (!cache) return;
        std::vector<uint32_t> image(side*side);
        cache->renderDisplay(view,scene,image);
        const auto stats=cache->sceneStats();
        const auto [hit,miss]=chartPixels(image);
        if (!expected) expected=hit;
        std::cout<<"Scale unit="<<unit<<" sign="<<sign<<" flat="<<flat<<" hits="<<hit<<" misses="<<miss
                 <<" demand="<<stats.surfaceDemand<<" charged="<<stats.surfaceTexels
                 <<" moving="<<stats.movingReceivers<<'\n';
        check(expected>side*side/2 && hit==(flat ? 0 : expected) && miss==(flat ? expected : 0) &&
              stats.surfaceDemand==demand && stats.surfaceTexels==(flat ? 0 : demand) &&
              stats.movingReceivers==stats.surfaceTexels,"Placement scale changed surface coverage");
    };
    sample(1,1,false);
    sample(0x1p-55f,1,false);
    sample(0x1p-55f,1,true);
    sample(0x1p-55f,1,false);
    sample(0x1p-55f,-1,false);
    sample(1,-1,false);
}

// The face normal in a receiver is packed with eight bits per component.
// A nearly tangent ray can see the other hemisphere after quantization.
// Also exercise a triangle that becomes narrower than its neighbor.
void chartPrecision(cosmic::RayMode mode,bool compute,bool gpu) {
    using namespace cosmic;
    Fixture fixture;
    auto json=change(exampleJson(),R"("sampler":0,"target":{"node":2,"path":"translation"})",
                     R"("sampler":0,"target":{"node":0,"path":"translation"})");
    auto data=exampleBytes();
    // Move just the top left vertex 7/8 of the way along the top edge.
    constexpr uint32_t root=0xff,child=0xff00;
    constexpr float tip[]{.875f,1,0};
    std::memcpy(data.data()+80,&root,sizeof(root));
    std::memcpy(data.data()+88,&child,sizeof(child));
    std::memcpy(data.data()+384,tip,sizeof(tip));
    const auto source=fixture.root/"Fold.glb";
    write(source,glb(json,data));
    cc::CharacterOptions import;
    import.textureSize=16;
    auto asset=cc::Character::open(source,import);
    cc::CharacterView actor(*asset);
    actor.add();
    auto& scene=actor.target();
    actor.sample({1,2});
    const auto posed=scene.posedSection(0);
    check(std::ranges::any_of(posed,[](const auto& v) {
        return glm::length(v.position-glm::vec3(.375f,2,0))<.00001f;
    }),"The upper triangle did not compress");
    if (!gpu) return;
    const auto geometry=actor.geometry();
    const auto settings=chartSettings(mode,compute,true);
    constexpr uint32_t side=144;
    Renderer renderer(OffscreenTarget{side,side},geometry,standard::shaders(geometry),settings);
    actor.releaseUpload();
    const auto inspect=[&](const char* name,View view,bool visible) {
        view.cut=true;
        view.resetTransport=true;
        std::vector<uint32_t> image(side*side);
        renderer.renderDisplay(view,scene,image);
        const auto [hit,miss]=chartPixels(image);
        std::cout<<"Chart "<<name<<" hits="<<hit<<" misses="<<miss<<'\n';
        return !miss && hit==(visible ? side*side : 0);
    };
    actor.sample({0,0});
    bool ok=inspect("grazing front",{{-1.6f,1,.0032f},{0,1,0},.0008f},true);
    ok&=inspect("grazing back",{{1.6f,1,-.0032f},{0,1,0},.0008f},false);
    actor.sample({1,2});
    // The compressed face occupies one corner of the original cell.
    // Its center belongs to the lower triangle, now over two chart texels
    // away in the upper triangle's frame. A neighbor still covers it.
    constexpr glm::vec3 point{.234375f/16,16.5f/16,0};
    ok&=inspect("shared cell",{point+glm::vec3(0,0,.6f),point,.0005f},true);
    check(ok,"A grazing or differentially deformed surface chose the wrong chart");
}

void chartScale(bool skinned,cosmic::RayMode mode,bool compute,bool coverage,bool gpu) {
    using namespace cosmic;
    constexpr uint32_t side=144;
    const auto render=[&](bool quantized) {
        Fixture f;
        const auto source=f.root/"Lighting.glb";
        write(source,chartActor(skinned,quantized,false,skinned));
        cc::CharacterOptions import;
        import.textureSize=16;
        cc::Character::open(source,import)->saveNew(f.root/"Packed");
        auto asset=cc::Character::openPacked(f.root/"Packed");
        cc::CharacterView actor(*asset);
        auto& scene=actor.target();
        const auto mirror=glm::scale(glm::mat4(1),{-1,1,1});
        const auto handle=actor.add(skinned ? mirror : glm::mat4(1));
        const auto back=glm::translate(glm::mat4(1),{0,0,1.6f});
        actor.add(glm::scale(back,{-1,1,-1}));
        const auto geometry=actor.geometry();
        check(geometry.surfaces && geometry.surfaces->texels,"A chart fixture has no samples");
        const uint64_t expected=2ull*geometry.surfaces->texels;
        check(!skinned || (!geometry.vertices.empty() && geometry.vertices.front().normal.z<0),
              "Fixture lost its reversed shading normals");
        std::vector<std::vector<uint32_t>> frames;
        if (!gpu) return frames;
        const auto settings=chartSettings(mode,compute,coverage);
        Renderer renderer(OffscreenTarget{side,side},geometry,standard::shaders(geometry),settings);
        actor.releaseUpload();
        check(renderer.info().pickingAvailable,"Missing charted pose picking");
        check(renderer.info().surfaceCache==(mode!=RayMode::Off),"Missing lighting charts on a posed mesh");

        View view{{0,1,1.15f},{0,1,0},1.15f};
        view.lighting.daylight.direction=glm::normalize(glm::vec3(.3f,.6f,1));
        view.lighting.sunLux=2200;
        view.lighting.skyLux=900;
        view.lighting.ev100=9;
        for (double t:{0.,.125,.375,.625}) {
            actor.sample({0,t});
            if (t==0 && !coverage) view.pick=PickRequest{{.52f,.49f},1};
            auto& image=frames.emplace_back(side*side);
            renderer.renderDisplay(view,scene,image);
            if (coverage) {
                const auto [covered,missed]=chartPixels(image);
                std::cout<<"Scale coverage t="<<t<<" hits="<<covered<<" misses="<<missed<<'\n';
                check(covered>side*side/4 && !missed,"A visible posed surface lost chart samples");
            } else if (t==0) {
                const auto pick=renderer.pollPick();
                check(pick && pick->hit && pick->hit->instance==handle &&
                      std::abs(pick->hit->world.z)<.0001f,"Wrong surface on independently encoded actors");
                view.pick.reset();
            }
            if (renderer.info().surfaceCache) {
                const auto stats=renderer.sceneStats();
                check(stats.movingReceivers==expected && stats.surfaceDemand==expected &&
                      stats.surfaceTexels==expected,"Scaled actors lost lighting charts or allocated culled faces");
            }
        }
        check(frames.front()!=frames.back(),"Changing a pose did not change the rendered frame");
        std::cout<<"Scale sample quantized="<<quantized<<" skinned="<<skinned<<" compute="<<compute
                 <<" backend="<<int(renderer.info().rays)<<" cache="<<renderer.info().surfaceCache
                 <<" chart samples="<<renderer.sceneStats().surfaceTexels<<'\n';
        return frames;
    };
    const auto a=render(false), b=render(true);
    check(a==b,"Position units changed rendered lighting");
}

void projectedPose(cosmic::RayMode mode,bool compute) {
    using namespace cosmic;
    Fixture f;
    const auto source=f.root/"Projection.glb";
    write(source,zeroScaleGlb());
    cc::CharacterOptions options;
    options.textureSize=16;
    options.chartDensity=0;
    cc::Character::open(source,options)->saveNew(f.root/"Packed");
    cc::CharacterView actor(*cc::Character::openPacked(f.root/"Packed"));
    auto& scene=actor.target();
    const auto base=glm::translate(glm::mat4(1),{-3,-5,0});
    const auto plane=glm::scale(base,{1,1,0});
    const auto handle=actor.add(base);
    // Keep an ordinary copy of the same deforming geometry in the TLAS.
    const auto spare=actor.add(glm::translate(base,{5,0,0}));
    const auto geometry=actor.geometry();
    RendererOptions settings;
    settings.validate=true;
    settings.rays=mode;
    settings.gi=GlobalIllumination::Environment;
    settings.pathTrace=mode!=RayMode::Off;
    settings.reference={1,0,17};
    settings.multisample=false;
    settings.gpuSkinning=compute;
    settings.antialiasing=AntiAliasing::Off;
    settings.ambient=AmbientMode::Off;
    settings.optics=false;
    constexpr uint32_t side=128;
    Renderer renderer(OffscreenTarget{side,side},geometry,standard::shaders(geometry),settings);
    actor.releaseUpload();
    check(renderer.info().pickingAvailable,"Missing projected geometry picking");
    check(renderer.info().pathTracingActive==settings.pathTrace,"Unexpected projection tracing mode");
    View view{{0,0,3},{0,0,0},.8f};
    view.cut=true;
    view.resetTransport=true;
    view.lighting.daylight.direction=glm::normalize(glm::vec3(.3f,.6f,1));
    view.lighting.sunLux=2200;
    view.lighting.skyLux=900;
    view.lighting.ev100=9;
    std::vector<uint32_t> image(side*side);
    uint64_t counter=0;
    const auto frame=[&](bool visible) {
        view.pick=PickRequest{{.52f,.49f},++counter};
        renderer.renderDisplay(view,scene,image);
        const auto result=renderer.pollPick();
        check(result && result->id==counter && bool(result->hit)==visible &&
              (!visible || (result->hit->instance==handle && std::abs(result->hit->world.z)<1.e-4f)),
              "Projection changed viewport picking or exposed a collapsed face");
        return image[(side/2)*side+side/2];
    };
    actor.sample({0,0});
    const auto original=frame(true);
    scene.setTransform(handle,plane);
    check(frame(true)==original,"A retained surface changed shading when flattened");
    actor.sample({0,1});
    const auto background=frame(false);
    check(original!=background,"Collapsed joint still blocked the camera");
    actor.sample({1,2});
    check(frame(true)==original,"Projected BLAS did not recover after a collapsed pose");
    scene.setTransform(handle,glm::scale(base,glm::vec3(0)));
    check(frame(false)==background,"Collapsed instance still blocked the camera");
    scene.setTransform(spare,glm::scale(base,{0,1,0}));
    check(frame(false)==background,"An entirely collapsed scene still blocked the camera");
    scene.setVisible(handle,false);
    scene.setTransform(handle,plane);
    check(frame(false)==background,"Pose update discarded authored visibility");
    scene.setVisible(handle,true);
    check(frame(true)==original,"Projected instance failed to reappear");
    scene.setTransform(handle,base);
    check(frame(true)==original,"Inverse restoration changed shading");
    if (mode==RayMode::Off) {
        // A tiny rotated skin and its reciprocal instance reproduce the
        // same screen-space triangle. Losing its cofactor normal turns
        // the lit plane edge-on, even though its positions still match.
        const glm::mat4 turn({0,0,-1,0},{0,1,0,0},{1,0,0,0},{0,0,0,1});
        constexpr float small=0x1p-20f;
        const SkinTransform pose(glm::scale(turn,{small,small,0}));
        const std::vector<SkinTransform> palette(scene.jointTransforms().size(),pose);
        scene.setSkin(0,palette);
        const auto center=glm::translate(glm::mat4(1),{0,-1,0});
        scene.setTransform(handle,glm::scale(center*glm::transpose(turn),glm::vec3(1/small)));
        check(frame(true)==original,"Scale changed the surviving skin's lighting");
    }
    std::cout<<"Scale recovery and picking passed with backend "<<int(renderer.info().rays)<<'\n';
}

void exercise(bool gpu,bool rays,bool compute,const fs::path& output) {
    if (!gpu) {
        zeroScale(false);
        zeroScale(true);
        flatHierarchy();
        controllerTransfer(false);
        controllerTransfer(true);
        sharedActorInstances(false);
        sharedActorInstances(true);
        animatedProperties();
        for (auto material:{CurveSurface::Unlit,CurveSurface::DiffuseTransmission,CurveSurface::Scattering})
            animatedSurfaces(material);
        nodeSwitches(false);
        nodeSwitches(true);
        detachedSwitches(false);
        detachedSwitches(true);
        detachedActor();
        sharedRootSwitches(false);
        sharedRootSwitches(true);
        markerInteractions();
        independentComponents(false,false);
        independentComponents(true,false);
        independentComponents(true,true);
    }
    sectionMorphs(gpu && !rays);
    animatedMorph(false,gpu,rays,compute,output);
    animatedMorph(true,gpu,rays,compute,output);
    extendedWeights(gpu,compute,output);
    extendedWeights(gpu,compute,output,true);
    extendedWeights(gpu,compute,output,true,true);
    extendedWeights(gpu,compute,output,true,true,true);
    mountedComponents();
    assembled();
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
        bool gpu=true,rays=false,compute=true,projection=false,instances=false,surfaces=false,charts=false,sides=false;
        auto backend=cosmic::RayMode::Automatic;
        fs::path output;
        for (int i=1;i<argc;++i) {
            const std::string_view flag=argv[i];
            if (flag=="--cpu") gpu=false;
            else if (flag=="--rays") rays=true;
            else if (flag=="--projection") projection=true;
            else if (flag=="--instances") instances=true;
            else if (flag=="--material-curves") surfaces=true;
            else if (flag=="--chart-scale") charts=true;
            else if (flag=="--chart-sides") sides=true;
            else if (flag=="--software-rays") backend=cosmic::RayMode::Software;
            else if (flag=="--hardware-rays") backend=cosmic::RayMode::Hardware;
            else if (flag=="--software-pose") compute=false;
            else if (flag=="--output" && i+1<argc) {
                output=cosmic::pathFromUtf8(argv[++i]);
                check(fs::create_directory(output),"Choose a fresh output directory");
            } else throw std::invalid_argument("Unknown character check option");
        }
        if (sides) {
            chartSides(backend,compute,gpu);
        } else if (charts) {
            const auto mode=rays ? backend : cosmic::RayMode::Off;
            if (rays || !gpu) {
                chartPrecision(mode,compute,gpu);
                chartUnits(mode,compute,gpu);
            }
            for (const bool skinned:{false,true}) {
                chartScale(skinned,mode,compute,false,gpu);
                if (rays && gpu) chartScale(skinned,mode,compute,true,true);
            }
        } else if (surfaces) {
            for (auto material:{CurveSurface::Unlit,CurveSurface::DiffuseTransmission,CurveSurface::Scattering})
                animatedSurfaces(material,gpu,rays ? backend : cosmic::RayMode::Off);
        } else if (instances) {
            const auto mode=rays ? backend : cosmic::RayMode::Off;
            sharedActorInstances(false,gpu,mode,compute);
            sharedActorInstances(true,gpu,mode,compute);
        } else if (projection && gpu) {
            projectedPose(rays ? backend : cosmic::RayMode::Off,compute);
            if (rays && backend==cosmic::RayMode::Automatic) projectedPose(cosmic::RayMode::Software,compute);
            mixed(gpu,rays,compute,output,true);
        } else {
            if (!gpu) {
                chartSides(backend,compute,false);
                chartUnits(backend,compute,false);
            }
            exercise(gpu,rays,compute,output);
        }
        check(!cosmic::Renderer::validationErrors(),"GPU validation errors during animation");
        return 0;
    } catch (const std::exception& e) {
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
