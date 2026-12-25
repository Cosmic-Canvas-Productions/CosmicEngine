#include "ContentFixture.hpp"
#include <Content/RenderAssets.hpp>
#include <Content/MotionView.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <iostream>

namespace {
using namespace content_test;
namespace sc=cosmic::scene;
using glm::vec3;

void motion() {
    Fixture f;
    const auto library=f.create();
    const auto& mesh=library->meshes().front();
    const auto asset=mesh.id;
    check(mesh.materials.size()==2,"Expected a two-material panel");
    sc::MeshMotion wind;
    wind.sceneWind=true;
    wind.flexibility=.1f;
    sc::MeshMotion cloth;
    cloth.kind=sc::MeshMotion::Kind::Cloth;
    cloth.axis={0,-1,0};
    cloth.wind={0,0,3};
    cloth.gust=.2f;
    cloth.contacts={{{0,0,1},{},-.08f,0,.2f},{{0,1,0},{.4f,0,-.55f},0,.3f,.6f}};
    check(sc::MeshMotion::decode(cloth.encode())==cloth,"Lost fabric settings");
    reject([] { (void)sc::MeshMotion::decode(R"({"kind":"wind","gust":0.2,"gust":0.6})"); });
    reject([] { (void)sc::MeshMotion::decode(R"({"kind":"cloth","axis":[0,0,0]})"); });
    reject([] { (void)sc::MeshMotion::decode(R"({"kind":"cloth","contacts":[{"center":[0,0,0],"radius":-1}]})"); });
    reject([] { (void)sc::MeshMotion::decode(R"({"kind":"cloth","pins":[1,1]})"); });

    sc::Document doc;
    doc.lastId=835;
    doc.environment.emplace();
    doc.environment->windX=3;
    doc.environment->windZ=4;
    const auto turn=glm::scale(glm::rotate(glm::mat4(1),1.27f,vec3{0,1,0}),vec3{2,.75f,.5f});
    // Out-of-order IDs, two independent poses and a rigid placement of
    // the same mesh. The simulated section table is in persistent ID order.
    doc.objects.push_back({{835,0,glm::mat4(1)},"Rigid",sc::Mesh{asset,mesh.materials}});
    doc.objects.push_back({{104,0,glm::mat4(1)},"Cloth",sc::Mesh{asset,mesh.materials,sc::MotionComponent(cloth)}});
    doc.objects.push_back({{21,0,turn},"Rotated",sc::Mesh{asset,mesh.materials,sc::MotionComponent(wind)}});
    doc.objects.push_back({{6,0,glm::mat4(1)},"Original",sc::Mesh{asset,mesh.materials,sc::MotionComponent(wind)}});
    const auto output=f.directory/"Motion.scene.json";
    doc.saveNew(output);
    auto scene=sc::Session::load(output);
    check(scene.document().objects[1].mesh==doc.objects[1].mesh,"Motion did not survive a cold reload");
    const auto moving=sc::planMotion(scene.document());
    check(moving==sc::MotionPlan(3,asset),"Incorrect reserved stream count");
    const sc::PlayReserve copies{scene.world().find(21),4};
    check(sc::planMotion(scene,{&copies,1})==sc::MotionPlan(6,asset),"A pooled copy reused its source motion");
    cc::RenderAssets assets(scene,scene.revision(),f.recipe,2,library);
    const auto layout=assets.geometry().deformation;
    check(layout && layout->sections().size()==6,"Private material section layout missing");
    assets.releaseUpload();

    auto sample=[&](uint64_t tick) {
        scene.finishTick(tick);
        assets.publish();
        auto& target=assets.target();
        const auto revision=target.deformationRevision();
        assets.publish();
        check(target.deformationRevision()==revision,"A repeated view advanced cloth");
        std::vector<vec3> result;
        for (size_t j=0;j<layout->sections().size();++j) {
            const auto part=layout->sections()[j].primitive;
            const auto rest=layout->rest(part);
            const auto posed=target.posedSection(part);
            check(posed.size()==rest.size(),"Motion lost vertices");
            for (size_t i=0;i<rest.size();++i) {
                const auto p=posed[i].position;
                const auto delta=p-rest[i].position;
                check(std::abs(glm::length(posed[i].normal)-1)<1e-4f,"Motion changed normal length");
                if (j<4) {
                    const auto world=j<2 ? delta : glm::mat3(turn)*delta;
                    const auto expected=rest[i].position.y>0 ? vec3{.3f,0,.4f} : vec3(0);
                    check(glm::distance(world,expected)<1e-5f,"Rotating a plant changed the world wind direction");
                } else {
                    if (rest[i].position.y>0) check(glm::length(delta)<1e-6f,"Pinned edge moved");
                    check(p.z>=-.08001f,"Cloth crossed the contact plane");
                    result.push_back(p);
                }
            }
        }
        return result;
    };

    scene.enterPlay(scene.revision());
    std::vector<vec3> first;
    for (uint64_t t=1;t<=72;++t) first=sample(t);
    check(std::ranges::any_of(first,[](vec3 p) {return p.z>.04f;}),"Cloth did not respond to wind");
    scene.leavePlay(scene.revision());
    assets.publish();
    scene.enterPlay(scene.revision());
    check(sample(72)==first,"Visual frame grouping changed fixed-step replay");
    scene.leavePlay(scene.revision());
    assets.publish();

    // Rotate the air rather than the original or the scaled placement.
    auto env=doc.environment;
    env->windX=-4;
    env->windZ=3;
    scene.editVisuals(scene.revision(),{},{},&env);
    scene.enterPlay(scene.revision());
    scene.finishTick(1);
    assets.publish();
    for (size_t j=0;j<4;++j) {
        const auto id=layout->sections()[j].primitive;
        const auto rest=layout->rest(id);
        const auto posed=assets.target().posedSection(id);
        for (size_t i=0;i<rest.size();++i) if (rest[i].position.y>0) {
            const auto delta=posed[i].position-rest[i].position;
            const auto world=j<2 ? delta : glm::mat3(turn)*delta;
            check(glm::distance(world,vec3{-.4f,0,.3f})<1e-5f,"Rotated world wind used a hidden shelter");
        }
    }
    scene.leavePlay(scene.revision());
}
} // namespace

int main() {
    try {motion();std::cout<<"Verified independent mesh wind, cloth, pinning and replay.\n";return 0;}
    catch (const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}
