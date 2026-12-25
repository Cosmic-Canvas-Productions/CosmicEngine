#include <Core/Diagnostics.hpp>
#include <Core/WorkBatch.hpp>
#include <Scene/TransformGraph.hpp>
#include <glm/ext/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <iostream>
#include <limits>
#include <numeric>
#include <random>
#include <stdexcept>

namespace {
using namespace cosmic::scene;
using glm::mat4;
using glm::vec3;

void check(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

template<class Error = std::logic_error>
void reject(auto operation) {
    try { operation(); }
    catch (const Error&) { return; }
    throw std::runtime_error("Invalid graph operation accepted");
}

mat4 moveX(float value) { return glm::translate(mat4(1),vec3(value,0,0)); }

void construction() {
    TransformGraph empty({});
    check(!empty.size() && !empty.find(1) && empty.affected().empty(),"Invalid empty scene");
    reject([&] { empty.at(0); });
    reject([] { TransformGraph graph({},nullptr); });
    reject([] { TransformGraph graph(std::array{Transform{0}}); });
    reject([] { TransformGraph graph(std::array{Transform{1},Transform{1}}); });
    reject([] { TransformGraph graph(std::array{Transform{1,2}}); });
    reject([] { TransformGraph graph(std::array{Transform{1,1}}); });
    reject([] { TransformGraph graph(std::array{Transform{2,3},Transform{3,1},Transform{1,2}}); });
    reject([] { TransformGraph graph(std::array{Transform{1,0,mat4(0)}}); });
    const std::array pair{Transform{1},Transform{2}};
    cosmic::TrackingResource sample;
    { TransformGraph graph(pair,&sample); }
    const auto peak = sample.stats().peakBytes;
    for (size_t budget = 0; budget < peak; budget += 8) {
        cosmic::TrackingResource limited(budget);
        reject<std::bad_alloc>([&] { TransformGraph graph(pair,&limited); });
        const auto stats = limited.stats();
        check(!stats.bytes && !stats.allocations && stats.failures == 1,"Partially constructed graph leaked");
    }
}

void invalidMatrices() {
    // Test every matrix element including the entire affine row. A bad
    // root may be handled by any worker in a dense update.
    constexpr uint32_t count = 4096;
    std::vector<Transform> data;
    for (uint32_t slot = 0; slot < count; ++slot) data.push_back({slot+1,0,moveX(float(slot))});
    TransformGraph graph(data);
    cosmic::WorkBatch workers(4);
    std::vector<TransformEdit> batch;
    for (uint32_t slot = 0; slot < count; ++slot)
        batch.push_back({graph.at(slot),moveX(-float(slot)),{}});
    const auto infinity = std::numeric_limits<float>::infinity();
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    const auto original = std::vector(graph.matrices().begin(),graph.matrices().end());
    const auto affected = std::vector(graph.affected().begin(),graph.affected().end());
    const auto invalid = [&](uint32_t i, const mat4& bad) {
        reject<std::invalid_argument>([&] { TransformGraph constructed(std::array{Transform{1,0,bad}}); });
        const auto old = batch[i].local;
        batch[i].local = bad;
        reject<std::invalid_argument>([&] { graph.apply(batch,0,&workers); });
        batch[i].local = old;
        check(graph.revision() == 0 && std::ranges::equal(original,graph.localMatrices()) &&
              std::ranges::equal(original,graph.matrices()) && std::ranges::equal(affected,graph.affected()),
              "Invalid dense pose modified the graph");
    };
    for (const auto value : {infinity,-infinity,nan}) {
        for (int col = 0; col < 4; ++col) {
            for (int row = 0; row < 4; ++row) {
                mat4 bad(1);
                bad[col][row] = value;
                invalid(uint32_t(col*1024+row*341),bad);
            }
        }
    }
    const auto largest = std::numeric_limits<float>::max();
    // Volume overflow is legal. Actual coordinate overflow must roll back.
    const auto wide=glm::scale(mat4(1),vec3(largest,2,1));
    TransformGraph chain(std::array{Transform{1,0,wide},Transform{2,1,mat4(1)}});
    const auto child=chain.find(2);
    const auto revision=chain.revision();
    reject<std::invalid_argument>([&] {
        chain.apply(std::array{TransformEdit{child,moveX(2),{}}});
    });
    check(chain.revision()==revision && chain.world(child)==wide &&
          chain.localMatrices()[child.slot]==mat4(1),"Coordinate overflow was published");
    batch[1024].local=wide;
    batch[2048].local=glm::scale(moveX(2048),vec3(1,0,1));
    // A mirrored, sheared basis with signed zero is still affine.
    auto legal = glm::scale(moveX(largest),vec3(-1,2,3));
    legal[2].x = .25f;
    legal[1].w = -0.f;
    batch.back().local = legal;
    graph.apply(batch,0,&workers);
    check(graph.revision() == 1 && graph.matrices().back() == legal &&
          graph.matrices()[1024]==wide && graph.matrices()[2048]==*batch[2048].local &&
          graph.localMatrices().front() == *batch.front().local && graph.affected().size() == count,
          "Dense retry rejected a valid affine matrix");
}

void exactComposition() {
    // Include negative scales, signed zero, nonuniform bases and shear.
    // Shared draw matrices and managed replay keys depend on all 64 bytes.
    constexpr uint32_t pairs = 4096;
    std::mt19937 random(50065);
    auto coefficient = [&] {
        return (int32_t(random()&0xffff)-32768)*(1.f/32768.f);
    };
    auto generate = [&] {
        auto result = mat4(1);
        for (int col = 0; col < 3; ++col) {
            for (int row = 0; row < 3; ++row)
                result[col][row] = coefficient()*.4f;
            result[col][col] += random()&1 ? -2.f : 2.f;
            result[col].w = random()&1 ? -0.f : 0.f;
            result[3][col] = coefficient()*7345.13f;
        }
        return result;
    };
    std::vector<Transform> data;
    for (uint32_t slot = 0; slot < pairs; ++slot) {
        data.push_back({2*slot+1,0,generate()});
        data.push_back({2*slot+2,2*slot+1,generate()});
    }
    std::ranges::reverse(data);
    TransformGraph graph(data);
    cosmic::WorkBatch workers(4);
    std::vector<TransformEdit> batch;
    const auto compare = [&] {
        using Words = std::array<uint32_t,16>;
        for (uint32_t i = 0; i < data.size(); i += 2) {
            auto expected = data[i+1].local*data[i].local;
            check(std::bit_cast<Words>(graph.matrices()[i]) == std::bit_cast<Words>(expected) &&
                  std::bit_cast<Words>(graph.matrices()[i+1]) == std::bit_cast<Words>(data[i+1].local),
                  "Composition differs from GLM");
        }
    };
    compare();
    for (uint32_t pass = 0; pass < 12; ++pass) {
        batch.clear();
        const auto stride = std::array{1u,2u,3u,89u}[pass%4];
        for (auto i = pass%stride; i < data.size(); i += stride) {
            data[i].local = generate();
            batch.push_back({graph.at(i),data[i].local,{}});
        }
        std::ranges::shuffle(batch,random);
        graph.apply(batch,pass,pass%3 ? &workers : nullptr);
        compare();
    }
}

void delayedReaders() {
    std::array<Transform,64> nodes{};
    for (unsigned i=0;i<nodes.size();++i) nodes[i].id=i+1;
    cosmic::TrackingResource memory;
    TransformGraph graph(nodes,&memory);
    const auto allocations=memory.stats().totalAllocations;
    std::vector<uint32_t> seen;
    auto read=[&](uint64_t before) {
        seen.clear();
        return graph.visitAffectedSince(before,[&](uint32_t slot) { seen.push_back(slot); });
    };
    for (unsigned i=0;i<24;++i) {
        const auto next=graph.at(i%5);
        graph.apply(std::array{TransformEdit{next,moveX(float(i+1)),{}}});
        graph.apply({});
        reject([&] { graph.apply(std::array{TransformEdit{next,glm::mat4(0),{}}}); });
        const auto version=graph.revision();
        check(read(version) && seen.empty() && !read(version+1) && seen.empty(),"Invalid history boundary");
        if (version>8) check(!read(version-9) && seen.empty(),"Expired transform history was partially visited");
        for (unsigned age=1;age<=std::min<uint64_t>(8,version);++age) {
            check(read(version-age) && seen.size()==age,"Delayed reader missed a sparse tick");
            for (unsigned k=0;k<age;++k)
                check(seen[k]==(version-age+k)%5,"Wrong sparse tick after wrap");
        }
    }
    const auto prior=graph.revision();
    std::array<TransformEdit,64> large{};
    for (unsigned i=0;i<large.size();++i) large[i]={graph.at(i),moveX(-1),{}};
    graph.apply(large);
    check(read(prior) && seen.size()==large.size(),"Latest dense change unavailable");
    graph.apply(std::array{TransformEdit{graph.at(7),moveX(9),{}}});
    check(!read(prior-1) && seen.empty() && read(prior+1) && seen==std::vector<uint32_t>{7},
          "Dense change leaked partial history");
    check(allocations==memory.stats().totalAllocations,"Sparse change history grew storage");
}

void transactions() {
    constexpr ObjectId high = UINT64_MAX;
    const std::array nodes{Transform{4,2,moveX(4)},Transform{2,1,moveX(2)},Transform{1,0,moveX(1)},
                           Transform{high,1,moveX(8)}};
    TransformGraph scene(nodes), other(nodes);
    const auto a = scene.find(1), b = scene.find(2), c = scene.find(4), d = scene.find(high);
    check(scene.at(0) == c && scene.id(d) == high && !scene.find(0) && !scene.find(5),"Persistent ID lookup");
    check(scene.world(c) == moveX(7) && scene.parent(b) == a && !scene.parent(a),"Unordered hierarchy");
    check(!other.contains(a) && !scene.contains({scene.generation(),4}),"Cross-world handle");
    reject([&] { other.world(a); });
    scene.apply(std::array{TransformEdit{b,moveX(3),{}}},0);
    check(scene.revision() == 1 && scene.world(c) == moveX(8) && scene.affected().size() == 2,"Sparse edit");
    const auto original = std::vector(scene.affected().begin(),scene.affected().end());
    const auto worlds = std::vector(scene.matrices().begin(),scene.matrices().end());
    auto unchanged = [&] {
        check(scene.revision() == 1 && std::ranges::equal(original,scene.affected()) &&
              std::ranges::equal(worlds,scene.matrices()) && scene.local(b) == moveX(3) &&
              scene.parent(c) == b && !scene.parent(a),"Rejected edit changed public state");
    };
    auto invalid = [&](auto batch) {
        reject([&] { scene.apply(batch,1); });
        unchanged();
    };
    invalid(std::array{TransformEdit{a,moveX(20),{}},TransformEdit{c,{},other.at(2)}});
    invalid(std::array{TransformEdit{a,moveX(20),{}},TransformEdit{a,moveX(10),{}}});
    invalid(std::array{TransformEdit{a,moveX(20),c}});
    invalid(std::array{TransformEdit{a,{},Entity{0,7}}});
    invalid(std::array{TransformEdit{b,{},{}}});
    invalid(std::array{TransformEdit{b,{},b}});
    invalid(std::array{TransformEdit{b,moveX(std::numeric_limits<float>::quiet_NaN()),{}}});
    const auto large = moveX(std::numeric_limits<float>::max());
    invalid(std::array{TransformEdit{a,large,{}},TransformEdit{b,large,{}}});
    auto projection = mat4(1);
    projection[2].w = -1;
    invalid(std::array{TransformEdit{b,projection,{}}});
    reject([&] { scene.apply(std::array{TransformEdit{a,moveX(500),{}}},0); });
    scene.apply({},1);
    unchanged();
    // Rotating the hierarchy is legal even though the first individual
    // change would create a cycle. The final state is C -> A -> B and D.
    scene.apply(std::array{TransformEdit{a,{},c},TransformEdit{c,{},Entity{}}},1);
    check(scene.parent(a) == c && !scene.parent(c) && scene.world(b) == moveX(8) &&
          scene.world(d) == moveX(13) && scene.affected().size() == nodes.size(),"Batch rotation");
    scene.apply(std::array{TransformEdit{a,moveX(9),{}}});
    check(scene.world(b) == moveX(16) && scene.world(d) == moveX(21) && scene.affected().size() == 3,
          "Incorrect child links after rotation");
    const auto flat=glm::scale(moveX(2),vec3(0,-2,3));
    scene.apply(std::array{TransformEdit{a,flat,{}}});
    check(scene.world(b)==moveX(4)*flat*moveX(3) && scene.world(d)==moveX(4)*flat*moveX(8),
          "Zero parent scale changed local child offsets");
    scene.apply(std::array{TransformEdit{d,moveX(6),{}}});
    check(scene.local(d)==moveX(6) && scene.world(d)==scene.world(b),"Hidden local edit was discarded");
    scene.apply(std::array{TransformEdit{a,moveX(9),{}}});
    check(scene.world(b)==moveX(16) && scene.world(d)==moveX(19),"Revealed descendants did not recover");
}

void deepChain() {
    constexpr uint32_t count = 65'536;
    std::vector<Transform> nodes;
    for (uint32_t i = count; i; --i) nodes.push_back({i,i-1,moveX(1)});
    cosmic::TrackingResource memory;
    {
        TransformGraph graph(nodes,&memory);
        const auto initial = memory.stats();
        auto root = graph.find(1), leaf = graph.find(count);
        check(graph.world(leaf) == moveX(float(count)),"Deep chain lost a parent");
        reject([&] { graph.apply(std::array{TransformEdit{root,{},leaf}}); });
        graph.apply(std::array{TransformEdit{root,moveX(-1),{}}});
        check(graph.affected().size() == count && graph.world(leaf) == moveX(float(count-2)),"Deep chain update");
        graph.apply(std::array{TransformEdit{leaf,moveX(5),{}}});
        check(graph.affected().size() == 1 && graph.world(leaf) == moveX(float(count+2)),"Deep leaf update");
        check(initial.totalAllocations == memory.stats().totalAllocations,"Hierarchy updates allocated");
        std::cout << count << " nodes, " << initial.bytes << " bytes tracked\n";
    }
    check(!memory.stats().allocations,"Scene memory leaked");
}

void flatMotion() {
    constexpr uint32_t count=8193;
    std::vector<Transform> data;
    for (uint32_t i=0;i<count;++i) data.push_back({i+1,0,moveX(float(i))});
    cosmic::TrackingResource memory;
    TransformGraph graph(data,&memory);
    cosmic::WorkBatch team(4);
    std::vector<TransformEdit> batch;
    for (uint32_t i=0;i<count;i+=2) batch.push_back({graph.at(i),moveX(float(i+10)),{}});
    const auto allocated=memory.stats().totalAllocations;
    check(graph.allRoots(),"Independent roots misclassified");
    graph.apply(batch,0,&team);
    check(graph.affected().size()==batch.size(),"Flat motion lost changes");
    for (uint32_t i=0;i<count;++i) {
        check(graph.matrices()[i]==moveX(float(i+(i%2 ? 0 : 10))) &&
              graph.localMatrices()[i]==graph.matrices()[i],"Flat local and world transforms differ");
        if (i%2==0) check(graph.affected()[i/2]==i,"Independent root missing from change list");
    }

    const auto correct=batch.back();
    const auto poses=std::vector(graph.matrices().begin(),graph.matrices().end());
    const auto dirty=std::vector(graph.affected().begin(),graph.affected().end());
    batch.front().local=moveX(42);
    auto failed=[&](TransformEdit bad) {
        batch.back()=bad;
        reject([&]{graph.apply(batch,1,&team);});
        check(graph.revision()==1 && graph.allRoots() && std::ranges::equal(poses,graph.matrices()) &&
              std::ranges::equal(poses,graph.localMatrices()) && std::ranges::equal(dirty,graph.affected()),
              "Rejected root transaction partially published");
    };
    failed(batch[10]);
    failed(batch[batch.size()-2]);
    std::swap(batch[1],batch[2]);
    failed(batch[3]);
    failed({correct.entity,moveX(1),graph.at(count-1)});
    std::swap(batch[1],batch[2]);
    failed({correct.entity,{},{}});
    failed({{correct.entity.generation,count},moveX(2),{}});
    failed({{correct.entity.generation+1,count-1},moveX(2),{}});
    failed({correct.entity,moveX(std::numeric_limits<float>::quiet_NaN()),{}});
    failed({correct.entity,mat4(0),{}});
    failed({correct.entity,moveX(1),correct.entity});

    // The slow path must work after any length of validated prefix.
    batch.back()={correct.entity,moveX(-1),graph.at(0)};
    graph.apply(batch,1,&team);
    check(!graph.allRoots() && graph.matrices().back()==moveX(41),"Final reparent was ignored");
    graph.apply(std::array{TransformEdit{graph.at(0),moveX(12),{}}},2);
    check(graph.affected().size()==2 && graph.matrices().back()==moveX(11),"Lost child of a former root");
    graph.apply(std::array{TransformEdit{correct.entity,moveX(5),Entity{}}},3);
    check(graph.allRoots() && graph.matrices().back()==moveX(5),"Root count after detach");
    batch.back()=correct;
    std::ranges::reverse(batch);
    graph.apply(batch,4,&team);
    check(graph.affected().size()==batch.size() && graph.matrices().front()==moveX(42) &&
          graph.matrices().back()==*correct.local,"Unsorted independent batch");
    std::ranges::reverse(batch);
    graph.apply(batch,5,&team);
    check(graph.revision()==6 && graph.affected().size()==batch.size() &&
          memory.stats().totalAllocations==allocated,"Flat updates lost repeated poses or allocated scratch");
}

void denseBatches() {
    std::vector<Transform> data;
    for (uint32_t i = 0; i < 1024; ++i) data.push_back({i+1,i%8 ? i : 0,moveX(1)});
    TransformGraph graph(data);
    std::vector<TransformEdit> batch;
    for (uint32_t i = 0; i < graph.size(); i += 8) batch.push_back({graph.at(i),moveX(2),{}});
    graph.apply(batch);
    check(graph.affected().size() == graph.size() && graph.world(graph.at(1023)) == moveX(9),"Dense motion");
    // Half the roots stay still, and one independent leaf moves under a
    // clean parent. Its parent's current pose must survive the buffer swap.
    batch.resize(64);
    for (auto& edit : batch) edit.local = moveX(3);
    batch.push_back({graph.at(1023),moveX(4),{}});
    graph.apply(batch);
    check(graph.affected().size() == 513 && graph.world(graph.at(7)) == moveX(10) &&
          graph.world(graph.at(1023)) == moveX(12),"Mixed dense and sparse motion");
    const auto large = moveX(std::numeric_limits<float>::max());
    batch.back().local = large;
    batch.push_back({graph.at(1022),large,{}});
    reject([&] { graph.apply(batch); });
    check(graph.revision() == 2 && graph.affected().size() == 513 && graph.world(graph.at(1023)) == moveX(12),
          "Dense failure published partial edits");
    // Reparent behind a later slot. The next dense batch must follow
    // dependencies until parent-first ordering is restored.
    graph.apply(std::array{TransformEdit{graph.at(0),{},graph.at(512)}});
    batch.resize(64);
    batch.push_back({graph.at(512),moveX(10),{}});
    graph.apply(batch);
    check(graph.world(graph.at(7)) == moveX(20),"Late parent pose was skipped");
    graph.apply(std::array{TransformEdit{graph.at(0),{},Entity{}}});
    graph.apply(batch);
    check(graph.world(graph.at(7)) == moveX(10),"Dense traversal failed after detach");
}

void parallelMotion() {
    cosmic::WorkBatch workers(4);
    cosmic::TrackingResource memory;
    std::vector<Transform> data;
    for (uint32_t i = 0; i < 8192; ++i) data.push_back({i+1,i%4 ? i : 0,moveX(1)});
    TransformGraph graph(data,&memory);
    const auto initial = memory.stats();
    std::vector<TransformEdit> edits;
    for (uint32_t i = 0; i < graph.size(); i += 4) edits.push_back({graph.at(i),moveX(2),{}});
    graph.apply(edits,0,&workers);
    check(graph.world(graph.at(8191)) == moveX(5),"Parallel chain");
    // This link crosses two candidate partitions. The graph must invalidate
    // and merge the ranges before the next parallel update.
    graph.apply(std::array{TransformEdit{graph.at(2047),{},graph.at(510)}});
    for (uint32_t i = 1; i < 128; ++i) {
        edits.front().local = moveX(float(i));
        edits[127].local = moveX(float(i));
        graph.apply(edits,{},&workers);
        check(graph.world(graph.at(2047)) == moveX(float(i+3)) && graph.affected().size() == graph.size(),
              "Worker read a stale parent across partitions");
    }
    const auto version = graph.revision();
    const auto large = moveX(std::numeric_limits<float>::max());
    edits.back().local = large;
    edits.push_back({graph.at(8189),large,{}});
    reject([&] { graph.apply(edits,version,&workers); });
    check(graph.revision() == version && graph.world(graph.at(8191)) == moveX(5),"Rejected worker published state");
    edits.back().local = moveX(1);
    edits[edits.size()-2].local = moveX(7);
    graph.apply(edits,version,&workers);
    check(graph.world(graph.at(8191)) == moveX(10) && memory.stats().totalAllocations == initial.totalAllocations,
          "Worker recovery failed or grew storage");
}

void mixedPartitions() {
    // Alternate independently animated and stationary subtrees. A final
    // camera root slightly changes the density at the parallel threshold.
    constexpr uint32_t groups = 8192, width = 8, count = groups*width;
    std::vector<Transform> data;
    for (uint32_t slot = 0; slot < count; ++slot)
        data.push_back({slot+1,slot%width ? slot : 0,moveX(1)});
    data.push_back({count+1,0,moveX(-42)});
    cosmic::TrackingResource memory;
    cosmic::WorkBatch workers(4);
    TransformGraph graph(data,&memory);
    const auto initial = memory.stats();
    std::vector<TransformEdit> batch;
    for (uint32_t i = 0; i < count; i += width*2) batch.push_back({graph.at(i),moveX(5),{}});
    graph.apply(batch,0,&workers);
    check(graph.affected().size() == count/2 && graph.matrices().back() == moveX(-42),
          "Mixed propagation touched stationary roots");
    for (uint32_t i = 0; i < count; ++i) {
        const auto expected = float(i%width+1+(i/width%2 ? 0 : 4));
        check(graph.matrices()[i] == moveX(expected),"Changed or stationary pose was corrupted by the buffer swap");
    }
    const auto poses = std::vector<mat4>(graph.matrices().begin(),graph.matrices().end());
    const auto changed = std::vector<uint32_t>(graph.affected().begin(),graph.affected().end());
    const auto large = moveX(std::numeric_limits<float>::max());
    batch.back().local = large;
    batch.push_back({graph.at(count-width*2+1),large,{}});
    reject([&] { graph.apply(batch,1,&workers); });
    check(std::ranges::equal(poses,graph.matrices()) && std::ranges::equal(changed,graph.affected()) &&
          graph.revision() == 1,"Partial dense update published on a worker failure");
    // A subsequent sparse edit must not inherit any dirty marks.
    graph.apply(std::array{TransformEdit{graph.at(1),moveX(2),{}}},1,&workers);
    check(graph.affected().size() == width-1 && graph.matrices()[width-1] == moveX(13),"Stale dirty flags");
    batch.pop_back();
    batch.back().local = moveX(3);
    for (auto& edit : batch) edit.entity = graph.at(edit.entity.slot+width);
    graph.apply(batch,2,&workers);
    check(graph.matrices()[width-1] == moveX(13) && graph.matrices()[count-1] == moveX(10) &&
          graph.affected().size() == count/2 && graph.matrices().back() == moveX(-42) &&
          initial.totalAllocations == memory.stats().totalAllocations,"Mixed recovery, change count or allocation");
}

void independentOrder() {
    // Test chains and siblings in four storage layouts. Recompute the
    // oracle in ID order, with non-commuting local rotations and offsets.
    constexpr uint32_t groups = 512, width = 12, count = groups*width;
    cosmic::WorkBatch workers(4);
    std::mt19937 random(31077);
    for (unsigned layout = 0; layout < 8; ++layout) {
        const auto order = layout%4;
        const bool siblings = layout >= 4;
        std::vector<Transform> data;
        for (uint32_t slot = 0; slot < count; ++slot) {
            const auto i = order == 1 ? (slot%groups)*width + slot/groups : slot;
            const auto part = i%width;
            const auto parent = part ? (siblings ? i-part+1 : i) : 0;
            data.push_back({i+1,parent,moveX(siblings ? float(part+1) : 1.f)});
        }
        if (order == 2) std::ranges::reverse(data);
        if (order == 3) std::ranges::shuffle(data,random);
        data.push_back({count+1,0,moveX(-42)});
        cosmic::TrackingResource memory;
        TransformGraph graph(data,&memory);
        const auto initial = memory.stats();
        std::vector<Entity> handles;
        for (uint32_t i = 0; i <= count; ++i) handles.push_back(graph.find(i+1));
        std::vector<mat4> roots(groups,moveX(1));
        std::vector<TransformEdit> batch;
        std::vector<bool> dirty(count+1);
        for (uint32_t tick = 0; tick < 24; ++tick) {
            batch.clear();
            std::fill(dirty.begin(),dirty.end(),false);
            const auto stride = tick%3 == 0 ? 1u : tick%3 == 1 ? 2u : 37u;
            for (auto g = tick%stride; g < groups; g += stride) {
                roots[g] = glm::rotate(moveX(float(g)),.01f*float(tick+1),vec3(0,1,0));
                batch.push_back({handles[g*width],roots[g],{}});
                for (uint32_t j = 0; j < width; ++j) dirty[g*width+j] = true;
            }
            if (tick%6 == 0) {
                batch.push_back({handles.back(),moveX(-42),{}});
                dirty.back() = true;
            }
            std::ranges::shuffle(batch,random);
            graph.apply(batch,tick,tick/6%2 ? nullptr : &workers);
            for (auto slot : graph.affected()) {
                const auto i = data[slot].id-1;
                check(dirty[i],"Incorrect or duplicate affected slot");
                dirty[i] = false;
            }
            check(std::ranges::find(dirty,true) == dirty.end(),"Missed a moving descendant");
            for (uint32_t g = 0; g < groups; ++g) {
                auto pose = roots[g];
                for (uint32_t j = 0; j < width; ++j) {
                    const auto e = handles[g*width+j];
                    check(graph.world(e) == pose && graph.id(e) == data[e.slot].id,"File order changed the pose or slot");
                    pose = siblings ? roots[g]*moveX(float(j+2)) : pose*moveX(1);
                }
            }
        }
        check(graph.world(handles.back()) == moveX(-42) && initial.totalAllocations == memory.stats().totalAllocations,
              "Layout changed the camera or allocated scratch storage");
    }
}

void broadTree() {
    constexpr uint32_t width = 4096;
    constexpr ObjectId root = width*2+1;
    std::vector<Transform> data;
    // Breadth-first children, one shared parent at the end of the file.
    for (uint32_t slot = 0; slot < width; ++slot) data.push_back({slot+1,root,moveX(1)});
    for (uint32_t slot = 0; slot < width; ++slot) data.push_back({width+slot+1,slot+1,moveX(2)});
    data.push_back({root,0,moveX(3)});
    cosmic::TrackingResource memory;
    cosmic::WorkBatch workers(4);
    TransformGraph graph(data,&memory);
    const auto initial = memory.stats();
    const auto shared = graph.find(root), first = graph.find(1), last = graph.find(width*2);
    graph.apply(std::array{TransformEdit{shared,moveX(7),{}}},0,&workers);
    check(graph.affected().size() == graph.size() && graph.world(last) == moveX(10),"Shared parent was skipped");
    const auto large = moveX(std::numeric_limits<float>::max());
    reject([&] {
        graph.apply(std::array{TransformEdit{shared,moveX(41),{}},TransformEdit{graph.parent(last),large,{}},
                               TransformEdit{last,large,{}}},1,&workers);
    });
    check(graph.revision() == 1 && graph.world(last) == moveX(10) && graph.world(first) == moveX(8) &&
          graph.affected().size() == graph.size(),"Failed last depth published a partial world");
    // Detach one subtree and move the rest. Reattach under a sibling.
    // Both changes require a fresh execution order with stable slots.
    graph.apply(std::array{TransformEdit{first,{},Entity{}}},1,&workers);
    graph.apply(std::array{TransformEdit{shared,moveX(9),{}}},2,&workers);
    check(graph.world(graph.find(width+1)) == moveX(3) && graph.world(last) == moveX(12) &&
          graph.affected().size() == graph.size()-2,"A detached subtree moved with its old parent");
    graph.apply(std::array{TransformEdit{first,{},graph.find(width)}},3,&workers);
    graph.apply(std::array{TransformEdit{shared,moveX(12),{}}},4,&workers);
    check(graph.world(graph.find(width+1)) == moveX(16) && graph.world(last) == moveX(15) &&
          graph.affected().size() == graph.size() && memory.stats().totalAllocations == initial.totalAllocations,
          "Depth plan failed after reparenting or acquired new scratch storage");
}

void randomized() {
    constexpr uint32_t count = 257;
    std::mt19937 random(847223);
    std::vector<Transform> reference;
    for (uint32_t i = 0; i < count; ++i) reference.push_back({i+1,random()%(i+1),moveX(float(i%7))});
    std::ranges::shuffle(reference,random);
    cosmic::TrackingResource memory;
    TransformGraph scene(reference,&memory);
    const auto base = memory.stats();
    std::ranges::sort(reference,{},&Transform::id);
    std::array<uint32_t,count> selected;
    std::iota(selected.begin(),selected.end(),0u);
    std::array<TransformEdit,8> edits;
    for (uint32_t step = 0; step < 4096; ++step) {
        std::ranges::shuffle(selected,random);
        for (size_t j = 0; j < edits.size(); ++j) {
            auto& target = reference[selected[j]];
            // Decreasing persistent IDs in the oracle guarantee no cycles.
            target.parent = random()%target.id;
            target.local = glm::translate(mat4(1),vec3(float(random()%7),float(random()%5),float(step%11)));
            edits[j] = {scene.find(target.id),target.local,scene.find(target.parent)};
        }
        scene.apply(edits,step);
        for (const auto& target : reference) {
            auto pose = target.local;
            for (auto parent = target.parent; parent; parent = reference[parent-1].parent)
                pose = reference[parent-1].local*pose;
            const auto entity = scene.find(target.id);
            check(scene.world(entity) == pose && scene.parent(entity) == scene.find(target.parent),
                  "Randomized edit differed from full traversal");
        }
    }
    check(base.totalAllocations == memory.stats().totalAllocations,"Randomized hierarchy grew storage");
}
} // namespace

int main() {
    try {
        auto run = [](const char* name, auto test) {
            const auto start = std::chrono::steady_clock::now();
            test();
            const auto elapsed = std::chrono::steady_clock::now()-start;
            std::cout << name << " " << std::chrono::duration<double,std::milli>(elapsed).count() << " ms" << std::endl;
        };
        run("Construction",construction);
        run("Matrix validation",invalidMatrices);
        run("Exact composition",exactComposition);
        run("Transactions",transactions);
        run("Delayed transform readers",delayedReaders);
        run("Deep chain",deepChain);
        run("Independent roots",flatMotion);
        run("Dense batches",denseBatches);
        run("Parallel motion",parallelMotion);
        run("Mixed partitions",mixedPartitions);
        run("Independent order",independentOrder);
        run("Broad tree",broadTree);
        run("Randomized",randomized);
        std::cout << "Transform identities, atomic edits, 65,536-depth hierarchy and 4096 randomized batches passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
