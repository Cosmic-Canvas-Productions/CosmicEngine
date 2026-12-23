#pragma once

#include <Content/Library.hpp>
#include <Renderer/StandardModel.hpp>
#include <Scene/Publication.hpp>

namespace cosmic::content {

struct PublishedModel {
    LibraryPtr assets;
    std::unique_ptr<RenderScene> target;
    std::unique_ptr<scene::Publication> publication;
};

// The library and renderer arrays are in persistent ID order. Keep the
// publication, renderer target and uploaded streams together until commit.
struct ModelUpload {
    std::unique_ptr<standard::Model> model;
    PublishedModel bound;

    void build(LibraryPtr library, std::stop_token stop = {});
    // Rigid streams precede the relocated skin slots for a character.
    static void attachLights(RenderScene& target,std::span<const Mesh> meshes,
                             std::span<const Material> materials,uint32_t skinSlots=0);
    // Append texture streams and material bindings in persistent ID order.
    static void appendMaterials(std::span<const Material> materials,uint32_t side,
        std::vector<standard::TextureLayer>& layers,std::vector<SceneMaterial>& table);
};

} // namespace cosmic::content
