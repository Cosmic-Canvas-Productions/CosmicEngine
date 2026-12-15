// Private module for a single-owner test process. All stores run the
// existing gameplay study. The host owns the frame and checkpoint copies.
// No C++ component, allocator or entity handle enters the script assembly.
#include "../Storage.hpp"
#include "../StateSave.hpp"
#include "../../../Tests/AllocationProbe.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>

#ifdef _WIN32
#define YARD_API extern "C" __declspec(dllexport)
#else
#define YARD_API extern "C" __attribute__((visibility("default")))
#endif

namespace {
using namespace study;
using Clock=std::chrono::steady_clock;
struct Timings {
    int64_t change,update,publish,flecs;
    uint64_t calls,allocated;
};
static_assert(sizeof(Timings)==48 && sizeof(Packet)==16 && offsetof(Packet,x)==8);

int64_t elapsed(Clock::time_point from,Clock::time_point to) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(to-from).count();
}

struct Session {
    Mode mode;
    uint32_t count;
    uint64_t last;
    uint32_t tick;
    bool failed{};
    std::vector<std::byte> checkpoint;
    Session(Mode kind,const Snapshot& start)
        :mode(kind),count(uint32_t(start.rows.size())),last(start.last),tick(start.tick) {}
    virtual ~Session()=default;
    virtual void advance(std::span<Packet>,Timings&)=0;
    virtual void read(Snapshot&)=0;
    void write() {
        Snapshot state{};
        state.tick=tick;
        state.last=last;
        read(state);
        checkpoint=saved::encode(mode,state,0,1);
    }
};
template<class Store>
struct Game final : Session {
    Store store;
    Game(Mode kind,const Snapshot& start) : Session(kind,start), store(start,false) {}
    void read(Snapshot& state) override { store.read(state); }
    void advance(std::span<Packet> out,Timings& result) override {
        const auto os=store.flecsAllocations();
        const auto before=allocations.load(std::memory_order_relaxed);
        const auto used=bytes.load(std::memory_order_relaxed);
        watching.store(true,std::memory_order_relaxed);
        const auto a=Clock::now();
        changes(store,mode,count,++tick,last);
        const auto b=Clock::now();
        store.update();
        const auto c=Clock::now();
        store.publish(out);
        const auto d=Clock::now();
        watching.store(false,std::memory_order_relaxed);
        result={elapsed(a,b),elapsed(b,c),elapsed(c,d),store.flecsAllocations()-os,
            allocations.load(std::memory_order_relaxed)-before,bytes.load(std::memory_order_relaxed)-used};
    }
};
std::unique_ptr<Session> create(uint32_t variant,Mode mode,const Snapshot& state) {
    switch (variant) {
    case 0: return std::make_unique<Game<Pools<false>>>(mode,state);
    case 1: return std::make_unique<Game<Registry<false,false>>>(mode,state);
    case 2: return std::make_unique<Game<Registry<true,false>>>(mode,state);
    case 3: return std::make_unique<Game<Pools<true>>>(mode,state);
    case 4: return std::make_unique<Game<Registry<false,true>>>(mode,state);
    case 5: return std::make_unique<Game<Registry<true,true>>>(mode,state);
    default: throw std::invalid_argument("Unknown store");
    }
}
template<class F> int invoke(F action) noexcept {
    try { action(); return 0; }
    catch (const std::exception& e) { std::fprintf(stderr,"Yard study failed. %s\n",e.what()); }
    catch (...) {}
    watching=false;
    return 1;
}
void layout(const Snapshot& state,Packet* output) {
    for (const auto& unit : state.rows) output[unit.key.slot]=packet(unit.key,unit.position);
}
} // namespace

YARD_API int yard_open(uint32_t mode,uint32_t variant,uint32_t count,uint64_t tick,
                       const std::byte* snapshot,uint32_t length,Packet* packets,Session** result) {
    if (!result) return 1;
    *result=nullptr;
    return invoke([&]{
        saved::verifyCount(count);
        check(mode<names.size() && packets && bool(snapshot)==bool(length),"Invalid session inputs");
        const auto task=Mode(mode);
        const auto initial=snapshot ? saved::decode(task,{snapshot,length},0,1) : make(task,count);
        check(initial.tick==tick && initial.rows.size()==count,"Wrong saved location");
        auto session=create(variant,task,initial);
        layout(initial,packets);
        *result=session.release();
    });
}

YARD_API void yard_close(Session* game) { delete game; }

YARD_API int yard_step(Session* game,uint64_t tick,Packet* packets,uint32_t count,Timings* stats) {
    if (!game || game->failed || !packets || !stats || count!=game->count ||
        tick!=uint64_t(game->tick)+1 || tick>=UINT32_MAX) return 1;
    const auto rc=invoke([&]{ game->advance({packets,count},*stats); });
    if (rc) game->failed=true;
    return rc;
}

// The buffer belongs to the caller's session until the next save or Close.
// Copy it synchronously into a StateWriter while the sole owner is paused.
YARD_API int yard_capture(Session* game,const std::byte** data,uint32_t* length) {
    if (!game || game->failed || !data || !length) return 1;
    *data=nullptr;
    *length=0;
    return invoke([&]{
        game->write();
        *data=game->checkpoint.data();
        *length=uint32_t(game->checkpoint.size());
    });
}

// Never called from a measured tick. Check every component against the
// independent serial model as well as the exact serialized payload.
YARD_API int yard_reference(uint32_t mode,uint32_t count,uint32_t ticks,Packet* packets,
                            const std::byte* snapshot,uint32_t length) {
    return invoke([&]{
        saved::verifyCount(count);
        check(packets && mode<names.size() && ticks<=4096 && (snapshot || (!length && !ticks)),
              "Invalid reference request");
        const auto task=Mode(mode);
        Reference yard{make(task,count)};
        for (uint32_t i=0;i<ticks;++i) yard.step(task);
        layout(yard.data,packets);
        if (!snapshot) return;
        const auto copy=saved::decode(task,{snapshot,length},0,1);
        check(copy==yard.data,"Reference differs from saved components or identities");
        const auto encoded=saved::encode(task,yard.data,0,1);
        check(encoded.size()==length && !std::memcmp(encoded.data(),snapshot,length),"Serialization changed");
    });
}
