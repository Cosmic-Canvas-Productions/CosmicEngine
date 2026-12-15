#include <Audio/Transport.hpp>

#include "AudioFixture.hpp"
#include "AllocationProbe.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <iostream>
#include <thread>

namespace {
using namespace cosmic::audio;
using namespace audioTest;

Stereo frame(uint32_t n) noexcept { return {float(n),-float(n)}; }

template<size_t N> auto data(uint32_t first=1) {
    std::array<Stereo,N> result{};
    for (auto& sample:result) sample=frame(first++);
    return result;
}

void limits() {
    for (const auto& cfg:{TransportLimits{0,0,0,0},TransportLimits{3,1,1,0},TransportLimits{1u<<21,1,3,4},
                         TransportLimits{8,5,4,0},TransportLimits{8,2,9,1},TransportLimits{8,1,4,9}})
        reject([&]{(void)Transport(cfg);});
    Transport q({8,4,8,0});
    auto a=data<3>();
    auto b=data<5>(4);
    auto c=data<2>(9);
    auto out=data<2>();
    check(q.writable()==8 && q.push({}) && !q.pull({}) && q.push(a) && q.writable()==5,"Initial enqueue");
    check(!q.pull(out) && out==std::array<Stereo,2>{} && q.writable()==5,"Consumed before warm-up");
    check(q.push(b) && !q.push(c) && q.writable()==0 && q.delivery().rejected==2,"Overwrote unconsumed frames");
    check(q.pull(out)==2 && out==data<2>() && q.writable()==2 && q.push(c),"FIFO");
    std::array<Stereo,10> block{};
    check(q.pull(block)==8,"Queue wrap");
    auto delivered=data<8>(3);
    check(std::ranges::equal(delivered,std::span(block).first(8)) && block[8]==Stereo{} && block[9]==Stereo{},
          "Queue wrapped out of order or did not clear the unused tail");
    auto summary=q.delivery();
    check(summary.accepted==10 && summary.played==10 && summary.underruns==1 && summary.missing==2 &&
          summary.queued==0 && !summary.skipped,"Counters after starvation");
    check(q.push(a) && !q.pull(out),"An underrun did not rebuffer");
    q.clear();
    check(q.push(b) && q.pull(out)==2 && out==data<2>(4) && q.delivery().skipped==3,"Clear crossed sessions");
    q.clear();
    q.clear();
    check(!q.pull(out) && q.delivery().skipped==6 && q.writable()==8,"Repeated clear");
    check(q.push(a),"Queue after clear");
    q.discard();
    check(q.delivery().skipped==9 && q.writable()==8 && q.push(b) && q.pull(out)==2 &&
          out==data<2>(4),"An exclusive reset retained stale samples");
    Transport late({16,6,9,0});
    std::array<Stereo,4> read{};
    check(late.push(data<15>()) && late.pull(read)==4 && read==data<4>(10),"Backlog was not trimmed");
    check(late.delivery().skipped==9 && late.delivery().queued==2,"Backlog count");

    Transport ramp({16,3,16,4});
    auto signal=data<6>();
    signal.fill({1,-1});
    std::array<Stereo,3> samples{};
    check(ramp.push(signal) && ramp.pull(samples)==3 && samples[0]==Stereo{.25f,-.25f} &&
          samples[2]==Stereo{.75f,-.75f},"Attack");
    check(ramp.pull(read)==3 && read[0]==Stereo{2.f/3,-2.f/3} && read[1]==Stereo{1.f/3,-1.f/3} &&
          read[2]==Stereo{} && read[3]==Stereo{},"Missing ramp or silence at starvation");
    check(ramp.push(signal) && ramp.pull(read)==4 && read[0].left==.25f && read[3].left==1.f,"Recover");
    std::cout<<"Warm-up, starvation, session cuts, saturation, latency cap and wrapping passed\n";
}

void threads(bool reset) {
#if defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL
    constexpr uint32_t total=1u<<18;
#else
    constexpr uint32_t total=1u<<22;
#endif
    Transport q({4096,0,4096,0});
    std::atomic_bool started{},failed{},done{};
    std::atomic_uint32_t seen{};
    auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
    auto expired=[&]{return failed.load() || std::chrono::steady_clock::now()>=deadline;};
    std::jthread reader([&]{
        while (!started.load()) std::this_thread::yield();
        uint32_t last=0;
        std::array<Stereo,317> out{};
        uint32_t k=0;
        while (true) {
            const bool finished=done.load();
            auto available=q.delivery().queued;
            if (finished && !available) break;
            if (expired()) { failed=true; break; }
            if (!available) { std::this_thread::yield(); continue; }
            auto demand=std::min(available,++k*373u%317+1);
            auto count=q.pull(std::span(out).first(demand));
            for (size_t i=0;i<count;++i) {
                auto value=uint32_t(out[i].left);
                if (value<=last || (!reset && value!=last+1) || out[i]!=frame(value)) failed=true;
                last=value;
            }
            seen+=count;
        }
    });
    std::array<Stereo,211> chunk{};
    uint32_t next=1,k=0;
    started=true;
    while (next<=total) {
        const auto count=std::min(total-next+1,++k*61u%211+1);
        while (q.writable()<count && !expired()) std::this_thread::yield();
        if (expired()) { failed=true; break; }
        if (reset && k%17==0) q.clear();
        for (size_t n=0;n<count;++n) chunk[n]=frame(next++);
        if (!q.push(std::span(chunk).first(count))) failed=true;
    }
    done=true;
    reader.join();
    const auto stats=q.delivery();
    check(!failed && stats.accepted==total && stats.queued==0 && stats.rejected==0 &&
          stats.played==seen && stats.played+stats.skipped==total &&
          (reset || stats.played==total),"Lost, duplicated or reordered samples across threads");
    std::cout<<stats.accepted<<" frames on two threads, played="<<stats.played<<" discarded="<<stats.skipped
             <<" with resets="<<reset<<'\n';
}

void noAllocations() {
    Transport q({4096,768,4096,32});
    const auto voice=data<400>();
    std::array<Stereo,256> out{};
    auto loop=[&]{
        for (unsigned i=0;i<64;++i) {
            check(q.push(voice),"Short write");
            while (q.delivery().queued>=1024) check(q.pull(out)==out.size(),"Short read");
        }
    };
    loop();
    const auto start=allocations.load();
    watching=true;
    for (unsigned i=0;i<256;++i) loop();
    watching=false;
    const auto calls=allocations.load()-start;
    std::cout<<"16384 music blocks to 256-frame output, allocations="<<calls<<'\n';
#if !defined(_ITERATOR_DEBUG_LEVEL) || _ITERATOR_DEBUG_LEVEL==0
    check(!calls,"Device handoff allocated");
#endif
}
} // namespace

int main() {
    try {
        limits();
        threads(false);
        threads(true);
        noAllocations();
        return 0;
    } catch (const std::exception& e) {
        watching=false;
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
