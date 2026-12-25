#include "TestWorld.hpp"
#include "../../Tests/AllocationProbe.hpp"
#include <Jolt/Jolt.h>
#include <Jolt/Core/Memory.h>
#include "StepBuffers.hpp"

#include <charconv>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <string_view>
#include <thread>

namespace {

using Clock = std::chrono::steady_clock;
std::atomic_uint64_t joltCalls{}, joltBytes{};
JPH::AllocateFunction alloc{};
JPH::ReallocateFunction resize{};
JPH::AlignedAllocateFunction aligned{};

void track(size_t n) {
    if (watching.load(std::memory_order_relaxed)) {
        joltCalls.fetch_add(1,std::memory_order_relaxed);
        joltBytes.fetch_add(n,std::memory_order_relaxed);
    }
}

struct Sample {
    int64_t nanos;
    uint64_t cpp, totalBytes, jolt, requested;
    uint32_t active, transitions;
    uint64_t digest;
};

uint32_t parse(std::string_view text, uint32_t limit) {
    uint32_t value{};
    auto [end,ec] = std::from_chars(text.data(),text.data()+text.size(),value);
    if (ec != std::errc{} || end != text.data()+text.size() || value == 0 || value > limit)
        throw std::invalid_argument("Out of range test argument");
    return value;
}

void bodyStorage() {
    using Store = cosmic::physics::StepBuffers::BodyStore;
    using trial::check;
    Store a, b;
    // Both length computations must reject overflow before allocating.
    auto rejects = [&](size_t count, size_t width) {
        try { a.prepare(count,width); }
        catch (const std::bad_alloc&) { return true; }
        return false;
    };
    check(rejects(SIZE_MAX,33) && rejects(2,SIZE_MAX),"Body storage length overflow");
    failAfter = 0;
    const bool failed = rejects(2,33);
    failAfter = SIZE_MAX;
    check(failed && !a.live(),"Partial body reservation after allocation failure");
    a.prepare(2,33);
    b.prepare(1,33);
    {
        const Store::Scope next(a);
        auto* other = JPH::Allocate(34);
        auto* later = JPH::Allocate(33);
        check(!a.live(),"Unexpected size captured the next allocation");
        JPH::Free(other);
        JPH::Free(later);
    }
    {
        const Store::Scope next(a);
        auto* other = JPH::AlignedAllocate(33,512);
        check(!a.live() && uintptr_t(other)%512==0,"Over-aligned body did not fall back");
        JPH::AlignedFree(other);
    }
    void* first{};
    void* second{};
    void* nested{};
    {
        const Store::Scope next(a);
        {
            const Store::Scope inner(b);
            nested = JPH::Allocate(33);
            std::memset(nested,0xcc,33);
            check(!a.live() && b.live()==1 && b.full(),"Nested body reservation");
        }
        // Reservation applies to the loading thread only.
        std::jthread([] { JPH::Free(JPH::Allocate(33)); }).join();
        first = JPH::AlignedAllocate(33,16);
        std::memset(first,0x55,33);
        auto* outside = JPH::Allocate(33);
        check(a.live()==1 && !a.full(),"Body reservation captured an extra request");
        JPH::Free(outside);
    }
    {
        const Store::Scope next(a);
        second = JPH::Allocate(33);
        std::memset(second,0x12,33);
        check(a.live()==2 && a.full() && uintptr_t(first)%16==0 && uintptr_t(second)%16==0 &&
              uintptr_t(second)-uintptr_t(first)==64,"Unexpected body storage layout");
    }
    {
        const Store::Scope overflow(a);
        auto* more = JPH::Allocate(33);
        check(more && more!=first && more!=second && a.live()==2,"Full body store lost a live block");
        JPH::Free(more);
    }
#ifdef COSMIC_STEP_ASAN
    for (auto* ptr : {first,second,nested}) {
        auto* p = static_cast<char*>(ptr);
        check(__asan_address_is_poisoned(p-1) && !__asan_address_is_poisoned(p) &&
              !__asan_address_is_poisoned(p+32) && __asan_address_is_poisoned(p+33),
              "Missing body red zone");
    }
#endif
    std::jthread([=] { JPH::AlignedFree(first); }).join();
    check(a.live()==1 && b.live()==1 && static_cast<unsigned char*>(second)[0]==0x12 &&
          static_cast<unsigned char*>(nested)[32]==0xcc,"Cross-thread body return");
    auto* grown = JPH::Reallocate(second,33,96);
    check(!a.live() && static_cast<unsigned char*>(grown)[32]==0x12,"Lost body contents on resize");
    JPH::Free(grown);
    JPH::Free(nested);
    check(!b.live(),"Lost nested body");
#ifdef COSMIC_STEP_ASAN
    check(__asan_address_is_poisoned(first) && __asan_address_is_poisoned(second) &&
          __asan_address_is_poisoned(nested),"Freed body still visible to sanitizer");
#endif
}

void storage() {
    using cosmic::physics::StepBuffers;
    using trial::check;
    StepBuffers a(64), b(8);
    // One node page in this small world. It can span multiple update scopes,
    // survive temporary allocations and return from a different thread.
    {
        StepBuffers tree(32);
        void* page{};
        {
            const StepBuffers::Scope opening(tree,StepBuffers::Phase::Open);
            page=JPH::AlignedAllocate(32768,64);
            std::memset(page,0xe3,32768);
        }
        const StepBuffers::Scope step(tree);
        auto* ids=JPH::Allocate(128);
        auto* centers=JPH::AlignedAllocate(512,16);
        check(ids && centers && !tree.fallbacks(),"Page stole transient storage");
        auto* extra=JPH::AlignedAllocate(32768,64);
        check(extra!=page && tree.fallbacks()==1,"Unreported page overflow");
        JPH::AlignedFree(extra);
        check(static_cast<unsigned char*>(page)[32767]==0xe3,"Page changed");
        std::jthread([=] { JPH::AlignedFree(page); }).join();
        auto* reused=JPH::AlignedAllocate(32768,64);
        check(reused==page && tree.fallbacks()==1,"Page not returned");
        JPH::AlignedFree(reused);
        JPH::AlignedFree(centers);
        JPH::Free(ids);
    }
    JPH::Free(nullptr);
    JPH::AlignedFree(nullptr);
    void* small{};
    void* large{};
    {
        const StepBuffers::Scope use(a);
        small = JPH::Reallocate(nullptr,0,33);
        std::memset(small,0xac,33);
        large = JPH::AlignedAllocate(1024,64);
        check(small && large && small!=large && a.fallbacks()==0,"Reserved blocks");
        check(uintptr_t(small)%16==0 && uintptr_t(large)%64==0,"Alignment");
#ifdef COSMIC_STEP_ASAN
        check(!__asan_address_is_poisoned(static_cast<char*>(small)+32) &&
                __asan_address_is_poisoned(static_cast<char*>(small)+33),"Missing block red zone");
#endif
        {
            const StepBuffers::Scope nested(b);
            auto copy = JPH::Reallocate(small,33,48);
            for (size_t i=0; i<33; ++i)
                check(static_cast<unsigned char*>(copy)[i]==0xac,"Lost block on resize");
            JPH::Free(copy);
        }
#ifdef COSMIC_STEP_ASAN
        check(__asan_address_is_poisoned(small),"Free block visible to sanitizer");
#endif
        auto* next = JPH::Allocate(256);
        check(next==small && !b.fallbacks(),"Restoring previous world");
        small = next;
        auto* spill = JPH::Allocate(16);
        auto* over = JPH::AlignedAllocate(7,512);
        check(over && uintptr_t(over)%512==0 && spill && a.fallbacks()==2,"Unreported heap fallback");
        JPH::Free(spill);
        JPH::AlignedFree(over);
    }
    std::jthread([=] { JPH::Free(small); JPH::AlignedFree(large); }).join();
    std::atomic_uint failures{};
    auto attempt = [&] {
        const StepBuffers::Scope use(a);
        for (size_t step=0; step<1000; ++step) {
            void* p = JPH::Reallocate(nullptr,0,128);
            auto value = static_cast<unsigned char>(step%250);
            std::memset(p,value,128);
            p = JPH::Reallocate(p,128,400);
            p = JPH::Reallocate(p,400,123);
            for (size_t n=0; n<123; ++n)
                if (static_cast<unsigned char*>(p)[n]!=value) ++failures;
            JPH::Free(p);
        }
    };
    {
        std::array<std::jthread,4> concurrent;
        for (auto& thread : concurrent) thread = std::jthread(attempt);
        attempt();
    }
    check(!failures,"Corrupted allocation under contention");
    {
        const StepBuffers::Scope use(a);
        const auto count = a.fallbacks();
        auto* first = JPH::Allocate(256);
        auto* second = JPH::AlignedAllocate(1024,64);
        check(first==small && second==large && a.fallbacks()==count,"Lost cross-thread blocks");
        JPH::Free(first);
        JPH::AlignedFree(second);
    }
}

// Recycle all slots in a single batch, replace one live group every
// tick, or keep the entire reserve parked. Build inputs and verify the
// returned bytes outside the timed span and inside the allocation check.
struct Pool {
    bool burst, rotate, tiles, enabled;
    uint32_t first{}, live{}, changes{};

    explicit Pool(std::string_view mode) : burst(mode=="burst"), rotate(mode=="rotate"),
        tiles(mode=="tiles"), enabled(burst || rotate || tiles || mode=="dormant") {}

    void prepare(std::vector<CosmicBody>& layout) const {
        trial::check(!rotate || layout.size()>=65,"A rotating pool needs at least 64 bodies");
        for (size_t i=1; i<layout.size(); ++i) {
            auto& desc = layout[i];
            if (tiles && i%3==0)
                desc = trial::box(desc.object,desc.position,{0.4f,0.4f,0.4f});
            desc.flags |= COSMIC_START_SUSPENDED;
            desc.position.z = -4;
        }
    }

    void update(std::vector<CosmicPhysicsCommand>& input, std::span<const CosmicBody> layout, size_t tick) {
        const auto count = uint32_t(layout.size()-1);
        input.clear();
        constexpr CosmicQuaternion identity{0,0,0,1};
        for (uint32_t j=0; j<live; ++j) {
            const auto i = 1+(first+j)%count;
            input.push_back({i,COSMIC_SUSPEND,layout[i].position,identity});
        }
        changes = live;
        first = rotate ? uint32_t(tick*32%count) : 0;
        live = rotate ? 32 : (burst || tiles) && tick%2==0 ? count : 0;
        changes += live;
        for (uint32_t j=0; j<live; ++j) {
            const auto i = 1+(first+j)%count;
            auto at = layout[i].position;
            at.z = 2;
            input.push_back({i,COSMIC_RESUME,at,identity});
            if (layout[i].motion==COSMIC_DYNAMIC)
                input.push_back({i,COSMIC_IMPULSE,{1,0,0},{}});
        }
    }

    void verify(const trial::World& world, std::span<const CosmicBody> layout) const {
        const auto count = uint32_t(layout.size()-1);
        uint32_t active{};
        for (uint32_t i=1; i<=count; ++i) {
            const auto& pose = world.poses[i];
            const bool inside = (i-1+count-first)%count < live;
            const bool moving = inside && layout[i].motion==COSMIC_DYNAMIC;
            active += uint32_t(moving);
            trial::check(pose.object==layout[i].object && pose.suspended==uint16_t(!inside) &&
                         pose.active==uint16_t(moving) && pose.position.z==(inside ? 2 : -4) &&
                         (moving ? pose.linear.x>0.9f && pose.linear.x<=1 : pose.linear.x==0),
                         "Pool lost a body or published a stale pose");
        }
        trial::check(world.frame.suspended==count-live && world.frame.membershipChanges==changes &&
                     world.frame.active==active && world.frame.events==0,"Unexpected pool activity");
    }
};

// Two transitions per crossing, including the first simulated step.
// All continuous sensor storage must already exist when stepping begins.
void sensorBudget() {
    using namespace trial;
    auto gate=box(101,{},{3,3,.02f});
    gate.flags=COSMIC_SENSOR|COSMIC_CONTINUOUS;
    World game({gate,box(12,{0,0,-2},{.2f,.2f,.2f},COSMIC_KINEMATIC)});
    watching=true;
    for (unsigned i=0;i<512;++i) {
        game.command(1,COSMIC_KINEMATIC_TARGET,{0,0,i%2 ? -2.f : 2.f},{0,0,0,1});
        check(game.frame.events==2,"A rapid passage lost a sensor event");
    }
    watching=false;
    check(allocations.load()==0 && joltCalls.load()==0 && !game.frame.scratchFallbacks &&
          !game.frame.bufferFallbacks,"Heap traffic in continuous sensing");
}

void capsuleBudget() {
    using namespace trial;
    World game({box(1,{0,-.25f,0},{16,.25f,16}),box(2,{1.5f,.105f,0},{1,.105f,1}),
                box(3,{3.5f,.21f,0},{1,.21f,1}),box(4,{5.5f,.85f,0},{1,.85f,2})});
    CosmicCapsuleMove q{0,{-.5f,.8f,0},255,{3,-.08f,0},.3f,.5f,46,.30f,.26f,{0,1,0},1,0,0};
    CosmicCapsuleResult result{};
    uint64_t hash=14695981039346656037ull;
    const auto step=game.frame.stamp;
    watching=true;
    for (unsigned i=0;i<2048;i++) {
        if (i%256==0) q.position={-.5f,.8f,0};
        ok(cosmic_physics_test_move(game.get(),step,&q,&result));
        q.position=result.position;
        hash=mix(hash,&result,sizeof(result));
    }
    watching=false;
    game.advance();
    std::cout << "Capsule tests=2048 Cpp=" << allocations.load() << " Jolt=" << joltCalls.load()
              << " Spills=" << game.frame.scratchFallbacks << " Fallbacks=" << game.frame.bufferFallbacks
              << " Scratch=" << game.frame.scratchPeak << " Digest=" << std::hex << hash << std::dec << '\n';
    check(allocations.load()==0 && joltCalls.load()==0 && !game.frame.scratchFallbacks &&
          !game.frame.bufferFallbacks,"Heap traffic in a movement query");
    check(q.position.x>4.1f && q.position.x<4.21f,"Movement trial did not reach the wall");
}

// Match the managed query fixture. At each step mix a downward sweep,
// a stationary overlap and a horizontal sweep crossing eight bodies.
void queryScale(uint32_t requests, uint32_t steps, std::string_view mode, const char* path) {
    using namespace trial;
    constexpr uint32_t warm=24;
    const bool batch = mode=="batch";
    const bool single = mode=="single";
    check(batch || single || mode=="prefix","Expected batch, single or prefix queries");
    std::vector<CosmicBody> bodies;
    for (uint32_t slot=0; slot<4096; ++slot) {
        auto body = box((slot+1)*0x100000001ull,{3*float(slot%64),3*float(slot/64),0},{0.5f,0.5f,0.5f});
        body.shape=slot%3+1;
        if (body.shape==COSMIC_SPHERE) body.size={0.5f,0,0};
        if (body.shape==COSMIC_CAPSULE) body.size={0.5f,0.25f,0};
        if (slot%8==4) body.flags=COSMIC_SENSOR;
        body.layer=slot%8;
        bodies.push_back(body);
    }
    World game(bodies);
    std::vector<CosmicShapeQuery> input(requests);
    std::vector<CosmicShapeHit> hits(requests);
    std::vector<uint32_t> targets(requests);
    struct Row { int64_t nanos; uint64_t digest; };
    std::vector<Row> rows(warm+steps);
    uint64_t hash = 14695981039346656037ull;
    const auto id=game.frame.stamp;
    watching=true;
    for (uint32_t tick=0; tick<warm+steps; ++tick) {
        for (uint32_t i=0; i<requests; ++i) {
            uint32_t slot = (i*197+tick*257)%4096;
            if (i%3==2) slot = slot/64*64+slot%57;
            targets[i]=slot;
            auto at = bodies[slot].position;
            CosmicVector3 displacement{};
            if (i%3==0) { at.z=3; displacement.z=-6; }
            if (i%3==1) at.z=0.5f;
            if (i%3==2) { at.x-=1.25f; displacement.x=24; }
            const auto shape=(i/3+tick)%3+1;
            const auto size = shape==COSMIC_BOX ? CosmicVector3{0.25f,0.25f,0.25f} :
                              shape==COSMIC_SPHERE ? CosmicVector3{0.25f,0,0} : CosmicVector3{0.25f,0.125f,0};
            input[i]={0,at,shape,size,255,{0,0,0,1},displacement,1};
        }
        const auto start=Clock::now();
        if (batch)
            ok(cosmic_physics_query_shapes(game.get(),id,input.data(),requests,hits.data(),requests));
        else if (single) {
            for (uint32_t i=0; i<requests; ++i)
                ok(cosmic_physics_query_shapes(game.get(),id,&input[i],1,&hits[i],1));
        } else {
            CosmicShapeHit prefix[3]{};
            for (uint32_t i=0; i<requests; ++i) {
                uint32_t total{};
                ok(cosmic_physics_query_all(game.get(),id,&input[i],prefix,3,&total));
                hits[i]=prefix[0];
                if (i%3!=2) check(total==1,"Single obstacle count");
                else check(total==8 && prefix[1].object==bodies[targets[i]+1].object &&
                           prefix[2].object==bodies[targets[i]+2].object,"Lane prefix or count");
            }
        }
        const auto elapsed=Clock::now()-start;
        for (uint32_t i=0; i<requests; ++i) {
            const auto& hit=hits[i];
            const auto& target=bodies[targets[i]];
            const auto fraction=i%3==0 ? 2.25f/6 : i%3==1 ? 0 : 0.5f/24;
            check(hit.object==target.object && hit.sensor==uint32_t((target.flags&COSMIC_SENSOR)!=0) &&
                  std::abs(hit.fraction-fraction)<0.0005f && hit.depth>=0 &&
                  (i%3==1 ? std::abs(hit.depth-0.25f)<0.001f : hit.depth==0),
                  "Shape query target, travel or overlap mismatch");
        }
        hash = mix(hash,hits.data(),hits.size()*sizeof(CosmicShapeHit));
        rows[tick]={std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count(),hash};
    }
    watching=false;
    check(allocations.load()==0 && joltCalls.load()==0,"Heap traffic in a shape query");
    if (path) {
        std::ofstream out;
        out.exceptions(std::ios::badbit|std::ios::failbit);
        out.open(path,std::ios::out|std::ios::noreplace);
        out << "Tick,Measured,Nanoseconds,Digest\n";
        for (uint32_t i=0; i<warm+steps; ++i)
            out << i+1 << ',' << (i>=warm) << ',' << rows[i].nanos << ',' << std::hex << rows[i].digest << std::dec << '\n';
        out.close();
    }
    std::cout << "Queries=" << mode << " Count=" << requests << " Steps=" << rows.size()
              << " Cpp=" << allocations.load() << " Jolt=" << joltCalls.load()
              << " Digest=" << std::hex << hash << std::dec << '\n';
}

void profile(uint32_t count, uint32_t workers, std::string_view mode, uint32_t ticks, const char* path, bool delta=false) {
    using namespace trial;
    constexpr uint32_t warm = 180;
    Pool pool(mode);
    check(pool.enabled || mode=="stack" || mode=="rolling" || mode=="rest","Unknown workload");
    auto config = settings(workers);
    config.maxPairs = std::max(count*8,4096u);
    config.maxConstraints = std::max(count*4,2048u);
    config.maxEvents = std::max(count*4,1024u);
    // Account for per-job buffers as well as constraints and body pairs.
    config.scratchBytes = (4u<<20) + count*2560;
    const bool boxes = mode=="stack";
    auto layout = field(count,boxes,mode!="rest");
    std::vector<Sample> samples(size_t(ticks)+warm);
    std::vector<CosmicPhysicsCommand> input;
    if (pool.enabled) {
        config.gravity = {};
        pool.prepare(layout);
        input.reserve(size_t(count)*2);
    } else if (mode == "rolling") {
        for (uint32_t i=1; i<=count; ++i) {
            layout[i].linear.x = 0.75f;
            layout[i].angular.y = 1.875f;
            input.push_back({i,COSMIC_IMPULSE,{-1.5f,0,0},{}});
        }
    }

    std::vector<uint32_t> updated(delta ? layout.size() : 0);
    uint64_t published{};
    // Trace construction separately. The first open includes module
    // startup. These are requested bytes, not a resident memory estimate.
    watching = true;
    auto loadStart = Clock::now();
    World game(layout,config);
    auto startup = Clock::now()-loadStart;
    watching = false;
    const auto initCpp = allocations.exchange(0);
    const auto initBytes = bytes.exchange(0);
    const auto initJolt = joltCalls.exchange(0);
    const auto initJoltBytes = joltBytes.exchange(0);
    uint64_t hash = 14695981039346656037ull;
    uint64_t eventCount{};
    watching = true;
    for (size_t n=0; n<samples.size(); ++n) {
        if (pool.enabled) pool.update(input,layout,n);
        const bool impulse = mode=="rolling" && n%120==119;
        const auto cpp = allocations.load();
        const auto stored = bytes.load();
        const auto jolt = joltCalls.load();
        const auto used = joltBytes.load();
        const auto t = Clock::now();
        const auto nCommands = uint32_t(pool.enabled || impulse ? input.size() : 0);
        uint32_t changeCount=game.frame.bodies;
        if (delta) {
            ok(cosmic_physics_step_delta(game.get(),game.frame.stamp,input.data(),nCommands,game.poses.data(),
                                         updated.data(),game.frame.bodies,&changeCount,&game.frame));
            if (game.frame.events) ok(cosmic_physics_contacts(game.get(),game.frame.stamp,game.events.data(),
                                                              uint32_t(game.events.size())));
        }
        else game.advance({input.data(),nCommands});
        const auto elapsed = Clock::now()-t;
        const auto& frame = game.frame;
        check(changeCount<=game.frame.bodies && (!delta || changeCount>=frame.active),"Invalid update count");
        if (delta && pool.enabled)
            check(changeCount==pool.changes,"Sparse writes changed the untouched pool");
        published += changeCount;
        check(frame.stamp.tick == n+1,"Incorrect simulation time");
        if (impulse) for (auto& command : input) command.value.x = -command.value.x;
        if (pool.enabled) pool.verify(game,layout);
        eventCount += frame.events;
        hash = mix(hash,game.poses.data(),game.poses.size()*sizeof(CosmicBodyPose));
        hash = mix(hash,game.events.data(),frame.events*sizeof(CosmicContact));
        samples[n] = {std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count(),
                      allocations.load()-cpp,bytes.load()-stored,joltCalls.load()-jolt,joltBytes.load()-used,
                      frame.active,frame.events,hash};
    }
    watching = false;
    if (!pool.enabled) {
        check(game.frame.bodies == 1+count && eventCount >= count,"Missing physics workload");
        for (size_t i=1; i<game.poses.size(); ++i)
            check(game.poses[i].position.z>0.25f && game.poses[i].position.z<4,"Body left the test floor");
        if (mode=="rest") check(game.frame.active==0,"Sleeping workload stayed active");
        else check(game.frame.active==count,"Active workload fell asleep");
    }

    std::vector<int64_t> times;
    times.reserve(ticks);
    std::ofstream out;
    if (path) {
        out.exceptions(std::ios::badbit|std::ios::failbit);
        out.open(path,std::ios::out|std::ios::noreplace);
        out << "Tick,Measured,Nanoseconds,Active,Contacts,NewCalls,NewBytes,JoltCalls,JoltBytes,Digest\n";
    }
    uint64_t late{};
    for (size_t n=0; n<samples.size(); ++n) {
        const auto& s = samples[n];
        if (n>=warm) {
            times.push_back(s.nanos);
            late += s.nanos > 8333333;
        }
        if (path) out << n+1 << ',' << (n>=warm) << ',' << s.nanos << ',' << s.active << ',' << s.transitions
                      << ',' << s.cpp << ',' << s.totalBytes << ',' << s.jolt << ',' << s.requested
                      << ',' << std::hex << s.digest << std::dec << '\n';
    }
    if (path) out.close();
    std::sort(times.begin(),times.end());
    std::cout << "Mode=" << mode << " Bodies=" << count << " Workers=" << workers << " Steps=" << samples.size()
              << " Delta=" << delta << " Published=" << published
              << " OpenMs=" << std::chrono::duration<double,std::milli>(startup).count()
              << " OpenCpp=" << initCpp << " OpenCppBytes=" << initBytes
              << " OpenJolt=" << initJolt << " OpenJoltBytes=" << initJoltBytes
              << " MedianNs=" << times[ticks/2] << " P99Ns=" << times[(ticks*99+99)/100-1]
              << " MaxNs=" << times.back() << " Late=" << late
              << " Contacts=" << eventCount << " Peak=" << game.frame.scratchPeak
              << " Upstream=" << game.frame.bufferFallbacks
              << " Spills=" << game.frame.scratchFallbacks << " Cpp=" << allocations.load() << " Jolt=" << joltCalls.load()
              << " Bytes=" << bytes.load()+joltBytes.load() << " World=" << std::hex << hash << std::dec << '\n';
    check(game.frame.scratchFallbacks==0,"Scratch spill");
    check(game.frame.bufferFallbacks==0,"Step buffer spill");
    check(allocations.load()==0 && joltCalls.load()==0,"Heap traffic in a fixed update");
}

} // namespace

namespace cosmic::physics {

void instrumentAllocator() {
    alloc = JPH::Allocate;
    resize = JPH::Reallocate;
    aligned = JPH::AlignedAllocate;
    JPH::Allocate = [](size_t size) { track(size); return alloc(size); };
    JPH::Reallocate = [](void* data, size_t before, size_t after) { track(after); return resize(data,before,after); };
    JPH::AlignedAllocate = [](size_t size, size_t alignment) { track(size); return aligned(size,alignment); };
}

} // namespace cosmic::physics

int main(int argc, char** argv) {
    try {
        if (argc==2 && std::string_view(argv[1])=="--check") {
            // Validate allocation failure before touching the solver.
            auto cfg = trial::settings();
            auto layout = trial::field(32,false,true);
            CosmicPhysics* raw{};
            CosmicPhysicsFrame frame{};
            failAfter = 0;
            const auto code = cosmic_physics_open(&cfg,layout.data(),uint32_t(layout.size()),&raw,&frame);
            failAfter = SIZE_MAX;
            trial::check(!raw && code==COSMIC_PHYSICS_FAILED,"Open published a partial world");
            profile(256,1,"rolling",240,nullptr);
            storage();
            bodyStorage();
            profile(256,2,"rolling",240,nullptr);
            profile(512,4,"stack",120,nullptr);
            // Regression at tick 162. Count every warm-up tick as well.
            profile(4096,1,"stack",12,nullptr);
            profile(256,4,"rest",180,nullptr);
            profile(1,1,"burst",120,nullptr);
            profile(1033,4,"rotate",120,nullptr,true);
            profile(512,2,"tiles",120,nullptr,true);
            profile(4096,1,"burst",16,nullptr,true);
            profile(4097,4,"burst",16,nullptr,true);
            profile(4096,1,"dormant",16,nullptr,true);
            profile(64,2,"rest",30,nullptr,true);
            sensorBudget();
            capsuleBudget();
            for (auto mode : {"batch","single","prefix"}) queryScale(257,12,mode,nullptr);
            return 0;
        }
        if (argc==6 && std::string_view(argv[1])=="--query-scale") {
            queryScale(parse(argv[2],65536),parse(argv[3],100000),argv[4],argv[5]);
            return 0;
        }
        const bool delta=argc==7 && std::string_view(argv[6])=="--delta";
        if (argc!=6 && !delta) throw std::invalid_argument("Expected count workers workload ticks output.csv [--delta]");
        profile(parse(argv[1],65535),parse(argv[2],16),argv[3],parse(argv[4],100000),argv[5],delta);
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
