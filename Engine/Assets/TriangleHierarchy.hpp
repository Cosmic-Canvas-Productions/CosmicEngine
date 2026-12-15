#pragma once

#include "Mesh.hpp"
#include <filesystem>
#include <span>
#include <vector>

namespace cosmic {

// Binary SAH layout shared with SoftwareTrace.slang. Siblings are adjacent.
// count == 0 identifies a branch, otherwise first addresses leaf data.
struct HierarchyNode {
    glm::vec3 lower;
    uint32_t first;
    glm::vec3 upper;
    uint32_t count;

    Bounds box() const { return {lower, upper}; }
};
static_assert(sizeof(HierarchyNode) == 32 && offsetof(HierarchyNode, first) == 12 &&
              offsetof(HierarchyNode, upper) == 16 && offsetof(HierarchyNode, count) == 28);

struct TriangleHierarchy {
    static constexpr unsigned stackDepth = 32;
    struct Root {
        MeshRange mesh;
        uint32_t node;
    };
    std::vector<Root> roots;
    std::vector<HierarchyNode> nodes;
    std::vector<uint32_t> triangles;
    uint32_t depth{};
    uint64_t geometryHash{};

    static TriangleHierarchy build(std::span<const Vertex> vertices, std::span<const uint32_t> indices,
                                   std::span<const MeshPrimitive> primitives);
    void append(std::span<const Vertex> vertices, std::span<const uint32_t> indices,
                std::span<const MeshPrimitive> primitives);
    void save(const std::filesystem::path& path) const;
    static TriangleHierarchy load(const std::filesystem::path& path, std::span<const Vertex> vertices,
                                  std::span<const uint32_t> indices);

    // Check addressability, bounds and depth before using untrusted data.
    void validate(std::span<const Vertex> vertices, std::span<const uint32_t> indices) const;
};
static_assert(sizeof(TriangleHierarchy::Root) == 12);

struct InstanceHierarchy {
    static constexpr unsigned stackDepth = 24;
    std::vector<HierarchyNode> nodes;
    uint32_t depth{};

    // Each leaf addresses one original instance. Rebuilds only this small
    // level when a transform, instance or transport mask changes.
    static InstanceHierarchy build(std::span<const Bounds> bounds);
};

} // namespace cosmic
