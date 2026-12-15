#pragma once

#include <Assets/SceneCache.hpp>
#include <Renderer/RenderScene.hpp>

namespace sponza {

// Append ordinary geometry and texture layers to the imported sample before
// creating RenderScene. Both tracing backends consume the same indices.
struct DecorationScene {
    std::vector<cosmic::Vertex>& vertices;
    std::vector<uint32_t>& indices;
    std::vector<uint8_t>& paint;
    std::vector<uint8_t>& surface;
    std::vector<cosmic::MeshAsset>& meshes;
    std::vector<cosmic::MeshPrimitive>& primitives;
    std::vector<cosmic::SceneMaterial>& materials;
    std::vector<cosmic::cache::Instance>& nodes;
    std::vector<uint32_t>& bindings;
    // Streaming keeps the imported layers on disk. New procedural layers
    // are still built at full resolution and follow those logical indices.
    uint32_t firstLayer{};
    std::span<const uint64_t> metalWeights{};
};

} // namespace sponza
