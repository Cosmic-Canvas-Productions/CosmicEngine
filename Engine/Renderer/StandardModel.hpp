#pragma once

#include <Renderer/Standard.hpp>
#include <Assets/SurfaceAtlas.hpp>

namespace cosmic::standard {

// Local vertex indices, in primitive order. Each section selects a
// contiguous range of indices and gets its own material binding. Omit
// sections for a single binding covering the entire mesh.
struct MeshSource {
    std::span<const Vertex> vertices;
    std::span<const uint32_t> indices;
    std::span<const MeshRange> sections{};
    // Optional mesh-local charts at the requested density. Provide for
    // all meshes or leave empty throughout to bake during construction.
    const SurfaceAtlas* charts{};
    std::span<const glm::vec4> colors{};
    float chartDensity{}; // Explicit mesh-local rate for world-scaled imports. Zero inherits the model rate.
    std::span<const glm::vec4> tangents{};
    std::span<const glm::vec2> additionalUV{};
    std::span<const MeshTopology> topologies{}; // Empty selects triangle lists throughout.
};

struct TextureLayer {
    TextureArray color;
    TextureArray surface;
    TextureArray lighting{};
    TextureArray reflectance{};
};

// A library with a retained detail source can generate its resident mips
// directly into the upload, without a second full-size copy.
struct TexturePlan {
    uint32_t residentSide{};
    std::shared_ptr<const TextureSource> source{};
    std::shared_ptr<const NativeTextures> native{};
};

// A small project can construct this directly from its mesh and texture
// sources. IDs for meshes, layers and materials follow input order. Large
// cooked worlds can supply Geometry and RenderScene directly instead.
class Model final {
public:
    struct BackgroundOnly {};
    explicit Model(BackgroundOnly);

    // The constructor copies all inputs. Set density to zero to omit GI
    // charts, or use texels per meter in local mesh space.
    Model(std::span<const MeshSource> meshes, std::span<const TextureLayer> layers,
          std::span<const SceneMaterial> materials, float density = 16, std::stop_token stop = {},
          TexturePlan textures = {});

    // Independent instance lifetimes over identical immutable resources.
    // The model must stay alive until the Renderer constructor returns.
    std::unique_ptr<RenderScene> createScene(std::shared_ptr<const DeformationLayout> layout={}) const;
    std::unique_ptr<RenderScene> createScene(std::shared_ptr<const DeformationLayout> layout,
                                             std::vector<MaterialPose> initialProperties) const;
    std::span<const MeshAsset> meshAssets() const noexcept { return meshes; }
    std::span<const MeshPrimitive> sections() const noexcept { return primitives; }
    Geometry geometry(const Environment* sky = nullptr) const &;
    Geometry geometry(const Environment* sky = nullptr) const && = delete;
    const MeshAsset& mesh(uint32_t id) const { return meshes.at(id); }
    const MeshPrimitive& primitive(uint32_t id) const { return primitives.at(id); }

private:
    GeometryKey library = std::make_shared<const GeometryIdentity>();
    std::vector<Vertex> vertices;
    std::vector<VertexColorRange> vertexColorRanges;
    std::vector<glm::vec4> vertexColors, vertexTangents;
    std::vector<VertexColorRange> tangentRanges;
    std::vector<VertexUVRange> uvRanges;
    std::vector<glm::vec2> additionalUV;
    std::vector<uint32_t> indices;
    std::vector<MeshAsset> meshes;
    std::vector<MeshPrimitive> primitives;
    std::vector<SceneMaterial> materials;
    std::vector<uint8_t> color, surface, lighting;
    uint32_t colorSize{}, surfaceSize{}, lightingSize{};
    std::shared_ptr<const TextureSource> detail;
    std::shared_ptr<const NativeTextures> native;
    SurfaceAtlas atlas;
    bool opaqueOnly{}, thinSheets{}, angularEmitters{};
};
} // namespace cosmic::standard
