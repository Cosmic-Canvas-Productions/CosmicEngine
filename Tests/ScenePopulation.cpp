#include "SceneFixture.hpp"
#include "AllocationProbe.hpp"
#include <Scene/Session.hpp>

#include <algorithm>
#include <array>
#include <iostream>

namespace {
using namespace scene_test;

Document source(bool suspended=true) {
    Document doc{1000};
    // Noncontiguous IDs. The leaf comes before both of its ancestors.
    doc.objects.push_back({{90,16,pose(3)},"Leaf",Mesh{7,{8}}});
    doc.objects.push_back({{41,0,pose(1)},"Stand",{},{},{},{501},ScriptFields({
        {501,1,ObjectReference{16}},{501,2,ObjectReference{5}},{501,3,ObjectReference{41}},
        {501,4,ObjectReference{12}}})});
    doc.objects.push_back({{5},"External reference",{},Camera{1.f}});
    doc.objects.push_back({{16,41,pose(2)},"Lamp",{},{},PointLight{}, {502},ScriptFields({
        {502,1,ObjectReference{41}},{502,2,ObjectReference{90}},{502,3,ObjectReference{5}},
        {502,4,std::string(45,'a')}})});
    auto definition=bodyDefaults(COSMIC_DYNAMIC,COSMIC_SPHERE,{.25f,0,0});
    if (suspended) definition.flags=COSMIC_START_SUSPENDED;
    doc.objects.push_back({{12},"Ball",{},{},{},{},{},BodyComponent(definition)});
    return doc;
}

auto requests(const Session& session) {
    return std::array{PlayReserve{session.world().find(41),3},PlayReserve{session.world().find(12),2}};
}

void reservations() {
    auto authored=source();
    authored.objects[0].nodeFlags=Object::unselectable;
    authored.objects[3].nodeFlags=Object::unhoverable;
    Session game(std::move(authored));
    const auto& edit=game.world();
    const auto original=game.document().encode();
    game.rename(game.revision(),edit.find(5),"Target");
    game.select(game.revision(),edit.find(16));
    const auto expected=game.document().encode();
    const auto selection=game.selection();
    const auto saved=game.documentState();
    const auto version=game.outlineRevision();
    const auto query=requests(game);
    const auto stamp=game.revision();
    game.enterPlay(stamp,query);
    const auto& graph=game.world();
    const auto members=game.playMembership();
    const auto groups=game.playInstances();
    const auto& objects=game.document().objects;
    const auto required=game.playReserveBytes();
    check(required && saved==game.documentState() && game.authoredLastId()==1000 &&
          game.document().lastId==1007 && graph.size()==12 && game.bodyCount()==2 &&
          game.outlineRevision()!=version && !game.outlinePatch(version,{}),"Reserve metadata");
    check(groups.size()==5 && members.size()==12 && members[2]==Session::ordinarySlot &&
          graph.id(graph.at(groups[0].rootSlot))==12 && groups[1].prototype==12 &&
          groups[1].ordinal==1 && groups[2].prototype==41 && groups[2].ordinal==0 &&
          groups[4].ordinal==2 && !graph.contains(query[0].root),"Reserve identity");
    auto reference=[&](ObjectId id,uint32_t field) {
        const auto& object=objects[graph.find(id).slot];
        return std::get<ObjectReference>(object.scriptFields.all()[field].value).id;
    };
    check(reference(41,0)==16 && reference(16,0)==41 && objects[5].body==objects[4].body,
          "Template changed during preparation");
    for (auto first : {1002u,1005u}) {
        const auto stand=graph.find(first);
        const auto neck=graph.find(first+1);
        const auto lamp=graph.find(first+2);
        check(!graph.parent(stand) && graph.parent(neck)==stand && graph.parent(lamp)==neck &&
              graph.world(lamp)==pose(6) && members[stand.slot]==members[lamp.slot] &&
              groups[members[stand.slot]].rootSlot==stand.slot,"Internal parent map");
        check(reference(first,0)==first+1 && reference(first,1)==5 && reference(first,2)==first &&
              reference(first,3)==12 && reference(first+1,0)==first && reference(first+1,1)==first+2 &&
              reference(first+1,2)==5,"Internal or external object link");
        check(objects[lamp.slot].nodeFlags==Object::unselectable && objects[neck.slot].nodeFlags==Object::unhoverable &&
              !objects[stand.slot].nodeFlags,"Pool copy flattened the authored node state");
        check(objects[lamp.slot].mesh->materials.data()==objects[0].mesh->materials.data() &&
              objects[neck.slot].scripts.data()==objects[3].scripts.data(),"Duplicated static bindings");
    }
    const std::array<ObjectId,8> actors{12,16,41,1001,1002,1003,1005,1006};
    auto slots=game.playSlots();
    check(std::ranges::equal(slots,actors,{},[&](uint32_t slot){return graph.id(graph.at(slot));}),
          "Expanded script order");
    for (uint32_t i=0;i<graph.size();++i)
        check(game.visible(graph.at(i))==(members[i]==Session::ordinarySlot),"Active reserve before spawn");
    const auto root=graph.find(1005), leaf=graph.find(1007),outside=graph.find(5);
    reject([&]{ game.simulate(std::array{TransformEdit{leaf,{},outside}}); });
    reject([&]{ game.simulate(std::array{TransformEdit{outside,{},root}}); });
    reject([&]{ game.simulate(std::array{TransformEdit{root,{},outside}}); });
    check(!graph.parent(root) && !graph.parent(outside) && graph.world(leaf)==pose(6),"Partial reparent");
    game.simulate(std::array{TransformEdit{root,pose(12),{}}},nullptr,std::array{VisibilityEdit{root,true}});
    auto snapshot=game.snapshot();
    check(game.visible(leaf) && !game.visible(graph.find(90)) && !game.visible(graph.find(1004)) &&
          graph.world(leaf)==pose(17) && snapshot.lastId==1007 && snapshot.objects[leaf.slot].mesh &&
          !snapshot.objects[0].mesh && snapshot.objects[2].camera && snapshot.objects[10].light &&
          !snapshot.objects[3].light,"Visible reserve snapshot");
    check(snapshot.objects[leaf.slot].nodeFlags==Object::unselectable &&
          snapshot.objects[3].nodeFlags==Object::unhoverable,"Activation changed authored flags");
    (void)snapshot.compile();
    const auto playing=game.outlineRevision();
    game.leavePlay(game.revision());
    check(game.document().encode()==expected && game.bodyCount()==1 && game.selection()==selection &&
          game.world().contains(query[0].root) && !game.world().contains(root) && game.playMembership().empty() &&
          !game.playReserveBytes() && !game.outlinePatch(playing,{}),"Reserve data survived play");
    const auto before=game.revision();
    reject<std::length_error>([&]{game.enterPlay(before,query,required-1);});
    check(before==game.revision(),"Rejected budget consumed a revision");
    auto reverse=query;
    std::ranges::reverse(reverse);
    game.enterPlay(before,reverse,required);
    check(game.playReserveBytes()==required && !game.world().contains(root) &&
          game.playInstances().back().rootSlot==root.slot && !game.visible(game.world().find(1007)),
          "Order-dependent identities or retained visibility");
    game.leavePlay(game.revision());
    game.undo(game.revision());
    check(game.document().encode()==original,"Play modified undo");
    game.redo(game.revision());
    check(game.document().encode()==expected,"Play modified redo");
    check(game.create(game.revision(),Object{{},"Next"})==1001,"Play consumed an authored ID");
    std::cout << "Five lifetimes, two templates, scene snapshots and " << required << " logical reserve bytes\n";
}

void rejectPlans() {
    Session game(source());
    Session other(source());
    const auto stamp=game.revision();
    const auto& graph=game.world();
    const auto valid=PlayReserve{graph.find(41),1};
    const auto version=game.outlineRevision();
    for (auto bad : {PlayReserve{{},1},PlayReserve{other.world().find(41),2},PlayReserve{graph.find(16),1},
                     PlayReserve{valid.root,0},PlayReserve{valid.root,UINT32_MAX}})
        reject([&]{game.enterPlay(stamp,std::array{bad});});
    reject([&]{game.enterPlay(stamp,std::array{valid,valid});});
    reject<std::length_error>([&]{game.enterPlay(stamp,std::array{PlayReserve{graph.find(12),65537}});});
    reject<std::length_error>([&]{game.enterPlay(stamp,std::array{PlayReserve{valid.root,100000}});});
    Session actors(source(false));
    auto active=actors.document().encode();
    actors.enterPlay(actors.revision(),std::array{PlayReserve{actors.world().find(5),2},
                                                 PlayReserve{actors.world().find(12),2}});
    check(actors.playInstances().size()==4 && !actors.visible(actors.world().find(5)) &&
          !actors.visible(actors.world().find(12)) && actors.document().objects[5].camera &&
          actors.document().objects[6].body && (*actors.document().objects[6].body).flags==0,
          "Camera or authored body did not survive dormant reservation");
    actors.leavePlay(actors.revision());
    check(active==actors.document().encode(),"Reserving bodies changed the authored document");
    auto full=source();
    full.lastId=UINT64_MAX-6;
    Session exhausted(std::move(full));
    reject<std::overflow_error>([&]{exhausted.enterPlay(exhausted.revision(),requests(exhausted));});
    check(!game.playing() && stamp==game.revision() && !exhausted.playing() && !actors.playing(),"Bad play leaked");
    game.enterPlay(stamp,std::array{valid});
    check(game.world().size()==5 && !game.visible(game.world().find(90)) && game.outlineRevision()==version,
          "Singleton changed membership");
    game.leavePlay(game.revision());
    reject([&]{game.enterPlay(stamp,std::array{valid});});
    game.enterPlay(game.revision());
    check(game.visible(game.world().find(90)) && game.playInstances().empty(),"Normal play inherited a reserve");
    game.leavePlay(game.revision());
}

void faultInjection() {
    Session game(source());
    auto stamp=game.revision();
    const auto input=requests(game);
    const auto before=game.document().encode();
    size_t i{};
    for (;i<1024;++i) {
        failAfter=i;
        bool failed=false;
        try { game.enterPlay(stamp,input); } catch (const std::bad_alloc&) { failed=true; }
        failAfter=SIZE_MAX;
        if (!failed) break;
        check(!game.playing() && game.playInstances().empty() && game.revision()==stamp &&
              game.document().encode()==before && game.visible(input.front().root),"Partial allocation failure");
    }
    check(i && i<1024 && game.playing(),"No successful reserve");
    const auto count=allocations.load();
    watching=true;
    game.leavePlay(game.revision());
    watching=false;
    check(allocations==count && game.document().encode()==before,"Leaving a reserve allocated or lost data");
    std::cout << i << " rejected allocations left the editor intact\n";
}

void dense() {
    constexpr uint32_t count=65536;
    Document one{UINT64_MAX-(count-1)};
    one.objects.push_back({{1},"Counter"});
    Session game(std::move(one));
    game.enterPlay(game.revision(),std::array{PlayReserve{game.world().find(1),count}});
    check(game.playInstances().size()==count && game.world().find(UINT64_MAX).slot==count-1 &&
          game.playMembership()[count-1]==count-1,"Highest possible reserve ID");
    std::vector<VisibilityEdit> changes(count);
    for (uint32_t i=0;i<count;++i) changes[i]={game.world().at(i),true};
    const auto start=allocations.load();
    watching=true;
    for (uint32_t i=0;i<32;++i) {
        game.simulate({},nullptr,changes);
        for (auto& edit:changes) edit.visible=!edit.visible;
    }
    watching=false;
    check(game.visibilityChanges().size()==count && !game.visible(game.world().at(0)) &&
          !game.visible(game.world().at(count-1)) && allocations==start,"Dense reserve allocated or lost a lane");
    game.leavePlay(game.revision());

    Document chain{count};
    chain.objects.reserve(count);
    for (auto id=count;id;--id) chain.objects.push_back({{id,id-1},"Joint"});
    Session tree(std::move(chain));
    tree.enterPlay(tree.revision(),std::array{PlayReserve{tree.world().find(1),4}});
    check(tree.world().size()==Document::maxObjects && tree.playMembership().back()==3 &&
          tree.world().parent(tree.world().at(4*count-1)).slot==4*count-2,"Reversed branch remap");
    tree.simulate({},nullptr,std::array{VisibilityEdit{tree.world().at(3*count),true}});
    check(tree.visible(tree.world().at(4*count-1)) && !tree.visible(tree.world().at(3*count-1)) &&
          tree.visibilityChanges().size()==count,"Deep branch propagation");
    tree.leavePlay(tree.revision());
    std::cout << "65536 copies, 2097152 allocation-free visibility edits and a 262144-object hierarchy passed\n";
}
} // namespace

int main() {
    try {
        reservations();
        rejectPlans();
        faultInjection();
        dense();
        return 0;
    } catch (const std::exception& error) {
        watching=false;
        failAfter=SIZE_MAX;
        std::cerr << error.what() << '\n';
        return 1;
    }
}
