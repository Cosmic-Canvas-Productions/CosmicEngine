#pragma once

#include <glm/glm.hpp>
#include <cstdint>

namespace cosmic {

// Four contiguous streams in the cooked scene. Mesh ranges index absolute
// vertex numbers, allowing raster draws and ray builds to share the same data.
struct Vertex {
    glm::vec3 position;
    glm::vec3 normal;
    glm::vec2 uv{};
    glm::vec2 uv1{};
};

struct MeshRange {
    uint32_t firstIndex;
    uint32_t indexCount;
};

struct Bounds {
    glm::vec3 lower, upper;
};

struct MeshAsset {
    Bounds bounds;
    uint32_t sourceId{}, firstPrimitive{}, primitiveCount{}, uvChannels{};
};

struct MeshPrimitive {
    MeshRange range;
    Bounds bounds;
    uint32_t materialSlot{};
};

} // namespace cosmic
