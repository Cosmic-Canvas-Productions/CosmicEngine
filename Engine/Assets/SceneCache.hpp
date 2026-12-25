#pragma once

#include <Assets/Mesh.hpp>
#include <Assets/Material.hpp>
#include <array>
#include <cstddef>
#include <type_traits>

namespace cosmic::cache {

// Local build product. Increment the version when changing layout or packing.
constexpr std::array<char, 8> signature{'C','O','S','M','I','C',4,0};
constexpr uint32_t colorSize = 2048;
constexpr uint32_t surfaceSize = 1024;
constexpr size_t colorBytes = size_t(colorSize) * colorSize * 4;
constexpr size_t surfaceBytes = size_t(surfaceSize) * surfaceSize * 4;

struct Header {
    std::array<char, 8> magic = signature;
    uint32_t vertices{}, indices{}, materials{};
    uint32_t meshes{}, primitives{}, instances{}, bindings{};
};

using Surface = MaterialKind;

struct Instance {
    glm::mat4 world;
    uint32_t mesh{}, firstBinding{}, sourceId{};
    std::array<char, 96> name{};
};

inline uint64_t fileSize(const Header& h) {
    return sizeof(Header) + uint64_t(h.materials) * (sizeof(Surface) + colorBytes + surfaceBytes)
        + uint64_t(h.meshes) * sizeof(MeshAsset) + uint64_t(h.primitives) * sizeof(MeshPrimitive)
        + uint64_t(h.instances) * sizeof(Instance) + uint64_t(h.bindings) * sizeof(uint32_t)
        + uint64_t(h.vertices) * sizeof(Vertex) + uint64_t(h.indices) * sizeof(uint32_t);
}

static_assert(sizeof(Vertex) == 40 && std::is_trivially_copyable_v<Vertex>);
static_assert(sizeof(MeshAsset) == 40 && sizeof(MeshPrimitive) == 40 && sizeof(Header) == 36);
static_assert(sizeof(Instance) == 172 && std::is_trivially_copyable_v<Instance>);

} // namespace cosmic::cache
