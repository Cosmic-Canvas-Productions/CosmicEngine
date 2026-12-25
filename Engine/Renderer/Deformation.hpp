#pragma once

#include <Assets/TriangleHierarchy.hpp>
#include <Renderer/Skinning.hpp>
#include <memory>
#include <optional>
#include <span>
#include <variant>
#include <vector>

namespace cosmic {

// Direct simulations update positions and shading normals. Authored
// morphs can also animate texture coordinates and the shading frame.
// Both routes keep topology and the bind pose immutable.
struct DeformedVertex {
    glm::vec3 position, normal;
};

// Optional attributes cover the same local vertex interval as the
// position stream. UV sets after the first two are interleaved by vertex.
struct MorphAttributes {
    std::span<const glm::vec4> tangents{}, colors{};
    std::span<const glm::vec2> additionalUV{};
    void validate(size_t vertices) const;
};

// Borrowed only for layout construction, in section-local vertex order.
// Each registered section accepts either a complete pose or a reset.
struct MorphBinding {
    uint32_t primitive;
    MorphAttributes rest{};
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
// the complete bind pose. Morph vertices and optional attributes are
// final mesh-local values after evaluating both weights and skinning.
struct PoseUpdate {
    using Vertices = std::span<const DeformedVertex>;
    using Joints = std::span<const SkinTransform>;
    // Optional high-precision linear parts for DQ hemisphere selection.
    // The affine palette continues to supply translation and linear blends.
    struct OrientedJoints {
        Joints transforms;
        std::span<const glm::dmat3> bases;
    };
    struct Morph {
        std::span<const Vertex> vertices;
        MorphAttributes attributes{};
    };
    uint32_t primitive;
    std::variant<std::monostate,Vertices,Joints,Morph,OrientedJoints> data{};
    // True when a rigid transform baked into this pose reverses winding.
    // All sections of one mesh share the same authored front side.
    bool reflected{};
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
    // UVs, colors and tangents can change without geometric displacement.
    uint64_t appearanceRevision{};
};

class DeformationLayout {
public:
    // Keep sparse attribute streams packed. A single immutable layout
    // can supply the bind pose for any number of independent scenes.
    struct Attributes {
        std::vector<glm::vec4> tangents, colors;
        std::vector<glm::vec2> additionalUV;
    };
    struct MorphRange {
        size_t firstUV{};
        uint32_t stride{}, firstTangent=UINT32_MAX, firstColor=UINT32_MAX;
        bool dense{};
        MorphAttributes read(const Attributes& source,uint32_t count) const;
        void write(Attributes& target,MorphAttributes attributes) const noexcept;
    };
    struct Section {
        uint32_t primitive{}, firstVertex{}, vertexCount{};
        MeshRange range{};
        Bounds bounds{};
        std::vector<uint32_t> indices;
        SkinSection skin;
        std::optional<MorphRange> morph{};
        MeshTopology topology{};
    };

    // Selected primitives need private vertex spans. Instances of the same
    // mesh intentionally share its pose. Gaps may contain rigid geometry.
    DeformationLayout(std::span<const Vertex> vertices, std::span<const uint32_t> indices,
                      std::span<const MeshPrimitive> primitives, std::span<const uint32_t> selected,
                      std::span<const SkinBinding> skinning = {}, std::span<const MorphBinding> morphs = {});
    void validate(std::span<const Vertex> vertices, std::span<const uint32_t> indices) const;
    void validate(std::span<const MeshPrimitive> primitives) const;

    const Section* section(uint32_t primitive) const;
    std::span<const Section> sections() const { return parts; }
    uint32_t firstVertex() const { return first; }
    uint32_t jointCount() const { return joints; }
    std::span<const SkinWeights> skinWeights() const { return influences; }
    std::span<const Vertex> rest() const { return reference; }
    std::span<const Vertex> rest(uint32_t primitive) const;
    const Attributes& restAttributes() const { return attributes; }

private:
    uint32_t first{}, joints{};
    std::vector<SkinWeights> influences;
    size_t vertices{}, indices{};
    std::vector<Vertex> reference;
    Attributes attributes;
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
