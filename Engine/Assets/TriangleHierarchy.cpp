#include "TriangleHierarchy.hpp"
#include <Core/Paths.hpp>

#include <glm/common.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace cosmic {
namespace {

using Node = HierarchyNode;
constexpr float limit = std::numeric_limits<float>::max();
constexpr Bounds empty{{limit,limit,limit}, {-limit,-limit,-limit}};

void include(Bounds& target, Bounds additional) {
    target.lower = glm::min(target.lower, additional.lower);
    target.upper = glm::max(target.upper, additional.upper);
}

bool valid(Bounds box) {
    // Midpoint sums and edge differences must fit in the float
    // traversal records. Local coordinates can otherwise be much
    // larger than the placed geometry.
    constexpr glm::vec3 maximum(0.5f*limit);
    return glm::all(glm::lessThanEqual(box.lower,box.upper)) &&
           glm::all(glm::lessThanEqual(glm::abs(box.lower),maximum)) &&
           glm::all(glm::lessThanEqual(glm::abs(box.upper),maximum));
}

bool contains(Bounds box, Bounds child) {
    return glm::all(glm::lessThanEqual(box.lower,child.lower)) &&
           glm::all(glm::greaterThanEqual(box.upper,child.upper));
}

// The surface area heuristic squares lengths and multiplies by a
// primitive count. Use double for the costs and centroid ratios only.
// Nodes, triangle order and the device layout stay in source units.
double area(Bounds box) {
    const auto d = glm::dvec3(box.upper)-glm::dvec3(box.lower);
    return d.x*d.y + d.y*d.z + d.z*d.x;
}

uint32_t narrow(size_t count) {
    if (count > UINT32_MAX) throw std::length_error("Hierarchy exceeds 32-bit addressing");
    return uint32_t(count);
}

struct Item {
    Bounds box;
    glm::vec3 center;
    uint32_t index;
};

struct Bin {
    Bounds box = empty;
    uint32_t count{};
    void add(Bounds b, uint32_t n) {
        include(box,b);
        count += n;
    }
    double cost() const { return count ? area(box)*count : 0; }
};

struct Builder {
    std::vector<Node>& nodes;
    std::vector<uint32_t>* triangles;
    uint32_t& depth;

    uint32_t allocate(uint32_t count) {
        const auto first = narrow(nodes.size());
        if (count > UINT32_MAX-first) throw std::length_error("BVH node index overflow");
        nodes.resize(size_t(first) + count);
        return first;
    }

    // Binned SAH over all three centroid axes. Stop when leaf testing
    // costs less than traversal. Force median splits before the proven
    // stack limit so even a pathological centroid distribution fits.
    void split(uint32_t index, std::span<Item> items, uint32_t level) {
        depth = std::max(depth,level);
        const uint32_t maxDepth = triangles ? TriangleHierarchy::stackDepth : InstanceHierarchy::stackDepth;
        const uint32_t leafLimit = triangles ? 6u : 1u;
        const auto n = narrow(items.size());
        Bounds box = empty, centers = empty;
        for (auto& item : items) {
            include(box,item.box);
            include(centers,{item.center,item.center});
        }
        if (!valid(box) || !n || level > maxDepth) throw std::logic_error("Invalid BVH partition");
        auto leaf = [&] {
            auto first = items.front().index;
            if (triangles) {
                first = narrow(triangles->size());
                for (auto& item : items) triangles->push_back(item.index);
            } else if (items.size() > 1) throw std::length_error("Instance hierarchy exceeded traversal stack");
            nodes[index] = {box.lower, first, box.upper, n};
        };
        if (n <= (triangles ? 3u : 1u) || level == maxDepth) {
            leaf();
            return;
        }
        constexpr unsigned bins = 16;
        int axis = -1;
        uint32_t plane = 0;
        double best = std::numeric_limits<double>::max(), multiplier = 0;
        const auto lower = glm::dvec3(centers.lower);
        const auto extent = glm::dvec3(centers.upper)-lower;
        const auto bucket = [&](const Item& item, int dim, double scale) {
            return std::min(uint32_t((item.center[dim]-lower[dim])*scale), bins-1);
        };
        const bool forceMedian = uint32_t(std::bit_width(n-1)) >= maxDepth - level;
        if (!forceMedian) {
            for (int dim = 0; dim < 3; ++dim) {
                if (extent[dim] <= 0) continue;
                const double scale = bins/extent[dim];
                std::array<Bin,bins> slices{};
                for (const auto& item : items) slices[bucket(item,dim,scale)].add(item.box,1);
                Bin right, left;
                std::array<double,bins> rightCost{};
                for (int i = bins-1; i > 0; --i) {
                    right.add(slices[i].box,slices[i].count);
                    rightCost[i] = right.cost();
                }
                for (uint32_t i = 1; i < bins; ++i) {
                    left.add(slices[i-1].box, slices[i-1].count);
                    if (!left.count || left.count == n) continue;
                    const double cost = left.cost() + rightCost[i];
                    if (cost < best) {
                        best = cost;
                        axis = dim;
                        plane = i;
                        multiplier = scale;
                    }
                }
            }
        }
        // A branch fetches two 32-byte child records. Calibrate the SAH
        // traversal cost in units of leaf triangle tests.
        if (n <= leafLimit && (axis < 0 || best >= area(box) * (double(n)-1.5))) {
            leaf();
            return;
        }
        size_t mid = 0;
        if (axis >= 0) {
            const auto part = std::partition(items.begin(),items.end(),[&](const Item& item) {
                return bucket(item,axis,multiplier) < plane;
            });
            mid = size_t(part - items.begin());
        }
        if (mid == 0 || mid == items.size()) {
            mid = n/2;
            axis = extent.y > extent.x ? 1 : 0;
            if (extent.z > extent[axis]) axis = 2;
            std::nth_element(items.begin(),items.begin()+mid,items.end(),[&](const Item& a, const Item& b) {
                if (a.center[axis] == b.center[axis]) return a.index < b.index;
                return a.center[axis] < b.center[axis];
            });
        }
        const auto children = allocate(2);
        nodes[index] = {box.lower, children, box.upper, 0};
        split(children,items.first(mid),level+1);
        split(children+1,items.subspan(mid),level+1);
    }
};

Bounds triangle(std::span<const Vertex> vertices, std::span<const uint32_t> indices, uint32_t first) {
    Bounds box = empty;
    for (unsigned j = 0; j < 3; ++j) {
        const auto index = indices[first+j];
        if (index >= vertices.size()) throw std::invalid_argument("BVH vertex index outside mesh");
        const auto p = vertices[index].position;
        if (!valid({p,p})) throw std::invalid_argument("Non-finite or oversized vertex in BVH");
        include(box,{p,p});
    }
    return box;
}

void checkRange(MeshRange mesh, size_t count) {
    if (!mesh.indexCount || mesh.indexCount % 3 || mesh.firstIndex > count || mesh.indexCount > count-mesh.firstIndex)
        throw std::invalid_argument("Invalid BVH mesh range");
}

uint64_t fingerprint(std::span<const Vertex> vertices, std::span<const uint32_t> indices) {
    uint64_t hash = 14695981039346656037ull;
    auto mix = [&](uint32_t value) { hash = (hash ^ value) * 1099511628211ull; };
    mix(narrow(vertices.size()));
    mix(narrow(indices.size()));
    for (const auto& vertex : vertices)
        for (int j = 0; j < 3; ++j) mix(std::bit_cast<uint32_t>(vertex.position[j]));
    for (auto i : indices) mix(i);
    return hash;
}

struct FileHeader {
    static constexpr uint32_t signature = 0x48564243; // CBVH
    uint32_t magic, version, roots, nodes, triangles, depth;
    uint64_t geometry;
};
static_assert(sizeof(FileHeader) == 32);

} // namespace

TriangleHierarchy TriangleHierarchy::build(std::span<const Vertex> vertices, std::span<const uint32_t> indices,
                                           std::span<const MeshPrimitive> primitives) {
    TriangleHierarchy result;
    result.append(vertices,indices,primitives);
    return result;
}

void TriangleHierarchy::append(std::span<const Vertex> vertices, std::span<const uint32_t> indices,
                               std::span<const MeshPrimitive> primitives) {
    geometryHash = fingerprint(vertices,indices);
    roots.reserve(roots.size()+primitives.size());
    nodes.reserve(indices.size()/4);
    triangles.reserve(indices.size()/3);
    std::vector<Item> items;
    Builder builder{nodes,&triangles,depth};
    for (const auto& primitive : primitives) {
        const auto mesh = primitive.range;
        if (primitive.topology!=MeshTopology::Triangles) {
            if (!validElements(primitive.topology,mesh.indexCount) || mesh.firstIndex>indices.size() ||
                mesh.indexCount>indices.size()-mesh.firstIndex)
                throw std::invalid_argument("Invalid non-surface range");
            continue;
        }
        checkRange(mesh,indices.size());
        items.clear();
        items.reserve(mesh.indexCount/3);
        for (uint32_t i = 0; i < mesh.indexCount; i += 3) {
            const auto box = triangle(vertices,indices,mesh.firstIndex+i);
            items.push_back({box,0.5f * (box.lower + box.upper),i/3});
        }
        const auto root = builder.allocate(1);
        builder.split(root,items,0);
        roots.push_back({mesh,root});
    }
}

InstanceHierarchy InstanceHierarchy::build(std::span<const Bounds> bounds) {
    InstanceHierarchy result;
    if (bounds.empty()) return result;
    if (bounds.size() > (1u << stackDepth)) throw std::length_error("Too many software tracing instances");
    std::vector<Item> items;
    items.reserve(bounds.size());
    for (auto box : bounds) {
        if (!valid(box)) throw std::invalid_argument("Invalid instance bounds in software tracing");
        items.push_back({box, 0.5f*(box.lower + box.upper), narrow(items.size())});
    }
    result.nodes.reserve(bounds.size()*2 - 1);
    Builder builder{result.nodes,nullptr,result.depth};
    builder.split(builder.allocate(1),items,0);
    return result;
}

void TriangleHierarchy::validate(std::span<const Vertex> vertices, std::span<const uint32_t> indices) const {
    if (depth > stackDepth || geometryHash != fingerprint(vertices,indices))
        throw std::invalid_argument("BVH does not match mesh data or supported depth");
    uint32_t maxDepth = 0;
    std::vector<bool> visited(nodes.size());
    size_t cursor = 0;
    for (const auto& root : roots) {
        checkRange(root.mesh,indices.size());
        const auto count = root.mesh.indexCount/3;
        const size_t start = cursor;
        std::vector<bool> referenced(count);
        auto visit = [&](auto&& recurse, uint32_t id, uint32_t level) -> Bounds {
            if (level > depth || id >= nodes.size() || visited[id])
                throw std::invalid_argument("Invalid BVH address, cycle or stack depth");
            maxDepth = std::max(maxDepth,level);
            visited[id] = true;
            const auto& node = nodes[id];
            if (!valid(node.box())) throw std::invalid_argument("Invalid BVH node bounds");
            if (node.count) {
                if (node.first != cursor || node.count > triangles.size() - cursor)
                    throw std::invalid_argument("Invalid BVH triangle list");
                for (uint32_t i = 0; i < node.count; ++i) {
                    const auto idInMesh = triangles[cursor++];
                    if (idInMesh >= count || referenced[idInMesh])
                        throw std::invalid_argument("Invalid or duplicate BVH triangle");
                    referenced[idInMesh] = true;
                    if (!contains(node.box(),triangle(vertices,indices,root.mesh.firstIndex + 3*idInMesh)))
                        throw std::invalid_argument("BVH excludes leaf geometry");
                }
            } else {
                if (size_t(node.first)+1 >= nodes.size() ||
                    !contains(node.box(),recurse(recurse,node.first,level+1)) ||
                    !contains(node.box(),recurse(recurse,node.first+1,level+1)))
                    throw std::invalid_argument("Invalid BVH branch");
            }
            return node.box();
        };
        visit(visit,root.node,0);
        if (cursor-start != count) throw std::invalid_argument("Missing BVH triangles");
    }
    if (maxDepth != depth || cursor != triangles.size() || std::ranges::find(visited,false) != visited.end())
        throw std::invalid_argument("Inconsistent BVH geometry or depth");
}

void TriangleHierarchy::save(const std::filesystem::path& path) const {
    std::ofstream out(path,std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    const FileHeader header{FileHeader::signature,1,narrow(roots.size()),narrow(nodes.size()),
                            narrow(triangles.size()),depth,geometryHash};
    out.write(reinterpret_cast<const char*>(&header),sizeof(header));
    auto write = [&](const auto& data) {
        out.write(reinterpret_cast<const char*>(data.data()),std::streamsize(data.size() * sizeof(data.front())));
    };
    write(roots);
    write(nodes);
    write(triangles);
    out.close();
}

TriangleHierarchy TriangleHierarchy::load(const std::filesystem::path& path, std::span<const Vertex> vertices,
                                          std::span<const uint32_t> indices) {
    std::ifstream in(path,std::ios::binary);
    if (!in) throw std::runtime_error("Missing triangle hierarchy " + pathToUtf8(path));
    in.exceptions(std::ios::badbit | std::ios::failbit);
    FileHeader header{};
    in.read(reinterpret_cast<char*>(&header),sizeof(header));
    const auto bytes = sizeof(header) + header.roots * sizeof(Root) + header.nodes * sizeof(Node) +
                       header.triangles * sizeof(uint32_t);
    if (header.magic != FileHeader::signature || header.version != 1 || header.depth > stackDepth ||
        header.roots > header.triangles || header.nodes > 2ull*header.triangles ||
        bytes != std::filesystem::file_size(path) || bytes > UINT32_MAX)
        throw std::invalid_argument("Invalid triangle hierarchy header");
    TriangleHierarchy result;
    result.depth = header.depth;
    result.geometryHash = header.geometry;
    auto read = [&](auto& data, uint32_t count) {
        data.resize(count);
        in.read(reinterpret_cast<char*>(data.data()),std::streamsize(count * sizeof(data.front())));
    };
    read(result.roots,header.roots);
    read(result.nodes,header.nodes);
    read(result.triangles,header.triangles);
    result.validate(vertices,indices);
    return result;
}

} // namespace cosmic
