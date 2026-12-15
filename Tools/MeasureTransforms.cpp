#include <Core/WorkBatch.hpp>
#include <Platform/PublishFile.hpp>
#include <Scene/TransformGraph.hpp>
#include "../Tests/AllocationProbe.hpp"
#include <glm/ext/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <memory>
#include <random>
#include <stdexcept>
#include <string_view>

namespace {

using Clock = std::chrono::steady_clock;
using namespace cosmic::scene;
using glm::mat4;
using glm::vec3;

struct Layout {
    std::string_view name;
    uint32_t groups, width, stride;
    bool rotate, shuffled, camera;
};
constexpr std::array cases{
    Layout{"roots",65536,1,1,true,false,false},
    Layout{"roots8k",8192,1,1,true,false,true},
    Layout{"rootsSparse",65536,1,64,true,false,true},
    Layout{"rootsMixed",65536,1,1,true,true,true},
    Layout{"pairs",65536,2,1,false,false,false},
    Layout{"partial",65536,2,4,false,false,false},
    Layout{"sparse",65536,2,64,true,false,true},
    Layout{"chains",8192,8,1,true,false,true},
    Layout{"shuffled",8192,8,1,true,true,true},
    Layout{"isolated",8192,8,8192,true,false,true}
};

void verify(bool ok, const char* text) {
    if (!ok) throw std::runtime_error(text);
}

struct Result {
    uint32_t tick, changes, affected;
    double prepare, apply, total;
    uint64_t allocated;
};

class Case final {
    Layout layout;
    std::vector<Transform> data;
    std::vector<Entity> handles;
    std::vector<TransformEdit> edits;
    std::vector<mat4> local, rotations;
    std::vector<uint8_t> dirty;
    std::unique_ptr<TransformGraph> graph;
    std::unique_ptr<cosmic::WorkBatch> workers;

    bool selected(uint32_t group, uint32_t tick) const {
        if (layout.stride == 1) return true;
        const auto i = (group+tick)%layout.stride;
        return layout.name == "partial" ? i != 0 : i == 0;
    }
    mat4 motion(uint32_t group, uint32_t tick) const {
        mat4 pose = layout.rotate ? rotations[(group+tick)&255] : mat4(1);
        pose[3] = {float(group&127),float((group^tick)&255)*0.125f,float(tick)*0.25f,1};
        return pose;
    }
    void prepare(uint32_t tick) {
        edits.clear();
        // Producers know the root slots, even in a shuffled hierarchy.
        const auto step = layout.stride > 4 ? layout.stride : 1u;
        for (auto g = (0u-tick)&(step-1); g < layout.groups; g += step) {
            if (layout.stride == 4 && !selected(g,tick)) continue;
            edits.push_back({handles[g*layout.width],motion(g,tick),{}});
        }
    }

public:
    Case(Layout info, uint32_t count) : layout(info) {
        if (count > 1) workers = std::make_unique<cosmic::WorkBatch>(count);
        for (uint32_t i = 0; i < 256; ++i)
            rotations.push_back(glm::rotate(mat4(1),float(i)*.01f,vec3(0,1,0)));
        const auto size = layout.groups*layout.width;
        data.reserve(size+1);
        for (uint32_t i = 0; i < size; ++i) {
            auto child = glm::translate(rotations[(i+7)&255],vec3(1,.125f,-.5f));
            const bool parent = i%layout.width == 0;
            data.push_back({i+1,parent ? 0u : i,parent ? mat4(1) : child});
        }
        if (layout.camera) data.push_back({size+1,0,glm::translate(mat4(1),vec3(1,2,-42))});
        for (auto& row : data) local.push_back(row.local);
        if (layout.shuffled) {
            std::mt19937 rng(7043);
            std::ranges::shuffle(data,rng);
        }
        graph = std::make_unique<TransformGraph>(data);
        for (size_t i = 0; i < data.size(); ++i) handles.push_back(graph->find(i+1));
        dirty.resize(data.size());
        edits.reserve(layout.groups);
    }

    Result step(uint32_t tick) {
        const auto initial = allocations.load();
        const auto a = Clock::now();
        prepare(tick);
        const auto b = Clock::now();
        graph->apply(edits,tick-1,workers.get());
        const auto c = Clock::now();
        const auto cost = [](auto d) { return std::chrono::duration<double,std::milli>(d).count(); };
        return {tick,uint32_t(edits.size()),uint32_t(graph->affected().size()),
                cost(b-a),cost(c-b),cost(c-a),allocations.load()-initial};
    }

    uint64_t compare(uint32_t tick) {
        verify(graph->revision() == tick,"Incorrect graph revision");
        std::ranges::fill(dirty,0);
        for (auto slot : graph->affected()) {
            verify(slot < dirty.size() && !dirty[slot],"Repeated or invalid affected slot");
            dirty[slot] = 1;
        }
        uint64_t fingerprint = 14695981039346656037ull;
        for (uint32_t g = 0; g < layout.groups; ++g) {
            auto last = tick;
            if (layout.stride == 4) {
                if (!selected(g,tick)) --last;
            } else if (layout.stride != 1) {
                const auto age = (g+tick)%layout.stride;
                last -= std::min(age,last);
            }
            const auto root = g*layout.width;
            auto current = last ? motion(g,last) : mat4(1);
            for (uint32_t j = 0; j < layout.width; ++j) {
                const auto handle = handles[root+j];
                const auto expected = j ? local[root+j] : current;
                if (j) current = current*expected;
                verify(graph->local(handle) == expected && graph->world(handle) == current &&
                       bool(dirty[handle.slot]) == selected(g,tick),"World, local or change-set mismatch");
                for (auto part : std::bit_cast<std::array<uint32_t,16>>(graph->world(handle))) {
                    fingerprint ^= part;
                    fingerprint *= 1099511628211ull;
                }
            }
        }
        if (layout.camera) {
            const auto h = handles.back();
            verify(!dirty[h.slot] && graph->local(h) == local.back() && graph->world(h) == local.back(),
                   "Stationary camera changed");
        }
        return fingerprint;
    }
};

uint32_t number(std::string_view text, uint32_t high) {
    uint32_t n{};
    const auto* end = text.data()+text.size();
    auto result = std::from_chars(text.data(),end,n);
    verify(result.ec == std::errc{} && result.ptr == end && n && n <= high,"Invalid positive count");
    return n;
}
void run(Layout layout, uint32_t threads, uint32_t warm, uint32_t ticks, bool check) {
    Case trial(layout,threads);
    std::vector<Result> results(ticks);
    for (uint32_t i = 1; i <= warm; ++i) {
        trial.step(i);
        if (check || i == warm) trial.compare(i);
    }
    watching.store(true);
    for (uint32_t i = 0; i < ticks; ++i) {
        results[i] = trial.step(warm+i+1);
        if (check) trial.compare(warm+i+1);
    }
    watching.store(false);
    const auto key = trial.compare(warm+ticks);
    verify(!std::ranges::any_of(results,[](const Result& row) { return row.allocated; }),
           "Allocation in a measured transform update");
    if (!check) cosmic::platform::writeNew("Ticks.csv",[&](std::ostream& out) {
        out << "Tick,Changes,Affected,PrepareMs,ApplyMs,TotalMs,Allocations\n" << std::fixed << std::setprecision(6);
        for (const auto& r : results) {
            out << r.tick << ',' << r.changes << ',' << r.affected << ',' << r.prepare << ',' << r.apply
                << ',' << r.total << ',' << r.allocated << '\n';
        }
    });
    std::cout << layout.name << " workers=" << threads << " ticks=" << ticks
              << " world=" << std::hex << key << std::dec << " allocations=0\n";
}

} // namespace

int main(int argc, char** argv) try {
    if (argc == 2 && std::string_view(argv[1]) == "--check") {
        for (auto layout : cases) {
            if (layout.groups > 4096) layout.groups = 4096;
            if (layout.stride > layout.groups) layout.stride = layout.groups;
            for (auto workers : {1u,4u}) run(layout,workers,2,10,true);
        }
        return 0;
    }
    verify(argc == 5,"Use --check or LAYOUT WORKERS WARMUP TICKS");
    const auto match = std::ranges::find(cases,std::string_view(argv[1]),&Layout::name);
    verify(match != cases.end(),"Unknown transform layout");
    run(*match,number(argv[2],8),number(argv[3],4096),number(argv[4],1000000),false);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << std::endl;
    return 1;
}
