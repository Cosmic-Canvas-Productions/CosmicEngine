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

// The cooked stream stores point, segment or triangle lists. A line
// strip or loop is expanded into a segment list, preserving every
// endpoint and edge in source order. The absence of normals on a
// non-surface primitive selects glTF's unlit color + emission rule.
enum class MeshTopology : uint32_t { Triangles, Lines, Points, UnlitLines, UnlitPoints };

constexpr uint32_t elementWidth(MeshTopology mode) noexcept {
    switch (mode) {
    case MeshTopology::Triangles: return 3;
    case MeshTopology::Lines:
    case MeshTopology::UnlitLines: return 2;
    case MeshTopology::Points:
    case MeshTopology::UnlitPoints: return 1;
    default: return 0;
    }
}

constexpr bool validElements(MeshTopology mode,uint32_t count) noexcept {
    const auto width=elementWidth(mode);
    return width && count && count%width==0;
}

constexpr bool unlitElements(MeshTopology mode) noexcept {
    return mode==MeshTopology::UnlitLines || mode==MeshTopology::UnlitPoints;
}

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
    MeshTopology topology{};
};

} // namespace cosmic
