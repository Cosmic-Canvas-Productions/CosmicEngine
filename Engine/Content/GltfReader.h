#pragma once

#include "Detail.h"
#include "AnimationPointer.h"
#include <algorithm>
#include <set>

namespace cosmic::animation { class Rig; }

namespace cosmic::content::detail {

// Four components rounded independently to three decimal places have
// at most .001 Euclidean error, plus conversion to binary32.
inline constexpr double gltfQuaternionTolerance=.0010002;

using MeshAliases=std::unordered_map<std::string,std::vector<uint32_t>>;

// Required alternatives take precedence. Within each group prefer codecs
// with authored mip chains. Mirror this order in ModelInputs.
struct TextureCodec { const char* name; const char* mime; };
inline constexpr TextureCodec textureCodecs[]{
    {"KHR_texture_basisu","image/ktx2"},
    {"MSFT_texture_dds","image/vnd-ms.dds"},
    {"EXT_texture_webp","image/webp"}
};
inline bool textureExtension(std::string_view name) {
    return std::ranges::any_of(textureCodecs,[&](const auto& codec){return name==codec.name;});
}

struct SourceBindings {
    struct Curve { uint32_t clip,channel,view; bool transform,parameter{}; };
    std::vector<std::string> meshes, materials;
    MeshAliases aliases;
    // Alternate identifiers for declarations first seen in tied, visually
    // identical slots. They remain resolvable when just one finish is edited.
    std::vector<std::string> materialSlots;
    std::vector<std::string> priorMaterialSlots; // Legacy global variant ordinals.
    std::vector<std::string> namedMaterialSlots; // Legacy primitive ordinals.
    std::vector<std::string> materialGroups,materialDeclarations;
    struct SlotSet { size_t count{}; std::vector<std::string> keys; };
    std::vector<SlotSet> primitiveSlots;
    std::vector<std::vector<uint32_t>> dracoIds;
    struct CodecImage { uint32_t image; const char* mime; };
    using CodecImages=std::unordered_map<size_t,CodecImage>;
    CodecImages codecImages;
    std::vector<Curve> curves;
    std::vector<AnimationPointer> pointers;
    // Keep distinct authored edges even when cgltf rounds both to one float.
    std::vector<glm::dvec2> lightCones;
    std::vector<std::pair<uint32_t,uint32_t>> projections; // node and source material
    std::vector<uint8_t> nodeFlags;
    uint8_t restrictions(size_t node) const { return nodeFlags.empty() ? 0 : nodeFlags.at(node); }
    std::vector<std::pair<uint32_t,uint32_t>> morphNormals;
    struct DualBinding { uint32_t mesh,primitive,view; };
    std::vector<DualBinding> dualWeights,orderedWeights;
    std::vector<std::pair<uint32_t,uint32_t>> dualBinds,associateBinds;
    std::vector<std::pair<uint32_t,uint32_t>> dualRest;
};

struct DecodedPrimitive {
    cgltf_accessor indices{};
    std::unordered_map<const cgltf_accessor*,std::vector<uint8_t>> values;
    Bytes stream(const cgltf_accessor& key) const {
        const auto row=values.find(&key);
        return row==values.end() ? Bytes{} : Bytes(row->second);
    }
};
struct BindingHistory {
    std::span<const Selection> materials{};
    // Optional inspection rows for managed dependency discovery.
    std::span<const char> encoded{};
};
SourceBindings sourceBindings(yyjson_val* root,BindingHistory previous);
// JSON metadata and encoded resources have different memory budgets.
// Preserve the parsed data strings by table index without duplicating
// them in the canonical JSON and the second parser.
struct EmbeddedUris {
    std::unordered_map<size_t,std::string> images,buffers;
};
std::string checkedJson(Bytes input, SourceBindings& bindings, EmbeddedUris* resources=nullptr,
                        BindingHistory previous={});

// Resolves views on demand. A selected mesh can be cooked without loading
// unrelated image files, mesh buffers or the rest of the scene hierarchy.
struct Gltf {
    Gltf(Files& files, const std::string& path,std::span<const Selection> materials={});
    Gltf(const Gltf&) = delete;
    Gltf& operator=(const Gltf&) = delete;

    const cgltf_data& data() const { return *model; }
    uint32_t morphWidth(const cgltf_mesh* mesh) const noexcept {
        return mesh ? morphWidths[mesh-model->meshes] : 0;
    }
    const AnimationPointer* pointer(const cgltf_animation_channel& channel) const noexcept {
        const auto found=pointerTargets.find(&channel);
        return found==pointerTargets.end() ? nullptr : found->second;
    }
    const cgltf_buffer_view* animationCurves(const cgltf_animation_channel& channel) const noexcept {
        const auto found=curveViews.find(&channel);
        return found==curveViews.end() ? nullptr : found->second;
    }
    const cgltf_buffer_view* morphNormals(const cgltf_mesh& mesh) const noexcept {
        const auto found=normalViews.find(&mesh);
        return found==normalViews.end() ? nullptr : found->second;
    }
    const cgltf_buffer_view* orderedWeights(const cgltf_primitive& p) const noexcept {
        const auto found=orderedViews.find(&p);
        return found==orderedViews.end() ? nullptr : found->second;
    }
    const cgltf_buffer_view* dualWeights(const cgltf_primitive& p) const noexcept {
        const auto found=dualViews.find(&p);
        return found==dualViews.end() ? nullptr : found->second;
    }
    const cgltf_buffer_view* associateBind(const cgltf_skin& skin) const noexcept {
        const auto found=associateViews.find(&skin);
        return found==associateViews.end() ? nullptr : found->second;
    }
    const cgltf_buffer_view* dualBind(const cgltf_skin& skin) const noexcept {
        const auto found=bindViews.find(&skin);
        return found==bindViews.end() ? nullptr : found->second;
    }
    const cgltf_buffer_view* dualLocal(const cgltf_node& node) const noexcept {
        const auto found=restViews.find(&node);
        return found==restViews.end() ? nullptr : found->second;
    }
    Bytes view(const cgltf_buffer_view& view, Provenance& origin);
    std::unique_ptr<DecodedPrimitive> compressed(const cgltf_primitive& part, Provenance& origin);
    Image image(const cgltf_texture_view& texture, Provenance& origin);
    Image image(const cgltf_image& input, Provenance& origin);
    void recordDependencies(Source& target) const;
    Files& files;
    const std::string& path;
    uint32_t file;
    bool quantized{}, usedMeshoptFallback{}, redundantStride{}, roundedRotation{};
    SourceBindings bindings;
    // All placements of one animated camera or lamp share this list.
    std::vector<std::vector<cgltf_node*>> targetNodes;
    // Material-local coordinate streams must not be baked into
    // vertices if the source can change their sampling transform.
    std::vector<uint8_t> animatedCoordinates;
    std::vector<uint32_t> morphWidths;

private:
    Bytes buffer(const cgltf_buffer& input, Provenance& origin);
    Bytes compressed(const cgltf_buffer_view& view, Provenance& origin);
    std::unordered_map<const cgltf_buffer_view*,std::vector<uint8_t>> expandedViews;
    std::unordered_map<const cgltf_primitive*,std::vector<uint32_t>> dracoAttributes;
    std::unordered_map<const cgltf_animation_channel*,const cgltf_buffer_view*> curveViews;
    std::unordered_map<const cgltf_animation_channel*,const AnimationPointer*> pointerTargets;
    std::unordered_map<const cgltf_mesh*,const cgltf_buffer_view*> normalViews;
    std::unordered_map<const cgltf_primitive*,const cgltf_buffer_view*> dualViews,orderedViews;
    std::unordered_map<const cgltf_skin*,const cgltf_buffer_view*> bindViews,associateViews;
    std::unordered_map<const cgltf_node*,const cgltf_buffer_view*> restViews;
    uint64_t expandedBytes{};
    bool dracoRequired{}, extMeshopt{}, khrMeshopt{};
    uint32_t externalFile(std::string_view uri, uint64_t limit);
    std::set<std::string> dependencies;
    struct Buffer {
        Blob owner;
        Bytes data;
        uint32_t file{};
    };
    Blob source;
    EmbeddedUris inlineData;
    std::string json;
    Bytes bin;
    size_t parserBytes{};
    std::unique_ptr<cgltf_data,decltype(&cgltf_free)> model{nullptr,cgltf_free};
    std::vector<Buffer> buffers;
};

struct Part {
    const cgltf_primitive* primitive{};
    std::optional<Mapping> mapping,secondary;
    std::span<const Mapping> additional{};
};
using SelectedMaterials=std::unordered_map<const cgltf_material*,size_t>;

struct VariantLayouts {
    std::unordered_map<const cgltf_primitive*,std::vector<Mapping>> coordinates;
    VariantLayouts(std::span<const cgltf_mesh* const> meshes,const SelectedMaterials& selected,
                   std::span<Paint> paints,std::stop_token stop);
    void apply(Builder& output,const cgltf_data& data,const Source& source,const Selection& item,
               const SelectedMaterials& selected,std::span<Part> parts) const;
};

// Image-based lighting belongs to the selected scene rather than a mesh.
bool hasImageLight(const Gltf& scene,std::optional<uint32_t> selection);
scene::AssetId readImageLight(Builder& output,Gltf& scene,const Source& source);
struct SkinDecode;
Mesh geometry(Builder& output, Gltf& scene, const Selection& selection,const cgltf_mesh& source,
              std::span<const Part> parts,
              SkinDecode* animated = nullptr, std::span<const float> morphs = {});
std::vector<uint8_t> sceneNodes(const Gltf& gltf, const SourceSelection& options);
Source discover(const Gltf& gltf, const SourceSelection& options, std::span<const uint8_t> active,
                const SkinDecode* character = nullptr, bool withScenery = false);
scene::Document placement(Gltf& gltf, const Source& source, std::stop_token stop,
                          const CharacterMotion* motion=nullptr);
std::vector<scene::AssetId> motionMaterials(const Gltf& gltf,const Source& source);
void compile(Builder& builder, Gltf& gltf, const Source& source, scene::Document* scene = nullptr,
             std::span<const uint8_t> active = {}, SkinDecode* skin = nullptr, bool importCameras = false,
             const animation::Rig* rig = nullptr);

} // namespace cosmic::content::detail
