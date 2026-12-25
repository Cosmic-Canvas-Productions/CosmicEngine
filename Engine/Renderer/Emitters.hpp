#pragma once

#include <Renderer/RenderScene.hpp>
#include <functional>
#include <unordered_map>

namespace cosmic {

// Check offsets and the directional partition without walking the triangle
// array. validateEmitter also checks the actual geometry and sampling PDF.
void validateEmitterRange(const EmitterRange& mesh, size_t triangleCount);
void validateEmitter(const PointLight& light, std::span<const LightTriangle> triangles);

// One-sided diffuse emitters. Each material on an instance can carry
// independent radiance and a texture. Manual lights may span an instance.
// The distribution covers world triangles, including nonuniform scales.
struct MeshLights {
    std::vector<PointLight> sources;
    std::vector<LightTriangle> triangles;
    std::vector<EmitterPaint> paint;
    uint64_t sceneId{}, revision{};

    void bind(Lighting& lighting) const {
        lighting.points = sources;
        lighting.triangles = triangles;
        lighting.emitterPaint = paint;
        lighting.emitterScene = sceneId;
        lighting.emitterRevision = revision;
    }
};

// Only emitting primitives need a resident CPU copy. Register any
// additional primitives that may be switched to emission at runtime.
class EmitterGeometry {
public:
    void add(uint32_t primitive, MeshRange range, std::span<const Vertex> vertices,
             std::span<const uint32_t> indices);
    // 'intensity' is total outward flux divided by 4 pi, in candela per
    // instance. Changing source size redistributes the same emitted power.
    MeshLights build(RenderScene& scene, glm::vec3 intensity, float range) const;

private:
    std::unordered_map<uint32_t,std::vector<glm::vec3>> local;
};


struct EmittingSection {
    std::span<const Vertex> vertices;
    std::span<const uint32_t> indices;
    std::span<const glm::vec4> colors{};
};

// A model can opt into mesh lights driven by its material table. Read
// immutable geometry only when a light changes. The callback owns its
// source and returns a mesh-local triangle list for a material slot.
class MaterialLights {
public:
    using Geometry = std::function<EmittingSection(uint32_t mesh,uint32_t section)>;
    // The mean radiance estimates flux for culling and distant probes.
    // Positive texture scales opt into per-hit color on camera and light samples.
    MaterialLights(std::vector<glm::vec3> radiance,Geometry source,std::vector<float> textureScales={});
    void bind(RenderScene& scene,Lighting& view);

private:
    Geometry geometry;
    std::vector<glm::vec3> colors;
    std::vector<float> scales;
    MeshLights cached;
    std::vector<PointLight> combined;
};

} // namespace cosmic
