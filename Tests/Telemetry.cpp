#include <Core/TraceOutput.hpp>
#include <Core/Diagnostics.hpp>
#include <Core/FailureJournal.hpp>
#include <Core/FrameScheduler.hpp>
#include <Core/WorkBatch.hpp>
#include "AllocationProbe.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <barrier>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace cosmic::trace;

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class T> void invalid(T action) {
    try { action(); } catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("Expected request to fail");
}

void memorySnapshots() {
    Recorder recorder(17),other(17);
    auto key=recorder.ticket({9,2,7,5});
    require(!recorder.memory().traceBytes && !recorder.memory().device.submission,"Unexpected GPU reading");
    recorder.observeMemory(key,{100,120,200,400,700,1});
    auto first=recorder.memory();
    require(!first.traceBytes && first.device.world==7 && first.device.submission==5 &&
            first.device.allocated==100 && first.device.frameLeases==1 && !recorder.read(0,{}).latest,
            "Reading memory enabled trace or lost the submission");
    recorder.configure(0,true);
    recorder.observeMemory(key,{900});
    recorder.observeMemory(other.ticket({0,0,1,1}),{800});
    recorder.observeMemory(recorder.ticket({1,1,1,0}),{700});
    require(recorder.memory().device.allocated==100 && recorder.memory().traceBytes==17*sizeof(Event),
            "Invalid ticket updated GPU memory");
    std::atomic_bool done{};
    std::jthread submit([&] {
        for (uint64_t i=6;i<10006;++i)
            recorder.observeMemory(recorder.ticket({i,i,i,i}),{i,2*i,0,0,0,i});
        done=true;
    });
    do {
        const auto device=recorder.memory().device;
        if (device.submission==5) continue;
        require(device.allocated==device.submission && device.world==device.allocated &&
                device.reserved==2*device.allocated && device.frameLeases==device.allocated,
                "Torn memory sample");
    } while (!done);
    submit.join();
    recorder.configure(1,false,true);
    require(!recorder.memory().traceBytes && recorder.memory().device.submission==10005,
            "Clearing events changed the most recent memory observation");
}

void controls() {
    invalid([] { Recorder empty(0); });
    invalid([] { Recorder huge(Recorder::maxCapacity + 1); });
    Recorder recorder(3);
    const auto before = recorder.read(0,{});
    require(!before.enabled && !before.latest && !before.version, "Unexpected initial state");
    failAfter = 0;
    try {
        recorder.configure(0,true);
        throw std::runtime_error("Missing failure under allocation pressure");
    } catch (const std::bad_alloc&) {}
    require(!recorder.enabled() && !recorder.read(0,{}).version, "Failed start changed settings");
    recorder.configure(0,true);
    invalid([&] { recorder.configure(0,false,true); });
    invalid([&] { (void)recorder.read(1,{}); });
    invalid([&] { (void)json(recorder,0,Recorder::maxCapacity + 1); });
    const Measurement metrics[]={{"unreported",UINT64_MAX},{"count",0}};
    require(json(recorder,0,0,false,metrics).find("\"measurements\":{\"unreported\":null,\"count\":0}")!=std::string::npos,
            "Missing measurements are distinct from zero");
    const Measurement duplicates[]={{"foo",1},{"foo",2}},badName[]={{"x\"",3}};
    invalid([&] { (void)json(recorder,0,0,false,duplicates); });
    invalid([&] { (void)json(recorder,0,0,true,badName); });
    const std::array<Measurement,129> tooMany{};
    invalid([&] { (void)json(recorder,0,0,true,tooMany); });
    const auto start = recorder.start();
    const auto submitted = recorder.ticket({1,2,3,44});
    for (uint32_t i = 1; i <= 5; ++i) recorder.sample({1,i,3,4},Kind::UploadBytes,i);
    std::array<Event,2> rows{};
    const auto a = recorder.read(0,rows);
    require(a.next == 4 && a.latest == 5 && a.missed == 2 && a.count == 2 && a.capacity == 3 &&
            rows[0].value == 3 && rows[1].sequence == 4, "Broken ring wrap");
    const auto b = recorder.read(a.next,rows);
    require(b.count == 1 && !b.missed && b.next == 5 && rows[0].ids == Ids{1,5,3,4}, "Broken cursor");
    recorder.configure(1,false);
    recorder.sample({},Kind::UploadBytes,6);
    require(recorder.read(0,{}).latest == 5, "Stop discarded or changed samples");
    recorder.configure(2,true,true);
    recorder.finish(start,{},Kind::Batch);
    recorder.resolve(submitted,Kind::GpuPass,13);
    Recorder other;
    other.configure(0,true);
    other.resolve(submitted,Kind::GpuPass,13);
    require(!other.read(0,{}).latest, "Cross-session GPU event");
    require(recorder.read(0,{}).missed == 5 && !recorder.read(0,{}).retained, "Old work crossed reset");
    recorder.configure(3,false,true);
    require(recorder.counter(Kind::UploadBytes).count == 6, "Lost disabled counter");
}

void steady() {
    Recorder r(256), other(1);
    require(!current().recorder, "Unexpected global recorder");
    {
        Binding selected(r,{2,3,5,7});
        {
            Binding isolated(other);
            sample(Kind::UploadBytes,17);
        }
        require(current().recorder == &r && !r.counter(Kind::UploadBytes).count &&
                other.counter(Kind::UploadBytes).last == 17, "Context escaped");
        std::array<Event,8> output{};
        for (bool enabled : {false,true}) {
            if (enabled) r.configure(0,true);
            const auto prior = allocations.load();
            watching = true;
            uint64_t cursor{};
            for (int i=0; i<65536; ++i) {
                {
                    Span work(Kind::Fixed);
                    sample(Kind::AssetBytes,1048576);
                }
                cursor = r.read(cursor,output).next;
            }
            watching = false;
            require(allocations == prior, "Steady capture or polling allocated");
            require(cursor == (enabled ? 131072u : 0u), "Unexpected event count");
        }
        try {
            Span frame(Kind::Frame);
            throw std::runtime_error("Expected");
        } catch (const std::runtime_error&) {}
        sample(Kind::GpuPass,13,"a\"b\\c\n");
        const auto page = r.read(131072,output);
        require(page.count == 2 && output[0].failed && output[0].ids.world == 5 &&
                r.counter(Kind::Frame).failures == 1, "Missing failed scope");
        require(json(r,131072,2).find("a\\\"b\\\\c?") != std::string::npos, "JSON label escaping");
    }
    require(!current().recorder, "Leaked thread binding");
}

void writers() {
    Recorder r(127);
    r.configure(0,true);
    std::atomic_uint pending{4};
    std::vector<std::jthread> workers;
    for (unsigned w=1; w<=4; ++w) workers.emplace_back([&,w] {
        Binding bound(r,{0,0,w,0});
        for (unsigned j=0; j<10000; ++j) sample(Kind::AssetBytes,j);
        --pending;
    });
    uint64_t cursor = 0, copied = 0, missed = 0;
    for (;;) {
        const auto complete = !pending.load();
        std::array<Event,17> events{};
        const auto page = r.read(cursor,events);
        missed += page.missed;
        copied += page.count;
        for (size_t i=0; i<page.count; ++i) {
            const auto& row = events[i];
            require(row.sequence == cursor + page.missed + i + 1 && row.ids.world >= 1 && row.ids.world <= 4 &&
                    row.thread && row.kind == Kind::AssetBytes && row.value < 10000, "Torn concurrent row");
        }
        cursor = page.next;
        if (complete && cursor == page.latest) break;
    }
    require(copied + missed == 40000 && r.counter(Kind::AssetBytes).count == 40000, "Incorrect loss accounting");
}

void scheduling() {
    using namespace cosmic;
    for (unsigned threads : {1u,4u}) {
        WorkBatch work(threads);
        Recorder r(256);
        Binding bind(r,{0,0,44,0});
        r.configure(0,true);
        FrameScheduler scheduler({{120,12},2});
        std::atomic_uint jobs{};
        FrameCallbacks callbacks;
        callbacks.fixedUpdate = [&](const FixedTime& clock) {
            work.run(128,[&](size_t) {
                const auto context = current();
                require(context.recorder == &r && context.ids == Ids{1,clock.tick,44,0}, "Lost worker association");
                ++jobs;
            });
        };
        callbacks.render = [](const FrameTime& f) {
            require(current().ids.tick == 2, "Incorrect render tick");
            return f.attempt == 0 ? FrameResult::Retry : FrameResult::Complete;
        };
        require(scheduler.advance({},callbacks) == FrameResult::Retry, "First frame did not retry");
        require(scheduler.advance({},callbacks) == FrameResult::Complete, "Retry did not complete");
        require(jobs == 256 && r.counter(Kind::Frame).count == 2 && r.counter(Kind::Fixed).count == 2 &&
                r.counter(Kind::Batch).count == 2 && scheduler.completed() == 1, "Retry repeated work");
        const auto helpers = work.concurrency() - 1;
        require(r.counter(Kind::DispatchDelay).count == 2 * helpers &&
                r.counter(Kind::Join).count == (helpers ? 2 : 0), "Queue delay and join counts");
        std::array<Event,64> events{};
        const auto page = r.read(0,events);
        uint64_t completed{}, frames{};
        for (size_t i = 0; i < page.count; ++i) {
            if (events[i].kind == Kind::Worker) completed += events[i].value;
            if (events[i].kind==Kind::Frame) {
                require(events[i].ids.tick==2 && events[i].ids.frame==1 &&
                        std::string_view(events[i].label.data())==(frames ? "" : "retry"),"Wrong frame attempt");
                ++frames;
            }
        }
        require(frames==2,"Lost frame attempt");
        require(completed == 256 && !page.missed, "Lost job counts");
        invalid([&] { work.run(64,[](size_t i) { if (i == 3) throw std::invalid_argument("worker"); }); });
        require(r.counter(Kind::Batch).failures == 1, "Missing failed batch");
        work.run(1,[](size_t) {});
    }
}

// An opt-in synthetic workload. Update packed transforms in independent
// ranges and rotate active slots. Keep hashing and printing out of the samples.
void measure() {
    using namespace cosmic;
    using Clock = std::chrono::steady_clock;
    struct Slot { uint32_t generation{}, x{}, y{}, z{}; };
    std::vector<Slot> slots(65536);
    uint64_t expected{};
    std::cout << "Round,Workers,Capture,Slots,Tick,ElapsedNs,Hash\n";
    for (unsigned round = 0; round < 6; ++round) {
        for (unsigned requested : {1u,4u}) {
            WorkBatch work(requested);
            for (unsigned option = 0; option < 3; ++option) {
                const auto mode = (round + option) % 3;
                std::fill(slots.begin(),slots.end(),Slot{});
                Recorder r(4096);
                if (mode == 2) r.configure(0,true);
                Binding bind(Context{mode ? &r : nullptr,{0,0,1,0}});
                FrameScheduler scheduler({{120,12},1});
                FrameCallbacks callbacks;
                callbacks.fixedUpdate = [&](const FixedTime& t) {
                    work.run(128,[&](size_t job) {
                        const auto tick = uint32_t(t.tick);
                        const auto end = uint32_t(job + 1) * 512;
                        for (auto k = end - 512; k < end; ++k) {
                            auto& slot = slots[k];
                            if (((k + tick) & 127) == 0) slot = Slot{slot.generation + 1,k,tick,k ^ tick};
                            slot.x += k + slot.generation;
                            slot.y += tick + slot.x;
                            slot.z ^= (slot.x + 3 * slot.y) * 0x9e3779b9u;
                        }
                    });
                };
                callbacks.render = [](const auto&) { return FrameResult::Complete; };
                std::array<int64_t,128> times{};
                for (int i = 0; i < 16; ++i) (void)scheduler.advance({},callbacks);
                const auto before = allocations.load();
                watching = true;
                for (auto& sampleNs : times) {
                    const auto start = Clock::now();
                    (void)scheduler.advance({},callbacks);
                    sampleNs = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
                }
                watching = false;
                require(allocations == before, "Timing path allocated");
                uint64_t hash = 14695981039346656037ull;
                for (const auto& slot : slots)
                    for (auto n : {slot.generation,slot.x,slot.y,slot.z}) hash = (hash ^ n) * 1099511628211ull;
                if (!expected) expected = hash;
                require(hash == expected && work.concurrency() == requested, "Synthetic simulation mismatch");
                const char* label = mode == 0 ? "unbound" : mode == 1 ? "counters" : "detailed";
                for (size_t i = 0; i < times.size(); ++i)
                    std::cout << round << ',' << requested << ',' << label << ',' << slots.size()
                              << ',' << i + 17 << ',' << times[i] << ',' << hash << '\n';
            }
        }
    }
}

void emit() {
    Recorder r(8);
    Binding bound(r,{7,11,13,17});
    r.configure(0,true);
    {
        Span frame(Kind::Frame);
        sample(Kind::GpuPass,333,"lamp\"\\test");
        sample(Kind::WorkingSet,1048576);
    }
    r.configure(1,false);
    std::cout << json(r,0,8) << '\n';
}

int journalJobs() {
    using namespace cosmic;
    failure::connect();
    WorkBatch pool(8);
    std::atomic_uint64_t sum{};
    const auto lanes=pool.concurrency();
    std::barrier start(lanes);
    pool.run(32768,[&](size_t i) {
        if (i<lanes) start.arrive_and_wait();
        sum.fetch_add(i+1,std::memory_order_relaxed);
        failure::record(failure::Phase::Sample,Kind::AssetBytes,{1,123,7,9},i);
        failure::record(failure::Phase::Sample,Kind::GpuPass,{1,123,7,9},i);
    });
    require(sum==uint64_t(32768)*32769/2,"Journal changed parallel results");
    return 0;
}

// Only this probe has a deliberate abrupt exit. No shutdown or trace flush
// is possible. The supervisor must recover solely from committed records.
int interruption(std::string_view command) {
    using namespace cosmic;
    Recorder recorder;
    Binding bound(recorder,{41,123,7,9});
    failure::signal(failure::Phase::Submitted,0,9);
    sample(Kind::UploadBytes,8388608,"private-asset-name");
    { Span frame(Kind::Frame); }
    { Span fixed(Kind::Fixed); }
    DiagnosticLog diagnostics;
    diagnostics.write(Severity::Warning,"private-category","private-warning",{7,123,0,0,LogPhase::Commit});
    for (unsigned i=0;i<512;++i) sample(Kind::AssetBytes,i);
    if (command=="--journal-return") {
        Recorder verifier;
        Binding replay(verifier,{123,123,7,0});
        for (unsigned i=0;i<300;++i) { Span frame(Kind::Frame); }
        return 0;
    }
    Binding next(recorder,{42,124,7,10});
    diagnostics.write(Severity::Error,"private-category","private-error",{7,124,0,0,LogPhase::FixedUpdate,true});
    if (command=="--journal-error") {
        Span update(Kind::Gameplay);
        throw std::runtime_error("controlled failure");
    }
    if (command=="--journal-device") {
        failure::signal(failure::Phase::DeviceLost,10,9);
        return 2;
    }
    Span attempt(Kind::Frame);
    Span job(Kind::Worker);
    std::_Exit(73);
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc==2) {
            std::string_view mode(argv[1]);
            if (mode=="--journal-jobs") return journalJobs();
            if (mode=="--journal-exit" || mode=="--journal-error" ||
                mode=="--journal-return" || mode=="--journal-device") return interruption(mode);
        }
        if (argc == 2 && std::string_view(argv[1]) == "--json") { emit(); return 0; }
        if (argc == 2 && std::string_view(argv[1]) == "--measure") { measure(); return 0; }
        controls();
        memorySnapshots();
        steady();
        writers();
        scheduling();
        std::cout << "Capture lifecycle, ring, 2 x 65536 allocation-free cycles and 40000 concurrent samples passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
