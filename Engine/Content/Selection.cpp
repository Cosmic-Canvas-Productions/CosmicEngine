#include "GltfReader.h"
#include "Character.hpp"

#include <glm/gtc/type_ptr.hpp>
#include <unordered_set>

namespace cosmic::content::detail {
namespace {
template<class T>
class Names {
public:
    Names(const T* items, size_t count) : values(items,count) {
        for (const auto& item : values) {
            if (!item.name || !*item.name) continue;
            const auto [it,inserted] = names.emplace(item.name,&item);
            if (!inserted) it->second = nullptr;
        }
    }

    const T* named(const std::string& name) const {
        const auto it = names.find(name);
        if (it == names.end()) throw std::invalid_argument("No glTF resource named "+name);
        if (!it->second) throw std::invalid_argument("Ambiguous glTF resource name "+name);
        return it->second;
    }

    const T* resolve(const Selection& selector) const {
        if (auto* name = std::get_if<std::string>(&selector.select)) return named(*name);
        if (auto* index = std::get_if<uint32_t>(&selector.select)) {
            require(*index < values.size(),"No glTF resource at selected index");
            return &values[*index];
        }
        return nullptr;
    }

    Selection select(const T* item, AssetId id, std::string_view kind) const {
        Selection result{id};
        if (!item) result.name = "Default material";
        else {
            const auto index = uint32_t(item-values.data());
            if (item->name && *item->name && names.at(item->name)) {
                result.select = result.name = item->name;
            } else {
                result.name = item->name && *item->name ? item->name : std::string(kind)+" "+std::to_string(index);
                result.select = index;
            }
        }
        return result;
    }
private:
    std::span<const T> values;
    std::unordered_map<std::string_view,const T*> names;
};

using SelectedMeshes = std::unordered_map<const cgltf_mesh*,const Selection*>;
using SelectedMaterials = std::unordered_map<const cgltf_material*,size_t>;

Paint surface(Builder& output, Gltf& scene, const Selection& item, const cgltf_material* material, Provenance& origin) {
    origin.files.push_back(scene.file);
    Paint result;
    result.profile = item.profile;
    if (!material) return result;
    const auto& m = *material;
    if (m.has_pbr_specular_glossiness || m.has_clearcoat || m.has_transmission || m.has_volume ||
        m.has_ior || m.has_specular || m.has_sheen || m.has_iridescence || m.has_diffuse_transmission ||
        m.has_anisotropy || m.has_dispersion || m.unlit || m.extensions_count)
        output.loss(item.name+" uses only its core metallic-roughness fallback");
    if (m.occlusion_texture.texture) output.loss(item.name+" omits baked occlusion");
    if (m.emissive_texture.texture || std::ranges::any_of(m.emissive_factor,[](float x) { return x != 0; }))
        output.loss(item.name+" omits emission");
    if (m.alpha_mode == cgltf_alpha_mode_blend) {
        output.loss(item.name+" uses a translucent decal for BLEND");
        result.decal = true;
    } else if (m.alpha_mode == cgltf_alpha_mode_mask) {
        require(m.alpha_cutoff >= 0 && m.alpha_cutoff <= 1,"Invalid alpha cutoff");
        result.cutoff = m.alpha_cutoff;
    }
    require(result.profile.valid(result.cutoff,result.decal),"Incompatible profile and material opacity");
    const auto& pbr = m.pbr_metallic_roughness;
    std::ranges::copy(pbr.base_color_factor,result.color.begin());
    result.roughness = pbr.roughness_factor;
    result.metallic = pbr.metallic_factor;
    if (m.normal_texture.texture) result.normalScale = m.normal_texture.scale;
    auto unit = [](float x) { return x >= 0 && x <= 1; };
    require(std::ranges::all_of(result.color,unit) && unit(result.roughness) && unit(result.metallic) &&
            std::abs(result.normalScale) <= 1024,"Invalid glTF material factor");
    result.base = scene.image(pbr.base_color_texture,origin);
    result.surface = scene.image(pbr.metallic_roughness_texture,origin);
    result.normal = scene.image(m.normal_texture,origin);
    return result;
}

std::vector<Part> matchParts(const cgltf_mesh& mesh, const Selection& selection,
                             const SelectedMaterials& selected, const Source& source, std::span<const Paint> paints) {
    if (selection.materials.size() != mesh.primitives_count)
        throw std::invalid_argument(selection.name+" changed primitive count");
    // Match by persistent material ID, so reordering distinct primitives
    // in the art file cannot silently move an authored override. Repeated
    // uses of the same material keep their source occurrence order.
    std::vector<Part> parts(mesh.primitives_count);
    std::unordered_map<AssetId,std::vector<size_t>> slots;
    for (auto i = parts.size(); i; --i) slots[selection.materials[i-1]].push_back(i-1);
    for (const auto& primitive : std::span(mesh.primitives,mesh.primitives_count)) {
        const auto it = selected.find(primitive.material);
        if (it == selected.end()) throw std::invalid_argument(selection.name+" uses a material outside the recipe");
        const auto id = source.materials[it->second].id;
        auto& remaining = slots[id];
        if (remaining.empty()) throw std::invalid_argument(selection.name+" changed primitive materials");
        parts[remaining.back()] = {&primitive,paints[it->second].textured()};
        remaining.pop_back();
    }
    return parts;
}

bool localLight(const cgltf_node& node) {
    return node.light && node.light->type!=cgltf_light_type_directional;
}

void instances(const cgltf_data& model, const SelectedMeshes& selected, std::span<const Selection> rows,
               scene::Document& doc, std::span<const uint8_t> active, bool localLights, bool staticOnly=false) {
    const auto nodes = std::span(model.nodes,model.nodes_count);
    std::vector<scene::ObjectId> ids(nodes.size());
    // A transform baked into the edit scene cannot also follow a joint
    // or a TRS channel. Reject only ancestors of the chosen rigid instances.
    std::vector<uint8_t> moving;
    if (staticOnly) {
        moving.resize(nodes.size());
        for (const auto& clip:std::span(model.animations,model.animations_count))
            for (const auto& track:std::span(clip.channels,clip.channels_count))
                if (track.target_node) moving[size_t(track.target_node-model.nodes)]=1;
        for (const auto& skin:std::span(model.skins,model.skins_count))
            for (const auto* joint:std::span(skin.joints,skin.joints_count))
                if (joint) moving[size_t(joint-model.nodes)]=1;
    }
    std::unordered_set<const Selection*> used;
    size_t slots{}, lamps{};
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (!active[i]) continue;
        const auto& node = nodes[i];
        const auto match = selected.find(node.mesh);
        const bool lamp=localLights && localLight(node);
        if (match==selected.end() && !lamp) continue;
        if (lamp) require(++lamps<=64,"At most 64 local lights per imported hierarchy");
        if (match!=selected.end()) {
            used.insert(match->second);
            slots+=match->second->materials.size();
            require(slots<=maxEdges,"Too many material slots across imported instances");
        }
        for (auto* n = &node; n; n = n->parent) {
            auto& id = ids[size_t(n-model.nodes)];
            if (id) break;
            id = ++doc.lastId;
        }
    }
    for (const auto& selection : rows) if (!used.contains(&selection)) {
        slots += selection.materials.size();
        require(slots <= maxEdges,"Too many imported material slots");
    }
    const auto count = doc.lastId + rows.size() - used.size();
    require(count < scene::Document::maxObjects,"No room for imported objects and preview camera");
    doc.objects.reserve(count+1);
    // Preserve local transforms and nested instance identity, including
    // transform-only ancestors of the selected nodes.
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (!ids[i]) continue;
        const auto& node = nodes[i];
        require(!staticOnly || !moving[i],"Scenery cannot follow an animated node or joint");
        require(!node.skin && !node.has_mesh_gpu_instancing,"Select a rigid mesh instance");
        scene::Object object;
        object.transform.id = ids[i];
        object.transform.parent = node.parent ? ids[size_t(node.parent-model.nodes)] : 0;
        cgltf_node_transform_local(&node,glm::value_ptr(object.transform.local));
        if (node.name) object.name = node.name;
        if (auto it = selected.find(node.mesh); it != selected.end()) {
            const auto& selection = *it->second;
            object.mesh = scene::Mesh{selection.id,selection.materials};
            if (object.name.empty()) object.name = selection.name;
        }
        if (localLights && localLight(node)) {
            const auto& light=*node.light;
            if (object.name.empty() && light.name) object.name=light.name;
            auto& lamp=object.light.emplace();
            lamp.intensity=glm::make_vec3(light.color)*light.intensity;
            // Punctual lights have zero area and no default cutoff in glTF.
            // Use the nearest supported finite values in the renderer.
            lamp.radius=.001f;
            lamp.range=light.range>0 ? light.range : 1e5f;
            if (light.type==cgltf_light_type_spot) {
                lamp.innerRadians=light.spot_inner_cone_angle;
                lamp.outerRadians=light.spot_outer_cone_angle;
            }
        }
        if (object.name.empty()) object.name = "Node "+std::to_string(i);
        doc.objects.push_back(std::move(object));
    }
    for (const auto& selection : rows) {
        if (used.contains(&selection)) continue;
        doc.objects.push_back({{++doc.lastId},selection.name,scene::Mesh{selection.id,selection.materials}});
    }
}
} // namespace

std::vector<uint8_t> sceneNodes(const Gltf& gltf, const SourceSelection& options) {
    const auto& data = gltf.data();
    const auto* chosen = data.scene;
    if (options.scene) {
        require(*options.scene < data.scenes_count,"Selected glTF scene does not exist");
        chosen = data.scenes+*options.scene;
    } else if (!chosen && data.scenes_count) chosen = data.scenes;
    std::vector<uint8_t> active(data.nodes_count,chosen ? 0 : 1);
    if (!chosen) return active;
    std::vector<const cgltf_node*> stack;
    for (const auto* node : std::span(chosen->nodes,chosen->nodes_count)) stack.push_back(node);
    while (!stack.empty()) {
        const auto* node = stack.back();
        stack.pop_back();
        auto& bit = active[size_t(node-data.nodes)];
        require(!bit,"Repeated node in the selected glTF scene");
        bit = 1;
        for (const auto* child : std::span(node->children,node->children_count)) stack.push_back(child);
    }
    return active;
}

Source discover(const Gltf& gltf, const SourceSelection& options, std::span<const uint8_t> active,
                const cgltf_mesh* only,bool withScenery) {
    const auto& data = gltf.data();
    const Names meshes(data.meshes,data.meshes_count);
    const Names materials(data.materials,data.materials_count);
    std::unordered_set<const cgltf_mesh*> requested;
    if (only) requested.insert(only);
    if (withScenery) {
        require(only && options.meshes.empty() && active.size()==data.nodes_count,"Missing character selection");
        for (size_t i=0;i<active.size();++i) {
            const auto& node=data.nodes[i];
            if (!active[i] || !node.mesh || node.skin) continue;
            require(node.mesh!=only,"A rigid object cannot reuse the selected skin mesh");
            requested.insert(node.mesh);
        }
        require(requested.size()>1,"The selected scene contains no rigid scenery");
    }
    for (const auto& name : options.meshes)
        require(requested.insert(meshes.named(name)).second,"Duplicate mesh selection");
    // A named mesh can be extracted from a resource-only file. Otherwise
    // only select meshes reachable from the chosen graph, so unrelated
    // resources and their potentially missing files stay untouched.
    const bool filter = !requested.empty() || data.scenes_count;
    if (requested.empty() && filter)
        for (size_t i = 0; i < active.size(); ++i)
            if (active[i] && data.nodes[i].mesh) requested.insert(data.nodes[i].mesh);
    Source result{gltf.path};
    // A named mesh or character extraction must not pull in the stage rig.
    if (!only && options.meshes.empty()) {
        for (size_t i=0;i<active.size();++i)
            if (active[i] && localLight(data.nodes[i])) { result.localLights=true; break; }
    }
    if (options.model) {
        options.model->validate();
        result.model=ModelSource{*options.model,options.scene};
    }
    std::unordered_map<const cgltf_material*,AssetId> bindings;
    auto append=[&](const cgltf_mesh& mesh) {
        auto row = meshes.select(&mesh,result.meshes.size()+1,"Mesh");
        require(mesh.primitives_count && mesh.primitives_count <= maxSections,"Invalid glTF primitive count");
        for (const auto& part : std::span(mesh.primitives,mesh.primitives_count)) {
            auto [it,added] = bindings.emplace(part.material,bindings.size()+1);
            if (added) result.materials.push_back(materials.select(part.material,it->second,"Material"));
            row.materials.push_back(it->second);
        }
        result.meshes.push_back(std::move(row));
    };
    // Preserve the character's mesh and material IDs, even when a
    // scenery mesh appears earlier in the file or reuses its materials.
    if (withScenery) append(*only);
    for (const auto& mesh:std::span(data.meshes,data.meshes_count)) {
        if (withScenery && &mesh==only) continue;
        if (!filter || requested.contains(&mesh)) append(mesh);
    }
    require(!result.meshes.empty() && result.materials.size() <= maxMaterials,"Invalid glTF selection size");
    return result;
}

scene::Document placement(const Gltf& gltf, const Source& source, std::stop_token stop) {
    require(source.model.has_value(),"No placement information for this source");
    const auto& data=gltf.data();
    const Names names(data.meshes,data.meshes_count);
    SelectedMeshes meshes;
    for (const auto& item : source.meshes) {
        checkStop(stop);
        const auto* mesh=names.resolve(item);
        require(mesh && meshes.emplace(mesh,&item).second,"Invalid or duplicate mesh selection");
    }
    const auto nodes=sceneNodes(gltf,{{},source.model->sceneIndex});
    scene::Document doc;
    instances(data,meshes,source.meshes,doc,nodes,source.localLights);
    return doc;
}

void compile(Builder& builder, Gltf& gltf, const Source& source, scene::Document* scene,
             std::span<const uint8_t> active, SkinDecode* skin) {
    try {
        const auto& data = gltf.data();
        const Names names(data.meshes,data.meshes_count);
        const Names finishes(data.materials,data.materials_count);
        SelectedMaterials selected;
        std::vector<Paint> paints;
        const size_t first = builder.materials.size();
        for (const auto& item : source.materials) {
            const auto* material = finishes.resolve(item);
            require(selected.emplace(material,paints.size()).second,"Duplicate material selection");
            auto& layer = builder.materials.emplace_back();
            layer.id = item.id;
            paints.push_back(surface(builder,gltf,item,material,layer.origin));
        }
        SelectedMeshes meshes;
        require(!skin || (!source.meshes.empty() && source.meshes.front().id==Character::skinMesh &&
                !builder.previous && !builder.shared && !source.model),"Invalid character conversion");
        for (const auto& item : source.meshes) {
            checkStop(builder.stop);
            const auto* mesh = names.resolve(item);
            const bool animated=skin && item.id==Character::skinMesh;
            require(mesh,"Invalid mesh selection");
            if (!animated) require(meshes.emplace(mesh,&item).second,"Duplicate mesh selection");
            const auto parts = matchParts(*mesh,item,selected,source,paints);
            builder.meshes.push_back(geometry(builder,gltf,item,parts,animated ? skin : nullptr));
        }
        if (scene) instances(data,meshes,std::span(source.meshes).subspan(skin ? 1u : 0u),
                             *scene,active,source.localLights,skin!=nullptr);
        if (source.model) {
            // Validate what a later placement will see, then keep just
            // the index. No duplicate scene is retained at play time.
            scene::Document checked;
            if (!scene) {
                const auto nodes=sceneNodes(gltf,{{},source.model->sceneIndex});
                instances(data,meshes,source.meshes,checked,nodes,source.localLights);
                (void)checked.compile();
            }
            auto& record=builder.models.emplace_back(*source.model);
            record.file=gltf.file;
            record.meshes=uint32_t(source.meshes.size());
            record.materials=uint32_t(source.materials.size());
            record.objects=uint32_t((scene ? *scene : checked).objects.size()+1);
        }
        bake(builder,gltf.files,paints,first);
    } catch (const std::invalid_argument& error) {
        throw std::invalid_argument(source.file+": "+error.what());
    }
}

} // namespace cosmic::content::detail
