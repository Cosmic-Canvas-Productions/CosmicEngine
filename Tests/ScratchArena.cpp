#include <Core/Diagnostics.hpp>
#include <Core/JobScheduler.hpp>
#include <Core/ScratchArena.hpp>
#include "AllocationProbe.hpp"

#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>
#include <vector>

using namespace cosmic;
namespace {
void require(bool ok,const char* what) {
    if (!ok) throw std::runtime_error(what);
}
template<class F> void exhausted(F action) {
    try { action(); } catch (const std::bad_alloc&) { return; }
    throw std::runtime_error("Missed allocation failure");
}

void pressure() {
    TrackingResource budget(8192);
    {
        ScratchArena empty(0,128);
        exhausted([&] { (void)empty.allocate(1); });
        ScratchArena arena(1024,256,&budget);
        require(!budget.stats().bytes,"Eager cache");
        auto* zero=arena.allocate(0,1);
        auto* word=static_cast<uint64_t*>(arena.allocate(sizeof(uint64_t),alignof(uint64_t)));
        require(zero!=word && uintptr_t(word)%alignof(uint64_t)==0,"Invalid page alignment");
        *word=456;
        arena.deallocate(zero,0,1);
        require(!arena.trim(),"Trim released live storage");
        auto* aligned=arena.allocate(512,256);
        require(uintptr_t(aligned)%256==0,"Invalid over-aligned burst");
        exhausted([&] { (void)arena.allocate(257); });
        exhausted([&] { (void)arena.allocate(SIZE_MAX); });
        require(*word==456 && arena.stats().liveBytes==520 && arena.stats().reservedBytes==768,
                "Failed request damaged existing allocations");
        arena.deallocate(word,sizeof(uint64_t),alignof(uint64_t));
        require(arena.trim() && arena.stats().reservedBytes==512,"Burst prevents idle page trim");
        arena.deallocate(aligned,512,256);
        failAfter=0;
        exhausted([&] { (void)arena.allocate(64); });
        failAfter=SIZE_MAX;
        require(arena.stats().failures==3 && !arena.stats().liveBlocks && !budget.stats().bytes,
                "Failure poisoned accounting");
        auto* small=arena.allocate(50);
        arena.deallocate(small,50);
        require(arena.stats().reservedBytes==256,"No lazy page retained");
        auto* full=arena.allocate(1024);
        require(!arena.stats().cachedBytes && budget.stats().bytes==1024,"Idle cache blocked legal burst");
        arena.deallocate(full,1024);
        require(arena.stats().peakLive==1024 && arena.stats().peakReserved==1024,"Wrong peak");
        // Leave room for checked-iterator proxies in Debug. A second
        // payload allocation during growth still exceeds the budget.
        ScratchArena uncached(384,0,&budget);
        std::pmr::vector<unsigned> values(64,7,&uncached);
        exhausted([&] { values.push_back(1); });
        require(values.size()==64 && values.back()==7,"Lost values on failed growth");
    }
    require(!budget.stats().allocations && !budget.stats().bytes,"Arena leaked through destruction");
}

void jobs() {
    JobScheduler pool(4);
    TrackingResource budget(4*4096);
    auto run=[&](size_t i,const JobContext&) {
        ScratchArena scratch(4096,1024,&budget);
        std::pmr::vector<unsigned> a(224,unsigned(i),&scratch);
        std::pmr::vector<unsigned> b(704,unsigned(i+1),&scratch);
        require(a.back()==i && b.front()==i+1,"Concurrent scratch corruption");
    };
    require(pool.parallelFor(4096,run)==JobResult::Complete,"Concurrent scratch failure");
    require(!budget.stats().bytes && budget.stats().peakBytes<=4*4096,"Job storage survived a join");
    try {
        (void)pool.parallelFor(256,[&](size_t i,const JobContext& context) {
            if (i==2) {
                ScratchArena tight(100,50,&budget);
                std::pmr::vector<int> tooLarge(100,0,&tight);
            }
            run(i,context);
        });
        throw std::runtime_error("Expected bounded job failure");
    } catch (const std::bad_alloc&) {}
    require(!budget.stats().bytes && !pool.stats().active && pool.stats().failed==1,"Join lost a budget charge");
}

struct Pose { uint64_t id,parent; std::array<float,16> local; };

uint64_t commands(std::pmr::memory_resource& memory) {
    uint64_t hash=0;
    for (unsigned i=1;i<=2048;++i) {
        const auto count=1+(i*31)%512;
        std::pmr::vector<Pose> poses(&memory);
        std::pmr::vector<uint64_t> ids(&memory);
        poses.reserve(count);
        ids.reserve(count);
        for (unsigned j=0;j<count;++j) {
            poses.push_back({i+j,i,{}});
            ids.push_back(poses.back().id);
        }
        for (unsigned j=0;j<count;++j) hash=(hash^ids[j]^poses[j].parent)*1099511628211ull;
    }
    return hash;
}

void reuse() {
    TrackingResource reference(65536), source(65536);
    const auto expected=commands(reference);
    ScratchArena scratch(65536,65536,&source);
    require(commands(scratch)==expected,"Pooled data changed");
    const auto before=allocations.load();
    watching=true;
    const auto actual=commands(scratch);
    watching=false;
    const auto state=scratch.stats();
    require(actual==expected && state.requests>=8192 && state.upstreamAllocations==1 &&
            !state.liveBytes && state.cachedBytes==65536,"Scratch cache failed to stabilise");
#if !defined(_ITERATOR_DEBUG_LEVEL) || !_ITERATOR_DEBUG_LEVEL
    require(before==allocations,"Warmed commands allocated");
    require(reference.stats().totalAllocations==4096 && state.requests==8192,"Unexpected traffic");
#else
    (void)before;
#endif
    require(scratch.trim() && !source.stats().bytes,"Trim retained an idle page");
    std::cout<<"Commands=2048 hash="<<actual<<" dedicated="<<reference.stats().totalAllocations
             <<" cold="<<state.upstreamAllocations<<" warm=0 peakLive="<<state.peakLive
             <<" peakReserved="<<state.peakReserved<<'\n';
}
}
int main() try {
    pressure();
    jobs();
    reuse();
    return 0;
} catch (const std::exception& e) {
    watching=false;
    std::cerr<<e.what()<<'\n';
    return 1;
}
