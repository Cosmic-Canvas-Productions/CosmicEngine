#pragma once

#include <stop_token>

#include <Renderer/RenderScene.hpp>
#include <Assets/SurfaceAtlas.hpp>
#include <array>
#include <span>
#include <vector>

namespace cosmic::cards {

inline constexpr uint32_t groupSize = 64;

// Count materialized receivers, including independent copies and both
// faces of a sheet. The immutable chart and sparse page table are shared.
inline constexpr uint32_t surfaceBytes = 32, lightingBytes = 16, maskBytes = 4, stationaryBytes = 16;
// Standalone draw lists without a material table must conservatively
// treat every masked draw as a possible cutout.
uint32_t surfaceCount(std::span<const SurfaceAtlas::Range> ranges, const Draw& draw,
                      std::span<const SceneMaterial> materials = {});

// Fixed samples consume one bit per lamp, plus the sun and a veto bit.
bool replayLights(const Lighting& lights);

struct Reservation {
    uint64_t requested{};
    uint32_t capacity{}, linkOffset{}, stationaryOffset{};
    // Last priority after both resident texels and occlusion links.
    uint32_t replayOffset(uint64_t budget, uint32_t maxRange) const;
};
Reservation reserve(std::span<const SurfaceAtlas::Range> ranges, std::span<const Draw> draws,
                    uint32_t current, uint64_t budget, uint32_t maxRange, bool links, bool stationary = false,
                    std::span<const SceneMaterial> materials = {});

// Conservative envelope of every beam from a receiver box. For the sun
// the far box is a translation and expansion of the receiver. Local lights
// have fixed world-space endpoints and finite ranges.
struct Beam {
    Beam(Bounds blocker, Bounds endpoint, glm::vec3 center, float range, bool directional, uint32_t bit = 0);
    uint32_t sourceBit() const { return bit; }
    std::array<glm::uvec4,4> planes() const;
    bool affects(Bounds receiver) const;
private:
    glm::vec4 lower, upper, inverseA, inverseB;
    glm::vec3 center{};
    float range{};
    bool directional{};
    uint32_t bit{};
};
std::vector<Beam> influences(std::span<const Bounds> occluders, const Lighting& lighting);

// A sphere source can emit towards every receiver in range. For a
// spotlight keep the cone swept by the finite radius of the source.
struct LightVolume {
    explicit LightVolume(const PointLight& source);
    bool affects(Bounds receiver) const;
private:
    glm::vec3 origin{}, axis{};
    float range{}, radius{}, sine{}, cosine{};
    bool directional{};
};

// Local pose comparisons cover transforms and shape changes. Material
// animation can change coverage or radiance with no geometric motion.
// Only queue submission advances the key of the captured field.
struct CaptureKey {
    uint64_t sceneId{}, topology{}, materials{};
    CaptureKey() = default;
    explicit CaptureKey(const RenderScene& scene)
        : sceneId(scene.id()), topology(scene.topologyRevision()), materials(scene.materialRevision()) {}
    bool sameBindings(const RenderScene& scene) const {
        return sceneId==scene.id() && topology==scene.topologyRevision();
    }
    bool canTrackPoses(const RenderScene& scene) const {
        return sameBindings(scene) && materials==scene.materialRevision();
    }
};

// Independent of the renderer's two in-flight mappings. Only an accepted
// submission advances the baseline for transform comparisons.
struct Pose {
    glm::mat4 world;
    Bounds box;
    MeshChange shape{};
    bool hidden{};
    // Stable for this instance until its material bindings change.
    bool affectsTransport{true};
    // The slot already received a dense resolve while other actors
    // kept moving. Advance only with the submitted pose snapshot.
    bool settled{};
};
struct Changes {
    // Zero for stationary slots, otherwise the maximum number of bounce
    // samples worth averaging at this rate of travel (1 discards history).
    std::vector<uint8_t> moved;
    std::vector<Beam> beams;
    // Same finite sweeps as projections, retained for whole-pose tests.
    std::vector<Beam> animated;
    std::vector<LightVolume> lights;
    bool local{};
    // Only deformable sections moved, by pose or instance transform.
    // All previously permanent blockers remain fixed.
    bool shapeOnly{};
    // With both kinds of movement, beams holds the rigid endpoints
    // and projections describes the deforming shadow casters.
    bool mixed{};
    // Deforming shadows may clip against a small array of signed slab
    // coefficients on the GPU. Headers are keyed by visibility mask bit.
    std::vector<glm::uvec4> projections;
    std::vector<Bounds> deformation;
};
// Static receivers near animated geometry keep full-rate bounces. The
// two header rows contain the world origin and inverse cell dimensions.
using MotionCells = std::array<glm::uvec4,2 + 32*32/4>;
MotionCells motionCells(std::span<const Bounds> deformation);
// Two world-to-cell rows followed by a 64x64 light-space depth bound.
using SunCells = std::array<glm::uvec4,2 + 64*64/4>;
SunCells sunCells(std::span<const Bounds> deformation, const Daylight& sun);
Changes compare(std::span<const Pose> previous, std::span<const InstanceData> current, const Lighting& lighting,
                std::span<const MeshChange> shapes = {});

// One conservative leaf per 32 spatial samples. Paired captures spend two
// invocations per sample, so the same tree supports both mesh layouts.
class Coverage {
public:
    void build(const SurfaceAtlas& atlas, std::span<const Vertex> vertices, std::span<const uint32_t> indices,
               std::stop_token cancel = {});
    static uint64_t requiredBytes(const SurfaceAtlas& atlas);
    uint64_t bytes() const noexcept { return trees.capacity()*sizeof(Tree)+nodes.capacity()*sizeof(Bounds); }
    // Returns unique indices of affected workgroups within this primitive.
    // Callers walking several primitives may reuse candidate capacity.
    // Keep scratch with the query, since coverage is shared by cameras.
    struct Scratch { std::vector<size_t> candidates; };
    void select(std::vector<uint32_t>& result, uint32_t primitive, const glm::mat4& world,
                bool paired, bool masked, std::span<const Beam> beams, Scratch* scratch = nullptr,
                bool refineOnGpu = false) const;
    void selectLights(std::vector<uint32_t>& result, uint32_t primitive, const glm::mat4& world,
                      bool paired, bool masked, std::span<const LightVolume> lights, Scratch* scratch = nullptr) const;
private:
    template<class Region>
    void visitRegions(std::vector<uint32_t>& result, uint32_t primitive, const glm::mat4& world,
                      bool paired, bool masked, std::span<const Region> regions, Scratch* scratch,
                      bool refineOnGpu = false) const;
    struct Tree {
        uint32_t first{}, leaves{}, count{};
        float padding{};
    };
    std::vector<Tree> trees;
    std::vector<Bounds> nodes;
};
} // namespace cosmic::cards
