#pragma once

#include <Renderer/Renderer.hpp>
#include <Assets/Material.hpp>
#include <Assets/MaterialPose.hpp>
#include <Renderer/Deformation.hpp>
#include <array>
#include <compare>
#include <optional>
#include <vector>

namespace cosmic {

class WorkBatch;
class MaterialLights;

struct SceneMaterial {
    glm::vec4 parameters;
    bool castShadow = true;
    bool alphaBlend = false;
    float alphaCutoff{}; // Positive selects texture coverage. The standard material carries it in parameters.w.
    bool thinSheet{};    // Allocate and transport both faces of a thin material.
    bool emissive{};     // An opaque source outside the indirect atlas.
    bool pane{};         // Ordered, straight-through dielectric with a separate ray mask.
    bool decal{};        // Blended geometry visible to the reference camera only.
    // Independent of explicit area-light sampling. Zero lightingLayer
    // uses constant emission and full ambient visibility.
    MaterialSampling sampling;
    glm::vec3 emission{};
    uint32_t lightingLayer{}; // One-based index into Geometry::lighting.
    bool sourceAlpha{}; // Ordered transparency with straight opacity.
    // Both optional color textures use the same sRGB auxiliary array.
    // Low 9 bits of the surface metadata still select sampler and UV.
    uint32_t reflectanceLayer{};
    bool transmission{}; // Ordered RGB transmittance and independent alpha coverage.
    bool usesBlendPipeline() const noexcept { return alphaBlend && !transmission; }
    // These are the camera-only overlays in Draw::rayMask. Neither
    // receives a surface chart. Transmission and panes do affect rays.
    bool cameraOnlyOverlay() const noexcept {
        return (sourceAlpha || decal) && alphaBlend && !castShadow && !transmission && !pane && !emissive;
    }
    bool frontOnly{};
    bool diffuseTransmission{}; // Request paired surface charts for the physical material.
    bool animatedCutoff{}; // Retain the masked draw path even when a key sets the cutoff to zero.
    bool pairedLighting() const noexcept { return thinSheet || diffuseTransmission; }
    static constexpr uint32_t maxReflectanceLayer=(1u<<15)-1u;
    bool needsCoverageTest() const noexcept {
        return frontOnly || animatedCutoff || alphaCutoff>0 || ((parameters.y==float(MaterialKind::unlit) || parameters.y==float(MaterialKind::blend)) &&
                                  parameters.z==float(UnlitTexture::FrontColor));
    }
    bool extended() const noexcept {
        return frontOnly || lightingLayer || reflectanceLayer || emission!=glm::vec3(0) || sampling!=MaterialSampling{};
    }
};

// Column-major matrices. Keep this storage layout aligned with the vertex shader.
struct InstanceData {
    glm::mat4 world, previous, normal;
    // lower.w is negative for a reflected local pose. upper.w selects
    // current local positions for a pose new to this instance.
    glm::vec4 lower, upper;
    glm::uvec4 identity; // slot, generation, mesh, state (0 retired, 1 visible, 2 hidden)
    bool visible() const { return identity.w==1; }
    // A flat object can still contain triangles. The classification never
    // writes to the independent visibility flag supplied by the scene.
    bool projected() const { return normal[3].w!=1; }
    bool hasInverse() const { return normal[3].w>0; }
    bool hasArea() const { return normal[3].w>=0; }
};
static_assert(sizeof(InstanceData) == 240 && offsetof(InstanceData, identity) == 224);

// Opaque game-side identity. An object can publish several independent
// parts. The application defines the meaning and persistence of both.
struct InstanceKey {
    uint64_t object{}, part{};
    auto operator<=>(const InstanceKey&) const = default;
};

struct InstanceInput {
    InstanceKey key;
    uint32_t mesh{};
    glm::mat4 world{1};
    std::span<const uint32_t> materials; // One binding per primitive of this mesh
    bool visible = true;
};

struct ExtractionStats {
    uint32_t added{}, removed{}, replaced{}, unchanged{};
    uint32_t transformed{}, rebound{}, visibilityChanged{}; // May overlap for a retained instance
};

// Material bindings and mesh topology have a fixed layout. Instances
// hold one material index per primitive. Only the reserved tail of the
// material table accepts per-controller numeric property updates.
class RenderScene {
public:
    RenderScene(std::vector<MeshAsset> meshes, std::vector<MeshPrimitive> primitives,
                std::vector<SceneMaterial> materials, std::shared_ptr<const DeformationLayout> shapes = {},
                GeometryKey library = {},std::vector<MaterialPose> initialProperties = {});
    ~RenderScene();
    RenderScene(const RenderScene&) = delete;
    RenderScene& operator=(const RenderScene&) = delete;

    InstanceHandle add(uint32_t mesh, const glm::mat4& world, std::span<const uint32_t> bindings);
    InstanceHandle duplicate(InstanceHandle source, const glm::mat4& world);
    void remove(InstanceHandle id);

    // Synchronize the complete set of game-owned instances. The input
    // order is irrelevant. Missing keys retire, changing a mesh replaces
    // its handle, and manual add/duplicate instances stay independent.
    // Borrow inputs only for this call. Failed validation publishes nothing.
    ExtractionStats extract(std::span<const InstanceInput> snapshot, WorkBatch* workers = nullptr);
    // Apply just the specified transform/visibility changes to the last
    // keyed snapshot. Ordinals in the key-sorted input must be strictly
    // increasing. Only those entries are read. Check the revision and
    // all modified bindings before publishing any change.
    ExtractionStats updateMotion(std::span<const InstanceInput> ordered, std::span<const uint32_t> modified,
                                 uint64_t expectedRevision);
    std::optional<InstanceHandle> find(InstanceKey key) const;
    std::optional<InstanceKey> key(InstanceHandle handle) const;
    std::optional<InstanceKey> pickedKey(const PickResult& pick) const;
    std::span<const uint32_t> materialBindings(InstanceHandle handle) const;

    // Updates one primitive on all instances that reference it. Positions
    // are mesh-local. Supply a complete span in the original vertex order.
    // Validate all sections and world bounds, then publish one revision.
    // The optional batch measures sections in parallel and stays caller-owned.
    void setPose(std::span<const PoseUpdate> edits, WorkBatch* workers = nullptr);
    void setPose(std::span<const PoseUpdate> edits, PoseWorkspace& storage, WorkBatch* workers = nullptr);
    void setDeformation(uint32_t primitive, std::span<const DeformedVertex> vertices);
    void setSkin(uint32_t primitive, std::span<const SkinTransform> palette);
    void resetDeformation(uint32_t primitive);
    const DeformationLayout* deformation() const { return shapes.get(); }
    // Requesting a full CPU pose materializes any pending skin changes.
    std::span<const Vertex> posedVertices() const;
    // Section-local positions for consumers such as authored lights.
    // Other skinned primitives can remain GPU-only until requested.
    std::span<const Vertex> posedSection(uint32_t primitive) const;
    std::span<const Vertex> directPose(uint32_t primitive) const;
    MorphAttributes morphAttributes(uint32_t primitive) const;
    // Retains even unused joints. Changing just those advances revision()
    // without advancing the geometry or lighting revisions.
    std::span<const SkinTransform> jointTransforms() const { return palette; }
    std::span<const glm::dmat3> jointBases() const { return orientation; }
    std::span<const MeshChange> meshChanges() const { return meshMotion; }
    // Bounds and vertices include hidden and uninstantiated meshes.
    // Only batches that affect at least one visible instance advance
    // both the world revision and the visible pose counter.
    uint64_t deformationRevision() const { return deformationVersion; }
    uint64_t visibleDeformationRevision() const { return visibleDeformationVersion; }
    uint64_t poseRevision(uint32_t primitive) const { return shapes ? primitiveMotion.at(primitive) : 0; }
    void setTransform(InstanceHandle id, const glm::mat4& world);
    // Retain the handle and geometry. Showing a previously hidden instance
    // starts with its current pose as the motion history.
    void setVisible(InstanceHandle id, bool visible);
    void setMaterial(InstanceHandle id, uint32_t primitive, uint32_t material);
    bool contains(InstanceHandle id) const;
    const InstanceData& instance(InstanceHandle id) const;

    uint64_t id() const { return sceneId; }
    const GeometryKey& geometryKey() const { return library; }
    uint64_t revision() const { return version; }
    // Tracks the inputs to scene extraction, including parked transforms
    // but excluding history uploads and per-vertex animation.
    uint64_t instanceRevision() const { return instanceVersion; }
    uint64_t topologyRevision() const { return topologyVersion; }
    // Hiding a packet keeps its index but invalidates prior coverage.
    uint64_t visibilityRevision() const { return visibilityVersion; }
    // Changes on transport edits, never on a history-only upload.
    uint64_t worldRevision() const { return worldVersion; }
    uint64_t lastWorldRevision() const { return submittedWorld; }
    // Can the opaque motion buffer describe all geometry edits since
    // submitted()? The camera must also have seen that same submission.
    bool motionHistoryValid() const {
        return submittedTopology==topologyVersion && visibilityVersion<=submittedWorld && !overlayCount;
    }
    // Conservative world bounds of the old and new blended coverage.
    // Every camera in the submission projects these independently.
    std::span<const Bounds> overlayMotion() const { return {movedOverlays.data(),overlayCount}; }
    const MeshAsset& meshAsset(uint32_t index) const { return meshes.at(index); }
    const MeshPrimitive& primitive(uint32_t index) const { return primitives.at(index); }
    // Changes to visible emitter membership, materials, transforms or poses.
    uint64_t emissionRevision() const { return emissionVersion; }
    // Optional source for emissive materials. Ordinary application
    // lighting and manually bound mesh lights keep the original path.
    void setMaterialLights(std::unique_ptr<MaterialLights> lights);
    MaterialLights* materialLights() { return emission.get(); }
    uint64_t shadowRevision() const { return shadowVersion; }
    std::span<const InstanceData> records() const { return data; }
    std::span<const SceneMaterial> materials() const { return table; }
    std::span<const MaterialPose> materialPoses() const { return properties; }
    uint32_t materialPoseStride() const { return propertyRows; }
    uint64_t materialRevision() const { return materialVersion; }
    bool sampleMaterials(std::span<const MaterialPose> samples);
    std::span<const Draw> draws();
    uint64_t recordRevision(size_t slot) const { return slots.at(slot).revision; }
    // Advance history only once the queue has accepted the current snapshot.
    void submitted();

private:
    struct Slot {
        std::vector<uint32_t> bindings;
        uint64_t revision{}, created{};
        bool moved{};
        uint32_t source = UINT32_MAX;
        uint32_t firstPacket{};
        uint64_t visibilityStamp{};
    };
    struct Binding { InstanceKey key; uint32_t slot; };
    InstanceHandle attach(uint32_t mesh, InstanceData record, std::vector<uint32_t> materials);
    void retire(uint32_t slot);
    // A worker writes compact derived data for changed transforms only.
    // The full matrices stay in the immutable input until publication.
    struct Placement { glm::mat4 normal; Bounds bounds; };
    struct MotionEdit { uint32_t ordinal; std::optional<Placement> placement; };
    struct MotionBatch {
        std::vector<MotionEdit> changes;
        bool structural{};
        uint32_t transforms{}, toggles{};
    };
    std::span<const Vertex> materialize(const DeformationLayout::Section& part) const;
    void submitPose(std::span<const PoseUpdate> edits, PoseWorkspace::Data& storage, WorkBatch* workers);
    void showInstance(uint32_t slot, bool visible) noexcept;
    void moveInstance(uint32_t slot, const glm::mat4& world, const Placement& placement);
    static Placement place(const glm::mat4& world, Bounds local);
    std::optional<ExtractionStats> moveSnapshot(std::span<const InstanceInput> snapshot, WorkBatch* workers,
                                                std::span<const uint32_t> modified = {});
    void checkBindings(uint32_t mesh, std::span<const uint32_t> materials) const;
    void require(InstanceHandle id) const;
    static InstanceData transformInstance(const glm::mat4& world, Bounds local);
    bool castsShadow(uint32_t slot) const;
    bool emits(uint32_t slot) const;
    bool blended(uint32_t slot) const;
    void includeOverlay(const InstanceData& record) noexcept;
    std::unique_ptr<MaterialLights> emission;
    uint64_t sceneId;
    GeometryKey library;
    uint64_t instanceVersion{}, visibilityVersion{}, submittedTopology{};
    // Keep distinct endpoints for per-camera culling. Bound both the
    // storage and the projection cost during large animation updates.
    std::array<Bounds,16> movedOverlays{};
    size_t overlayCount{};
    uint64_t version{}, submittedVersion{}, submittedWorld{}, shadowVersion{}, topologyVersion{}, worldVersion{}, emissionVersion{};
    std::vector<MeshAsset> meshes;
    std::vector<MeshPrimitive> primitives;
    std::vector<SceneMaterial> table;
    std::vector<MaterialPose> properties;
    uint64_t materialVersion{};
    uint32_t propertyRows{};
    std::shared_ptr<const DeformationLayout> shapes;
    mutable std::vector<Vertex> posed;
    DeformationLayout::Attributes attributes;
    struct SectionState { mutable bool pendingSkin{}; bool reflected{}; };
    std::vector<SectionState> sectionState;
    mutable uint32_t pendingSkins{};
    std::vector<SkinTransform> palette;
    std::vector<glm::dmat3> orientation;
    std::vector<MeshChange> meshMotion;
    std::vector<uint64_t> primitiveMotion;
    uint64_t deformationVersion{}, visibleDeformationVersion{};
    std::vector<Slot> slots;
    std::vector<MotionBatch> motionBatches;
    std::vector<Binding> indexed; // Sorted by key, independent of GPU slot order
    std::vector<InstanceData> data;
    std::vector<uint32_t> freeSlots, moving;
    std::vector<Draw> packets;
    std::vector<uint32_t> packetByPrimitive;
    bool topologyChanged = true;
};

} // namespace cosmic
