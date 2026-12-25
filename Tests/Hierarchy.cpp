#include <Assets/TriangleHierarchy.hpp>

#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
void require(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

template<class Function> void reject(Function function) {
    try { function(); }
    catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("Invalid software hierarchy accepted");
}
} // namespace

void hierarchyTests() {
    using namespace cosmic;
    // Long strip of slender triangles with repeated centroids. Exercise
    // both binned partitions and the fallback for identical centroids.
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    for (unsigned i = 0; i < 2048; ++i) {
        const float x = i < 1024 ? 1.f : std::exp2(float(i-1024) * (25.f / 1024.f));
        const auto first = uint32_t(vertices.size());
        for (auto v : {glm::vec3(x,0,0),glm::vec3(x,0.001f,0),glm::vec3(x,0,2)})
            vertices.push_back({v,glm::vec3(1,0,0)});
        indices.insert(indices.end(),{first,first+1,first+2});
    }
    const MeshPrimitive meshes[] = {{{0,3072},{}},{{3072,3072},{}}};
    auto tree = TriangleHierarchy::build(vertices,indices,meshes);
    tree.validate(vertices,indices);
    require(tree.roots.size() == 2 && tree.depth <= TriangleHierarchy::stackDepth &&
            tree.triangles.size() == indices.size()/3, "Improper triangle hierarchy");
    // Re-encoding every coordinate in different units preserves
    // partition costs, even when individual areas cannot fit in a float.
    for (float unit:{0x1p-100f,0x1p-70f,0x1p70f,0x1p100f}) {
        auto scaled=vertices;
        for (auto& vertex:scaled) vertex.position*=unit;
        const auto other=TriangleHierarchy::build(scaled,indices,meshes);
        other.validate(scaled,indices);
        require(other.depth==tree.depth && other.nodes.size()==tree.nodes.size() &&
                other.triangles==tree.triangles,"Local units changed triangle partitions");
    }
    for (float unsafe:{std::numeric_limits<float>::max(),std::numeric_limits<float>::infinity(),
                       std::numeric_limits<float>::quiet_NaN()}) {
        auto broken=vertices;
        broken.front().position.z=unsafe;
        reject([&] { TriangleHierarchy::build(broken,indices,meshes); });
    }
    auto invalid = [&](auto damage) {
        auto copy = tree;
        damage(copy);
        reject([&] { copy.validate(vertices,indices); });
    };
    invalid([](auto& t) { t.nodes[0].first = 0; });
    invalid([](auto& t) { t.depth = 33; });
    invalid([](auto& t) { t.nodes[1].lower.x = std::numeric_limits<float>::quiet_NaN(); });
    invalid([](auto& t) { t.triangles[1] = t.triangles[0]; });
    invalid([](auto& t) { t.nodes.front().upper = glm::vec3(-2); });
    invalid([](auto& t) { t.nodes.clear(); });
    invalid([](auto& t) { t.triangles.pop_back(); });
    invalid([](auto& t) { t.roots.front().node = UINT32_MAX; });
    vertices.front().position.z = 1;
    reject([&] { tree.validate(vertices,indices); });
    indices.back() = UINT32_MAX;
    reject([&] { TriangleHierarchy::build(vertices,indices,meshes); });

    require(InstanceHierarchy::build({}).nodes.empty(), "Empty world must produce no instances");
    std::vector<Bounds> boxes(1025,{glm::vec3(-1),glm::vec3(1)});
    const auto instances = InstanceHierarchy::build(boxes);
    require(instances.depth <= InstanceHierarchy::stackDepth &&
            instances.nodes.size() == 2*boxes.size()-1, "Overlapping instance bounds");
    std::vector<bool> seen(boxes.size());
    for (const auto& node : instances.nodes) {
        if (!node.count) continue;
        require(node.count == 1 && node.first < boxes.size() && !seen[node.first], "Invalid instance leaf");
        seen[node.first] = true;
    }
    for (bool visible : seen) require(visible, "Unreferenced software instance");
    boxes.front().lower.y = 42;
    reject([&] { InstanceHierarchy::build(boxes); });
}
