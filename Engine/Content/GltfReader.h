#pragma once

#include "Detail.h"

namespace cosmic::content::detail {

std::string checkedJson(Bytes input);

// Resolves views on demand. A selected mesh can be cooked without loading
// unrelated image files, mesh buffers or the rest of the scene hierarchy.
struct Gltf {
    Gltf(Files& files, const std::string& path);
    Gltf(const Gltf&) = delete;
    Gltf& operator=(const Gltf&) = delete;

    const cgltf_data& data() const { return *model; }
    Bytes view(const cgltf_buffer_view& view, Provenance& origin);
    Image image(const cgltf_texture_view& texture, Provenance& origin);
    Files& files;
    const std::string& path;
    uint32_t file;

private:
    struct Buffer {
        Blob owner;
        Bytes data;
        uint32_t file{};
    };
    Blob source;
    std::string json;
    Bytes bin;
    size_t parserBytes{};
    std::unique_ptr<cgltf_data,decltype(&cgltf_free)> model{nullptr,cgltf_free};
    std::vector<Buffer> buffers;
};

struct Part {
    const cgltf_primitive* primitive{};
    bool textured{};
};
struct SkinDecode;
Mesh geometry(Builder& output, Gltf& scene, const Selection& selection, std::span<const Part> parts,
              SkinDecode* skin = nullptr);
std::vector<uint8_t> sceneNodes(const Gltf& gltf, const SourceSelection& options);
Source discover(const Gltf& gltf, const SourceSelection& options, std::span<const uint8_t> active,
                const cgltf_mesh* only = nullptr, bool withScenery = false);
scene::Document placement(const Gltf& gltf, const Source& source, std::stop_token stop);
void compile(Builder& builder, Gltf& gltf, const Source& source, scene::Document* scene = nullptr,
             std::span<const uint8_t> active = {}, SkinDecode* skin = nullptr);

} // namespace cosmic::content::detail
