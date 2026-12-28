#pragma once

#include <Assets/Mesh.hpp>
#include <Scene/Json.h>

#include <array>
#include <bit>
#include <filesystem>
#include <functional>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace cosmic::authoring {

// The interchange document is ordinary glTF. It is staged on the target
// volume and published as a new directory only after all streams close.
class SourceDocument final {
    using Val=yyjson_mut_val;
    std::unique_ptr<yyjson_mut_doc,decltype(&yyjson_mut_doc_free)> storage;
    const std::filesystem::path target;
    std::filesystem::path folder;
    std::ofstream binary;
    uint64_t bytes{};
    Val *accessors{},*views{},*textures{},*images{},*buffers{},*samplers{};
    Val *used{},*requiredList{};
    std::set<std::string> usedNames,requiredNames;
    std::vector<const char*> codecs;
    bool published{};
public:
    yyjson_mut_doc* const doc;
    Val *root{},*meshes{},*materials{},*nodes{},*roots{};
    explicit SourceDocument(const std::filesystem::path& destination,std::string_view generator="Cosmic");
    ~SourceDocument();
    Val* object(Val* parent,const char* key=nullptr) const;
    Val* array(Val* parent,const char* key) const;
    void text(Val* parent,const char* key,std::string_view value) const;
    void number(Val* parent,const char* key,uint64_t value) const;
    void scalar(Val* parent,const char* key,double value) const;
    void floats(Val* parent,const char* key,std::span<const float> values) const;
    void index(Val* list,uint64_t value) const;
    void bind(Val* parent,const char* key,uint32_t texture) const;
    void extension(const char* name,bool required=false);
    uint32_t image(std::span<const uint8_t> data,std::string_view extension);
    uint32_t png(std::span<const uint8_t> data,uint32_t width,uint32_t height);
    uint32_t png(std::span<const uint16_t> data,uint32_t width,uint32_t height);
    // A texture is a sampler view of an image. Several views can refer
    // to the same encoded source, including its authored mip levels.
    uint32_t bindTexture(uint32_t imageIndex,bool clampU=false,bool clampV=false);
    struct Maps { uint32_t color,metalRough,normal; };
    Maps standardMaps(std::span<const uint8_t> color,uint32_t colorSide,
                      std::span<const uint8_t> surface,uint32_t surfaceSide);
    uint32_t timeline(std::span<const float> times);
    uint32_t bufferView(std::span<const std::byte> data);
    // Choose sparse or dense storage without changing any source component.
    uint32_t displacement(uint32_t count,std::span<const uint32_t> indices,std::span<const glm::vec3> values);
    uint32_t accessor(std::span<const std::byte> data,uint32_t count,const char* type,uint32_t component,
                      const glm::vec3* lower=nullptr,const glm::vec3* upper=nullptr);
    Val* primitive(Val* primitives,std::span<const Vertex> vertices,std::span<const uint32_t> indices,
                   uint32_t material,MeshTopology topology=MeshTopology::Triangles,bool hasUV=true);
    void publish(const std::function<void(const std::filesystem::path&)>& finish={});
};

void gallerySource(const std::filesystem::path& destination);
struct CacheOptions {
    uint32_t textureSize=1024,workers=4;
    float chartDensity{},emitterNits=1000,decalOpacity=1;
};
void convertCache(const std::filesystem::path& input,const std::filesystem::path& destination,const CacheOptions& options);
enum class ModelFormat { Fbx, Obj };
void convertInterchange(ModelFormat format,const std::filesystem::path& input,const std::filesystem::path& destination,
                uint32_t textureSize,bool approximate);

} // namespace cosmic::authoring
