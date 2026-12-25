#include <Core/WorkBatch.hpp>
#include <Scene/PoseBindings.hpp>
#include <Scene/Session.hpp>
#include "AllocationProbe.hpp"
#include <algorithm>
#include <array>
#include <iostream>

namespace {
using namespace cosmic::scene;
using Map=PoseBindings;

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
template<class F> void reject(F&& operation) {
    try { operation(); }
    catch (const std::logic_error&) { return; }
    throw std::runtime_error("Invalid pose accepted");
}

void exercise(unsigned workers, uint32_t step) {
    constexpr uint32_t count=8192;
    constexpr uint64_t base=(uint64_t(1)<<56)+85;
    std::vector<Transform> objects;
    std::vector<Map::Binding> bindings;
    std::vector<Map::Translation> positions(count);
    std::vector<Map::Matrix> poses(count);
    std::vector<TransformEdit> edits;
    // Children precede their parents. Reverse row order relative to slots.
    for (uint32_t i=0;i<count;++i) {
        glm::mat4 m(1);
        m[0].x=(i%2) ? -2.f : 1.f;
        m[3].y=float(i+1);
        objects.push_back({base+i,i%2 ? 0 : base+i+1,m});
    }
    TransformGraph graph(objects), reference(objects);
    cosmic::WorkBatch jobs(workers);
    for (uint32_t i=0;i<count;i+=step) {
        const auto target=count-1-i;
        bindings.push_back({i,base+i,graph.at(target)});
        positions[i]={base+i,{float(i),4,2}};
        auto pose=objects[target].local;
        pose[3]=glm::vec4(positions[i].local,1);
        poses[i]={base+i,pose};
        edits.push_back({reference.at(target),pose,{}});
    }
    Map map(graph,count,bindings), other(graph,count,bindings);
    check(map.reservedBytes()>0,"Missing pose reservation");
    auto ticket=map.stamp(graph);
    reject([&] { (void)map.stamp(reference); });
    reject([&] { map.publish(graph,other.stamp(graph),positions); });
    reject([&] { map.publish(graph,ticket,std::span(positions).subspan(1)); });
    if (step>1) reject([&] { (void)map.published(1); });
    auto bad=bindings;
    bad[1].target=bad[0].target;
    reject([&] { Map invalid(graph,count,bad); });
    bad[1]=bindings[1];
    bad[1].row=bad[0].row;
    reject([&] { Map invalid(graph,count,bad); });
    reference.apply(edits);
    check(map.publish(graph,ticket,positions,&jobs)==bindings.size(),"Missing positions");
    check(std::ranges::equal(reference.matrices(),graph.matrices()) &&
          std::ranges::equal(reference.localMatrices(),graph.localMatrices()),"Changed pose or basis");
    reject([&] { map.publish(graph,ticket,positions,&jobs); });
    ticket=map.stamp(graph);
    check(map.publish(graph,ticket,poses,&jobs)==0 && map.stamp(graph)==ticket,"No-op changed revision");
    reject([&] { map.replace(0,base+1,base+count); });
    map.replace(0,base,base+count);
    reject([&] { map.publish(graph,ticket,positions); });
    ticket=map.stamp(graph);
    reject([&] { map.publish(graph,ticket,positions,&jobs); });
    poses.front().actor=base+count;
    const auto last=bindings.back().row;
    auto previous=poses[last].local;
    const std::vector<uint32_t> affected(graph.affected().begin(),graph.affected().end());
    poses[last].local[0].w=1;
    reject([&] { map.publish(graph,ticket,poses,&jobs); });
    poses[last].local=previous;
    poses[last].local[3].x=std::numeric_limits<float>::quiet_NaN();
    reject([&] { map.publish(graph,ticket,poses,&jobs); });
    check(map.stamp(graph)==ticket && map.published(0)==base &&
          std::ranges::equal(affected,graph.affected()) && std::ranges::equal(reference.matrices(),graph.matrices()),
          "Partial publication on late failure");
    poses[last].local=previous;
    check(map.publish(graph,ticket,poses,&jobs)==1 && map.published(0)==base+count &&
          graph.affected().size()==2,"Same-pose replacement invisible");
    ticket=map.stamp(graph);
    map.replace(0,base+count,base);
    map.replace(0,base,base+count);
    reject([&] { map.publish(graph,ticket,poses); });
    check(map.publish(graph,map.stamp(graph),poses,&jobs)==1,"Actor reuse was missed");
    poses[last].local[0].x=0;
    check(map.publish(graph,map.stamp(graph),poses,&jobs)==1,"Collapsed actor was not published");
    poses[last].local=previous;
    check(map.publish(graph,map.stamp(graph),poses,&jobs)==1,"Revealed actor was not published");

    auto id=base+count;
    const auto calls=allocations.load();
    watching=true;
    for (uint32_t i=0;i<64;++i) {
        map.replace(0,id,id+1);
        poses[0].actor=++id;
        poses[0].local[3].x=float(i+5);
        check(map.publish(graph,map.stamp(graph),poses,&jobs)==1,"Lost actor");
    }
    watching=false;
#if !defined(_ITERATOR_DEBUG_LEVEL) || !_ITERATOR_DEBUG_LEVEL
    check(allocations.load()==calls,"Pose publication allocated");
#else
    (void)calls;
#endif
    check(map.published(0)==id && graph.world(graph.at(count-1))[3].x==68,"Unstable publication");
}

void session() {
    Document source;
    source.lastId=10;
    auto& object=source.objects.emplace_back();
    object.transform.id=10;
    object.name="Proxy";
    Session scene(std::move(source));
    const auto original=scene.revision();
    scene.enterPlay(original);
    const auto& graph=scene.world();
    std::array bindings{Map::Binding{0,31,graph.at(0)}};
    std::array positions{Map::Translation{31,{2,4,8}}};
    Map map(graph,1,bindings);
    const auto ticket=map.stamp(graph);
    check(map.publish(scene,ticket,positions)==1 && scene.world().matrices()[0][3].z==8 &&
          scene.document().objects[0].transform.local[3].z==0,"Published into document");
    scene.leavePlay(scene.revision());
    reject([&] { map.publish(scene,ticket,positions); });
    check(!scene.canUndo() && scene.world().matrices()[0][3].z==0,"Play poses reached edit history");
    scene.enterPlay(scene.revision());
    reject([&] { map.publish(scene,ticket,positions); });
    scene.leavePlay(scene.revision());
}
} // namespace

int main() try {
    for (auto workers : {1u,2u,4u,8u})
        for (auto stride : {1u,32u}) exercise(workers,stride);
    session();
    std::cout << "Dense, sparse, lifetime, generation, publication, rollback and allocation checks passed\n";
    return 0;
} catch (const std::exception& error) {
    watching=false;
    std::cerr << error.what() << '\n';
    return 1;
}
