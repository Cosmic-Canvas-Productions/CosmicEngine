#pragma once

#include <Content/Library.hpp>
#include <Content/MotionView.hpp>
#include <Content/TexturePolicy.hpp>
#include <Renderer/StandardModel.hpp>
#include <Scene/Publication.hpp>

namespace cosmic::content {
class SceneAssets;

struct PublishedModel {
    LibraryPtr assets;
    std::unique_ptr<RenderScene> target;
    std::unique_ptr<scene::Publication> publication;
    std::unique_ptr<MotionView> motion;
    ExtractionStats publish(const scene::Session& scene,WorkBatch* workers=nullptr) {
        const auto stats=publication->publish(scene,*target,workers);
        if (motion) motion->sample(scene,*publication,*target,workers);
        return stats;
    }
};

// The library and renderer arrays are in persistent ID order. Keep the
// publication, renderer target and uploaded streams together until commit.
struct ModelUpload {
    std::unique_ptr<standard::Model> model;
    PublishedModel bound;

    std::shared_ptr<const DeformationLayout> layout;
    cosmic::Geometry geometry() const & {
        auto result=model->geometry();
        result.deformation=layout;
        return result;
    }
    void build(LibraryPtr library,std::stop_token stop={},MotionView::Slots plan={},TexturePolicy textures={});
    void build(const SceneAssets& selection,std::stop_token stop={},MotionView::Slots plan={},TexturePolicy textures={});
    // A compatible edit may have no changed pixels. The layer spans
    // borrow from 'after' and must be submitted before it is released.
    enum class Change { Layout, Geometry, Layers };
    static Change compare(const Library& before, const Library& after, std::vector<TexturePatch>& patches,
                          TexturePolicy textures={});
    static Change compare(const SceneAssets& before,const SceneAssets& after,std::vector<TexturePatch>& patches,
                          TexturePolicy textures={});
    // Rigid streams precede the relocated skin slots for a character.
    static void attachLights(RenderScene& target,std::span<const Mesh> meshes,
                             std::span<const Material> materials,std::span<const uint32_t> order={},
                             std::span<const uint32_t> animated={});
    // The full-resolution CPU pages stay owned by the source while the
    // renderer needs them. Count only the resident copy in staging.
    static uint64_t savedBytes(std::span<const Material> materials,uint32_t side,TexturePolicy textures,
                               std::span<const NativeTextures::Motion> motion={}) noexcept;
    static standard::TexturePlan texturePlan(std::span<const Material> materials,uint32_t side,TexturePolicy textures,
                                             std::span<const NativeTextures::Motion> motion={});
    // Append texture streams and material bindings in persistent ID order.
    static void appendMaterials(std::span<const Material> materials,uint32_t side,
        std::vector<standard::TextureLayer>& layers,std::vector<SceneMaterial>& table);
};

} // namespace cosmic::content
