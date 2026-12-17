#include <Core/JobScheduler.hpp>
#include <Core/Telemetry.hpp>
#include <Core/WorkBatch.hpp>
#include "AllocationProbe.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <vector>

using namespace cosmic;

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
template<class E, class F> void rejects(F action) {
    try { action(); } catch (const E&) { return; }
    throw std::runtime_error("Expected a rejected operation");
}
template<class F> void until(F ready) {
    const auto deadline = std::chrono::steady_clock::now()+std::chrono::seconds(4);
    while (!ready()) {
        require(std::chrono::steady_clock::now() < deadline,"Worker made no progress");
        std::this_thread::yield();
    }
}

void invariants() {
    rejects<std::invalid_argument>([] { JobScheduler invalid(0); });
    rejects<std::invalid_argument>([] { JobScheduler invalid(65); });
    rejects<std::invalid_argument>([] { JobScheduler invalid(1,0); });
    rejects<std::invalid_argument>([] { JobScheduler invalid(1,65); });
    failAfter=0;
    rejects<std::bad_alloc>([] { JobScheduler failed(4); });
    failAfter=SIZE_MAX;
    JobScheduler pool(1);
    auto none = [](size_t,const JobContext&) { throw std::runtime_error("Unexpected callback"); };
    require(pool.parallelFor(0,none)==JobResult::Complete,"Empty group");
    rejects<std::length_error>([&] { (void)pool.parallelFor(SIZE_MAX,none); });
    std::array<uint64_t,65> invalid{};
    rejects<std::invalid_argument>([&] { (void)pool.run(invalid,none); });
    rejects<std::invalid_argument>([&] { (void)pool.parallelFor(1,none,JobPriority(3)); });
    for (uint64_t bad : {1ull,2ull,1ull<<63}) {
        invalid[0]=bad;
        rejects<std::invalid_argument>([&] { (void)pool.run(std::span(invalid).first(64),none); });
    }
    rejects<std::logic_error>([&] {
        (void)pool.parallelFor(1,[&](size_t,const JobContext&) { (void)pool.parallelFor(1,none); });
    });
    rejects<std::logic_error>([&] {
        (void)pool.parallelFor(1,[&](size_t,const JobContext&) { pool.shutdown(); });
    });
    require(pool.stats().failed==2,"Reentrancy failures lost");
    std::stop_source source;
    source.request_stop();
    require(pool.parallelFor(3,none,JobPriority::Normal,source.get_token())==JobResult::Cancelled,"Early cancel");
    pool.shutdown();
    pool.shutdown();
    require(pool.parallelFor(1,none)==JobResult::Closed,"Pool admitted work after shutdown");
}

void dependencies() {
    for (unsigned n : {1u,2u,4u,8u}) {
        JobScheduler pool(n);
        std::array<uint64_t,64> parents{};
        for (unsigned i=1;i<63;++i) parents[i]=1;
        parents[63]=(uint64_t{1}<<63)-1;
        std::array<unsigned,64> values{};
        for (unsigned frame=1;frame<=192;++frame) {
            require(pool.run(parents,[&](size_t i,const JobContext&) {
                if (!i) values[0]=frame;
                else if (i<63) values[i]=values[0]+unsigned(i);
                else for (unsigned j=0;j<63;++j) require(values[j]==frame+j,"Incorrect fork/join visibility");
            },JobPriority::Frame)==JobResult::Complete,"Graph failed");
        }
        require(pool.stats().tasks==192*64 && pool.stats().peakHelpers<n,"Unbounded team");
        std::array<std::atomic_uint,133> seen{};
        auto once=[&](size_t i,const JobContext&) { ++seen[i]; };
        require(pool.parallelFor(seen.size(),once)==JobResult::Complete,"Parallel loop");
        for (auto& i : seen) require(i==1,"Lost or repeated item");
        std::atomic_uint active{},successors{};
        const uint64_t graph[]{0,0,3};
        rejects<std::invalid_argument>([&] {
            (void)pool.run(graph,[&](size_t i,const JobContext& context) {
                if (i==2) ++successors;
                if (i==0) throw std::invalid_argument("original failure");
                ++active;
                until([&] { return context.cancelled(); });
                --active;
            });
        });
        require(!active && !successors && pool.stats().active==0,"Failure escaped before drain");
        require(pool.parallelFor(1,once)==JobResult::Complete && seen[0]==2,"Pool poisoned after failure");
    }
}

void admission() {
    JobScheduler pool(4,3);
    std::atomic_uint waiting{};
    std::atomic_bool release{};
    auto hold=[&](size_t,const JobContext& context) {
        ++waiting;
        until([&] { return release || context.cancelled(); });
    };
    std::stop_source source;
    JobResult delayed{},normal{};
    std::jthread background([&] {
        delayed=pool.parallelFor(4,hold,JobPriority::Background,source.get_token());
    });
    until([&] { return waiting>=2; });
    std::jthread regular([&] { normal=pool.parallelFor(1,hold); });
    until([&] { return pool.stats().active==2; });
    std::atomic_uint calls{};
    auto count=[&](size_t,const JobContext&) { ++calls; };
    require(pool.parallelFor(1,count)==JobResult::Busy && !calls,"Admission mutated a rejected group");
    // Reserve capacity for a frame even while background clients are blocked.
    const auto owner=std::this_thread::get_id();
    std::atomic_bool helper{};
    require(pool.parallelFor(4,[&](size_t i,const JobContext&) {
        if (std::this_thread::get_id()!=owner) helper=true;
        if (!i) until([&] { return helper.load(); });
        ++calls;
    },JobPriority::Frame)==JobResult::Complete,"Frame admission");
    require(helper && calls==4,"No spare frame helper");
    source.request_stop();
    release=true;
    background.join();
    regular.join();
    require(delayed==JobResult::Cancelled && normal==JobResult::Complete,"Incorrect cancellation isolation");
    const auto stats=pool.stats();
    require(stats.accepted==3 && stats.rejected==1 && stats.cancelled==1 &&
            stats.completed==2 && !stats.active && stats.peak==3 && stats.peakHelpers<=3,"Wrong group counts");
}

void order() {
    // Pin the only helper in an existing group. Each subsequent caller
    // blocks in its own first job, leaving one ready job per priority.
    JobScheduler pool(2,5);
    std::atomic_uint held{},waiting{},finished{};
    std::atomic_bool release{};
    std::array<JobPriority,3> observed{};
    std::jthread owner([&] {
        require(pool.parallelFor(2,[&](size_t,const JobContext&) {
            ++held;
            until([&] { return release.load(); });
        })==JobResult::Complete,"Could not occupy helper");
    });
    until([&] { return held==2; });
    auto compete=[&](JobPriority priority) {
        require(pool.parallelFor(2,[&](size_t i,const JobContext&) {
            if (!i) {
                ++waiting;
                until([&] { return finished==3; });
            } else {
                observed[finished.load()]=priority;
                ++finished;
            }
        },priority)==JobResult::Complete,"Priority contender failed");
    };
    std::jthread slow(compete,JobPriority::Background);
    std::jthread normal(compete,JobPriority::Normal);
    std::jthread frame(compete,JobPriority::Frame);
    until([&] { return waiting==3; });
    release=true;
    owner.join();
    frame.join();
    normal.join();
    slow.join();
    require(observed==std::array{JobPriority::Frame,JobPriority::Normal,JobPriority::Background},
            "Helper selected lower priority first");
}

void clients() {
    JobScheduler pool(4);
    WorkBatch streaming(pool,JobPriority::Background), frame(pool,JobPriority::Frame);
    rejects<std::invalid_argument>([&] { WorkBatch bad(pool,JobPriority(9)); });
    require(streaming.concurrency()==pool.concurrency(),"Adapter created another team");
    rejects<std::invalid_argument>([&] { frame.run(1,{}); });
    frame.run(0,{});
    rejects<std::overflow_error>([&] {
        streaming.run(3,[](size_t i) { if (i==1) throw std::overflow_error("page error"); });
    });
    std::array<std::jthread,8> clients{};
    std::atomic_uint completed{};
    for (unsigned index=0;index<clients.size();++index) {
        clients[index]=std::jthread([&,index] {
            auto& lane=index%3 ? streaming : frame;
            for (unsigned round=0;round<128;++round) {
                std::array<unsigned,79> output{};
                lane.run(output.size(),[&](size_t i) { output[i]=round+index+unsigned(i)+1; });
                for (unsigned i=0;i<output.size();++i)
                    require(output[i]==round+index+i+1,"Concurrent output mismatch");
                ++completed;
            }
        });
    }
    for (auto& client : clients) client.join();
    auto stats=pool.stats();
    require(completed==1024 && stats.completed==1024 && stats.failed==1 && stats.peakHelpers<=3 &&
            stats.active==0 && !stats.rejected,"Concurrent groups leaked or stalled");
    pool.shutdown();
    rejects<std::runtime_error>([&] { streaming.run(1,[](size_t) {}); });
}

void teardown() {
    JobScheduler pool(4);
    std::atomic_uint entered{};
    std::array<JobResult,4> result{};
    std::array<std::jthread,4> clients{};
    for (unsigned i=0;i<clients.size();++i)
        clients[i]=std::jthread([&,i] {
            result[i]=pool.parallelFor(41,[&](size_t,const JobContext& context) {
                ++entered;
                until([&] { return context.cancelled(); });
                --entered;
            });
        });
    until([&] { return pool.stats().active==4 && entered>=4; });
    std::jthread concurrent([&] { pool.shutdown(); });
    pool.shutdown();
    concurrent.join();
    for (auto& t : clients) t.join();
    for (auto state : result) require(state==JobResult::Cancelled,"Shutdown status");
    require(!entered && pool.stats().cancelled==4,"Work survived shutdown");
}

void capture() {
    using namespace cosmic::trace;
    JobScheduler pool(4);
    Recorder recorder(128);
    recorder.configure(0,true);
    const Ids ids{49,177,23,0};
    Binding bind(recorder,ids);
    constexpr uint64_t masks[]{0,1,1,6};
    auto check=[&](size_t,const JobContext&) {
        require(current().recorder==&recorder && current().ids==ids,"Missing context");
    };
    require(pool.run(masks,check,JobPriority::Frame)==JobResult::Complete,"Trace group");
    std::array<Event,64> events{};
    auto page=recorder.read(0,events);
    unsigned waiting{},working{};
    for (size_t i=0;i<page.count;++i) {
        auto& e=events[i];
        require(e.ids==ids && std::string_view(e.label.data())=="frame","Mixed queue labels");
        waiting+=unsigned(e.kind==Kind::DispatchDelay);
        working+=unsigned(e.kind==Kind::Worker);
    }
    require(waiting==4 && working==4,"Lost dispatch trace");
    auto before=allocations.load();
    watching=true;
    for (unsigned i=0;i<2048;++i)
        require(pool.run(masks,check)==JobResult::Complete,"Allocation check failed");
    watching=false;
    require(allocations==before,"Jobs allocated after warm-up");
}

struct Slot { uint32_t generation{},x{},y{},z{}; };

// Both modes update the same packed slots as the Phase 2A control. Report
// one row per tick. No hashing or logging in the timed interval.
void measure() {
    std::cout << "Round,Workers,Mode,Tick,ElapsedNs,Hash\n";
    for (unsigned workers : {1u,4u}) {
        WorkBatch old(workers);
        JobScheduler pool(workers);
        for (unsigned round=0;round<8;++round) for (unsigned side=0;side<2;++side) {
            bool scheduled=((side+round)&1)!=0;
            std::vector<Slot> slots(65536);
            std::array<int64_t,128> samples{};
            uint32_t tick{};
            auto item=[&](size_t i) {
                for (uint32_t k=uint32_t(i)*512;k<(i+1)*512;++k) {
                    auto& s=slots[k];
                    if (((k+tick)&127)==0) s={s.generation+1,k,tick,k^tick};
                    s.x+=k+s.generation;
                    s.y+=tick+s.x;
                    s.z^=(s.x+3*s.y)*0x9e3779b9u;
                }
            };
            auto run=[&] {
                ++tick;
                if (scheduled)
                    require(pool.parallelFor(128,[&](size_t i,const JobContext&) { item(i); },
                        JobPriority::Frame)==JobResult::Complete,"Timing group denied");
                else old.run(128,item);
            };
            for (int i=0;i<16;++i) run();
            const auto before=allocations.load();
            watching=true;
            for (auto& ns : samples) {
                const auto start=std::chrono::steady_clock::now();
                run();
                ns=std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now()-start).count();
            }
            watching=false;
            require(allocations==before,"Measured job allocated");
            uint64_t hash=14695981039346656037ull;
            for (const auto& s : slots)
                for (auto word : {s.generation,s.x,s.y,s.z}) hash=(hash^word)*1099511628211ull;
            for (size_t i=0;i<samples.size();++i)
                std::cout<<round<<','<<workers<<','<<(scheduled ? "pool" : "batch")<<','
                         <<i+1<<','<<samples[i]<<','<<hash<<'\n';
        }
    }
}
} // namespace

int main(int argc, char** argv) try {
    if (argc==2 && std::string_view(argv[1])=="--measure") { measure(); return 0; }
    invariants();
    dependencies();
    admission();
    order();
    clients();
    teardown();
    capture();
    std::cout<<"Jobs passed 64-node joins, cancellation, priority admission, shutdown, trace and allocation checks\n";
    return 0;
} catch (const std::exception& e) {
    watching=false;
    std::cerr<<e.what()<<'\n';
    return 1;
}
