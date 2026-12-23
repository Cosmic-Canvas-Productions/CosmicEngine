#pragma once

#include <Renderer/RenderScene.hpp>
#include <functional>
#include <unordered_map>

namespace cosmic {

// Check offsets and the directional partition without walking the triangle
// array. validateEmitter also checks the actual geometry and sampling PDF.
void validateEmitterRange(const EmitterRange& mesh, size_t triangleCount);
void validateEmitter(const PointLight& light, std::span<const LightTriangle> triangles);

// One-sided diffuse emitters. All emitting primitives of an instance form
// one source with a common radiance. The distribution is over the actual
// triangles after the world transform, including nonuniform scales.
struct MeshLights {
    std::vector<PointLight> sources;
    std::vector<LightTriangle> triangles;
    uint64_t sceneId{}, revision{};

    void bind(Lighting& lighting) const {
        lighting.points = sources;
        lighting.triangles = triangles;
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
};

// A model can opt into mesh lights driven by its material table. Read
// immutable geometry only when a light changes. The callback owns its
// source and returns a mesh-local triangle list for a material slot.
class MaterialLights {
public:
    using Geometry = std::function<EmittingSection(uint32_t mesh,uint32_t section)>;
    MaterialLights(std::vector<glm::vec3> radiance,Geometry source);
    void bind(RenderScene& scene,Lighting& view);

private:
    Geometry geometry;
    std::vector<glm::vec3> colors;
    MeshLights cached;
    std::vector<PointLight> combined;
};

} // namespace cosmic
