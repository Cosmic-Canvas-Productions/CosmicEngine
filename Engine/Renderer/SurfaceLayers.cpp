#include "SurfaceLayers.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace cosmic::cards {
namespace {
constexpr unsigned pageArea = SurfaceAtlas::pageSide * SurfaceAtlas::pageSide;
constexpr unsigned maxBins = 1023;
constexpr float binWidth = 4.f, guard = 3.f;

template<class V> auto magnitude(const V& v) {
    return std::max({std::abs(v.x),std::abs(v.y),std::abs(v.z)});
}

double rowNorm(const glm::dmat3& m) {
    return magnitude(glm::abs(m[0]) + glm::abs(m[1]) + glm::abs(m[2]));
}

// The shader accepts a candidate within two texels. Allow one additional
// texel on both sides for barycentric arithmetic, the affine round trip
// and bin boundaries. Use the actual pair of single-precision matrices,
// including their residual, with a large margin for rounding. A poorly
// conditioned or very distant instance simply takes the full cell.
bool stable(const InstanceData& instance, double radius, double density) {
    const glm::dmat3 a(instance.world), b = glm::transpose(glm::dmat3(instance.normal));
    const auto world = rowNorm(a)*radius + magnitude(instance.world[3]);
    const auto ray = std::max(magnitude(instance.lower),magnitude(instance.upper));
    const auto residual = rowNorm(b*a-glm::dmat3(1))*radius;
    const auto scale = radius + rowNorm(b)*(world + ray + 1);
    return density*(residual + 128*std::numeric_limits<float>::epsilon()*scale) < 0.5;
}

// Compute the smallest *contiguous* span for each depth interval. A
// filtered lookup visits candidates in the original order, including ties.
// Each receiver can overlap at most three bins, independent of layer count.
bool append(std::vector<uint32_t>& words, size_t limit, uint32_t cell, std::span<const float> depths) {
    const auto [low,high] = std::minmax_element(depths.begin(),depths.end());
    if (!(*low >= -500000 && *high <= 500000)) return false;
    auto bin = [](float z) { return int(std::floor(z/binWidth)); };
    const int base = bin(*low-guard);
    const auto bins = unsigned(bin(*high+guard)-base+1);
    const auto start = (words.size()+3) & ~size_t(3);
    const auto end = start+2+(bins+1)/2;
    if (bins < 2 || bins > maxBins || bins > depths.size()*32 || end > limit) return false;
    // Empty spans have length zero. Both offset and length fit in a byte.
    std::array<uint16_t,maxBins> spans;
    std::fill_n(spans.begin(),bins,uint16_t(0));
    uint32_t candidates = 0;
    for (unsigned i = 0; i < depths.size(); ++i) {
        const auto last = bin(depths[i]+guard)-base;
        for (int j = bin(depths[i]-guard)-base; j <= last; ++j) {
            const unsigned first = spans[j] ? spans[j] & 255u : i;
            const auto count = i+1-first;
            candidates += count-(spans[j] >> 8);
            spans[j] = uint16_t(first | count << 8);
        }
    }
    if (2*candidates > bins*depths.size()) return false;
    words.resize(end);
    words[start] = words[cell];
    words[start+1] = (uint32_t(base) << 10) | bins;
    for (unsigned i = 0; i < bins; ++i) words[start+2+i/2] |= uint32_t(spans[i]) << (16*(i%2));
    // A nonzero aligned pointer in the unused offset of a zero-length
    // cell denotes a depth table. Zero still denotes an empty cell.
    words[cell] = uint32_t(start/4);
    return true;
}
} // namespace

size_t LayerIndex::wordCapacity(size_t words, uint32_t maxBytes) noexcept {
    // Keep at most eight extra MiB. A 24-bit pointer addresses 2^26 words.
    const size_t limit = std::min<size_t>(maxBytes/4,1u<<26);
    if (!words || words>=limit) return 0;
    return std::min(limit,words+std::min<size_t>(2u<<20,words/4+1024));
}

std::vector<uint32_t> LayerIndex::build(const SurfaceAtlas& atlas, std::span<const Vertex> vertices,
                                        std::span<const uint32_t> indices, uint32_t maxBytes, std::stop_token cancel) {
    accelerated = 0;
    extent.clear();
    const auto& src = atlas.words;
    if (cancel.stop_requested()) throw std::runtime_error("Surface preparation cancelled");
    const auto capacity=wordCapacity(src.size(),maxBytes);
    if (!capacity) return {};
    std::vector<uint32_t> dst;
    dst.reserve(capacity);
    dst.assign(src.begin(),src.end());
    std::vector<float> bounds(atlas.ranges.size(),-1.f);
    uint32_t count = 0;
    size_t cursor = 0;
    // Only modify the disjoint pages produced by SurfaceAtlas::pack.
    // Custom layouts can alias pages or leave gaps. Preserve them verbatim.
    for (size_t primitive = 0; primitive < atlas.ranges.size(); ++primitive) {
        if (cancel.stop_requested()) throw std::runtime_error("Surface preparation cancelled");
        const auto& range = atlas.ranges[primitive];
        const auto mesh = range.mesh;
        if (range.projection != cursor) return {};
        cursor += 15 + (mesh.indexCount/3+15)/16;
        if (cursor > range.samples || range.samples > src.size() || range.count > (src.size()-range.samples)/2 ||
            mesh.firstIndex > indices.size() || mesh.indexCount > indices.size()-mesh.firstIndex ||
            !(std::isfinite(range.density) && range.density > 0) || range.count > SurfaceAtlas::maxTexels)
            throw std::invalid_argument("Invalid primitive for surface layer index");
        const auto stream = indices.subspan(mesh.firstIndex,mesh.indexCount);
        for (int axis = 0; axis < 3; ++axis) {
            const unsigned header = range.projection+5*axis;
            const auto first = src[header+4];
            const auto tiles = uint64_t(src[header+2])*src[header+3];
            if (first != cursor || tiles > range.samples-cursor) return {};
            cursor += size_t(tiles);
            for (unsigned tile = 0; tile < tiles; ++tile) {
                if (!(tile&63) && cancel.stop_requested()) throw std::runtime_error("Surface preparation cancelled");
                const auto page = src[first+tile];
                if (!page) continue;
                if (page != cursor || pageArea > range.samples-cursor) return {};
                cursor += pageArea;
                for (uint32_t cell = page; cell < cursor; ++cell) {
                    const auto layers = src[cell] >> 24, firstLayer = src[cell] & SurfaceAtlas::maxTexels;
                    if (!layers) dst[cell] = 0;
                    if (layers < minLayers || capacity-dst.size() < 3) continue;
                    if (firstLayer + layers > range.count) throw std::invalid_argument("Invalid surface layer span");
                    float radius = 0;
                    std::array<float,255> depths;
                    for (unsigned i = 0; i < layers; ++i) {
                        const auto pair = range.samples+2*(firstLayer+i);
                        const auto t = src[pair], bary = src[pair+1];
                        if (t >= stream.size()/3) throw std::invalid_argument("Invalid surface layer triangle");
                        auto z = [&](unsigned j) {
                            const auto index = stream[3*t+j];
                            if (index >= vertices.size()) throw std::invalid_argument("Invalid surface layer vertex");
                            const auto p = vertices[index].position;
                            if (!glm::all(glm::lessThan(glm::abs(p),glm::vec3(1e30f))))
                                throw std::invalid_argument("Invalid surface layer position");
                            radius = std::max(radius,magnitude(p));
                            return p[axis];
                        };
                        const float u = float(bary & 65535u)/65535.f, v = std::min(float(bary >> 16)/65535.f,1.f-u);
                        const float a = z(0), b = z(1), c = z(2);
                        depths[i] = ((1.f-u-v)*a+u*b+v*c)*range.density;
                    }
                    if (append(dst,capacity,cell,{depths.data(),layers})) {
                        bounds[primitive] = std::max(bounds[primitive],radius);
                        ++count;
                    }
                }
            }
        }
        if (cursor != range.samples) return {};
        cursor += 2*range.count;
    }
    if (!count) return {};
    accelerated = count;
    extent = std::move(bounds);
    return dst;
}

uint32_t LayerIndex::projection(const SurfaceAtlas::Range& range, uint32_t primitive,
                                const InstanceData& instance, bool fixedPoint) const {
    if (extent.empty() || extent[primitive] < 0) return range.projection;
    const bool safe = fixedPoint && stable(instance,extent[primitive],range.density);
    return range.projection | indexed | (safe ? narrow : 0u);
}

} // namespace cosmic::cards
