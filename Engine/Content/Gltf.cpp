#include "GltfReader.h"
#include "OrderedSkin.hpp"

#include <Core/Utf8.h>
#include <glm/gtc/type_ptr.hpp>
#include <cstring>
#include <numbers>

namespace cosmic::content::detail {
namespace {
thread_local bool invalidNumber{};

double number(std::string_view value) {
    double n{};
    const auto end = value.data()+value.size();
    const auto parsed = std::from_chars(value.data(),end,n);
    if (parsed.ec == std::errc{} && parsed.ptr == end && std::isfinite(n)) return n;
    invalidNumber = true;
    return 0;
}

uint32_t word(Bytes data, size_t offset) {
    require(offset <= data.size() && data.size()-offset >= 4,"Truncated GLB header");
    uint32_t result{};
    std::memcpy(&result,data.data()+offset,4);
    return result;
}

void decode(char* value, size_t limit = 1024) {
    if (!value) return;
    const auto length = cgltf_decode_string(value);
    require(length <= limit && validUtf8({value,length}),"Invalid glTF string");
}

// A glTF primitive may omit all targets even if other primitives of
// the same mesh have them. cgltf_validate infers the common width from
// primitive zero and assumes every primitive repeats it. Validate the
// omitted primitives separately, without constructing a potentially
// quadratic array of empty targets or changing the authored order.
bool validateMeshes(cgltf_data& data,std::vector<uint32_t>& widths) {
    struct Mixed {
        cgltf_mesh* mesh{};
        std::span<cgltf_primitive> original;
        std::vector<cgltf_primitive> targeted;
    };
    std::vector<Mixed> mixed;
    std::vector<cgltf_primitive> omitted;
    for (auto& mesh:std::span(data.meshes,data.meshes_count)) {
        uint32_t width{};
        bool missing{};
        for (auto& part:std::span(mesh.primitives,mesh.primitives_count)) {
            if (!part.targets_count) missing=true;
            else {
                require(!width || part.targets_count==width,"Inconsistent morph target count");
                width=uint32_t(part.targets_count);
            }
        }
        widths.push_back(width);
        for (auto& name:std::span(mesh.target_names,mesh.target_names_count)) decode(name);
        if (!width || !missing) continue;
        auto& item=mixed.emplace_back();
        item.mesh=&mesh;
        item.original={mesh.primitives,mesh.primitives_count};
        for (const auto& part:item.original) (part.targets_count ? item.targeted : omitted).push_back(part);
    }
    if (!omitted.empty()) {
        cgltf_mesh mesh{};
        mesh.primitives=omitted.data();
        mesh.primitives_count=omitted.size();
        cgltf_data extra{};
        extra.meshes=&mesh;
        extra.meshes_count=1;
        extra.variants=data.variants;
        extra.variants_count=data.variants_count;
        if (cgltf_validate(&extra)!=cgltf_result_success) return false;
    }
    for (auto& item:mixed) {
        item.mesh->primitives=item.targeted.data();
        item.mesh->primitives_count=item.targeted.size();
    }
    const auto result=cgltf_validate(&data);
    for (auto& item:mixed) {
        item.mesh->primitives=item.original.data();
        item.mesh->primitives_count=item.original.size();
    }
    return result==cgltf_result_success;
}

void validate(cgltf_data& data,bool& roundedRotation,std::vector<uint32_t>& widths) {
    require(data.asset.version && std::string_view(data.asset.version) == "2.0" &&
            (!data.asset.min_version || std::string_view(data.asset.min_version) == "2.0"),
            "Expected glTF 2.0");
    const std::pair<std::string_view,cgltf_bool cgltf_material::*> physical[]{
        {"KHR_materials_specular",&cgltf_material::has_specular},
        {"KHR_materials_volume",&cgltf_material::has_volume},
        {"KHR_materials_anisotropy",&cgltf_material::has_anisotropy},
        {"KHR_materials_sheen",&cgltf_material::has_sheen},
        {"KHR_materials_iridescence",&cgltf_material::has_iridescence},
        {"KHR_materials_dispersion",&cgltf_material::has_dispersion},
        {"KHR_materials_diffuse_transmission",&cgltf_material::has_diffuse_transmission}};
    for (auto* name : std::span(data.extensions_required,data.extensions_required_count)) {
        const std::string_view extension(name);
        const auto layer=std::ranges::find_if(physical,[&](const auto& entry){return entry.first==extension;});
        if (layer!=std::end(physical)) {
            require(std::ranges::any_of(std::span(data.materials,data.materials_count),
                [&](const auto& material) { return material.*(layer->second)!=0; }),
                "Missing required glTF physical material extension");
            continue;
        }
        if (extension=="KHR_lights_punctual")
            require(data.lights_count,"Missing required glTF lighting extension");
        else if (extension=="COSMIC_light")
            require(std::ranges::any_of(std::span(data.nodes,data.nodes_count),[](const auto& node) {
                return node.light && std::ranges::any_of(std::span(node.extensions,node.extensions_count),
                    [](const auto& item){return item.name && std::string_view(item.name)=="COSMIC_light";});
            }),"Missing required light settings");
        else if (extension=="KHR_materials_clearcoat")
            require(std::ranges::any_of(std::span(data.materials,data.materials_count),
                    [](const auto& m) { return m.has_clearcoat!=0; }),
                    "Missing required glTF clearcoat extension");
        else if (extension=="KHR_materials_transmission")
            require(std::ranges::any_of(std::span(data.materials,data.materials_count),
                    [](const auto& m) { return m.has_transmission!=0; }),
                    "Missing required glTF transmission extension");
        else if (extension=="KHR_materials_ior")
            require(std::ranges::any_of(std::span(data.materials,data.materials_count),
                    [](const auto& m) { return m.has_ior!=0; }),
                    "Missing required glTF ior extension");
        else if (extension=="KHR_materials_variants")
            require(data.variants_count,"Missing required glTF material variants");
        else if (extension=="KHR_materials_unlit")
            require(std::ranges::any_of(std::span(data.materials,data.materials_count),
                    [](const auto& m) { return m.unlit!=0; }),
                    "Missing required glTF unlit material");
        else if (extension=="KHR_materials_pbrSpecularGlossiness")
            require(std::ranges::any_of(std::span(data.materials,data.materials_count),
                    [](const auto& m) { return m.has_pbr_specular_glossiness!=0; }),
                    "Missing required glTF specular-glossiness material");
        else if (extension=="KHR_materials_emissive_strength")
            require(std::ranges::any_of(std::span(data.materials,data.materials_count),
                    [](const auto& m) { return m.has_emissive_strength!=0; }),
                    "Missing required glTF emissive strength extension");
        else if (extension=="KHR_materials_scatter" || extension=="KHR_materials_retroreflection")
            require(std::ranges::any_of(std::span(data.materials,data.materials_count),[&](const auto& material) {
                return std::ranges::any_of(std::span(material.extensions,material.extensions_count),[&](const auto& item) {
                    return item.name && std::string_view(item.name)==extension && item.data;
                });
            }),"Missing required physical material extension");

        else if (extension=="COSMIC_material_maps")
            require(std::ranges::any_of(std::span(data.materials,data.materials_count),[](const auto& material) {
                return std::ranges::any_of(std::span(material.extensions,material.extensions_count),[](const auto& item) {
                    return item.name && std::string_view(item.name)=="COSMIC_material_maps";
                });
            }),"Missing required independent material map bindings");
        else if (extension=="EXT_lights_image_based")
            require(std::ranges::any_of(std::span(data.data_extensions,data.data_extensions_count),
                [&](const auto& item) { return item.name && std::string_view(item.name)==extension && item.data; }),
                "Missing required scene light definitions");
        else if (extension=="EXT_mesh_gpu_instancing")
            require(std::ranges::any_of(std::span(data.nodes,data.nodes_count),
                    [](const auto& n) { return n.has_mesh_gpu_instancing!=0; }),
                    "Missing required glTF GPU instancing extension");
        else if (textureExtension(extension)) continue; // Required declarations checked in GltfJson.
        else if (extension=="KHR_draco_mesh_compression")
            require(std::ranges::any_of(std::span(data.meshes,data.meshes_count),[](const auto& mesh) {
                return std::ranges::any_of(std::span(mesh.primitives,mesh.primitives_count),
                    [](const auto& part) { return part.has_draco_mesh_compression!=0; });
            }),"Missing required Draco primitive");
        else if (extension=="EXT_meshopt_compression" || extension=="KHR_meshopt_compression")
            require(std::ranges::any_of(std::span(data.buffer_views,data.buffer_views_count),
                [&](const auto& view) { return view.has_meshopt_compression &&
                    bool(view.meshopt_compression.is_khr)==(extension=="KHR_meshopt_compression"); }),
                    "Missing required meshopt buffer view");
        else if (!std::ranges::any_of(nodeProperties,[&](const auto& entry){return extension==entry.extension;}) &&
                 extension!="KHR_animation_pointer" && extension!="KHR_texture_transform" && extension!="KHR_mesh_quantization" &&
                 extension!="COSMIC_morph_curves" && extension!="COSMIC_morph_normals" &&
                 extension!="COSMIC_transform_curves" && extension!="COSMIC_dual_quaternion" &&
                 extension!="COSMIC_node_visibility" && extension!="COSMIC_parameter_curves" &&
                 extension!="COSMIC_texture_basis" &&
                 extension!="COSMIC_ordered_skin" && extension!="COSMIC_associate_skin")
            throw std::invalid_argument("Unsupported required glTF extension: "+std::string(name));
    }
    require(data.nodes_count < scene::Document::maxObjects && data.meshes_count <= maxMeshes &&
            data.materials_count <= maxMaterials && data.variants_count <= maxMaterials &&
            data.samplers_count <= maxMaterials && data.textures_count <= maxMaterials &&
            data.buffers_count <= maxFiles && data.images_count <= maxFiles,"Excessive glTF resource count");
    for (auto& lamp : std::span(data.lights,data.lights_count)) {
        decode(lamp.name);
        require(std::ranges::all_of(lamp.color,[](float c){ return c>=0 && c<=1; }) &&
                lamp.intensity>=0 && std::isfinite(lamp.intensity) && std::isfinite(lamp.range),
                "Invalid glTF light color or intensity");
        // Spot angles were validated in double precision before cgltf parsing.
    }
    for (auto& m : std::span(data.meshes,data.meshes_count)) decode(m.name);
    for (auto& m : std::span(data.materials,data.materials_count)) decode(m.name);
    for (auto& variant:std::span(data.variants,data.variants_count)) decode(variant.name);
    for (auto& camera:std::span(data.cameras,data.cameras_count)) {
        decode(camera.name);
        if (camera.type==cgltf_camera_type_perspective) {
            const auto& p=camera.data.perspective;
            require(p.yfov>0 && p.yfov<std::numbers::pi_v<float> && p.znear>0 &&
                    (!p.has_zfar || p.zfar>p.znear) && (!p.has_aspect_ratio || p.aspect_ratio>0),
                    "Invalid glTF perspective camera");
        } else {
            const auto& o=camera.data.orthographic;
            require(camera.type==cgltf_camera_type_orthographic && o.xmag!=0 && o.ymag!=0 &&
                    o.znear>=0 && o.zfar>o.znear,"Invalid glTF orthographic camera");
        }
    }
    for (auto& clip : std::span(data.animations,data.animations_count)) decode(clip.name);
    for (auto& i : std::span(data.images,data.images_count)) decode(i.uri,6144);
    for (auto& b : std::span(data.buffers,data.buffers_count)) {
        decode(b.uri,6144);
        require(b.size && b.size <= maxBinary,"Invalid glTF buffer length");
    }
    for (auto& view : std::span(data.buffer_views,data.buffer_views_count)) {
        require(view.buffer && view.size && view.offset <= view.buffer->size &&
                view.size <= view.buffer->size-view.offset,"Invalid glTF buffer view");
        require(!view.stride || (view.stride%4 == 0 && view.stride >= 4 && view.stride <= 252),
                "Invalid glTF buffer stride");
    }
    for (const auto& a : std::span(data.accessors,data.accessors_count)) {
        require(a.count && a.count <= maxSource && a.offset <= maxBinary,"Invalid glTF accessor dimensions");
        if (a.is_sparse) {
            const auto& s = a.sparse;
            require(s.count && s.count <= a.count && s.indices_buffer_view && s.values_buffer_view &&
                    s.indices_byte_offset <= maxBinary && s.values_byte_offset <= maxBinary,
                    "Invalid glTF sparse accessor dimensions");
        }
    }
    for (auto& n : std::span(data.nodes,data.nodes_count)) {
        decode(n.name);
        require(!n.has_matrix || !(n.has_translation || n.has_rotation || n.has_scale),
                "A glTF node cannot contain a matrix and TRS");
        if (n.has_rotation) {
            double squared{};
            for (float v:n.rotation) squared+=double(v)*v;
            const double length=std::sqrt(squared);
            if (!(std::abs(length-1.0)<=gltfQuaternionTolerance))
                throw std::invalid_argument("Normalize the rotation quaternion on glTF node "+
                                            std::to_string(&n-data.nodes));
            if (std::abs(squared-1.0)>2*std::numeric_limits<float>::epsilon()) {
                for (auto& v:n.rotation) v=float(v/length);
                roundedRotation=true;
            }
        }
        unsigned depth{};
        for (auto* parent = n.parent; parent; parent = parent->parent)
            require(++depth < 1024,"Cyclic or excessively deep glTF node hierarchy");
    }
    // No external buffers have been opened. Element bounds, actual
    // indices and finite attributes are checked again at conversion.
    require(validateMeshes(data,widths),"Invalid glTF structure");
}

void depend(Provenance& origin, uint32_t index) {
    if (index && !std::ranges::contains(origin.files,index)) origin.files.push_back(index);
}

TextureSampler sampling(const cgltf_sampler& input) {
    using Edge=TextureSampler::Edge;
    using Min=TextureSampler::Min;
    auto axis=[](cgltf_wrap_mode mode) {
        switch (mode) {
        case cgltf_wrap_mode_repeat: return Edge::Repeat;
        case cgltf_wrap_mode_clamp_to_edge: return Edge::Clamp;
        case cgltf_wrap_mode_mirrored_repeat: return Edge::Mirror;
        default: throw std::invalid_argument("Invalid glTF sampler wrap mode");
        }
    };
    Min min{};
    switch (input.min_filter) {
    case cgltf_filter_type_undefined:
    case cgltf_filter_type_linear_mipmap_linear: break;
    case cgltf_filter_type_nearest: min=Min::Nearest; break;
    case cgltf_filter_type_linear: min=Min::Linear; break;
    case cgltf_filter_type_nearest_mipmap_nearest: min=Min::NearestMipNearest; break;
    case cgltf_filter_type_linear_mipmap_nearest: min=Min::LinearMipNearest; break;
    case cgltf_filter_type_nearest_mipmap_linear: min=Min::NearestMipLinear; break;
    default: throw std::invalid_argument("Invalid glTF minification filter");
    }
    require(!input.mag_filter || input.mag_filter==cgltf_filter_type_nearest ||
            input.mag_filter==cgltf_filter_type_linear,"Invalid glTF magnification filter");
    return {axis(input.wrap_s),axis(input.wrap_t),input.mag_filter==cgltf_filter_type_nearest,min};
}
} // namespace

extern "C" int cosmic_gltf_int(const char* value) {
    const auto n = number(value);
    if (n >= 0 && n < INT32_MAX && std::trunc(n) == n) return int(n);
    invalidNumber = true;
    return 0;
}

extern "C" long long cosmic_gltf_size(const char* value) {
    const auto n = number(value);
    if (n >= 0 && n <= maxBinary && std::trunc(n) == n) return static_cast<long long>(n);
    invalidNumber = true;
    return 0;
}

extern "C" float cosmic_gltf_float(const char* value) {
    const auto n = number(value);
    if (std::abs(n) <= std::numeric_limits<float>::max()) return float(n);
    invalidNumber = true;
    return 0;
}

Gltf::Gltf(Files& inputs, const std::string& location,std::span<const Selection> materials)
    : files(inputs), path(location), file(files.add(path,maxBinary)), source(files.read(file)) {
    auto raw = bytes(*source);
    if (raw.size() >= 4 && word(raw,0) == 0x46546c67) {
        require(word(raw,4) == 2 && word(raw,8) == raw.size(),"Invalid GLB version or length");
        const auto size = word(raw,12);
        require(word(raw,16) == 0x4e4f534a && size%4 == 0 && size <= raw.size()-20,"Invalid GLB JSON chunk");
        // GLB 2.0 allows extension chunks following the standard chunks.
        // Leave their payload in the immutable source and never expose its
        // bytes through the embedded buffer, even for an empty BIN.
        auto tail=raw.subspan(size_t(20)+size);
        bool second=true;
        while (!tail.empty()) {
            checkStop(files.cancellation());
            require(tail.size()>=8,"Truncated GLB chunk");
            const auto length=word(tail,0), type=word(tail,4);
            require(length%4==0 && length<=tail.size()-8,"Invalid GLB chunk length");
            require(type!=0x4e4f534a,"Duplicate GLB JSON chunk");
            if (type==0x004e4942) {
                require(second,"Invalid GLB binary chunk position");
                bin=tail.subspan(8,length);
            }
            second=false;
            tail=tail.subspan(size_t(8)+length);
        }
        raw = raw.subspan(20,size);
    }
    json = checkedJson(raw,bindings,&inlineData,{materials});
    cgltf_options options{};
    options.type = cgltf_file_type_gltf;
    options.memory.user_data = &parserBytes;
    options.memory.alloc_func = [](void* context, size_t size) -> void* {
        auto& total = *static_cast<size_t*>(context);
        if (size > 384*MiB-total) return nullptr;
        total += size;
        return std::malloc(size);
    };
    options.memory.free_func = [](void*,void* allocation) { std::free(allocation); };
    cgltf_data* parsed{};
    invalidNumber = false;
    const auto result = cgltf_parse(&options,json.data(),json.size(),&parsed);
    model.reset(parsed);
    require(result == cgltf_result_success && !invalidNumber,"Cannot parse glTF or invalid numeric field");
    validate(*model,roundedRotation,morphWidths);
    // cgltf leaves pointer targets unbound. Validate the referenced
    // object and array width before exposing an ordinary node channel.
    std::unordered_map<const void*,uint32_t> groups;
    for (auto& entry:bindings.pointers) {
        require(entry.clip<model->animations_count && entry.channel<model->animations[entry.clip].channels_count &&
                (entry.component() || entry.index<model->nodes_count),"Invalid animation pointer binding");
        auto& channel=model->animations[entry.clip].channels[entry.channel];
        require(!channel.target_node && channel.target_path==cgltf_animation_path_type_invalid &&
                channel.sampler && pointerTargets.emplace(&channel,&entry).second,
                "Invalid or duplicate glTF animation pointer");
        if (entry.component()) {
            const animation::Parameter target{0,entry.target};
            if (target.material()) {
                require(entry.index<model->materials_count,"Missing animated material");
                if (animatedCoordinates.empty()) animatedCoordinates.resize(model->materials_count);
                if (target.texture()) animatedCoordinates[entry.index]=1;
                entry.group=groups.try_emplace(model->materials+entry.index,uint32_t(groups.size())).first->second;
                continue;
            }
            const bool camera=target.camera();
            require(entry.index<(camera ? model->cameras_count : model->lights_count),
                    "Missing animation component");
            const void* key=camera ? static_cast<const void*>(model->cameras+entry.index) :
                                     static_cast<const void*>(model->lights+entry.index);
            entry.group=groups.try_emplace(key,uint32_t(groups.size())).first->second;
            continue;
        }
        channel.target_node=&model->nodes[entry.index];
        channel.target_path=entry.path;
        if (animation::Parameter{0,entry.target}.lightProfile())
            require(channel.target_node->light,"Missing animated light");
        if (entry.path==cgltf_animation_path_type_weights) {
            const auto width=morphWidth(channel.target_node->mesh);
            require(width && (entry.element==UINT32_MAX || entry.element<width),
                    "Animation pointer addresses a missing morph weight");
        }
    }
    if (!groups.empty()) {
        targetNodes.resize(groups.size());
        std::vector<std::vector<uint32_t>> meshGroups;
        if (!animatedCoordinates.empty()) {
            meshGroups.resize(model->meshes_count);
            for (size_t i=0;i<model->meshes_count;++i) {
                auto& local=meshGroups[i];
                const auto add=[&](const cgltf_material* material) {
                    if (const auto it=groups.find(material);it!=groups.end()) local.push_back(it->second);
                };
                const auto& mesh=model->meshes[i];
                for (const auto& part:std::span(mesh.primitives,mesh.primitives_count)) {
                    add(part.material);
                    for (const auto& variant:std::span(part.mappings,part.mappings_count)) add(variant.material);
                }
                std::ranges::sort(local);
                local.erase(std::ranges::unique(local).begin(),local.end());
            }
        }
        size_t remaining=maxEdges;
        for (auto& node:std::span(model->nodes,model->nodes_count)) {
            const auto bind=[&](const void* item) {
                if (auto match=groups.find(item);match!=groups.end())
                    targetNodes[match->second].push_back(&node);
            };
            if (node.camera) bind(node.camera);
            if (node.light) bind(node.light);
            if (node.mesh && !meshGroups.empty()) {
                const auto& local=meshGroups[node.mesh-model->meshes];
                require(local.size()<=remaining,"Excessive animated material bindings");
                remaining-=local.size();
                for (const auto group:local) targetNodes[group].push_back(&node);
            }
        }
    }
    for (const auto* name:std::span(model->extensions_required,model->extensions_required_count)) {
        const std::string_view extension(name);
        if (extension=="KHR_mesh_quantization") quantized=true;
        if (extension=="KHR_draco_mesh_compression") dracoRequired=true;
        if (extension=="EXT_meshopt_compression") extMeshopt=true;
        if (extension=="KHR_meshopt_compression") khrMeshopt=true;
    }
    size_t cursor{};
    for (const auto& mesh:std::span(model->meshes,model->meshes_count))
        for (const auto& part:std::span(mesh.primitives,mesh.primitives_count))
            if (part.has_draco_mesh_compression) {
                require(cursor<bindings.dracoIds.size(),"Missing Draco attribute map");
                dracoAttributes.emplace(&part,std::move(bindings.dracoIds[cursor++]));
            }
    require(cursor==bindings.dracoIds.size(),"Unexpected Draco attribute map");
    for (const auto& entry:bindings.curves) {
        require(entry.clip<model->animations_count && entry.channel<model->animations[entry.clip].channels_count &&
                entry.view<model->buffer_views_count,"Invalid animation curve binding");
        const auto& channel=model->animations[entry.clip].channels[entry.channel];
        const auto& view=model->buffer_views[entry.view];
        const auto* sampler=channel.sampler;
        const auto* address=pointer(channel);
        require((entry.parameter ? (address && animation::Parameter{0,address->target}.parameterCurves()) :
                channel.target_node && (entry.transform ? channel.target_path==cgltf_animation_path_type_translation :
                channel.target_path==cgltf_animation_path_type_weights && morphWidth(channel.target_node->mesh))) &&
                sampler &&
                sampler->interpolation==cgltf_interpolation_type_linear &&
                sampler->input && sampler->input->count<=2 && sampler->output &&
                sampler->output->component_type==cgltf_component_type_r_32f &&
                !view.stride && !view.type && !view.has_meshopt_compression && view.offset%4==0,
                "Invalid animation curve channel or binary range");
        require(curveViews.emplace(&channel,&view).second,"Duplicate animation curve binding");
    }
    for (const auto& entry:bindings.orderedWeights) {
        require(entry.mesh<model->meshes_count && entry.view<model->buffer_views_count,
                "Invalid ordered skin binding");
        const auto& mesh=model->meshes[entry.mesh];
        require(entry.primitive<mesh.primitives_count,"Invalid ordered skin primitive");
        const auto& p=mesh.primitives[entry.primitive];
        const auto& view=model->buffer_views[entry.view];
        const auto* positions=cgltf_find_accessor(&p,cgltf_attribute_type_position,0);
        require(positions && cgltf_find_accessor(&p,cgltf_attribute_type_joints,0) &&
                cgltf_find_accessor(&p,cgltf_attribute_type_weights,0) &&
                !view.stride && !view.type && !view.has_meshopt_compression && view.offset%4==0 &&
                positions->count<=view.size/sizeof(OrderedSkin) &&
                (view.size-positions->count*sizeof(OrderedSkin))%sizeof(double)==0,
                "Invalid ordered skin range");
        require(orderedViews.emplace(&p,&view).second,"Duplicate ordered skin binding");
    }
    for (const auto& entry:bindings.dualWeights) {
        require(entry.mesh<model->meshes_count && entry.view<model->buffer_views_count,
                "Invalid dual quaternion weight binding");
        const auto& mesh=model->meshes[entry.mesh];
        require(entry.primitive<mesh.primitives_count,"Invalid dual quaternion primitive");
        const auto& p=mesh.primitives[entry.primitive];
        const auto& view=model->buffer_views[entry.view];
        const auto* positions=cgltf_find_accessor(&p,cgltf_attribute_type_position,0);
        require(positions && cgltf_find_accessor(&p,cgltf_attribute_type_joints,0) &&
                cgltf_find_accessor(&p,cgltf_attribute_type_weights,0) &&
                !view.stride && !view.type && !view.has_meshopt_compression && view.offset%4==0 &&
                view.size/sizeof(float)==positions->count && view.size%sizeof(float)==0,
                "Invalid dual quaternion weight range");
        require(dualViews.emplace(&p,&view).second,"Duplicate dual quaternion binding");
    }
    for (const auto& [skinIndex,viewIndex]:bindings.associateBinds) {
        require(skinIndex<model->skins_count && viewIndex<model->buffer_views_count,
                "Invalid associate skin binding");
        const auto& skin=model->skins[skinIndex];
        const auto& view=model->buffer_views[viewIndex];
        require(skin.joints_count && view.size &&
                view.size%sizeof(AssociateFrame)==0 && view.size/sizeof(AssociateFrame)<skin.joints_count &&
                !view.stride && !view.type && !view.has_meshopt_compression && view.offset%4==0,
                "Invalid associate skin frame range");
        require(associateViews.emplace(&skin,&view).second,"Duplicate associate skin frame binding");
    }
    for (const auto& [skinIndex,viewIndex]:bindings.dualBinds) {
        require(skinIndex<model->skins_count && viewIndex<model->buffer_views_count,
                "Invalid dual quaternion skin binding");
        const auto& skin=model->skins[skinIndex];
        const auto& view=model->buffer_views[viewIndex];
        const auto bytes=skin.joints_count*sizeof(double);
        require(skin.inverse_bind_matrices && skin.joints_count &&
                (view.size==9*bytes || (!bindings.orderedWeights.empty() && view.size==12*bytes)) &&
                !view.stride && !view.type &&
                !view.has_meshopt_compression && view.offset%4==0,"Invalid dual quaternion bind range");
        require(bindViews.emplace(&skin,&view).second,"Duplicate dual quaternion bind range");
    }
    for (const auto& [nodeIndex,viewIndex]:bindings.dualRest) {
        require(nodeIndex<model->nodes_count && viewIndex<model->buffer_views_count,
                "Invalid dual quaternion rest binding");
        const auto& node=model->nodes[nodeIndex];
        const auto& view=model->buffer_views[viewIndex];
        require(!node.has_matrix && (view.size==7*sizeof(double) ||
                (!bindings.orderedWeights.empty() && view.size==10*sizeof(double))) && !view.stride && !view.type &&
                !view.has_meshopt_compression && view.offset%4==0,"Invalid dual quaternion rest range");
        require(restViews.emplace(&node,&view).second,"Duplicate dual quaternion rest range");
    }
    for (const auto& [meshIndex,viewIndex]:bindings.morphNormals) {
        require(meshIndex<model->meshes_count && viewIndex<model->buffer_views_count,"Invalid morph normal binding");
        const auto& mesh=model->meshes[meshIndex];
        const auto& view=model->buffer_views[viewIndex];
        require(morphWidth(&mesh) && !view.stride && !view.type && !view.has_meshopt_compression &&
                view.offset%4==0,"Invalid polygonal morph normal range");
        uint64_t vertices{};
        for (const auto& p:std::span(mesh.primitives,mesh.primitives_count)) {
            const auto* positions=cgltf_find_accessor(&p,cgltf_attribute_type_position,0);
            const auto* normals=cgltf_find_accessor(&p,cgltf_attribute_type_normal,0);
            const bool stroke=p.type==cgltf_primitive_type_points || p.type==cgltf_primitive_type_lines ||
                              p.type==cgltf_primitive_type_line_strip || p.type==cgltf_primitive_type_line_loop;
            require(positions && (normals ? normals->count==positions->count : stroke),
                    "Polygonal morph normals need explicit source normals");
            vertices+=positions->count;
            for (const auto& target:std::span(p.targets,p.targets_count))
                for (const auto& a:std::span(target.attributes,target.attributes_count))
                    require(a.type!=cgltf_attribute_type_normal,"Conflicting generated and authored morph normals");
        }
        require(vertices*8==view.size && normalViews.emplace(&mesh,&view).second,
                "Wrong polygonal morph normal payload size or duplicate binding");
    }
    buffers.resize(model->buffers_count);
}

uint32_t Gltf::externalFile(std::string_view uri, uint64_t limit) {
    const auto name = localUri(path,uri);
    const auto index = files.add(name,limit);
    if (index != file) dependencies.emplace(name.substr(path.rfind('/')+1));
    return index;
}

void Gltf::recordDependencies(Source& target) const {
    target.dependencies.emplace(dependencies.begin(),dependencies.end());
    target.dependencySourceSha256 = dependencyDigest(bytes(*source));
}

Bytes Gltf::view(const cgltf_buffer_view& v, Provenance& origin) {
    if (v.has_meshopt_compression) {
        const auto required=v.meshopt_compression.is_khr ? khrMeshopt : extMeshopt;
        if (required || (!v.buffer->uri && (v.buffer!=model->buffers || bin.empty())))
            return compressed(v,origin);
        // Prefer a complete optional ordinary stream. This avoids
        // fetching a redundant sidecar and preserves unfiltered values.
        usedMeshoptFallback=true;
    }
    return buffer(*v.buffer,origin).subspan(v.offset,v.size);
}

Bytes Gltf::buffer(const cgltf_buffer& record, Provenance& origin) {
    const auto index = size_t(&record-model->buffers);
    auto& input = buffers.at(index);
    if (input.data.empty()) {
        const auto length = record.size;
        if (!record.uri) {
            require(!index && length <= bin.size() && bin.size()-length <= 3,"Missing or invalid GLB binary data");
            input.data = bin.first(length);
        } else {
            const std::string_view uri(record.uri);
            if (uri.starts_with("data:")) input.owner = base64(inlineData.buffers.at(index),false,files.cancellation());
            else {
                input.file = externalFile(uri,maxBinary);
                input.owner = files.read(input.file);
            }
            require(input.owner->size() == length,"glTF buffer does not match byteLength");
            input.data = bytes(*input.owner);
        }
    }
    depend(origin,input.file);
    return input.data;
}

Image Gltf::image(const cgltf_texture_view& texture, Provenance& origin) {
    if (!texture.texture) return {};
    const auto match=bindings.codecImages.find(size_t(texture.texture-model->textures));
    const auto* codec=match==bindings.codecImages.end() ? nullptr : &match->second;
    const auto* image=codec ? &model->images[codec->image] : texture.texture->image;
    require(image,"Missing glTF texture image");
    auto result=this->image(*image,origin);
    if (const auto* sampler=texture.texture->sampler) result.sampler=sampling(*sampler);
    if (codec) {
        require(result.mime.empty() || result.mime==codec->mime,"Texture extension and MIME type disagree");
        result.mime=codec->mime;
    }
    return result;
}

Image Gltf::image(const cgltf_image& input,Provenance& origin) {
    const auto* image=&input;
    require(bool(image->uri) != bool(image->buffer_view),"Invalid glTF image source");
    Image result;
    if (image->mime_type) result.mime = image->mime_type;
    if (image->buffer_view) {
        require(!result.mime.empty() && !image->buffer_view->stride &&
                image->buffer_view->size <= maxImage,"Invalid glTF image view");
        result.storage = Image::Storage::Embedded;
        result.embedded = view(*image->buffer_view,origin);
        // Keep a slice of a paged GLB or external binary. The parent
        // snapshot stays immutable and pageable throughout the material's life.
        const auto* record=image->buffer_view->buffer;
        const auto& parent=record->uri ? buffers.at(size_t(record-model->buffers)).owner : source;
        if (parent && parent->mapped() && !expandedViews.contains(image->buffer_view))
            result.backing=parent;
        // Some exporters include the buffer's four-byte alignment padding
        // in the embedded image view. Only PNG and JPEG end with a
        // nonzero marker. Strip at most the alignment bytes, then validate
        // the complete image as usual. Source and sidecar bytes stay intact.
        if ((result.mime=="image/png" || result.mime=="image/jpeg") && !(image->buffer_view->offset%4) &&
            !(result.embedded.size()%4) && result.embedded.size()>=4)
            for (unsigned i=0;i<3 && result.embedded.back()==0;++i)
                result.embedded=result.embedded.first(result.embedded.size()-1);
    } else if (std::string_view(image->uri).starts_with("data:")) {
        result.storage = Image::Storage::Base64;
        result.uri = inlineData.images.at(size_t(image-model->images));
        const auto type = result.uri.substr(5,result.uri.find(';')-5);
        require(result.mime.empty() || result.mime == type,"Inconsistent image MIME type");
        result.mime = type;
    } else {
        result.storage = Image::Storage::External;
        result.file = externalFile(image->uri,maxImage);
        depend(origin,result.file);
    }
    require(result.mime.empty() || result.mime=="image/png" || result.mime=="image/jpeg" ||
            std::ranges::any_of(textureCodecs,[&](const auto& codec){return result.mime==codec.mime;}),
            "Unsupported glTF texture MIME type");
    return result;
}

} // namespace cosmic::content::detail
