#include <Core/WorkBatch.hpp>
#include <Renderer/RenderScene.hpp>
#include <glm/ext/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>

namespace {
using namespace cosmic;
using glm::mat4;
using glm::vec3;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

RenderScene makeWorld() {
    const Bounds b{vec3(-1),vec3(1)};
    SceneMaterial matte{}, light{}, overlay{};
    light.emissive = true;
    overlay.castShadow = false;
    overlay.alphaBlend = true;
    return RenderScene({{b,10,0,1},{b,20,1,2}},{{{0,3},b},{{3,3},b},{{6,3},b}},{matte,light,overlay});
}

auto revisions(const RenderScene& world) {
    return std::array{world.revision(),world.worldRevision(),world.topologyRevision(),
                      world.shadowRevision(),world.emissionRevision(),world.lastWorldRevision()};
}

template<class T>
void reject(RenderScene& world, T run) {
    const auto before = revisions(world);
    const auto draws = world.draws().size();
    try {
        run();
    } catch (const std::logic_error&) {
        check(before == revisions(world) && draws == world.draws().size(),"Failed snapshot changed the scene");
        return;
    }
    throw std::runtime_error("Invalid snapshot accepted");
}

constexpr std::array<uint32_t,1> a{0u}, b{1u}, c{2u};
constexpr std::array dual{0u,2u};
constexpr mat4 origin(1);

void identity() {
    auto scene = makeWorld();
    auto other = makeWorld();
    const auto fixed = scene.add(0,origin,a);
    const InstanceKey body{0,0}, glow{0,1}, gate{UINT64_MAX,UINT64_MAX};
    const auto start = glm::translate(origin,vec3(2,3,4));
    const auto end = glm::scale(start,vec3(-1,2,3));
    std::array state{InstanceInput{body,0,origin,a},InstanceInput{glow,0,start,b},
                     InstanceInput{gate,1,end,dual}};
    auto result = scene.extract(state);
    check(result.added == 3 && scene.draws().size() == 5 && !scene.key(fixed),"Manual instance became managed");
    const auto id = scene.find(body).value();
    const auto lamp = scene.find(glow).value();
    const auto door = scene.find(gate).value();
    check(scene.key(id) == body && scene.key(lamp) == glow && scene.key(door) == gate,"Part identity lost");
    other.extract(state);
    check(!scene.key(other.find(body).value()),"Foreign handle resolved");
    scene.submitted();
    const auto original = revisions(scene);
    std::ranges::reverse(state);
    result = scene.extract(state);
    check(result.unchanged == 3 && original == revisions(scene),"Reordering changed the world");
    std::ranges::reverse(state);

    // Input materials may reference a binding being replaced in the same call.
    state[0].world = start;
    state[0].materials = scene.materialBindings(lamp);
    state[1].materials = scene.materialBindings(id);
    result = scene.extract(state);
    check(result.transformed == 1 && result.rebound == 2 && result.unchanged == 1 &&
          scene.materialBindings(lamp)[0] == 0 && scene.materialBindings(id)[0] == 1,
          "Atomic binding swap lost borrowed inputs");
    state[0].materials = b;
    state[1].materials = a;
    state[0].world = end;
    const auto before = revisions(scene);
    scene.extract(state);
    check(scene.instance(id).previous == origin && scene.instance(id).world == end &&
          scene.topologyRevision() == before[2] && scene.emissionRevision() > before[4],
          "A repeated transform lost history, topology or light invalidation");
    scene.submitted();
    check(scene.instance(id).previous == end,"Motion did not settle on submission");

    auto bad = state;
    bad[0].world = origin;
    bad[2].key = glow;
    reject(scene,[&]{scene.extract(bad);});
    bad[2].key = {8,9};
    bad[2].mesh = 33;
    reject(scene,[&]{scene.extract(bad);});
    bad[2].mesh = 1;
    bad[2].materials = a;
    reject(scene,[&]{scene.extract(bad);});
    std::array invalid{0u,3u};
    bad[2].materials = invalid;
    reject(scene,[&]{scene.extract(bad);});
    bad[2].materials = dual;
    bad[2].world = mat4(0);
    reject(scene,[&]{scene.extract(bad);});
    check(scene.instance(id).world == end && scene.find(gate) == door,"Rejected input retired valid data");

    PickResult picked;
    picked.scene = scene.id();
    picked.hit = PickHit{id,0,{},1};
    check(scene.pickedKey(picked) == body && !other.pickedKey(picked),"Pick crossed a scene");
    state[0] = {body,1,origin,dual};
    result = scene.extract(state);
    const auto replaced = scene.find(body).value();
    check(result.replaced == 1 && !result.removed && !result.added && id.slot == replaced.slot &&
          id.generation != replaced.generation && !scene.pickedKey(picked) && scene.key(replaced) == body &&
          scene.instance(replaced).previous == origin,"Mesh replacement inherited a pick or motion");
    const auto copy = scene.duplicate(replaced,origin);
    check(!scene.key(copy),"Duplicating a keyed instance copied its identity");
    scene.remove(lamp);
    check(!scene.find(glow) && scene.key(door) == gate && scene.key(replaced) == body,"Manual removal broke index");
    scene.extract(state);
    check(scene.find(glow) != lamp && scene.find(gate) == door,"Undone deletion revived retired generation");
    result = scene.extract({});
    check(result.removed == 3 && !scene.find(gate) && scene.contains(copy) && scene.contains(fixed) &&
          scene.draws().size() == 3,"Clearing a snapshot touched unowned instances");
    scene.extract(state);
    check(scene.records().size() == 5 && !scene.key(door),"Restoring a snapshot leaked slots or reused stale key");
}

void instanceVisibility() {
    auto scene=makeWorld();
    constexpr InstanceKey root{3,0}, child{7,0};
    std::array snapshot{InstanceInput{root,1,origin,dual},InstanceInput{child,0,origin,b,false}};
    auto result=scene.extract(snapshot);
    const auto body=*scene.find(root), lamp=*scene.find(child);
    check(result.added==2 && !result.visibilityChanged && scene.instance(body).visible() &&
          !scene.instance(lamp).visible(),"Initial hidden extraction lost a binding");
    const auto topology=scene.topologyRevision();
    auto packets=scene.draws();
    auto verifyPackets=[&](bool shown,bool lit) {
        const auto now=scene.draws();
        check(now.size()==3 && now.data()==packets.data() && scene.topologyRevision()==topology,
              "Visibility rebuilt the topology");
        size_t matching=0;
        for (const auto& packet:now) {
            const bool wanted=packet.instanceSlot==lamp.slot ? lit : shown;
            check(packet.hidden!=wanted,"Visibility missed a material-sorted packet");
            if (!wanted) check(!packet.rayMask(),"Hidden packet still intersects rays");
            if (packet.instanceSlot==body.slot) ++matching;
        }
        check(matching==2 && scene.key(body)==root && scene.key(lamp)==child,"Retired a hidden instance");
    };
    verifyPackets(true,false);
    scene.submitted();
    PickResult picked;
    picked.scene=scene.id();
    picked.hit=PickHit{body,0,{},1};
    picked.worldRevision=scene.worldRevision();
    check(scene.pickedKey(picked)==root,"Visible object lost a pick");
    const auto before=revisions(scene);
    snapshot[0].visible=false;
    snapshot[1].visible=true;
    auto bad=snapshot;
    bad.back().world[3].x=std::numeric_limits<float>::quiet_NaN();
    reject(scene,[&]{scene.extract(bad);});
    verifyPackets(true,false);
    result=scene.extract(snapshot);
    check(result.visibilityChanged==2 && !result.transformed && !result.unchanged && !result.rebound &&
          scene.shadowRevision()>before[3] && scene.emissionRevision()>before[4] && !scene.pickedKey(picked),
          "Visibility did not invalidate lighting, motion or selection");
    verifyPackets(false,true);
    const auto unchanged=revisions(scene);
    scene.setVisible(body,false);
    check(scene.extract(snapshot).unchanged==2 && revisions(scene)==unchanged,"No-op visibility dirtied the scene");
    scene.submitted();
    const auto parked=revisions(scene);
    snapshot.front().world=glm::translate(origin,vec3(500,3,7));
    result=scene.extract(snapshot);
    check(result.transformed==1 && scene.instance(body).world==snapshot.front().world &&
          scene.instance(body).previous==snapshot.front().world && scene.revision()>parked[0],
          "A hidden instance lost its new placement");
    scene.submitted();
    check(scene.worldRevision()==parked[1] && scene.shadowRevision()==parked[3] &&
          scene.emissionRevision()==parked[4],"Hidden motion invalidated visible lighting");
    snapshot.front().world=glm::translate(origin,vec3(2,1,-1));
    snapshot.front().visible=true;
    result=scene.extract(snapshot);
    check(result.visibilityChanged==1 && result.transformed==1 && result.unchanged==1 &&
          scene.instance(body).previous==snapshot.front().world && !scene.pickedKey(picked),
          "Showing a moved instance inherited old motion or a retired pick");
    picked.worldRevision=scene.worldRevision();
    scene.setTransform(body,origin);
    check(scene.instance(body).previous==origin && scene.pickedKey(picked)==root,
          "Movement before first visible submission retained the invisible pose");
    verifyPackets(true,true);
    scene.submitted();

    std::ranges::reverse(snapshot);
    snapshot[0].visible=false;
    snapshot[0].materials=a;
    result=scene.extract(snapshot);
    check(result.visibilityChanged==1 && result.rebound==1 && scene.find(child)==lamp &&
          !scene.instance(lamp).visible(),"Shuffled rebind lost hidden state");
    const auto clone=scene.duplicate(lamp,origin);
    check(!scene.instance(clone).visible(),"Copy lost its local visibility");
    scene.remove(clone);
    reject(scene,[&]{scene.setVisible(clone,true);});
    const auto other=scene.add(0,origin,b);
    check(scene.instance(other).visible(),"Recycled slot inherited hidden state");
}

void parallelVisibility() {
    constexpr uint32_t count=8193;
    auto scene=makeWorld();
    WorkBatch workers(4);
    std::vector<InstanceInput> items;
    items.reserve(count);
    for (uint32_t i=0;i<count;++i)
        items.push_back({{i+1,0},1,origin,dual,(i&1)==0});
    scene.extract(items,&workers);
    (void)scene.draws();
    const auto topology=scene.topologyRevision();
    for (int pass=0;pass<24;++pass) {
        scene.submitted();
        for (auto& item:items) item.visible=!item.visible;
        if (!pass) {
            const auto prior=scene.draws()[0].hidden;
            items.back().world[0].w=1;
            reject(scene,[&]{scene.extract(items,&workers);});
            check(scene.draws()[0].hidden==prior,"Failed parallel snapshot changed the first draw");
            items.back().world=origin;
        }
        const auto stats=scene.extract(items,&workers);
        check(stats.visibilityChanged==count && !stats.transformed && !stats.unchanged &&
              scene.topologyRevision()==topology,"Parallel visibility lost or recreated a packet");
        for (const auto& packet:scene.draws())
            check(packet.hidden!=items[packet.instanceSlot].visible,"Parallel visibility mismatch");
    }
}

void sparseMotion() {
    auto scene=makeWorld();
    std::vector<InstanceInput> inputs;
    for (uint32_t i=0;i<2049;++i) inputs.push_back({{i+1,3},0,origin,a});
    scene.extract(inputs);
    scene.submitted();
    // Warm several worker batches with actual changes. A sparse patch
    // must not replay any entry left in an idle worker's storage.
    for (auto& item:inputs) item.world[3].x=5;
    scene.extract(inputs);
    scene.submitted();
    const auto rev=scene.instanceRevision();
    const auto first=scene.find(inputs.front().key).value();
    const auto last=scene.find(inputs.back().key).value();
    inputs.front().world[3].x=6;
    inputs.back().visible=false;
    const std::array patch{0u,2048u};
    auto update=[&] { return scene.updateMotion(inputs,patch,rev); };
    reject(scene,[&] { scene.updateMotion(inputs,std::array{1u,0u},rev); });
    reject(scene,[&] { scene.updateMotion(inputs,std::array{0u,0u},rev); });
    reject(scene,[&] { scene.updateMotion(inputs,std::array{0u,2049u},rev); });
    reject(scene,[&] { scene.updateMotion(std::span(inputs).first(2),{},rev); });
    for (int kind=0;kind<4;++kind) {
        auto saved=inputs.back();
        if (kind==0) inputs.back().materials=b;
        if (kind==1) inputs.back().mesh=1;
        if (kind==2) inputs.back().key.part=4;
        if (kind==3) inputs.back().world=mat4(0);
        reject(scene,update);
        inputs.back()=saved;
    }
    check(scene.instance(first).world[3].x==5 && scene.instance(last).visible() &&
          scene.updateMotion(inputs,{},rev).unchanged==inputs.size(),"Partial motion escaped validation");
    inputs[2047].world=mat4(0); // Outside the patch, so it must not be read.
    const auto result=update();
    check(result.transformed==1 && result.visibilityChanged==1 && result.unchanged==inputs.size()-2 &&
          scene.instance(first).world[3].x==6 && scene.instance(first).previous[3].x==5 &&
          !scene.instance(last).visible(),"Motion patch changed untouched records");
    reject(scene,update);
    inputs[2047].world=inputs.back().world;
    check(scene.extract(inputs).unchanged==inputs.size(),"Patch differed from full extraction");
    inputs.back().world[2].z=0;
    scene.updateMotion(inputs,patch,scene.instanceRevision());
    check(scene.instance(last).projected() && scene.instance(last).hasArea() && !scene.instance(last).visible(),
          "Sparse projection changed visibility");
    inputs.back().world[0].x=0;
    scene.extract(inputs);
    check(scene.instance(last).projected() && !scene.instance(last).hasArea() && !scene.instance(last).visible(),
          "Full extraction dropped a hidden scale edit");
}

void orderedMotion() {
    WorkBatch workers(4);
    auto scene = makeWorld();
    auto control = makeWorld();
    std::vector<InstanceInput> edits;
    for (uint32_t i = 0; i < 4097; ++i)
        edits.push_back({{i,0},0,origin,i%17 == 0 ? b : i%2 ? c : a});
    scene.extract(edits);
    control.extract(edits);
    scene.submitted();
    control.submitted();
    for (uint32_t n = 1; n <= 24; ++n) {
        const auto stride = n%3 == 0 ? 8192u : n%3 == 1 ? 17u : 1u;
        uint32_t changed = 0;
        for (size_t i = 0; i < edits.size(); i += stride) {
            const auto pose = glm::translate(origin,vec3(float(n),0,float(i%11)));
            edits[i].world = glm::scale(pose,vec3(i%2 ? -2.f : 3.f,.75f,1));
            ++changed;
        }
        if (n == 5) {
            auto bad = edits;
            bad.back().world[3].x = std::numeric_limits<float>::infinity();
            const auto h = scene.find({0,0}).value();
            const auto old = scene.instance(h).world;
            reject(scene,[&]{scene.extract(bad,&workers);});
            check(scene.instance(h).world == old,"Another worker published a rejected pose");
        }
        const auto result = scene.extract(edits,&workers);
        check(result.transformed == changed && result.unchanged == edits.size()-changed && !result.rebound,
              "Incorrect sparse update accounting");
        for (auto& item : edits) {
            const auto id = scene.find(item.key).value(), other = control.find(item.key).value();
            control.setTransform(other,item.world);
            const auto& here = scene.instance(id);
            const auto& there = control.instance(other);
            check(here.world == there.world && here.normal == there.normal &&
                  here.lower == there.lower && here.upper == there.upper && here.previous == there.previous &&
                  scene.recordRevision(id.slot) == control.recordRevision(other.slot),"Ordered snapshot and direct edits disagree");
        }
        check(revisions(scene) == revisions(control),"Unexpected transport or shadow invalidation");
        const auto stationary = scene.extract(edits,&workers);
        check(stationary.unchanged == edits.size() && revisions(scene) == revisions(control),
              "Unchanged snapshot advanced a revision");
        if (n%2 == 0) {
            scene.submitted();
            control.submitted();
        }
    }
}

void parallelUpdates() {
    auto world = makeWorld();
    auto control = makeWorld();
    std::vector<InstanceInput> list;
    for (unsigned i = 0; i < 8193; ++i) list.push_back({{i/4,i%4},0,origin,i%3 ? a : c});
    WorkBatch workers(4);
    world.extract(list,&workers);
    control.extract(list);
    world.submitted();
    control.submitted();
    std::mt19937 random(17);
    for (unsigned frame = 0; frame < 24; ++frame) {
        for (auto& item : list) {
            item.world = glm::translate(origin,vec3(float(item.key.object),float(frame)+.25f,float(item.key.part)));
            if (item.key.part == 2) item.materials = frame%2 ? b : a;
        }
        if (frame == 4) {
            auto bad = list;
            bad.back().world = mat4(0);
            reject(world,[&]{world.extract(bad,&workers);});
        }
        if (frame%3 == 2) {
            // Discard and restore one quarter in the next update.
            world.extract(std::span(list).first(6144),&workers);
            control.extract(std::span(list).first(6144));
        }
        std::shuffle(list.begin(),list.end(),random);
        world.extract(list,&workers);
        control.extract(list);
        check(revisions(world) == revisions(control) && world.records().size() == list.size(),
              "Parallel staging changed revision or capacity");
        for (auto& item : list) {
            const auto id = world.find(item.key).value();
            const auto& actual = world.instance(id);
            const auto& expected = control.instance(control.find(item.key).value());
            check(world.key(id) == item.key && actual.world == item.world && actual.identity == expected.identity &&
                  actual.previous == expected.previous && actual.normal == expected.normal &&
                  actual.lower == expected.lower && actual.upper == expected.upper &&
                  std::ranges::equal(world.materialBindings(id),item.materials),"Incorrect parallel extraction");
        }
        world.submitted();
        control.submitted();
    }
}
} // namespace

void checkSceneExtraction() {
    identity();
    instanceVisibility();
    parallelVisibility();
    sparseMotion();
    orderedMotion();
    parallelUpdates();
    std::cout << "Keyed extraction, rejected edits, 24 ordered and 24 shuffled snapshots passed\n";
}

void benchmarkSceneExtraction() {
    using namespace std::chrono;
    for (auto threads : {1u,4u}) {
        WorkBatch batch(threads);
        auto scene = makeWorld();
        std::vector<InstanceInput> list;
        constexpr uint32_t count = 65536;
        for (uint32_t i = 0; i < count; ++i)
            list.push_back({{i/4,i%4},0,glm::translate(origin,vec3(i%256,0,i/256)),a});
        scene.extract(list,&batch);
        scene.submitted();
        for (unsigned stride : {0u,100u,1u}) {
            std::vector<double> times;
            for (unsigned pass = 0; pass < 65; ++pass) {
                if (stride)
                    for (size_t i = 0; i < list.size(); i += stride) list[i].world[3].y += .1f;
                const auto start = steady_clock::now();
                const auto stats = scene.extract(list,&batch);
                const auto end = steady_clock::now();
                if (pass >= 5) times.push_back(duration<double,std::milli>(end-start).count());
                scene.submitted();
                check(stats.transformed == (stride ? (count+stride-1)/stride : 0),"Benchmark dropped moves");
            }
            std::ranges::sort(times);
            std::cout << "Extract " << count << " workers " << batch.concurrency() << " stride " << stride
                      << " median " << times[29] << " ms p95 " << times[56] << " ms\n";
        }
    }
}
