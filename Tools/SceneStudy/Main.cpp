#include <Core/WorkBatch.hpp>
#include <Renderer/RenderScene.hpp>
#include <glm/ext/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

#include "Stores.hpp"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#endif

namespace study {
using namespace cosmic;
using glm::mat4;
using glm::vec3;
using Clock = std::chrono::steady_clock;

enum class Case { Still, Sparse, Dense, Reparent };
constexpr std::array<uint32_t,2> bindings{0,1};

void check(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

// Per-process changes in committed private memory, sampled before the first
// render publication. Run each backend in a fresh process. Includes runtime,
// allocator and query overhead. This is not a component byte count.
int64_t privateBytes() {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS_EX memory{};
    memory.cb = sizeof(memory);
    if (!GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),sizeof(memory)))
        throw std::runtime_error("Unable to sample private memory");
    return static_cast<int64_t>(memory.PrivateUsage);
#else
    return 0;
#endif
}

double ms(Clock::time_point from, Clock::time_point to) { return std::chrono::duration<double,std::milli>(to-from).count(); }

mat4 rootPose(uint32_t group, uint32_t step) {
    return glm::translate(mat4(1),vec3(float(group%128)*4,float(step)*.125f,float(group/128)*6));
}

mat4 pivotPose() {
    return glm::rotate(glm::translate(mat4(1),vec3(0,1,0)),.5f,vec3(0,1,0));
}

mat4 partPose(uint32_t part) {
    return glm::scale(glm::translate(mat4(1),vec3(float(part),.125f,-.5f)),vec3(1,.75f,1));
}

void instantiate(auto& store, uint32_t groups) {
    const auto pivot = pivotPose();
    std::array<mat4,parts> offsets;
    for (uint32_t p = 0; p < parts; ++p) offsets[p] = partPose(p);
    for (uint32_t g = 0; g < groups; ++g) {
        const auto root = g*nodes;
        store.add(none,{rootPose(g,0),1});
        store.add(root,{pivot,1});
        for (uint32_t p = 0; p < parts; ++p)
            store.add(root+uint32_t(p >= 4),{offsets[p],1,g*parts+p});
    }
}

// One revision per completed simulation frame. Reparent one subtree and
// change the depth of a sibling every 32 groups, then undo on the next step.
uint32_t edit(auto& store, Case action, uint32_t groups, uint32_t step, uint32_t revision) {
    if (action == Case::Still) return 0;
    uint32_t changed{};
    if (action == Case::Reparent) {
        const bool shifted = step%2 == 1;
        for (uint32_t g = 0; g < groups; g += 32) {
            store.reparent(g*nodes+1,(shifted ? g+1 : g)*nodes,revision);
            store.reparent(g*nodes+2,g*nodes+uint32_t(shifted),revision);
            changed += 5;
        }
    } else {
        for (uint32_t g = 0; g < groups; g += action == Case::Sparse ? 100u : 1u) {
            store.move(g*nodes,rootPose(g,step),revision);
            changed += parts;
        }
    }
    return changed;
}

void verify(const RenderScene& scene, Packets output, Case action, uint32_t step) {
    // Derive the pose from the authored hierarchy independently of storage
    // order and dirty marks. Check the actual renderer records and bindings.
    for (uint32_t i = 0; i < output.size(); ++i) {
        const auto g = i/parts, p = i%parts;
        const bool moved = action == Case::Dense || (action == Case::Sparse && g%100 == 0);
        const bool shifted = action == Case::Reparent && step%2 && g%32 == 0;
        const bool attached = p >= 4 || (shifted && p == 0);
        auto pose = rootPose(g+uint32_t(shifted && attached),moved ? step : 0);
        if (attached) pose = pose*pivotPose();
        pose = pose*partPose(p);
        const auto handle = scene.find({i+1,0}).value();
        const auto& instance = scene.instance(handle);
        if (output[i].world != pose || instance.world != pose || instance.previous != pose) {
            std::cerr << "Transform mismatch for group " << g << ", part " << p << ", step " << step
                      << " (packet, renderer, history, expected)\n";
            for (int c = 0; c < 4; ++c) {
                for (int r = 0; r < 4; ++r) {
                    if (output[i].world[c][r] == pose[c][r] && instance.world[c][r] == pose[c][r] &&
                        instance.previous[c][r] == pose[c][r]) continue;
                    std::cerr << "  [" << c << "][" << r << "] " << output[i].world[c][r] << ", "
                              << instance.world[c][r] << ", " << instance.previous[c][r] << ", " << pose[c][r] << '\n';
                }
            }
            throw std::runtime_error("Published transform or committed history mismatch");
        }
        check(scene.materialBindings(handle).size() == 1 && scene.materialBindings(handle)[0] == i%2,
              "Material binding changed during hierarchy update");
    }
}

struct Sample {
    double edits{}, propagation{}, extraction{}, history{}, total{};
};

template<class Store>
void run(std::string_view name, bool quick) {
    const uint32_t groups = quick ? 258 : 8192; // even, so adjacent roots always exist
    const uint32_t warmup = quick ? 2 : 10, samples = quick ? 6 : 120;
    WorkBatch pool(4);
    std::vector<InstanceInput> output(groups*parts);
    for (uint32_t i = 0; i < output.size(); ++i)
        output[i] = {{i+1,0},0,mat4(1),{&bindings[i%2],1}};
    const auto initial = privateBytes();
    const auto start = Clock::now();
    Store store(groups*nodes);
    if constexpr (requires { store.workers = &pool; }) store.workers = &pool;
    instantiate(store,groups);
    if constexpr (requires { store.compile(); }) store.compile();
    const auto loaded = Clock::now();
    uint32_t revision = 1;
    store.publish(revision,output);
    const auto published = Clock::now();
    const auto bytes = privateBytes()-initial;
    const Bounds b{vec3(-1),vec3(1)};
    RenderScene scene({{b,10,0,1}},{{{0,3},b}},{SceneMaterial{},SceneMaterial{}});
    const auto before = Clock::now();
    const auto created = scene.extract(output,&pool);
    const auto after = Clock::now();
    check(created.added == output.size(),"Incomplete initial extraction");
    scene.submitted();
    verify(scene,output,Case::Still,0);
    std::cout << std::fixed << std::setprecision(6)
              << "backend=" << name << " groups=" << groups << " nodes=" << groups*nodes << " parts=" << output.size()
              << " workers=" << pool.concurrency() << " privateBytesDelta=" << bytes << " tables=" << store.tableCount()
              << " buildMs=" << ms(start,loaded) << " firstPropagationMs=" << ms(loaded,published)
              << " firstExtractionMs=" << ms(before,after) << '\n';
    std::cout << "Backend,Case,Frame,Changed,EditMs,PropagateMs,ExtractMs,HistoryMs,TotalMs\n";

    auto measure = [&](Case action, std::string_view label) {
        std::vector<Sample> timings(samples);
        uint32_t changed{};
        for (uint32_t i = 1; i <= warmup+samples; ++i) {
            ++revision;
            const auto t0 = Clock::now();
            changed = edit(store,action,groups,i,revision);
            const auto t1 = Clock::now();
            store.publish(revision,output);
            const auto t2 = Clock::now();
            const auto result = scene.extract(output,&pool);
            const auto t3 = Clock::now();
            scene.submitted();
            const auto t4 = Clock::now();
            check(result.transformed == changed && result.unchanged == output.size()-changed &&
                  !result.added && !result.removed && !result.replaced && !result.rebound,
                  "Changed part count or identity mismatch");
            if (i > warmup) timings[i-warmup-1] = {ms(t0,t1),ms(t1,t2),ms(t2,t3),ms(t3,t4),ms(t0,t4)};
            if (quick || i == 1 || i == warmup+samples) verify(scene,output,action,i);
        }
        // Restore the authored pose outside the measured interval.
        if (action == Case::Sparse || action == Case::Dense) {
            edit(store,action,groups,0,++revision);
            store.publish(revision,output);
            check(scene.extract(output,&pool).transformed == changed,"Incomplete reset");
            scene.submitted();
        }
        verify(scene,output,Case::Still,0);
        for (size_t i = 0; i < timings.size(); ++i) {
            const auto& t = timings[i];
            std::cout << name << ',' << label << ',' << i+1 << ',' << changed << ',' << t.edits << ','
                      << t.propagation << ',' << t.extraction << ',' << t.history << ',' << t.total << '\n';
        }
    };
    measure(Case::Still,"still");
    measure(Case::Sparse,"sparse");
    measure(Case::Dense,"dense");
    measure(Case::Reparent,"reparent");
}
} // namespace study

int main(int argc, char** argv) {
    try {
        using namespace study;
        const std::string_view backend = argc > 1 ? argv[1] : "";
        const bool quick = argc == 3 && std::string_view(argv[2]) == "--check";
        if (argc != 2 && !quick) throw std::invalid_argument("Usage: CosmicSceneStudy dense|parent|childof|cosmic|cosmic4 [--check]");
        if (backend == "dense") run<Dense>(backend,quick);
        else if (backend == "cosmic") run<Graph<false>>(backend,quick);
        else if (backend == "cosmic4") run<Graph<true>>(backend,quick);
        else if (backend == "parent") run<Registry<true>>(backend,quick);
        else if (backend == "childof") run<Registry<false>>(backend,quick);
        else throw std::invalid_argument("Unknown backend");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
