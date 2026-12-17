#pragma once

#include "Checkpoint.hpp"
#include "Publication.hpp"
#include "FlecsPublication.hpp"
#include "Storage.hpp"
#include "../../Tests/AllocationProbe.hpp"

#include <Platform/PublishFile.hpp>
#include <charconv>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif

namespace study {

using Clock = std::chrono::steady_clock;
inline double ms(Clock::time_point first, Clock::time_point last) {
    return std::chrono::duration<double,std::milli>(last-first).count();
}

inline int64_t privateBytes() {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS_EX state{};
    state.cb = sizeof(state);
    check(GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&state),
                               sizeof(state)) != 0,"Memory sampling failed");
    return static_cast<int64_t>(state.PrivateUsage);
#else
    return 0;
#endif
}

struct Sample {
    double edit, systems, publication, transform, total;
    uint32_t changed;
    int64_t osCalls;
    uint64_t cppCalls, cppBytes;
};

template<class Store>
class Trial final {
    Mode mode;
    uint32_t count;
    uint64_t last;
    uint32_t tick;
    std::vector<Packet> out;

public:
    Store store;
    std::unique_ptr<Publication> view;
    std::unique_ptr<FlecsPublication> hierarchy;
    Trial(Mode scenario, const Snapshot& start, bool graph, bool individual, bool ecsGraph=false, bool bind=false)
        : mode(scenario), count(uint32_t(start.rows.size())), last(start.last), tick(start.tick),
          out(count), store(start,individual) {
        if (ecsGraph) {
            if constexpr (requires { store.runtime(); })
                hierarchy=std::make_unique<FlecsPublication>(store.runtime(),start);
            else throw std::invalid_argument("Flecs publication requires an ECS backend");
        } else if (graph) view = std::make_unique<Publication>(start,Store::threaded,store.sharedWorkers(),bind);
    }

    Sample step(bool clear = false) {
        if (clear) std::ranges::fill(out,Packet{});
        const auto before = store.flecsAllocations();
        const auto calls = allocations.load(std::memory_order_relaxed);
        const auto heap = bytes.load(std::memory_order_relaxed);
        const auto a = Clock::now();
        changes(store,mode,count,++tick,last,[this](const Key& key) {
            if (view) view->replace(key);
            if (hierarchy) hierarchy->replace(key);
        });
        const auto b = Clock::now();
        store.update();
        const auto c = Clock::now();
        store.publish(out);
        const auto d = Clock::now();
        const auto changed = view ? view->submit(out) : hierarchy ? hierarchy->submit(out) : 0u;
        const auto e = view || hierarchy ? Clock::now() : d;
        return {ms(a,b),ms(b,c),ms(c,d),ms(d,e),ms(a,e),changed,store.flecsAllocations()-before,
                allocations.load(std::memory_order_relaxed)-calls,bytes.load(std::memory_order_relaxed)-heap};
    }
    Snapshot read() {
        Snapshot result{};
        result.last = last;
        result.tick = tick;
        store.read(result);
        return result;
    }
    void verify(const Snapshot& expected, const Snapshot& actual) const {
        if (expected != actual) {
            for (size_t i = 0; i < std::min(actual.rows.size(),expected.rows.size()); ++i) {
                if (expected.rows[i] != actual.rows[i]) {
                    std::cerr << "Divergence at tick " << tick << ", slot " << i << ", object "
                              << expected.rows[i].key.id << '\n';
                    break;
                }
            }
            throw std::runtime_error("Wrong component, override, lifetime or prototype state");
        }
        checkPackets(expected,out);
        if (view) view->verify(expected);
        if (hierarchy) hierarchy->verify(expected);
    }
};

template<class Store>
void verify(Mode mode) {
    constexpr uint32_t count = 4096;
    Reference ref{make(mode,count)};
    auto live = std::make_unique<Trial<Store>>(mode,ref.data,true,false);
    for (uint32_t i = 0; i < 80; ++i) {
        ref.step(mode);
        live->step(true);
        auto state = live->read();
        live->verify(ref.data,state);
        if (i == 39) {
            auto text = checkpoint::encode(state);
            auto copy = checkpoint::decode(text);
            check(copy == state && checkpoint::encode(copy) == text,"Checkpoint failed round trip");
            live.reset();
            live = std::make_unique<Trial<Store>>(mode,copy,true,true);
        }
    }
    std::cout << names[uint32_t(mode)] << " checked 80 states, " << count
              << " slots and a restart at tick 40, tables=" << live->store.tableCount() << std::endl;
}

inline void compareFile(const char* path, std::string_view text) {
    std::ifstream input(path,std::ios::binary);
    check(input.is_open(),"Missing canonical checkpoint");
    std::array<char,65536> block;
    while (!text.empty()) {
        const auto n = std::min(block.size(),text.size());
        check(input.read(block.data(),std::streamsize(n)) && std::string_view(block.data(),n) == text.substr(0,n),
              "Checkpoint byte mismatch");
        text.remove_prefix(n);
    }
    check(input.peek() == std::char_traits<char>::eof() && input.eof() && !input.bad(),
          "Unexpected data after checkpoint");
}

template<class Store>
void measure(Mode mode, uint32_t count, uint32_t warmup, uint32_t ticks,
             bool graph, bool individual, const char* match) {
    auto input = make(mode,count);
    std::vector<Sample> samples(ticks);
    const auto initial = privateBytes();
    const auto start = Clock::now();
    auto trial = std::make_unique<Trial<Store>>(mode,input,graph,individual);
    const auto built = Clock::now();
    const auto first = trial->step();
    const auto live = privateBytes();
    const auto tables = trial->store.tableCount();
    for (uint32_t i = 1; i < warmup; ++i) trial->step();
    const auto warmed = privateBytes();
    watching.store(true);
    for (auto& sample : samples) sample = trial->step();
    watching.store(false);
    const auto finished = privateBytes();
    const auto finalTables = trial->store.tableCount();

    const auto a = Clock::now();
    const auto state = trial->read();
    const auto b = Clock::now();
    const auto text = checkpoint::encode(state);
    const auto c = Clock::now();
    auto restored = checkpoint::decode(text);
    const auto d = Clock::now();
    check(restored == state,"Checkpoint lost components");
    // Run the serial oracle only after measurement, outside the cache
    // and timing path of the system under test.
    Reference oracle{std::move(input)};
    for (uint32_t i = 0; i < warmup+ticks; ++i) oracle.step(mode);
    trial->verify(oracle.data,state);
    trial.reset();
    const auto e = Clock::now();
    trial = std::make_unique<Trial<Store>>(mode,restored,graph,individual);
    const auto f = Clock::now();
    oracle.step(mode);
    trial->step();
    trial->verify(oracle.data,trial->read());

    using cosmic::platform::writeNew;
    if (match) compareFile(match,text);
    else writeNew("Checkpoint.scene.json",text);
    writeNew("Ticks.csv",[&](std::ostream& out) {
        out << "Tick,EditMs,SystemsMs,PublishMs,TransformMs,TotalMs,ChangedActors,FlecsOsAllocCalls,CppCalls,CppBytes\n"
            << std::fixed << std::setprecision(6);
        for (size_t i = 0; i < samples.size(); ++i) {
            const auto& row = samples[i];
            out << warmup+i+1 << ',' << row.edit << ',' << row.systems << ',' << row.publication
                << ',' << row.transform << ',' << row.total << ',' << row.changed << ',' << row.osCalls
                << ',' << row.cppCalls << ',' << row.cppBytes << '\n';
        }
    });
    writeNew("Setup.csv",[&](std::ostream& out) {
        out << "CreateMs,FirstMs,InitialPrivate,LoadedPrivate,WarmPrivate,EndPrivate,Tables,EndTables,"
               "ExtractMs,EncodeMs,DecodeMs,RebuildMs,Bytes,Families,Transforms,Individual\n"
            << std::fixed << std::setprecision(6) << ms(start,built) << ',' << first.total << ','
            << initial << ',' << live << ',' << warmed << ',' << finished << ',' << tables << ','
            << finalTables << ',' << ms(a,b) << ',' << ms(b,c) << ',' << ms(c,d) << ','
            << ms(e,f) << ',' << text.size() << ',' << families << ',' << (graph ? 2*count : 0) << ','
            << int(individual) << '\n';
    });
    std::cout << names[uint32_t(mode)] << ' ' << count << " slots, " << warmup << " warmup, " << ticks
              << " measured, " << finalTables << " tables, verified " << text.size() << " bytes and restart\n";
}

inline uint32_t number(std::string_view input, uint32_t max) {
    uint32_t value{};
    const auto end = input.data()+input.size();
    const auto result = std::from_chars(input.data(),end,value);
    check(result.ptr == end && result.ec == std::errc{} && value && value <= max,"Invalid or out-of-range count");
    return value;
}

// Deliberately separate from the authored-scene measurement. A million
// lightweight gameplay rows need no scene objects or large temporary saves.
template<class Store>
void scale(std::span<char*> args) {
    check(args.size()==8,"Use BACKEND --scale CASE COUNT WARMUP TICKS none|cosmic|flecs|bound");
    const auto selected=std::ranges::find(names,std::string_view(args[3]));
    check(selected!=names.end(),"Unknown scale scenario");
    const auto scenario=Mode(selected-names.begin());
    const auto count=number(args[4],1'000'000);
    const auto warmup=number(args[5],1000), ticks=number(args[6],10000);
    const std::string_view graph=args[7];
    check(count==10'000 || count==100'000 || count==1'000'000,"Use a supported scale population");
    check(graph=="none" || (count<=100'000 && (graph=="cosmic" || graph=="flecs" || graph=="bound")),
          "Large populations are simulation-only");
    std::vector<Sample> samples(ticks);
    auto input=make(scenario,count);
    auto create=[&](const Snapshot& snapshot) {
        return std::make_unique<Trial<Store>>(scenario,snapshot,graph=="cosmic" || graph=="bound",
                                              false,graph=="flecs",graph=="bound");
    };
    const auto initial=privateBytes();
    const auto a=Clock::now();
    auto trial=create(input);
    const auto b=Clock::now();
    for (uint32_t i=0;i<warmup;++i) trial->step();
    const auto warm=privateBytes();
    watching.store(true);
    for (auto& sample : samples) sample=trial->step();
    watching.store(false);
    const auto finish=privateBytes();
    const auto tables=trial->store.tableCount();

    auto saved=trial->read();
    Reference oracle{std::move(input)};
    for (uint32_t i=0;i<warmup+ticks;++i) oracle.step(scenario);
    trial->verify(oracle.data,saved);
    // Compare every field and pose against the serial oracle. The summary
    // fingerprint also lets separate processes cross-check the outcome.
    uint64_t signature=14695981039346656037ull;
    auto mixField=[&](uint64_t word) { signature=(signature^word)*1099511628211ull; };
    for (const auto& unit : saved.rows) {
        mixField(unit.key.id);
        mixField(unit.key.family);
        mixField(unit.position.x);
        mixField(unit.position.z);
        mixField(unit.docked);
        if (unit.cell) { mixField(unit.cell->charge); mixField(unit.cell->heat); }
        if (unit.cargo) { mixField(unit.cargo->progress); mixField(unit.cargo->delivered); }
    }
    trial.reset();
    trial=create(saved);
    oracle.step(scenario);
    trial->step();
    trial->verify(oracle.data,trial->read());
    std::cout << std::fixed << std::setprecision(6)
              << "verified," << signature << ',' << saved.last << ',' << saved.tick << ',' << ms(a,b)
              << ',' << initial << ',' << warm << ',' << finish << ',' << tables << '\n';
    for (const auto& row : samples)
        std::cout << "tick," << row.edit << ',' << row.systems << ',' << row.publication << ','
                  << row.transform << ',' << row.total << ',' << row.changed << ',' << row.osCalls
                  << ',' << row.cppCalls << ',' << row.cppBytes << '\n';
}

template<class Store>
void execute(std::span<char*> args) {
    if (args.size()>2 && std::string_view(args[2])=="--scale") return scale<Store>(args);
    if (args.size() == 3 && std::string_view(args[2]) == "--check") {
        for (uint32_t i = 0; i < names.size(); ++i) verify<Store>(Mode(i));
        return;
    }
    const bool graph = args.size() > 6 && std::string_view(args[6]) == "--graph";
    size_t param = graph ? 7 : 6;
    const bool individual = args.size() > param && std::string_view(args[param]) == "--individual";
    if (individual) ++param;
    check(args.size() == param || (args.size() == param+2 && std::string_view(args[param]) == "--match"),
          "Use BACKEND --check or BACKEND CASE SLOTS WARMUP TICKS [--graph] [--individual] [--match FILE]");
    const auto i = std::ranges::find(names,std::string_view(args[2]));
    check(i != names.end(),"Unknown gameplay scenario");
    const auto count = number(args[3],65536);
    check(count >= 1024 && !(count&(count-1)),"Slots must be a power of two in 1024..65536");
    measure<Store>(Mode(i-names.begin()),count,number(args[4],1000),number(args[5],10000),graph,individual,
                   args.size() == param+2 ? args[param+1] : nullptr);
}

inline int run(int argc, char** argv) try {
    if (argc == 2 && std::string_view(argv[1]) == "--check-publication") {
        checkPublication();
        return 0;
    }
    check(argc >= 3,"Specify a backend and scenario");
    const std::string_view backend = argv[1];
    const std::span args(argv,size_t(argc));
    if (backend == "pools") execute<Pools<false>>(args);
    else if (backend == "pools4") execute<Pools<true>>(args);
    else if (backend == "shared") execute<Registry<true,false>>(args);
    else if (backend == "shared4") execute<Registry<true,true>>(args);
    else if (backend == "indexed") execute<Registry<false,false>>(args);
    else if (backend == "indexed4") execute<Registry<false,true>>(args);
    else throw std::runtime_error("Unknown gameplay store");
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << std::endl;
    return 1;
}
} // namespace study
