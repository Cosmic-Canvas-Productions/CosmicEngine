#include "SurfaceLayers.hpp"

#include <algorithm>
#include <array>
#include <bit>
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
    if (instance.projected()) return false;
    const glm::dmat3 a(instance.world), b = glm::transpose(glm::dmat3(instance.normal));
    const auto world = rowNorm(a)*radius + magnitude(instance.world[3]);
    const auto ray = std::max(magnitude(instance.lower),magnitude(instance.upper));
    const auto residual = rowNorm(b*a-glm::dmat3(1))*radius;
    const auto scale = radius + rowNorm(b)*(world + ray + 1);
    return density*(residual + 128*std::numeric_limits<float>::epsilon()*scale) < 0.5;
}

// Widely separated layers can interleave in triangle order. When that
// happens, even a narrow depth span can include almost the entire cell.
// Append masks of original indices for half-width bins in these cells.
// Keep the complete coarse table for shaders that only understand spans.
// A leading empty span marks the extension. Ordinary tables always begin
// with the bin containing the lowest layer minus the guard.
int fineBin(float z) { return int(std::floor(z*(2/binWidth))); }

bool useMasks(std::span<const float> depths, int base, std::span<const uint16_t> spans, bool bounded) {
    if (depths.size()<16 || spans.size()>=maxBins || 2*spans.size()>depths.size()*32) return false;
    const auto row = [base](float z) { return fineBin(z)-2*base; };
    // Estimate both costs at the actual receiver depths. Skip short
    // scans and require a reduction of at least one fifth.
    uint32_t scans=0;
    for (auto z : depths) scans += bounded ? spans[row(z)/2]>>8 : uint32_t(depths.size());
    if (scans<=depths.size()*8) return false;
    std::array<uint16_t,2*maxBins> counts;
    std::fill_n(counts.begin(),2*spans.size(),uint16_t(0));
    for (auto z : depths)
        for (int j=row(z-guard); j<=row(z+guard); ++j) ++counts[j];
    uint32_t sparse=0;
    for (auto z : depths) sparse+=counts[row(z)];
    return 5*sparse<=4*scans;
}

constexpr unsigned maskWords(unsigned layers) { return (layers+31)/32; }

size_t tableWords(const uint32_t* table, unsigned layers) {
    const auto bins=table[1]&maxBins;
    const auto prefix=2+(bins+1)/2;
    return prefix+((table[2]&0xffffu) ? 0 : 2*(bins-1)*maskWords(layers));
}

// Compute the smallest *contiguous* span for each depth interval. A
// filtered lookup visits candidates in the original order, including ties.
// Each receiver can overlap at most three coarse bins, independent of layer count.
template<class Claim>
bool encode(uint32_t original, size_t available, std::span<const float> depths, Claim&& claim) {
    const auto [low,high] = std::minmax_element(depths.begin(),depths.end());
    if (!(*low >= -500000 && *high <= 500000)) return false;
    auto bin = [](float z) { return int(std::floor(z/binWidth)); };
    const int base = bin(*low-guard);
    const auto bins = unsigned(bin(*high+guard)-base+1);
    const auto size = 2+(bins+1)/2;
    if (bins < 2 || bins > maxBins || bins > depths.size()*32 || size > available) return false;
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
    const bool bounded=2*candidates<=bins*depths.size();
    const bool masked=useMasks(depths,base,{spans.data(),bins},bounded);
    if (!bounded && !masked) return false;
    // Decide the representation before applying the storage limit. This
    // keeps parallel page preparation identical to the scalar prefix.
    const unsigned padding=masked ? 1u : 0u;
    const auto prefix=2+(bins+padding+1)/2;
    const auto stride=maskWords(unsigned(depths.size()));
    const auto total=prefix+(masked ? 2*bins*stride : 0);
    if (total>available) return false;
    auto* words=claim(total);
    if (!words) return false;
    words[0]=original;
    words[1]=((uint32_t(base)-padding)<<10) | (bins+padding);
    for (unsigned i=0;i<bins;++i) {
        const auto j=i+padding;
        words[2+j/2] |= uint32_t(spans[i]) << (16*(j%2));
    }
    if (masked) {
        for (uint32_t i=0; i<depths.size(); ++i) {
            const auto first=fineBin(depths[i]-guard)-2*base;
            const auto last=fineBin(depths[i]+guard)-2*base;
            for (int j=first; j<=last; ++j)
                words[prefix+j*stride+i/32] |= 1u << (i&31);
        }
    }
    return true;
}

// Check all offsets before parallel writers can observe the layout.
template<class Visit>
bool visitPages(const SurfaceAtlas& atlas, std::span<const uint32_t> indices, std::stop_token cancel,
                Visit&& visit) {
    const auto& src=atlas.words;
    size_t cursor = 0;
    // Only modify the disjoint pages produced by SurfaceAtlas::pack.
    // Custom layouts can alias pages or leave gaps. Preserve them verbatim.
    for (size_t primitive = 0; primitive < atlas.ranges.size(); ++primitive) {
        if (cancel.stop_requested()) throw std::runtime_error("Surface preparation cancelled");
        const auto& range = atlas.ranges[primitive];
        const auto mesh = range.mesh;
        if (range.projection != cursor) return false;
        if (cursor>src.size() || src.size()-cursor<15)
            throw std::invalid_argument("Truncated surface projection header");
        // An empty non-surface range has no triangle assignment bitset.
        const bool empty=!range.count && src[cursor+4]==cursor+15;
        cursor += 15 + (empty ? 0u : (mesh.indexCount/3+15)/16);
        if (cursor > range.samples || range.samples > src.size() || range.count > (src.size()-range.samples)/2 ||
            mesh.firstIndex > indices.size() || mesh.indexCount > indices.size()-mesh.firstIndex ||
            !(std::isfinite(range.density) && range.density > 0) || range.count > SurfaceAtlas::maxTexels)
            throw std::invalid_argument("Invalid primitive for surface layer index");
        for (int axis = 0; axis < 3; ++axis) {
            const unsigned header = range.projection+5*axis;
            const auto first = src[header+4];
            const auto tiles = uint64_t(src[header+2])*src[header+3];
            if (first != cursor || tiles > range.samples-cursor) return false;
            cursor += size_t(tiles);
            for (unsigned tile = 0; tile < tiles; ++tile) {
                if (!(tile&63) && cancel.stop_requested()) throw std::runtime_error("Surface preparation cancelled");
                const auto page = src[first+tile];
                if (!page) continue;
                const auto words=pageArea+uint32_t((page & SurfaceAtlas::widePage)!=0);
                if ((page & SurfaceAtlas::pageAddress)!=cursor || words>range.samples-cursor) return false;
                cursor+=words;
                // The optional accelerator packs each span into two bytes.
                // Keep wide intervals intact in both serial and batch uploads.
                if (!(page & SurfaceAtlas::widePage)) visit(uint32_t(primitive),uint32_t(axis),page);
            }
        }
        if (cursor != range.samples) return false;
        cursor += 2*range.count;
    }
    return true;
}

float evaluate(const SurfaceAtlas& atlas, std::span<const Vertex> vertices, std::span<const uint32_t> indices,
               uint32_t primitive, uint32_t axis, uint32_t cell, std::span<float> depths) {
    const auto& src=atlas.words;
    const auto& range=atlas.ranges[primitive];
    const auto stream=indices.subspan(range.mesh.firstIndex,range.mesh.indexCount);
    const auto firstLayer=src[cell] & SurfaceAtlas::maxTexels;
    const auto layers=uint32_t(depths.size());
    if (firstLayer + layers > range.count) throw std::invalid_argument("Invalid surface layer span");
    float radius = 0;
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
    return radius;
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
    const bool valid=visitPages(atlas,indices,cancel,[&](uint32_t primitive,uint32_t axis,uint32_t page) {
        for (auto cell=page;cell<page+pageArea;++cell) {
            const auto layers=src[cell] >> 24;
            if (!layers) dst[cell]=0;
            if (layers<minLayers || capacity-dst.size()<3) continue;
            std::array<float,255> depths;
            const auto radius=evaluate(atlas,vertices,indices,primitive,axis,cell,{depths.data(),layers});
            const auto start=(dst.size()+3)&~size_t(3);
            if (encode(src[cell],capacity-start,{depths.data(),layers},[&](size_t size) {
                dst.resize(start+size);
                dst[cell]=uint32_t(start/4);
                return dst.data()+start;
            })) {
                bounds[primitive]=std::max(bounds[primitive],radius);
                ++count;
            }
        }
    });
    if (!valid || !count) return {};
    accelerated = count;
    extent = std::move(bounds);
    return dst;
}

uint64_t LayerIndex::Batch::scratchBytes() const noexcept {
    return pages.capacity()*sizeof(Page)+tables.capacity()*sizeof(uint32_t);
}

bool LayerIndex::Batch::begin(const SurfaceAtlas& source, std::span<const Vertex> positions,
                              std::span<const uint32_t> stream, uint32_t maxBytes, uint64_t scratch,
                              std::stop_token cancel) {
    const auto words=source.words.size();
    capacity=wordCapacity(words,maxBytes);
    if (!capacity || words<pageArea*chunk) return false;
    const auto maxPages=words/pageArea;
    const auto extra=capacity-words;
    if (maxPages*sizeof(Page)+extra*sizeof(uint32_t)>scratch) return false;
    pages.reserve(maxPages);
    if (!visitPages(source,stream,cancel,[&](uint32_t primitive,uint32_t axis,uint32_t offset) {
        pages.push_back({primitive,axis,offset,-1.f});
    }) || pages.size()<=chunk) return false;
    atlas=&source;
    vertices=positions;
    indices=stream;
    // The packed prefix stops at the device limit. Workers can encounter
    // more useful cells than will fit, so permit bounded oversubscription
    // within the scratch allowance. Scratch overflow still falls back.
    tables.resize(std::min<size_t>(3*extra,(scratch-maxPages*sizeof(Page))/sizeof(uint32_t)));
    packed.reserve(capacity);
    packed.assign(source.words.begin(),source.words.end());
    return scratchBytes()<=scratch;
}

void LayerIndex::Batch::run(size_t task, std::stop_token cancel) {
    const auto& src=atlas->words;
    const auto end=std::min(pages.size(),(task+1)*chunk);
    for (auto i=task*chunk;i<end;++i) {
        if (cancel.stop_requested()) throw std::runtime_error("Surface preparation cancelled");
        auto& page=pages[i];
        for (auto cell=page.offset;cell<page.offset+pageArea;++cell) {
            const auto layers=src[cell] >> 24;
            if (!layers) packed[cell]=0;
            if (layers<minLayers) continue;
            std::array<float,255> depths;
            const auto radius=evaluate(*atlas,vertices,indices,page.primitive,page.axis,cell,{depths.data(),layers});
            // Temporarily store the radius where the immutable base word
            // will go. Only cells accepted in packed order affect bounds.
            if (encode(std::bit_cast<uint32_t>(radius),tables.size(),{depths.data(),layers},[&](size_t size)->uint32_t* {
                const auto start=used.fetch_add(size,std::memory_order_relaxed);
                if (start+size>tables.size()) return nullptr;
                // Top byte zero denotes an empty cell or a temporary pointer.
                // The scratch pool is bounded to 3 * 2^21 words.
                packed[cell]=uint32_t(start+1);
                return tables.data()+start;
            })) page.radius=std::max(page.radius,radius);
        }
    }
}

bool LayerIndex::Batch::finish(LayerIndex& index, std::vector<uint32_t>& upload, std::stop_token cancel) {
    if (used.load(std::memory_order_relaxed)>tables.size()) return false;
    uint32_t count=0;
    std::vector<float> bounds(atlas->ranges.size(),-1.f);
    for (const auto& page : pages) {
        if (cancel.stop_requested()) throw std::runtime_error("Surface preparation cancelled");
        if (page.radius<0) continue;
        for (auto cell=page.offset;cell<page.offset+pageArea;++cell) {
            const auto offset=packed[cell];
            if (!offset || offset>>24) continue;
            const auto* table=tables.data()+offset-1;
            const auto start=(packed.size()+3)&~size_t(3);
            const auto size=tableWords(table,atlas->words[cell]>>24);
            if (start+size>capacity) {
                packed[cell]=atlas->words[cell];
                continue;
            }
            auto& radius=bounds[page.primitive];
            radius=std::max(radius,std::bit_cast<float>(table[0]));
            packed.resize(start+size);
            packed[start]=atlas->words[cell];
            std::copy_n(table+1,size-1,packed.data()+start+1);
            packed[cell]=uint32_t(start/4);
            ++count;
        }
    }
    if (count) {
        index.extent=std::move(bounds);
        index.accelerated=count;
        upload=std::move(packed);
    }
    return true;
}

uint32_t LayerIndex::projection(const SurfaceAtlas::Range& range, uint32_t primitive,
                                const InstanceData& instance, bool fixedPoint) const {
    if (extent.empty() || extent[primitive] < 0) return range.projection;
    const bool safe = fixedPoint && stable(instance,extent[primitive],range.density);
    return range.projection | indexed | (safe ? narrow : 0u);
}

} // namespace cosmic::cards
