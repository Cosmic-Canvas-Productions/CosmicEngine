#include "SurfaceAtlas.hpp"
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace cosmic {
namespace {
constexpr uint32_t pageSide = SurfaceAtlas::pageSide;
constexpr uint32_t pageSize = pageSide * pageSide;
constexpr uint32_t empty = UINT32_MAX;
constexpr uint32_t projectionSize = 5;
constexpr uint32_t headerSize = 3 * projectionSize;
using Words = std::vector<uint32_t>;

struct Header {
    std::array<char, 8> version{'C','O','S','C','A','R','D',1};
    uint32_t ranges, words, pages, texels;
};
static_assert(sizeof(Header) == 24);

uint32_t checked(size_t size) {
    if (size >= UINT32_MAX) throw std::length_error("Surface atlas exceeds 32-bit addressing");
    return uint32_t(size);
}

void checkpoint(const std::stop_token& stop) {
    if (stop.stop_requested()) throw std::runtime_error("Surface capture cancelled");
}

void charge(SurfaceAtlas::BakeBudget* budget, uint64_t bytes) {
    if (!budget) return;
    auto left = budget->available.load(std::memory_order_relaxed);
    do {
        if (bytes > left) throw std::length_error("Cooked chart budget exceeded");
    } while (!budget->available.compare_exchange_weak(left,left-bytes,std::memory_order_relaxed));
}

glm::vec2 project(glm::vec3 p, int axis) {
    return {p[(axis + 1) % 3], p[(axis + 2) % 3]};
}

float cross2(glm::vec2 a, glm::vec2 b) { return a.x * b.y - a.y * b.x; }

// Intersect the actual triangle with a texel. The barycentric centroid of
// the clipped polygon stays on this triangle even on sub-texel moldings.
struct Point {
    glm::vec2 p, bary;
};
using Polygon = std::array<Point, 9>;

unsigned clip(const Polygon& src, unsigned count, Polygon& dst, int axis, float sign) {
    if (!count) return 0;
    unsigned n = 0;
    Point prev = src[count-1];
    float da = 0.5f - sign * prev.p[axis];
    for (unsigned i = 0; i < count; ++i) {
        const Point current = src[i];
        const float db = 0.5f - sign * current.p[axis];
        if ((da < 0) != (db < 0)) {
            const float t = da / (da - db);
            dst[n++] = {glm::mix(prev.p, current.p, t), glm::mix(prev.bary, current.bary, t)};
        }
        if (db >= 0) dst[n++] = current;
        prev = current;
        da = db;
    }
    return n;
}

bool footprint(glm::vec2 a, glm::vec2 b, glm::vec2 c, float det, glm::vec2& bary, float& merit) {
    bary = glm::vec2(cross2(c, a), cross2(a, b)) / det;
    if (bary.x >= 0 && bary.y >= 0 && bary.x + bary.y <= 1) {
        merit = 2.f;
        return true;
    }
    Polygon x, y;
    x[0] = {a, {0,0}};
    x[1] = {b, {1,0}};
    x[2] = {c, {0,1}};
    unsigned count = clip(x, 3, y, 0, 1);
    count = clip(y, count, x, 0, -1);
    count = clip(x, count, y, 1, 1);
    count = clip(y, count, x, 1, -1);
    if (count < 3) return false;

    float area = 0;
    glm::vec2 sum(0), center(0);
    for (unsigned i = 1; i + 1 < count; ++i) {
        const auto& p = x[i];
        const auto& q = x[i+1];
        const float weight = std::abs(cross2(p.p-x[0].p, q.p-x[0].p));
        area += weight;
        sum += weight * (x[0].bary + p.bary + q.bary);
        center += weight * (x[0].p + p.p + q.p);
    }
    if (area < 1e-10f) return false;
    bary = sum / (3.f*area);
    center /= 3.f*area;
    merit = 1.f - glm::dot(center, center) + area * 0.25f;
    return true;
}

struct Candidate {
    glm::vec3 p, normal;
    glm::vec2 bary;
    float merit;
    uint32_t triangle, next;
};
struct Page {
    std::array<uint32_t, pageSize> first;
    Page() { first.fill(empty); }
};

struct Projection {
    glm::ivec2 origin;
    glm::uvec2 size;
    std::pmr::vector<uint32_t> tiles;
    std::pmr::vector<Page> pages;
    std::pmr::vector<Candidate> samples;

    Projection(glm::vec2 lo, glm::vec2 hi, std::pmr::memory_resource* scratch)
        : tiles(scratch), pages(scratch), samples(scratch) {
        origin = glm::ivec2(glm::floor(lo));
        const auto bounds = glm::uvec2(glm::floor(hi) - glm::vec2(origin)) + 1u;
        size = (bounds + (pageSide-1)) / pageSide;
        const auto count = size_t(size.x) * size.y;
        if (count > 16 * 1024 * 1024) throw std::length_error("Split oversized primitive before surface capture");
        tiles.resize(count, empty);
    }

    void insert(glm::ivec2 cell, Candidate hit) {
        const auto uv = glm::uvec2(cell - origin);
        auto& tile = tiles.at(size_t(uv.y / pageSide) * size.x + uv.x / pageSide);
        if (tile == empty) {
            tile = checked(pages.size());
            pages.emplace_back();
        }
        auto& head = pages[tile].first[(uv.y % pageSide) * pageSide + uv.x % pageSide];
        // Orient and test both tangent planes. Nearly coplanar faces share
        // lighting, while two sides of a thin wall can never be merged.
        unsigned depth = 0;
        for (auto i = head; i != empty; i = samples[i].next) {
            ++depth;
            auto& current = samples[i];
            if (glm::dot(current.normal, hit.normal) < 0.82f) continue;
            const auto delta = hit.p - current.p;
            if (std::abs(glm::dot(delta, current.normal)) > 0.18f ||
                std::abs(glm::dot(delta, hit.normal)) > 0.18f) continue;
            if (current.merit < hit.merit) {
                hit.next = current.next;
                current = hit;
            }
            return;
        }
        // The encoded cell has an eight-bit depth. Reject an unmergeable
        // layer here, before growing and walking an unbounded linked list.
        if (depth == 255)
            throw std::length_error("A surface cell already has 255 layers. Split the primitive or simplify overlapping detail.");
        if (samples.size() >= SurfaceAtlas::maxTexels)
            throw std::length_error("Surface chart exceeds 16,777,215 samples. Split the primitive or lower the chart density.");
        hit.next = head;
        head = checked(samples.size());
        samples.push_back(hit);
    }

    void rasterize(uint32_t triangle, int axis, glm::vec3 p0, glm::vec3 p1, glm::vec3 p2,
                   glm::vec3 face, const std::stop_token& stop) {
        const auto a = project(p0, axis), b = project(p1, axis), c = project(p2, axis);
        const auto lo = glm::ivec2(glm::floor(glm::min(a, glm::min(b,c))));
        const auto hi = glm::ivec2(glm::floor(glm::max(a, glm::max(b,c))));
        const auto det = cross2(b-a,c-a);
        if (std::abs(det) < 1e-12f) return;
        for (int y = lo.y; y <= hi.y; ++y) {
            if (y != lo.y && !((y-lo.y)&31)) checkpoint(stop);
            for (int x = lo.x; x <= hi.x; ++x) {
                if (x != lo.x && !((x-lo.x)&8191)) checkpoint(stop);
                glm::vec2 center(x+0.5f, y+0.5f), bary;
                float merit;
                if (lo == hi) {
                    bary = glm::vec2(1.f / 3.f);
                    const auto delta = (a + b + c) / 3.f - center;
                    merit = 1.f - glm::dot(delta, delta) + std::abs(det) * 0.25f;
                } else if (!footprint(a-center, b-center, c-center, det, bary, merit)) continue;
                const auto p = p0 + (p1-p0) * bary.x + (p2-p0) * bary.y;
                insert({x,y}, {p, face, bary, merit, triangle, empty});
            }
        }
    }

    void pack(Words& words, uint32_t header, uint32_t& directory, uint32_t payload,
              uint32_t& count, const std::stop_token& stop) const {
        words[header+0] = uint32_t(origin.x);
        words[header+1] = uint32_t(origin.y);
        words[header+2] = size.x;
        words[header+3] = size.y;
        const auto table = words[header+4] = directory;
        directory += uint32_t(tiles.size());
        for (size_t t = 0; t < tiles.size(); ++t) {
            if (!(t&255)) checkpoint(stop);
            if (tiles[t] == empty) continue;
            words[table+t] = directory;
            for (auto hit : pages[tiles[t]].first) {
                const auto start = count;
                for (auto i = hit; i != empty; i = samples[i].next) {
                    const auto& s = samples[i];
                    words[payload+count*2] = s.triangle;
                    words[payload+count*2+1] = glm::packUnorm2x16(s.bary);
                    ++count;
                }
                words[directory++] = start | ((count - start) << 24);
            }
        }
    }
};

uint32_t validateRange(std::span<const uint32_t> words, const SurfaceAtlas::Range& r,
                       const std::stop_token& stop = {}) {
    auto require = [](bool ok) {
        if (!ok) throw std::invalid_argument("Invalid surface atlas addressing");
    };
    const auto triangles = r.mesh.indexCount / 3;
    const auto end = uint64_t(r.projection) + headerSize + (uint64_t(triangles)+15)/16;
    require(triangles && r.mesh.indexCount%3 == 0 && r.count <= SurfaceAtlas::maxTexels &&
            r.density > 0 && std::isfinite(r.density) && end <= words.size() &&
            r.samples >= end && uint64_t(r.samples) + 2ull*r.count <= words.size());
    // The writer emits each directory, page and sample once, in order.
    // Checking that order bounds the work even for a corrupt pack with
    // many table entries pointing at the same page.
    uint64_t cursor = end;
    uint32_t pages = 0, samples = 0;
    for (unsigned axis = 0; axis < 3; ++axis) {
        const auto* info = words.data() + r.projection + projectionSize * axis;
        const auto n = uint64_t(info[2]) * info[3];
        require(n && n <= 16*1024*1024 && info[4] == cursor && cursor+n <= r.samples);
        cursor += n;
        for (size_t i = 0; i < n; ++i) {
            if (!(i&1023)) checkpoint(stop);
            const uint32_t page = words[info[4]+i];
            if (!page) continue;
            require(page == cursor && cursor+pageSize <= r.samples);
            cursor += pageSize;
            ++pages;
            for (auto cell : words.subspan(page, pageSize)) {
                require((cell & SurfaceAtlas::maxTexels) == samples);
                samples += cell >> 24;
                require(samples <= r.count);
            }
        }
    }
    require(cursor == r.samples && samples == r.count);
    for (unsigned i = 0; i < r.count; ++i) {
        if (!(i&65535)) checkpoint(stop);
        require(words[r.samples + 2*i] < triangles);
    }
    for (unsigned i = 0; i < triangles; ++i) {
        if (!(i&65535)) checkpoint(stop);
        require(((words[r.projection + headerSize + i/16] >> (2*(i%16))) & 3) < 3);
    }
    return pages;
}
} // namespace

SurfaceAtlas SurfaceAtlas::bake(std::span<const Vertex> vertices, std::span<const uint32_t> indices,
                                std::span<const Request> requests, std::stop_token stop) {
    SurfaceAtlas atlas;
    atlas.append(vertices, indices, requests, stop);
    return atlas;
}

void SurfaceAtlas::append(std::span<const Vertex> vertices, std::span<const uint32_t> indices,
                          std::span<const Request> requests, std::stop_token stop, BakeBudget* budget) {
    auto* scratch = budget ? &budget->scratch : std::pmr::get_default_resource();
    for (const auto& [mesh, density] : requests) {
        checkpoint(stop);
        if (mesh.firstIndex > indices.size() || mesh.indexCount > indices.size() - mesh.firstIndex ||
            !mesh.indexCount || mesh.indexCount % 3 || !(density > 0 && std::isfinite(density)))
            throw std::invalid_argument("Invalid surface capture request");
        const auto stream = indices.subspan(mesh.firstIndex, mesh.indexCount);
        glm::vec3 lo(1e30f), hi(-1e30f);
        for (size_t i = 0; i < stream.size(); ++i) {
            if (!(i&65535)) checkpoint(stop);
            const auto index = stream[i];
            if (index >= vertices.size()) throw std::invalid_argument("Invalid triangle in surface capture");
            const auto p = vertices[index].position * density;
            if (!glm::all(glm::lessThan(glm::abs(p), glm::vec3(8e6f))))
                throw std::invalid_argument("Invalid surface coordinate");
            lo = glm::min(lo, p);
            hi = glm::max(hi, p);
        }
        Projection axes[] = {{project(lo,0), project(hi,0), scratch}, {project(lo,1), project(hi,1), scratch},
                             {project(lo,2), project(hi,2), scratch}};
        const auto header = checked(words.size());
        const auto triangles = mesh.indexCount / 3;
        std::pmr::vector<uint32_t> assignment((triangles+15)/16,0,scratch);
        for (uint32_t t = 0; t < triangles; ++t) {
            if (!(t&4095)) checkpoint(stop);
            const auto a = vertices[stream[3*t+0]].position * density;
            const auto b = vertices[stream[3*t+1]].position * density;
            const auto c = vertices[stream[3*t+2]].position * density;
            const auto face = glm::cross(b-a,c-a);
            const auto v = glm::abs(face);
            const int axis = v.x >= std::max(v.y, v.z) ? 0 : v.y >= v.z ? 1 : 2;
            if (v[axis] < 1e-12f) continue;
            assignment[t/16] |= uint32_t(axis) << (2 * (t%16));
            axes[axis].rasterize(t, axis, a, b, c, glm::normalize(face), stop);
        }
        // Each candidate belongs to exactly one cell. The precise final
        // extent is known here. Write straight into the final buffer.
        size_t directorySize{}, pageCount{}, sampleCount{};
        for (const auto& axis : axes) {
            directorySize += axis.tiles.size() + pageSize*axis.pages.size();
            pageCount += axis.pages.size();
            sampleCount += axis.samples.size();
        }
        if (sampleCount > maxTexels)
            throw std::length_error("Surface chart exceeds 16,777,215 samples. Split the primitive or lower the chart density.");
        if (sampleCount > UINT32_MAX-texels || pageCount > UINT32_MAX-pages)
            throw std::length_error("Surface atlas exceeds 32-bit addressing. Split the model or lower the chart density.");
        auto directory = checked(words.size()+headerSize+assignment.size());
        const auto payload = checked(directory+directorySize);
        const auto end = checked(payload+2*sampleCount);
        checkpoint(stop);
        charge(budget,sizeof(Range)+uint64_t(end-header)*sizeof(uint32_t));
        words.resize(end);
        std::copy(assignment.begin(),assignment.end(),words.begin()+header+headerSize);
        uint32_t count = 0;
        for (unsigned axis = 0; axis < 3; ++axis)
            axes[axis].pack(words,header+axis*projectionSize,directory,payload,count,stop);
        if (directory != payload || count != sampleCount) throw std::logic_error("Incorrect surface chart size");
        ranges.push_back({mesh,density,header,payload,count});
        pages += uint32_t(pageCount);
        texels += count;
        validateRange(words,ranges.back(),stop);
    }
}

void SurfaceAtlas::validate(std::span<const MeshRange> sections, float density, std::stop_token stop) const {
    if (ranges.size() != sections.size() || words.size() >= UINT32_MAX)
        throw std::invalid_argument("Surface atlas does not match mesh sections");
    uint64_t total = 0, used = 0, cursor = 0;
    for (size_t i = 0; i < ranges.size(); ++i) {
        const auto& r = ranges[i];
        if (r.mesh.firstIndex != sections[i].firstIndex || r.mesh.indexCount != sections[i].indexCount ||
            r.density != density || r.projection != cursor)
            throw std::invalid_argument("Incorrect surface chart range or density");
        used += validateRange(words,r,stop);
        total += r.count;
        cursor = uint64_t(r.samples)+2ull*r.count;
    }
    if (total != texels || used != pages || cursor != words.size())
        throw std::invalid_argument("Surface atlas size does not match chart data");
}

void SurfaceAtlas::appendCooked(const SurfaceAtlas& mesh, uint32_t firstIndex, std::stop_token stop) {
    if (&mesh == this || mesh.ranges.empty() || words.size() >= UINT32_MAX ||
        mesh.words.size() >= UINT32_MAX-words.size() ||
        mesh.texels > UINT32_MAX-texels || mesh.pages > UINT32_MAX-pages)
        throw std::invalid_argument("Invalid or oversized cooked surface atlas");
    uint64_t cursor = 0, used = 0, total = 0;
    for (const auto& r : mesh.ranges) {
        if (r.projection != cursor || uint64_t(r.samples)+2ull*r.count > mesh.words.size() ||
            uint64_t(firstIndex)+r.mesh.firstIndex+r.mesh.indexCount > UINT32_MAX)
            throw std::invalid_argument("Invalid cooked surface range");
        used += validateRange(mesh.words,r,stop);
        total += r.count;
        cursor = uint64_t(r.samples)+2ull*r.count;
    }
    if (total != mesh.texels || used != mesh.pages || cursor != mesh.words.size())
        throw std::invalid_argument("Invalid cooked surface counts");
    const auto offset = checked(words.size());
    ranges.reserve(ranges.size()+mesh.ranges.size());
    words.insert(words.end(),mesh.words.begin(),mesh.words.end());
    for (auto r : mesh.ranges) {
        r.mesh.firstIndex += firstIndex;
        r.projection += offset;
        r.samples += offset;
        ranges.push_back(r);
        if (!offset) continue;
        for (unsigned axis = 0; axis < 3; ++axis) {
            auto* info = words.data()+r.projection+axis*projectionSize;
            info[4] += offset;
            const auto count = size_t(info[2])*info[3];
            for (size_t i = 0; i < count; ++i) {
                if (!(i&65535)) checkpoint(stop);
                auto& page = words[info[4]+i];
                if (page) page += offset;
            }
        }
    }
    pages += mesh.pages;
    texels += mesh.texels;
}

void SurfaceAtlas::save(const std::filesystem::path& path) const {
    Header header;
    header.ranges = checked(ranges.size());
    header.words = checked(words.size());
    header.pages = pages;
    header.texels = texels;
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.write(reinterpret_cast<const char*>(&header), sizeof(header));
    out.write(reinterpret_cast<const char*>(ranges.data()), ranges.size() * sizeof(Range));
    out.write(reinterpret_cast<const char*>(words.data()), words.size() * sizeof(uint32_t));
    out.close();
}

SurfaceAtlas SurfaceAtlas::load(const std::filesystem::path& path, std::span<const MeshPrimitive> primitives) {
    Header header{};
    std::ifstream in(path, std::ios::binary);
    if (!in.read(reinterpret_cast<char*>(&header), sizeof(header)) || header.version != Header{}.version ||
        header.ranges != primitives.size() ||
        sizeof(header) + uint64_t(header.ranges)*sizeof(Range) + 4ull*header.words != std::filesystem::file_size(path))
        throw std::invalid_argument("Missing or corrupt surface atlas. Rebuild the scene assets.");
    SurfaceAtlas result;
    result.ranges.resize(header.ranges);
    result.words.resize(header.words);
    result.pages = header.pages;
    in.exceptions(std::ios::badbit | std::ios::failbit);
    in.read(reinterpret_cast<char*>(result.ranges.data()), result.ranges.size() * sizeof(Range));
    in.read(reinterpret_cast<char*>(result.words.data()), result.words.size() * sizeof(uint32_t));
    for (size_t i = 0; i < primitives.size(); ++i) {
        const auto& r = result.ranges[i];
        if (r.mesh.firstIndex != primitives[i].range.firstIndex || r.mesh.indexCount != primitives[i].range.indexCount)
            throw std::invalid_argument("Surface atlas does not match the scene");
        validateRange(result.words, r);
        result.texels += r.count;
    }
    if (result.texels != header.texels) throw std::invalid_argument("Surface atlas is incomplete");
    return result;
}
} // namespace cosmic
