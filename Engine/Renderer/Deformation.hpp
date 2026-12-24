#pragma once

#include <Assets/TriangleHierarchy.hpp>
#include <Renderer/Skinning.hpp>
#include <memory>
#include <optional>
#include <span>
#include <variant>
#include <vector>

namespace cosmic {

// Fixed-topology streams. A controller updates positions and shading
// normals only. Mesh indices, UVs and the bind pose remain immutable.
struct DeformedVertex {
    glm::vec3 position, normal;
};

// Optional caller-owned storage for repeated RenderScene::setPose calls.
// Grows to fit edits and affected instances. A call retains no borrowed
// streams. One owner may reuse this storage sequentially across scenes.
class PoseWorkspace final {
public:
    PoseWorkspace();
    ~PoseWorkspace();
    PoseWorkspace(const PoseWorkspace&)=delete;
    PoseWorkspace& operator=(const PoseWorkspace&)=delete;
private:
    struct Data;
    std::unique_ptr<Data> data;
    friend class RenderScene;
};

// Borrowed until RenderScene::setPose returns. Omitting data restores
// the bind pose, for both direct and joint-driven sections.
struct PoseUpdate {
    using Vertices = std::span<const DeformedVertex>;
    using Joints = std::span<const SkinTransform>;
    uint32_t primitive;
    std::variant<std::monostate,Vertices,Joints> data{};
};

struct MeshChange {
    uint64_t revision{};
    double travel{}; // Sum of conservative per-edit displacements in local meters.
    // Local envelope of every deformable section in a mixed mesh.
    // An empty value requires the complete instance bounds.
    std::optional<Bounds> deformable{};
    // A transform change moves only variable blockers if every section
    // of this mesh is already marked deformable in the ray hierarchy.
    bool fullyDeformable{};
};

class DeformationLayout {
public:
    struct Section {
        uint32_t primitive{}, firstVertex{}, vertexCount{};
        MeshRange range{};
        Bounds bounds{};
        std::vector<uint32_t> indices;
        SkinSection skin;
    };

    // Selected primitives need private vertex spans. Instances of the same
    // mesh intentionally share its pose. Gaps may contain rigid geometry.
    DeformationLayout(std::span<const Vertex> vertices, std::span<const uint32_t> indices,
                      std::span<const MeshPrimitive> primitives, std::span<const uint32_t> selected,
                      std::span<const SkinBinding> skinning = {});
    void validate(std::span<const Vertex> vertices, std::span<const uint32_t> indices) const;
    void validate(std::span<const MeshPrimitive> primitives) const;

    const Section* section(uint32_t primitive) const;
    std::span<const Section> sections() const { return parts; }
    uint32_t firstVertex() const { return first; }
    uint32_t jointCount() const { return joints; }
    std::span<const SkinWeights> skinWeights() const { return influences; }
    std::span<const Vertex> rest() const { return reference; }
    std::span<const Vertex> rest(uint32_t primitive) const;

private:
    uint32_t first{}, joints{};
    std::vector<SkinWeights> influences;
    size_t vertices{}, indices{};
    std::vector<Vertex> reference;
    std::vector<MeshRange> ranges;
    std::vector<Section> parts;
};

// A post-order list for the deformable subset of a validated software
// hierarchy. Preserve original node addresses and triangle identities.
// Copy ranges are sorted, so a contiguous subtree needs just one upload.
class DeformationRefit {
public:
    struct Copy {
        uint32_t first, destination, count;
    };
    void build(const DeformationLayout& layout, const TriangleHierarchy& tree);
    std::span<const Copy> ranges() const { return copies; }
    size_t size() const { return work.size(); }
    void evaluate(std::span<const Vertex> posed, std::span<HierarchyNode> output) const;
    // Evaluate only the requested layout section. Other node slots in
    // output are untouched. Copy just the returned ranges to the device.
    std::span<const Copy> evaluateSection(size_t section, std::span<const Vertex> posed,
                                          std::span<HierarchyNode> output) const;

private:
    struct Task {
        uint32_t slot, first, count, input;
    };
    struct Batch {
        uint32_t first, count, vertex, vertices;
        std::vector<Copy> ranges;
    };
    void evaluate(std::span<const Task> tasks, std::span<const Vertex> posed, uint32_t origin,
                  std::span<HierarchyNode> output) const;
    std::vector<Batch> batches;
    uint32_t vertices{};
    std::vector<uint32_t> corners;
    std::vector<Task> work;
    std::vector<Copy> copies;
};

} // namespace cosmic
