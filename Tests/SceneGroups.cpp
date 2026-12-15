#include "SceneFixture.hpp"
#include <Scene/Session.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <random>

namespace {
using namespace scene_test;

const auto solid=bodyDefaults(COSMIC_DYNAMIC,COSMIC_SPHERE,{.25f,0,0});

void compare(const glm::mat4& a, const glm::mat4& b) {
    for (int c=0; c<4; ++c) for (int r=0; r<4; ++r)
        check(std::abs(a[c][r]-b[c][r])<=.000002f*std::max(1.f,std::abs(a[c][r])),
              "Grouping moved a world transform");
}

void validate(const Session& scene) {
    const auto& graph=scene.world();
    const auto independent=scene.document().compile();
    check(independent->size()==graph.size(),"Wrong group size");
    uint32_t bodies=0;
    for (uint32_t slot=0;slot<graph.size();++slot) {
        const auto a=graph.at(slot), b=independent->at(slot);
        check(graph.id(a)==independent->id(b) && graph.local(a)==independent->local(b) &&
              graph.world(a)==independent->world(b) && graph.parent(a).slot==independent->parent(b).slot &&
              bool(graph.parent(a))==bool(independent->parent(b)),"Live group differs from a fresh compilation");
        bodies+=uint32_t(bool(scene.document().objects[slot].body));
    }
    check(bodies==scene.bodyCount(),"Group body count changed");
}

void patch(Session& scene, uint64_t prior, bool added) {
    std::array<Session::OutlineRange,Session::maxOutlinePatches> edits{};
    const auto count=scene.outlinePatch(prior,edits);
    check(count && *count==3 && edits[0].first==0 && edits[1].first==3 && edits[2].first==6,
          "The editor did not receive the new root and both changed parent links");
    for (size_t i=0;i<2;++i)
        check(edits[i].removed==1 && edits[i].inserted==1,"Unexpected changed member range");
    check(edits[2].inserted==uint32_t(added) && edits[2].removed==uint32_t(!added),"Invalid root range");
    Session::OutlineRange single{};
    check(!scene.outlineRange(prior,single),"A partial update hid reparented rows");
}

void roundTrip() {
    auto input=example();
    input.objects[2].transform.local=glm::rotate(pose(3,5,-4),.38f,glm::vec3(0,1,0));
    input.objects[0].transform.local=glm::scale(pose(-1),glm::vec3(-2,.1f,4));
    input.objects[0].transform.local[2][1]+=.15f;
    input.objects.push_back({{16,4,pose(.08f,.25f,.125f)},"Submesh"});
    input.objects[5].scripts={42};
    input.objects[5].scriptFields=ScriptFields({{42,1,ObjectReference{5}},{42,2,ObjectReference{3}}});
    const auto original=input.compile();
    Session scene(input);
    const auto find=[&](ObjectId id){return scene.world().find(id);};
    scene.select(scene.revision(),find(2));
    const auto revision=scene.revision();
    const auto outline=scene.outlineRevision();
    const auto content=scene.documentState();
    const std::array members{find(4),find(5)};
    auto id=scene.group(revision,members,"Physical assembly",{},BodyComponent(solid));
    check(id==18 && scene.selection()==id && scene.revision().edit==revision.edit+1 &&
          !scene.world().contains(members[0]) && scene.bodyCount()==1,"Group did not publish once");
    check(scene.world().parent(find(4))==find(id) && scene.world().parent(find(5))==find(id) &&
          scene.world().parent(find(16))==find(4) && scene.world().parent(find(2))==find(1),
          "Wrong set of reparented branches");
    for (uint32_t slot=0; slot<original->size(); ++slot)
        check(original->matrices()[slot]==scene.world().matrices()[slot],"First pivot changed the visual pose");
    const auto grouped=scene.document().encode();
    const auto after=scene.documentState();
    validate(scene);
    patch(scene,outline,true);
    Session saved(Document::decode(grouped));
    check(saved.document().encode()==grouped && saved.bodyCount()==1,"Group did not round-trip");
    validate(saved);
    reject([&]{scene.group(scene.revision(),members,"Stale handles");});
    reject([&]{scene.group(scene.revision(),std::array{find(id)},"Nested body");});
    scene.enterPlay(scene.revision());
    reject([&]{scene.group(scene.revision(),std::array{find(5)},"While running");});
    scene.leavePlay(scene.revision());
    scene.undo(scene.revision());
    input.lastId=id;
    check(scene.selection()==2 && scene.documentState()==content && scene.bodyCount()==0 &&
          scene.document().encode()==input.encode(),"Undo did not restore original selection, links or transforms");
    validate(scene);
    patch(scene,scene.outlineRevision()-1,false);
    scene.redo(scene.revision());
    validate(scene);
    check(scene.document().encode()==grouped && scene.documentState()==after,"Group redo differed");
    const auto duplicate=scene.duplicate(scene.revision(),find(id));
    const auto copy=scene.world().subtree(find(duplicate));
    check(copy.size()==4 && scene.bodyCount()==2,"Duplicated group lost its body or a visual");
    for (auto slot : copy) {
        const auto fields=scene.document().objects[slot].scriptFields.forScript(42);
        if (!fields.empty()) {
            check(std::get<ObjectReference>(fields[0].value).id>id && std::get<ObjectReference>(fields[1].value).id==3,
                  "Group duplication changed the wrong references");
        }
    }
    scene.erase(scene.revision(),find(id));
    validate(scene);
    scene.undo(scene.revision());
    scene.undo(scene.revision());
    scene.undo(scene.revision());
    validate(scene);
    auto next=scene.group(scene.revision(),std::array{find(4)},"New branch");
    check(next>duplicate && !scene.canRedo() && !find(id),"A different group reused a persistent ID");
}

void failures() {
    auto doc=example();
    doc.objects[0].transform.local=pose(.25f);
    Session scene(doc);
    scene.rename(scene.revision(),scene.world().find(1),"Temporary name");
    scene.undo(scene.revision());
    const auto rev=scene.revision();
    const auto encoded=scene.document().encode();
    const auto bytes=scene.historyBytes();
    const auto A=scene.world().find(4), B=scene.world().find(1);
    const auto run=[&](std::span<const Entity> set,glm::mat4 m,bool physics=true) {
        scene.group(rev,set,"Pivot",m,physics ? BodyComponent(solid) : BodyComponent{});
    };
    reject([&]{run({},pose(1));});
    reject([&]{run(std::array{A,A},pose(0));});
    reject([&]{run(std::array{A,B},pose(0));});
    reject([&]{run(std::array{B,A},pose(0));});
    reject([&]{run(std::array{A,Entity{}},pose(0));});
    reject([&]{run(std::array{A},glm::mat4(0),false);});
    reject([&]{run(std::array{A},pose(1.e8f),false);});
    reject([&]{run(std::array{A},pose(100001.f));});
    reject([&]{run(std::array{A},glm::scale(pose(1),glm::vec3(.5f)));});
    reject([&]{run(std::array{A},pose(std::numeric_limits<float>::quiet_NaN()));});
    reject([&]{scene.group(rev,std::array{A},std::string(1025,'X'));});
    reject([&]{scene.group({},std::array{A},"Stale");});
    check(scene.revision()==rev && scene.canRedo() && scene.historyBytes()==bytes &&
          scene.document().encode()==encoded && scene.world().contains(A),"Invalid group changed the scene");
    validate(scene);
    scene.redo(scene.revision());
    validate(scene);
    scene.undo(scene.revision());
    const auto pivot=glm::rotate(pose(-1,2,-3),1.2f,glm::normalize(glm::vec3(2,3,7)));
    scene.group(scene.revision(),std::array{A},"Turned pivot",pivot,BodyComponent(solid));
    check(scene.world().local(scene.world().find(18))==pivot,"Group ignored explicit pivot");
    compare(pose(.25f),scene.world().world(scene.world().find(4)));
    validate(scene);
    Session budget(doc,1);
    reject<std::length_error>([&]{budget.group(budget.revision(),std::array{budget.world().find(1)},"Over budget");});
    check(!budget.canUndo() && budget.document().encode()==encoded,"Budget failure changed the scene");
    doc.lastId=UINT64_MAX;
    Session full(std::move(doc));
    reject<std::overflow_error>([&]{full.group(full.revision(),std::array{full.world().find(1)},"No IDs");});
}

void deepAndWide() {
    Document source{65536};
    source.objects.reserve(source.lastId);
    for (uint32_t i=0; i<source.lastId; ++i)
        source.objects.push_back({{i+1,i<64000 ? i : 0,pose(0,0,.25f)}});
    Session scene(std::move(source));
    const auto find=[&](ObjectId id){return scene.world().find(id);};
    reject([&]{scene.group(scene.revision(),std::array{find(63999),find(1)},"Overlap");});
    auto id=scene.group(scene.revision(),std::array{find(2)},"Deep group");
    check(scene.world().subtree(find(id)).size()==64000,"Deep grouping truncated children");
    validate(scene);
    scene.undo(scene.revision());
    std::vector<Entity> roots;
    for (uint32_t i=0; i<1025; ++i) roots.push_back(find(64001+i));
    reject([&]{scene.group(scene.revision(),roots,"Too wide");});
    roots.pop_back();
    std::mt19937 random(98762);
    std::shuffle(roots.begin(),roots.end(),random);
    auto outline=scene.outlineRevision();
    id=scene.group(scene.revision(),roots,"Wide group");
    std::array<Session::OutlineRange,Session::maxOutlinePatches> ranges{};
    check(!scene.outlinePatch(outline,ranges) && scene.world().subtree(find(id)).size()==1025,
          "Oversized group advertised a partial tree update");
    validate(scene);
    scene.undo(scene.revision());
    scene.redo(scene.revision());
    validate(scene);
}

} // namespace

int main() {
    try {
        roundTrip();
        failures();
        deepAndWide();
        std::cout << "Group and restore, 64,000 levels, 1,024 branches, body pivot, outline and references passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
