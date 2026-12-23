#pragma once

#include <Renderer/Standard.hpp>
#include <Assets/SurfaceAtlas.hpp>

namespace cosmic::standard {

// Local vertex indices, in triangle order. Each section selects a
// contiguous range of indices and gets its own material binding. Omit
// sections for a single binding covering the entire mesh.
struct MeshSource {
    std::span<const Vertex> vertices;
    std::span<const uint32_t> indices;
    std::span<const MeshRange> sections{};
    // Optional mesh-local charts at the requested density. Provide for
    // all meshes or leave empty throughout to bake during construction.
    const SurfaceAtlas* charts{};
};

struct TextureLayer {
    TextureArray color;
    TextureArray surface;
};

// A small project can construct this directly from its mesh and texture
// sources. IDs for meshes, layers and materials follow input order. Large
// cooked worlds can supply Geometry and RenderScene directly instead.
class Model final {
public:
    // The constructor copies all inputs. Set density to zero to omit GI
    // charts, or use texels per meter in local mesh space.
    Model(std::span<const MeshSource> meshes, std::span<const TextureLayer> layers,
          std::span<const SceneMaterial> materials, float density = 16, std::stop_token stop = {});

    // Independent instance lifetimes over identical immutable resources.
    // The model must stay alive until the Renderer constructor returns.
    std::unique_ptr<RenderScene> createScene() const;
    Geometry geometry(const Environment* sky = nullptr) const &;
    Geometry geometry(const Environment* sky = nullptr) const && = delete;
    const MeshAsset& mesh(uint32_t id) const { return meshes.at(id); }
    const MeshPrimitive& primitive(uint32_t id) const { return primitives.at(id); }

private:
    GeometryKey library = std::make_shared<const GeometryIdentity>();
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<MeshAsset> meshes;
    std::vector<MeshPrimitive> primitives;
    std::vector<SceneMaterial> materials;
    std::vector<uint8_t> color, surface;
    uint32_t colorSize{}, surfaceSize{};
    SurfaceAtlas atlas;
    bool opaqueOnly{}, thinSheets{}, angularEmitters{};
};
} // namespace cosmic::standard
