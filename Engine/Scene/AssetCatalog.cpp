#include "AssetCatalog.hpp"
#include <Core/Utf8.h>
#include "Json.h"
#include <Platform/PublishFile.hpp>

#include <map>
#include <numeric>
#include <utility>

namespace cosmic::scene {
namespace {
using json::require;
constexpr size_t maxBytes = 32*1024*1024;
constexpr size_t maxEntries = 262'144;

auto identity(const Asset& asset) noexcept { return std::pair{asset.kind,asset.id}; }
auto providerKey(const Asset& asset) noexcept { return std::pair{asset.kind,std::string_view(asset.source)}; }

bool validBounds(const Bounds& box) noexcept {
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(box.lower[i]) || !std::isfinite(box.upper[i]) || box.lower[i] > box.upper[i])
            return false;
    return true;
}

bool covers(const Bounds& declared, const Bounds& actual) noexcept {
    if (!validBounds(actual)) return false;
    for (int i = 0; i < 3; ++i) {
        // Permit a small conservative pad for procedural math, never a
        // smaller box. The player checks the actual indexed geometry.
        const double pad = 1.e-5*std::max({1.,std::abs(double(actual.lower[i])),std::abs(double(actual.upper[i]))});
        if (declared.lower[i] > actual.lower[i] || declared.upper[i] < actual.upper[i] ||
            double(actual.lower[i])-declared.lower[i] > pad || double(declared.upper[i])-actual.upper[i] > pad)
            return false;
    }
    return true;
}

uint32_t ordinal(const yyjson_val* value) {
    require(yyjson_is_uint(value) && yyjson_get_uint(value)<UINT32_MAX,"Invalid material variant index");
    return uint32_t(yyjson_get_uint(value));
}

void readVariants(Asset& asset,yyjson_val* sets) {
    json::fields(sets,{"group","entries"});
    asset.variantGroup=json::readId(yyjson_obj_get(sets,"group"));
    auto* entries=yyjson_obj_get(sets,"entries");
    require(yyjson_is_arr(entries) && yyjson_arr_size(entries) && yyjson_arr_size(entries)<=maxEntries,
            "Expected named material variants");
    size_t i{},count{};
    yyjson_val* row{};
    yyjson_arr_foreach(entries,i,count,row) {
        json::fields(row,{"index","name","slots"});
        auto& variant=asset.variants.emplace_back();
        variant.index=ordinal(yyjson_obj_get(row,"index"));
        variant.name=json::text(yyjson_obj_get(row,"name"));
        auto* slots=yyjson_obj_get(row,"slots");
        require(yyjson_is_arr(slots) && yyjson_arr_size(slots) && yyjson_arr_size(slots)<=asset.slots,
                "Invalid variant slot count");
        size_t j{},length{};
        yyjson_val* slot{};
        yyjson_arr_foreach(slots,j,length,slot) {
            json::fields(slot,{"slot","original","material"});
            variant.choices.push_back({ordinal(yyjson_obj_get(slot,"slot")),
                json::readId(yyjson_obj_get(slot,"original")),json::readId(yyjson_obj_get(slot,"material"))});
        }
    }
}

void writeVariants(yyjson_mut_doc* doc,yyjson_mut_val* item,const Asset& asset) {
    using json::allocated;
    auto* sets=allocated(yyjson_mut_obj_add_obj(doc,item,"variants"));
    json::addId(doc,sets,"group",asset.variantGroup);
    auto* entries=allocated(yyjson_mut_obj_add_arr(doc,sets,"entries"));
    for (const auto& variant:asset.variants) {
        auto* row=allocated(yyjson_mut_arr_add_obj(doc,entries));
        allocated(yyjson_mut_obj_add_uint(doc,row,"index",variant.index));
        allocated(yyjson_mut_obj_add_strncpy(doc,row,"name",variant.name.data(),variant.name.size()));
        auto* slots=allocated(yyjson_mut_obj_add_arr(doc,row,"slots"));
        for (const auto& choice:variant.choices) {
            auto* slot=allocated(yyjson_mut_arr_add_obj(doc,slots));
            allocated(yyjson_mut_obj_add_uint(doc,slot,"slot",choice.slot));
            json::addId(doc,slot,"original",choice.original);
            json::addId(doc,slot,"material",choice.material);
        }
    }
}

Asset readAsset(AssetKind kind, yyjson_val* item, std::vector<MeshBounds>* boxes) {
    Asset asset{kind};
    asset.id = json::readId(yyjson_obj_get(item,"id"));
    if (kind == AssetKind::Mesh) {
        if (boxes) {
            json::fields(item,{"id","name","source","slots","bounds","variants"});
            auto* values = yyjson_obj_get(item,"bounds");
            require(yyjson_is_arr(values) && yyjson_arr_size(values) == 6,"Expected six mesh bounds");
            Bounds b;
            for (int i = 0; i < 3; ++i) {
                b.lower[i] = json::scalar(yyjson_arr_get(values,i));
                b.upper[i] = json::scalar(yyjson_arr_get(values,i+3));
            }
            boxes->push_back({asset.id,b});
        } else json::fields(item,{"id","name","source","slots","variants"});
        const auto* slots = yyjson_obj_get(item,"slots");
        require(yyjson_is_uint(slots) && yyjson_get_uint(slots) && yyjson_get_uint(slots) <= 65'536,
                "Invalid mesh material slot count");
        asset.slots = uint32_t(yyjson_get_uint(slots));
        if (auto* sets=yyjson_obj_get(item,"variants")) readVariants(asset,sets);
    } else json::fields(item,{"id","name","source"});
    auto name = json::text(yyjson_obj_get(item,"name"));
    auto key = json::text(yyjson_obj_get(item,"source"));
    require(name.size() <= 1024 && key.size() <= 256,"Oversized asset field");
    asset.name = name;
    asset.source = key;
    return asset;
}
} // namespace

AssetCatalog AssetCatalog::fromEntries(std::vector<Asset> records, std::vector<MeshBounds> bounds) {
    require(records.size() <= maxEntries,"Too many catalog entries");
    for (const auto& asset : records) {
        require(asset.id != 0,"Zero asset ID");
        require(asset.kind == AssetKind::Mesh ? asset.slots && asset.slots <= 65'536 :
                asset.kind == AssetKind::Material && !asset.slots,"Invalid asset kind or slot count");
        require(!asset.name.empty() && asset.name.size() <= 1024 && validUtf8(asset.name),"Invalid asset name");
        require(!asset.source.empty() && asset.source.size() <= 256 &&
            std::ranges::all_of(asset.source,[](char c) {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                       c == '.' || c == '-' || c == '_' || c == '/';
            }),"Invalid asset source key");
    }
    AssetCatalog catalog(std::move(records));
    std::map<std::pair<AssetId,uint32_t>,std::string_view> names;
    for (const auto& asset:catalog.entries()) {
        require(asset.variants.empty()==!asset.variantGroup,"Inconsistent variant group");
        if (asset.variants.empty()) continue;
        require(asset.kind==AssetKind::Mesh && catalog.find(AssetKind::Mesh,asset.variantGroup) &&
                asset.variants.size()<=maxEntries,"Invalid material variant owner");
        std::map<uint32_t,AssetId> defaults;
        uint32_t previous{};
        for (const auto& variant:asset.variants) {
            require(variant.index!=UINT32_MAX && (&variant==asset.variants.data() || previous<variant.index) &&
                    variant.name.size()<=1024 && validUtf8(variant.name) && !variant.choices.empty() &&
                    variant.choices.size()<=asset.slots,"Invalid material variant");
            previous=variant.index;
            const auto group=std::pair{asset.variantGroup,variant.index};
            require(names.try_emplace(group,variant.name).first->second==variant.name,
                    "Inconsistent name for a material variant");
            uint32_t slot{};
            for (const auto& choice:variant.choices) {
                require(choice.slot>=slot && choice.slot<asset.slots &&
                        catalog.find(AssetKind::Material,choice.original) && catalog.find(AssetKind::Material,choice.material),
                        "Invalid material variant assignment");
                require(defaults.try_emplace(choice.slot,choice.original).first->second==choice.original,
                        "Inconsistent variant defaults");
                slot=choice.slot+1;
            }
        }
    }
    if (!bounds.empty()) {
        require(bounds.size() == size_t(std::ranges::count(catalog.assets,AssetKind::Mesh,&Asset::kind)),
                "Expected bounds for every mesh");
        std::ranges::sort(bounds,{},&MeshBounds::id);
        for (size_t i = 0; i < bounds.size(); ++i)
            require(bounds[i].id == catalog.assets[i].id && validBounds(bounds[i].box),"Invalid mesh bounds or ID");
        catalog.boxes = std::move(bounds);
    }
    return catalog;
}

AssetCatalog::AssetCatalog(std::vector<Asset> records) : assets(std::move(records)), bySource(assets.size()) {
    std::ranges::sort(assets,{},identity);
    require(std::ranges::adjacent_find(assets,{},identity) == assets.end(),"Duplicate asset ID");
    std::iota(bySource.begin(),bySource.end(),0u);
    auto source = [&](uint32_t slot) { return providerKey(assets[slot]); };
    std::ranges::sort(bySource,{},source);
    require(std::ranges::adjacent_find(bySource,{},source) == bySource.end(),"Duplicate asset source");
}

AssetCatalog AssetCatalog::decode(std::string_view bytes) {
    require(!bytes.empty() && bytes.size() <= maxBytes,"Invalid asset catalog size");
    std::unique_ptr<yyjson_doc,decltype(&yyjson_doc_free)> tree(
        yyjson_read(bytes.data(),bytes.size(),0),yyjson_doc_free);
    require(bool(tree),"Malformed asset catalog JSON");
    auto* root = yyjson_doc_get_root(tree.get());
    json::fields(root,{"cosmicAssets","meshes","materials"});
    const auto* version = yyjson_obj_get(root,"cosmicAssets");
    require(yyjson_is_uint(version) && (yyjson_get_uint(version) == 1 || yyjson_get_uint(version) == 2),"Unsupported asset catalog version");
    auto* meshes = yyjson_obj_get(root,"meshes");
    auto* materials = yyjson_obj_get(root,"materials");
    require(yyjson_is_arr(meshes) && yyjson_is_arr(materials),"Expected mesh and material arrays");
    const auto count = yyjson_arr_size(meshes)+yyjson_arr_size(materials);
    require(count <= maxEntries,"Too many catalog entries");
    std::vector<Asset> records;
    records.reserve(count);
    const bool bounded = yyjson_get_uint(version) == 2;
    std::vector<MeshBounds> boxes;
    if (bounded) {
        require(yyjson_arr_size(meshes) != 0,"Version 2 catalogs require at least one bounded mesh");
        boxes.reserve(yyjson_arr_size(meshes));
    }
    auto read = [&](AssetKind kind, yyjson_val* array) {
        size_t i{}, size{};
        yyjson_val* item{};
        yyjson_arr_foreach(array,i,size,item) records.push_back(readAsset(kind,item,bounded ? &boxes : nullptr));
    };
    read(AssetKind::Mesh,meshes);
    read(AssetKind::Material,materials);
    return fromEntries(std::move(records),std::move(boxes));
}

AssetCatalog AssetCatalog::load(const std::filesystem::path& path) {
    return decode(json::readFile(path,maxBytes));
}

std::string AssetCatalog::encode() const {
    using json::allocated;
    std::unique_ptr<yyjson_mut_doc,decltype(&yyjson_mut_doc_free)> tree(
        allocated(yyjson_mut_doc_new(nullptr)),yyjson_mut_doc_free);
    auto* doc = tree.get();
    auto* root = allocated(yyjson_mut_obj(doc));
    yyjson_mut_doc_set_root(doc,root);
    allocated(yyjson_mut_obj_add_uint(doc,root,"cosmicAssets",boxes.empty() ? 1 : 2));
    auto* meshes = allocated(yyjson_mut_obj_add_arr(doc,root,"meshes"));
    auto* materials = allocated(yyjson_mut_obj_add_arr(doc,root,"materials"));
    for (const auto& asset : assets) {
        const bool mesh = asset.kind == AssetKind::Mesh;
        auto* item = allocated(yyjson_mut_arr_add_obj(doc,mesh ? meshes : materials));
        json::addId(doc,item,"id",asset.id);
        allocated(yyjson_mut_obj_add_strncpy(doc,item,"name",asset.name.data(),asset.name.size()));
        allocated(yyjson_mut_obj_add_strncpy(doc,item,"source",asset.source.data(),asset.source.size()));
        if (mesh) allocated(yyjson_mut_obj_add_uint(doc,item,"slots",asset.slots));
        if (!asset.variants.empty()) writeVariants(doc,item,asset);
        if (mesh && !boxes.empty()) {
            auto* values = allocated(yyjson_mut_obj_add_arr(doc,item,"bounds"));
            const auto& b = boxes[size_t(&asset-assets.data())].box;
            for (auto v : {b.lower,b.upper})
                for (int i = 0; i < 3; ++i) allocated(yyjson_mut_arr_add_float(doc,values,v[i]));
        }
    }
    return json::encode(doc,assets.size(),maxBytes);
}

void AssetCatalog::saveNew(const std::filesystem::path& path) const {
    platform::writeNew(path,encode());
}

const Asset* AssetCatalog::find(AssetKind kind, AssetId id) const noexcept {
    const auto key = std::pair{kind,id};
    auto it = std::ranges::lower_bound(assets,key,{},identity);
    return it != assets.end() && identity(*it) == key ? &*it : nullptr;
}

const Bounds* AssetCatalog::bounds(AssetId mesh) const noexcept {
    if (boxes.empty()) return nullptr;
    const auto* asset = find(AssetKind::Mesh,mesh);
    return asset ? &boxes[size_t(asset-assets.data())].box : nullptr;
}

void AssetCatalog::validate(const Mesh& mesh) const {
    const auto* resource = find(AssetKind::Mesh,mesh.asset);
    if (!resource) throw std::invalid_argument("Unknown mesh asset " + std::to_string(mesh.asset));
    if (resource->slots != mesh.materials.size())
        throw std::invalid_argument("Mesh " + std::to_string(mesh.asset) + " requires " +
                                    std::to_string(resource->slots) + " material slots");
    for (auto id : mesh.materials)
        if (!find(AssetKind::Material,id))
            throw std::invalid_argument("Unknown material asset " + std::to_string(id));
}

void AssetCatalog::validateBindings(const Object& object) const {
    if (object.mesh) validate(*object.mesh);
    if (object.light && object.light->projectionMaterial &&
        !find(AssetKind::Material,object.light->projectionMaterial))
        throw std::invalid_argument("Unknown light projection material "+std::to_string(object.light->projectionMaterial));
}

AssetBindings AssetCatalog::bind(std::span<const MeshSlot> meshes,
                                 std::span<const std::string_view> materials) const {
    require(meshes.size() <= assets.size() && materials.size() == assets.size()-meshes.size(),
            "Provider and catalog have different resource counts");
    std::vector<uint8_t> used(assets.size());
    auto resolve = [&](AssetKind kind, std::string_view source, uint32_t slots) {
        const auto key = std::pair{kind,source};
        const auto it = std::ranges::lower_bound(bySource,key,{},[&](uint32_t i) { return providerKey(assets[i]); });
        require(it != bySource.end() && providerKey(assets[*it]) == key,"Unknown provider resource");
        require(!used[*it],"Duplicate provider resource");
        used[*it] = 1;
        const auto& asset = assets[*it];
        require(asset.slots == slots,"Provider mesh has an incompatible material layout");
        return asset.id;
    };
    AssetBindings result;
    result.meshes.reserve(meshes.size());
    result.materials.reserve(materials.size());
    for (const auto& mesh : meshes) {
        const auto id = resolve(AssetKind::Mesh,mesh.source,mesh.slots);
        if (const auto* box = bounds(id))
            require(mesh.bounds && covers(*box,*mesh.bounds),"Provider geometry disagrees with catalog bounds");
        result.meshes.push_back(id);
    }
    for (auto source : materials) result.materials.push_back(resolve(AssetKind::Material,source,0));
    return result;
}

ReferencePage assetUsers(const Document& scene, AssetKind kind, AssetId id, uint32_t offset,
                         std::span<ObjectId> output) {
    const auto count = scene.objects.size();
    require(count <= Document::maxObjects && offset <= count && !output.empty() && id,"Invalid asset query");
    require(kind == AssetKind::Mesh || kind == AssetKind::Material || kind == AssetKind::Script,
            "Unknown asset kind");
    uint32_t written{};
    for (auto slot = offset; slot < count; ++slot) {
        const auto& item = scene.objects[slot];
        const bool match = kind == AssetKind::Script ? std::ranges::contains(item.scripts,id) :
            kind == AssetKind::Mesh ? (item.mesh && item.mesh->asset == id) :
            (item.mesh && std::ranges::contains(item.mesh->materials,id)) ||
            (item.light && item.light->projectionMaterial==id);
        if (!match) continue;
        if (written == output.size()) return {written,slot};
        output[written++] = item.transform.id;
    }
    return {written,0};
}

} // namespace cosmic::scene
