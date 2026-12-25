#include "RayPartitions.hpp"

#include <Renderer/Deformation.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

namespace cosmic::vk {
namespace {
// Bound optional work per library. A project with many disconnected
// meshes can still use the ordinary representation after this allowance.
constexpr uint32_t maxTriangles = 2u << 20;
static_assert(maxTriangles <= (1u << 23)); // Available triangle base bits.
constexpr uint32_t maxExtraInstances = 4096;
constexpr uint32_t maxParts = 128;
constexpr uint32_t coarseSteps = 384;
static_assert(coarseSteps%2 == 0);

float area(const Bounds& box) {
    const auto d = box.upper-box.lower;
    return 2*(d.x*d.y + d.x*d.z + d.y*d.z);
}

void extend(Bounds& box, const Bounds& other) {
    box.lower = glm::min(box.lower,other.lower);
    box.upper = glm::max(box.upper,other.upper);
}

struct Step {
    Bounds box;
    float cost;
    uint32_t previous, end;
};

// Minimize the sum of box surface areas plus a per-instance charge.
// Each prefix stores its cheapest final cut. All cuts are at triangle
// boundaries, so raster, coverage and lighting share the original indices.
struct Planner {
    uint32_t triangles = maxTriangles;
    uint32_t intervals = 16u << 20;
    uint32_t extra{};
    std::vector<Step> path;

    void partition(const Geometry& source, MeshRange mesh, float charge, std::vector<MeshRange>& output) {
        const auto count = mesh.indexCount/3;
        if (!extra || count > triangles || !intervals) return;
        // Exact cuts on small pieces. On detailed meshes use coarse
        // contiguous blocks to bound the quadratic search.
        const auto steps = count <= 2048 ? count : coarseSteps;
        // A detailed mesh often has many small gaps. Charge more for
        // each extra structure to limit the cost of the larger top level.
        if (steps < count) charge *= 4;

        // Keep even seams, including the midpoint. For each pair of
        // coarse blocks, put their shared boundary at the largest gap
        // between consecutive triangle boxes. A connected sequence
        // keeps the ordinary equal split. No sorting or index changes.
        const auto stream = source.indices.subspan(mesh.firstIndex,mesh.indexCount);
        const auto read = [&](uint32_t t, Bounds& box) {
            const auto a = stream[3*t], b = stream[3*t+1], c = stream[3*t+2];
            if (std::max({a,b,c}) >= source.vertices.size()) return false;
            const auto p = source.vertices[a].position;
            const auto q = source.vertices[b].position;
            const auto r = source.vertices[c].position;
            box = {glm::min(p,glm::min(q,r)),glm::max(p,glm::max(q,r))};
            return true;
        };
        triangles -= count;
        path.resize(steps+1);
        path[0].cost = 0;
        path[0].end = 0;
        for (uint32_t i=1;i<=steps;) {
            auto& left = path[i];
            const auto start = path[i-1].end;
            if (steps==count) {
                if (!read(start,left.box)) return;
                left.end = i;
                ++i;
                continue;
            }

            auto& right = path[i+1];
            const auto middle = uint32_t(uint64_t(i)*count/steps);
            right.end = uint32_t(uint64_t(i+1)*count/steps);
            Bounds block;
            if (!read(start,block)) return;
            auto last = block;
            float best = 0;
            left.end = middle;
            for (auto k=start+1;k<right.end;++k) {
                Bounds box;
                if (!read(k,box)) return;
                const auto gap = glm::max(glm::max(last.lower-box.upper,box.lower-last.upper),glm::vec3(0));
                const auto distance = glm::dot(gap,gap);
                if (distance>best || (k==middle && best==0)) {
                    left.end = k;
                    left.box = block;
                    right.box = box;
                    best = distance;
                } else if (k>left.end) extend(right.box,box);
                extend(block,box);
                last = box;
            }
            i+=2;
        }
        Bounds whole{};
        for (uint32_t i=1;i<=steps;++i) {
            auto& step = path[i];
            if (i==1) whole = step.box;
            else extend(whole,step.box);
            step.cost = area(whole)+charge;
            step.previous = 0;
            auto last = step.box;
            for (uint32_t j=i-1;j>0;--j) {
                if (!intervals) return;
                --intervals;
                const auto price = area(last)+charge;
                // Extending the last box can only raise its area. Any
                // nonempty prefix also pays for at least one instance.
                if (price+charge >= step.cost) break;
                const auto cost = path[j].cost+price;
                if (cost < step.cost) {
                    step.cost = cost;
                    step.previous = j;
                }
                extend(last,path[j].box);
            }
        }
        if (!path.back().previous) return;
        auto parts = 1u;
        for (auto j=path.back().previous;j;j=path[j].previous)
            if (++parts > maxParts || parts-1 > extra) return;
        extra -= parts-1;
        const auto start = output.size();
        output.resize(start+parts);
        auto end = mesh.indexCount;
        for (auto i=steps;i;i=path[i].previous) {
            const auto begin = path[path[i].previous].end*3;
            output[start+(--parts)] = {mesh.firstIndex+begin,end-begin};
            end = begin;
        }
    }
};
} // namespace

RayPartitions RayPartitions::plan(const Geometry& source) {
    const auto primitives = source.rayPrimitives;
    if (primitives.empty() || primitives.size() > 65536) return {};
    const auto weight = [&](uint32_t i) {
        const auto mesh = primitives[i].range;
        if (primitives[i].topology!=MeshTopology::Triangles || mesh.indexCount < 6 || mesh.indexCount > 3*maxTriangles || mesh.indexCount%3 ||
            mesh.firstIndex > source.indices.size() || mesh.indexCount > source.indices.size()-mesh.firstIndex ||
            (source.deformation && source.deformation->section(i))) return 0.f;
        const auto a = area(primitives[i].bounds);
        return std::isfinite(a) ? a : 0.f;
    };
    float largest = 0;
    for (uint32_t i=0;i<primitives.size();++i) largest = std::max(largest,weight(i));
    if (!(largest>0)) return {};

    RayPartitions result;
    result.offsets.reserve(primitives.size()+1);
    result.offsets.push_back(0);
    Planner planner;
    planner.extra = maxExtraMeshes;
    // Ignore small packets and penalize fragmentation relative to
    // the same scale. Uniform changes of asset units do not affect it.
    const float minimum = .03f*largest;
    for (uint32_t i=0;i<primitives.size();++i) {
        if (weight(i)>minimum)
            planner.partition(source,primitives[i].range,.03f*minimum,result.ranges);
        result.offsets.push_back(uint32_t(result.ranges.size()));
    }
    if (result.ranges.empty()) return {};
    return result;
}

std::span<const MeshRange> RayPartitions::pieces(const Draw& draw) const {
    const auto i = draw.primitiveIndex;
    if (size_t(i)+1 < offsets.size() && offsets[i] != offsets[i+1]) {
        const auto run = std::span(ranges).subspan(offsets[i],offsets[i+1]-offsets[i]);
        const auto last = run.back();
        if (run.front().firstIndex == draw.mesh.firstIndex &&
            last.firstIndex-draw.mesh.firstIndex+last.indexCount == draw.mesh.indexCount)
            return run;
    }
    return {};
}

std::span<const MeshRange> RayPartitions::parts(const Draw& draw, const Selection& selection) const {
    if (selection.extra) {
        const auto split = pieces(draw);
        if (!split.empty() && !selection.excluded[offsets[draw.primitiveIndex]]) return split;
    }
    return {&draw.mesh,1};
}

uint32_t RayPartitions::Selection::capacity(uint32_t packets, uint64_t limit) const {
    // One optional part just beyond a power of two must not double
    // every camera's top-level structure and mapped instance buffer.
    // Keep geometric growth within the same extra-instance allowance.
    const auto ordinary = std::bit_ceil(std::max(1u,packets));
    const auto desired = std::bit_ceil(std::max(1u,packets+extra));
    return uint32_t(std::min<uint64_t>(limit,std::min(desired,ordinary+maxExtraInstances)));
}

RayPartitions::Selection RayPartitions::select(std::span<const Draw> draws, uint64_t limit) const {
    Selection result;
    if (ranges.empty() || draws.size() >= limit) return result;
    const auto budget = std::min<uint64_t>(maxExtraInstances,limit-draws.size());
    // Each draw contributes at most 127 extra entries and draw IDs
    // are 24-bit. Charge every copy of a primitive to the same group.
    std::array<uint32_t,2*maxExtraMeshes> cost{};
    for (const auto& draw : draws) {
        const auto run = pieces(draw);
        if (run.size() < 2) continue;
        const auto delta = uint32_t(run.size()-1);
        result.extra += delta;
        cost[offsets[draw.primitiveIndex]] += delta;
    }
    // A heavily instanced mesh can use one BLAS without forcing unrelated
    // static scenery to build a second, unsplit copy as well.
    while (result.extra > budget) {
        const auto largest = std::max_element(cost.data(),cost.data()+ranges.size());
        result.extra -= *largest;
        *largest = 0;
        result.excluded.set(size_t(largest-cost.data()));
    }
    return result;
}
} // namespace cosmic::vk
