#include "GltfReader.h"
#include "MaterialUV.h"
#include "Accessor.h"
#include "SkinDecode.h"
#include <Animation/WeightCurves.hpp>
#include <Scene/LightJson.h>

#include <glm/gtc/type_ptr.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cmath>
#include <tuple>
#include <unordered_set>

namespace cosmic::content::detail {
namespace {
template<class T>
class Names {
public:
    Names(const T* items,size_t count,std::span<const std::string> bindings,const MeshAliases* groups=nullptr,
          std::span<const std::string> slots={},std::span<const std::string> prior={},
          std::span<const std::string> named={})
        : values(items,count), keys(bindings), aliases(groups) {
        require(keys.size()==count,"Inconsistent glTF resource table");
        for (auto alternates:{slots,prior,named}) {
            require(alternates.empty() || alternates.size()==count,"Inconsistent glTF slot table");
            for (size_t i=0;i<alternates.size();++i) if (!alternates[i].empty() && alternates[i]!=keys[i]) {
                auto [entry,unique]=byBinding.emplace(alternates[i],&values[i]);
                if (!unique && entry->second!=&values[i]) entry->second=nullptr;
            }
        }
        for (size_t i=0; i<count; ++i) {
            const auto& item = values[i];
            const auto binding = byBinding.emplace(keys[i],&item);
            const bool shared=aliases && aliases->contains(keys[i]);
            if (!binding.second && !shared) binding.first->second = nullptr;
            if (!item.name || !*item.name) continue;
            const auto [it,inserted] = names.emplace(item.name,&item);
            if (!inserted && (!shared || it->second!=binding.first->second)) it->second = nullptr;
        }
    }

    const T* named(const std::string& name,bool allowGroup=false) const {
        const auto it = names.find(name);
        if (it == names.end()) throw std::invalid_argument("No glTF resource named "+name);
        if (!it->second || (!allowGroup && aliases && aliases->contains(keys[it->second-values.data()])))
            throw std::invalid_argument("Ambiguous glTF resource name "+name);
        return it->second;
    }

    const T* resolve(const Selection& selector,const T* attached=nullptr) const {
        if (auto* name = std::get_if<std::string>(&selector.select)) return named(*name);
        if (auto* index = std::get_if<uint32_t>(&selector.select)) {
            if (!selector.binding.empty()) {
                const auto found = byBinding.find(selector.binding);
                if (found==byBinding.end() || !found->second)
                    throw std::invalid_argument(selector.name+" no longer identifies one glTF resource or identical group. "
                        "Give distinct source resources unique names and remap the recipe selector.");
                if (attached && aliases && aliases->contains(selector.binding) &&
                    keys[attached-values.data()]==selector.binding) return attached;
                return found->second;
            }
            require(*index < values.size(),"No glTF resource at selected index");
            return &values[*index];
        }
        return nullptr;
    }

    // Bare legacy selectors are positional. Only a verified group binding
    // selects multiple source rows, including on cold recipe opens.
    template<class Apply>
    void each(const Selection& selector,const T* match,Apply apply) const {
        if (aliases && !selector.binding.empty()) {
            const auto group=aliases->find(selector.binding);
            if (group!=aliases->end()) {
                for (auto index:group->second) apply(&values[index]);
                return;
            }
        }
        apply(match);
    }

    Selection select(const T* item, AssetId id, std::string_view kind) const {
        Selection result{id};
        if (!item) result.name = "Default material";
        else {
            const auto index = uint32_t(item-values.data());
            if (item->name && *item->name && names.at(item->name) &&
                (!aliases || !aliases->contains(keys[index]))) {
                result.select = result.name = item->name;
            } else {
                result.name = item->name && *item->name ? item->name : std::string(kind)+" "+std::to_string(index);
                result.select = index;
                result.binding = keys[index];
                if (!byBinding.at(result.binding))
                    throw std::invalid_argument(result.name+" is indistinguishable from another glTF "+
                        std::string(kind)+". Give each resource a unique name before importing.");
            }
        }
        return result;
    }
private:
    std::span<const T> values;
    std::span<const std::string> keys;
    const MeshAliases* aliases;
    std::unordered_map<std::string_view,const T*> names, byBinding;
};

// Rigid morph weights belong to a placement. A single mesh may be used
// at several different poses, and any one of them can be reauthored
// without changing the others. Keep the existing selector for a single
// placement, including resource-only files with no nodes.
struct RigidPoses {
    struct Instance { const cgltf_node* node; std::string binding; };
    std::unordered_map<std::string_view,std::vector<Instance>> groups;
    std::unordered_map<std::string_view,const cgltf_node*> bindings;

    RigidPoses(const Gltf& gltf,std::span<const uint8_t> active) {
        const auto& data=gltf.data();
        for (size_t i=0;i<active.size();++i) {
            const auto& node=data.nodes[i];
            if (!active[i] || node.skin || !node.mesh || !node.mesh->primitives_count ||
                !gltf.morphWidth(node.mesh)) continue;
            const auto& key=gltf.bindings.meshes[node.mesh-data.meshes];
            groups[key].push_back({&node,{}});
        }
        // Use the named hierarchy and the source mesh identity, never
        // the editable weights or transform. Equal paths keep their
        // authored occurrence order. Cache common ancestors once.
        std::unordered_map<const cgltf_node*,Digest> paths;
        std::vector<const cgltf_node*> trail;
        for (auto& [mesh,instances]:groups) {
            if (instances.size()<2) continue;
            std::map<std::array<uint8_t,32>,uint32_t> next;
            for (auto& pose:instances) {
                trail.clear();
                for (auto* p=pose.node;p && !paths.contains(p);p=p->parent) trail.push_back(p);
                for (auto p=trail.rbegin();p!=trail.rend();++p) {
                    Hasher path;
                    if ((*p)->parent) path.field(paths.at((*p)->parent));
                    path.field((*p)->name ? (*p)->name : "");
                    paths.emplace(*p,path.finish());
                }
                Hasher identity;
                identity.field("glTF rigid morph placement 1");
                identity.field(mesh);
                const auto& path=paths.at(pose.node);
                identity.field(path);
                identity.scalar(next[path.bytes]++);
                pose.binding=identity.finish().hex();
                require(bindings.emplace(pose.binding,pose.node).second,"Duplicate morph placement binding");
            }
        }
    }

    const cgltf_node* resolve(const Selection& row) const {
        const auto it=bindings.find(row.binding);
        return it==bindings.end() ? nullptr : it->second;
    }
};

struct SelectedMeshes {
    std::unordered_map<const cgltf_mesh*,const Selection*> declarations;
    std::unordered_map<const cgltf_node*,const Selection*> poses;
    bool empty() const { return declarations.empty(); }
    void add(const cgltf_mesh* mesh,const Selection& item,const cgltf_node* node=nullptr) {
        require(mesh,"Invalid mesh selection");
        const auto [it,inserted]=declarations.emplace(mesh,node ? nullptr : &item);
        if (node) require(!it->second && poses.emplace(node,&item).second,"Duplicate morph placement selection");
        else require(inserted,"Duplicate mesh selection");
    }
    const Selection* find(const cgltf_node& node) const {
        const auto entry=declarations.find(node.mesh);
        if (entry==declarations.end()) return nullptr;
        if (entry->second) return entry->second;
        const auto pose=poses.find(&node);
        require(pose!=poses.end(),"Missing a selection for a morph placement");
        return pose->second;
    }
};

uint32_t scalarChannel(yyjson_val* value) {
    constexpr std::string_view names="rgbal";
    const auto channel=scene::json::text(value);
    require(channel.size()==1 && names.contains(channel),"Unknown scalar texture channel");
    return uint32_t(names.find(channel));
}

enum class TextureSchema { Cosmic, Gltf };

cgltf_texture_view textureView(yyjson_val* map,const cgltf_data& data,TextureSchema schema=TextureSchema::Cosmic) {
    // glTF permits zero fractional parts and exponent notation on integer
    // values. Retain the strict interchange schema for internal map records.
    const bool gltf=schema==TextureSchema::Gltf;
    const auto index=[&](yyjson_val* value,size_t count,const char* message) {
        const double n=yyjson_get_num(value);
        require((gltf ? yyjson_is_num(value) : yyjson_is_uint(value)) &&
                n>=0 && n<double(count) && std::trunc(n)==n,message);
        return size_t(n);
    };
    cgltf_texture_view view{};
    view.texture=data.textures+index(yyjson_obj_get(map,"index"),data.textures_count,"Invalid material texture index");
    if (auto* set=yyjson_obj_get(map,"texCoord"))
        view.texcoord=int(index(set,size_t(INT_MAX)+1,"Invalid material texture UV set"));
    if (auto* extensions=yyjson_obj_get(map,"extensions")) {
        // Required extension support is checked at document load. Optional
        // metadata may accompany or replace a transform in a textureInfo.
        if (!gltf) scene::json::fields(extensions,{"KHR_texture_transform","COSMIC_texture_basis"});
        else require(yyjson_is_obj(extensions),"Invalid texture extensions");
        if (const auto* affine=yyjson_obj_get(extensions,"COSMIC_texture_basis")) {
            auto* values=yyjson_obj_get(affine,"basis");
            require(yyjson_arr_size(values)==4,"Invalid animated material UV basis");
            for (size_t i=0;i<4;++i) scene::json::scalar(yyjson_arr_get(values,i));
        }
        auto* input=yyjson_obj_get(extensions,"KHR_texture_transform");
        if (!gltf) scene::json::fields(input,{"offset","scale","rotation","texCoord"});
        else if (!input) return view;
        else require(yyjson_is_obj(input),"Invalid texture transform");
        view.has_transform=true;
        auto& t=view.transform;
        t.scale[0]=t.scale[1]=1;
        const auto pair=[&](const char* key,float* values) {
            if (auto* tuple=yyjson_obj_get(input,key)) {
                require(yyjson_arr_size(tuple)==2,"Invalid material texture transform");
                values[0]=scene::json::scalar(yyjson_arr_get(tuple,0));
                values[1]=scene::json::scalar(yyjson_arr_get(tuple,1));
            }
        };
        pair("offset",t.offset);
        pair("scale",t.scale);
        if (auto* angle=yyjson_obj_get(input,"rotation")) t.rotation=scene::json::scalar(angle);
        if (auto* set=yyjson_obj_get(input,"texCoord")) {
            t.has_texcoord=true;
            t.texcoord=int(index(set,size_t(INT_MAX)+1,"Invalid material texture UV override"));
        }
    }
    return view;
}

// Interchange textures may supply a scalar in a different component from
// the packed glTF convention. Keep the image and its authored mip chain
// intact. Only the binding changes, after its UV set has been resolved.
struct LayerChannels {
    std::unique_ptr<yyjson_doc,decltype(&yyjson_doc_free)> expressions{nullptr,yyjson_doc_free};
    std::array<uint32_t,materialMapCount> flags{};
    bool absoluteSpecular{};
    void read(yyjson_val* maps) {
        if (auto* value=yyjson_obj_get(maps,"absoluteSpecular")) {
            require(yyjson_is_true(value),"Expected an explicit specular reflectance");
            absoluteSpecular=true;
        }
        auto* channels=yyjson_obj_get(maps,"channels");
        if (!channels) return;
        scene::json::fields(channels,{"occlusionTexture","clearcoatTexture","clearcoatRoughnessTexture","transmissionTexture",
            "specularTexture","thicknessTexture","sheenColorTexture","sheenRoughnessTexture","anisotropyTexture",
            "iridescenceTexture","iridescenceThicknessTexture","diffuseTransmissionTexture","retroreflectionTexture"});
        require(yyjson_obj_size(channels)>0,"Expected material layer channel selectors");
        const auto read=[&](MaterialMap id,const char* key) {
            if (auto* input=yyjson_obj_get(channels,key)) {
                scene::json::fields(input,{"channel","complement"});
                auto& bits=flags[size_t(id)];
                if (auto* value=yyjson_obj_get(input,"channel"))
                    bits=(scalarChannel(value)+1)<<TextureSampler::channelShift;
                if (auto* value=yyjson_obj_get(input,"complement")) {
                    require(id==MaterialMap::CoatRoughness && yyjson_is_true(value),
                            "Only coat glossiness can complement a physical layer input");
                    bits|=TextureSampler::complement;
                }
                require(bits!=0,"Expected a material layer channel or complement");
            }
        };
        read(MaterialMap::Occlusion,"occlusionTexture");
        read(MaterialMap::Coat,"clearcoatTexture");
        read(MaterialMap::CoatRoughness,"clearcoatRoughnessTexture");
        read(MaterialMap::Transmission,"transmissionTexture");
        read(MaterialMap::Specular,"specularTexture");
        read(MaterialMap::Thickness,"thicknessTexture");
        read(MaterialMap::SheenColor,"sheenColorTexture");
        read(MaterialMap::SheenRoughness,"sheenRoughnessTexture");
        read(MaterialMap::Anisotropy,"anisotropyTexture");
        read(MaterialMap::Iridescence,"iridescenceTexture");
        read(MaterialMap::IridescenceThickness,"iridescenceThicknessTexture");
        read(MaterialMap::DiffuseTransmission,"diffuseTransmissionTexture");
        read(MaterialMap::Retroreflection,"retroreflectionTexture");
    }
    void apply(Paint& paint) const {
        const auto set=[&](size_t slot,Image& image,TextureSampler& sampler) {
            if (!flags[slot]) return;
            require(image.storage!=Image::Storage::None,"Material layer channel has no texture");
            image.sampler.bits|=flags[slot];
            sampler=image.sampler;
        };
        set(size_t(MaterialMap::Occlusion),paint.occlusion,paint.occlusion.sampler);
        set(size_t(MaterialMap::Coat),paint.coat,paint.film.strengthMap);
        set(size_t(MaterialMap::CoatRoughness),paint.coatRoughness,paint.film.roughnessMap);
        set(size_t(MaterialMap::Transmission),paint.transmission,paint.film.transmissionMap);
        for (size_t i=0;i<physicalMapCount;++i)
            set(baseMapCount+i,paint.physicalMaps[i],paint.physical.samplers[i]);
        if (absoluteSpecular) paint.physical.mask|=MaterialOptics::absoluteSpecular;
        require(paint.film.valid() && paint.physical.valid(),"Invalid material layer channels or reflectance");
    }
};

// Map-adjustment names address bindings, not image IDs. A single
// image can be used in several slots with different roles and weights.
void textureAdjustments(yyjson_val* maps,Paint& paint) {
    if (auto* halo=yyjson_obj_get(maps,"halo")) {
        paint.halo=scene::json::scalar(halo);
        require(paint.halo>=0 && paint.halo<=1 && (paint.halo==1 || paint.blend),
                "A view-dependent dissolve requires a blended material and a unit opacity");
    }
    auto* controls=yyjson_obj_get(maps,"adjustments");
    if (!controls) return;
    constexpr auto keys=std::span(textureExpressionTargets).first<materialMapCount>();
    require(yyjson_is_obj(controls) && yyjson_obj_size(controls)>0,"Expected material map adjustments");
    std::array<bool,materialMapCount> seen{};
    size_t i{},count{};
    yyjson_val *key{},*value{};
    yyjson_obj_foreach(controls,i,count,key,value) {
        const auto found=std::ranges::find(keys,scene::json::text(key));
        require(found!=keys.end(),"Unknown adjusted material map");
        const auto index=size_t(found-keys.begin());
        require(!seen[index],"Duplicate material map adjustment");
        seen[index]=true;
        scene::json::fields(value,{"bias","gain"});
        auto& control=paint.adjust[index];
        control.bias=scene::json::scalar(yyjson_obj_get(value,"bias"));
        control.gain=scene::json::scalar(yyjson_obj_get(value,"gain"));
        require(control.valid() && control!=TextureAdjust{},"Expected a finite map adjustment");
    }
}

// Separate maps in converted materials retain distinct source images and
// samplers. Resolve them through the regular image loader so texture limits,
// dependencies, UV sets and content change detection stay identical.
LayerChannels scalarMaps(const cgltf_material& material, const cgltf_data& data, Paint& paint, auto& image) {
    LayerChannels layers;
    constexpr std::array keys{"roughnessTexture","metallicTexture","opacityTexture","heightTexture","shininessTexture"};
    static_assert(keys.size()==scalarMapCount);
    bool seen=false;
    for (const auto& extension : std::span(material.extensions,material.extensions_count)) {
        if (!extension.name || std::string_view(extension.name)!="COSMIC_material_maps") continue;
        require(!seen && extension.data,"Invalid or duplicate COSMIC_material_maps");
        seen=true;
        const auto size=std::char_traits<char>::length(extension.data);
        require(size && size<=2*MiB,"Oversized COSMIC_material_maps");
        std::unique_ptr<yyjson_doc,decltype(&yyjson_doc_free)> storage(
            yyjson_read(extension.data,size,0),yyjson_doc_free);
        require(bool(storage),"Malformed COSMIC_material_maps");
        auto* maps=yyjson_doc_get_root(storage.get());
        scene::json::fields(maps,{keys[0],keys[1],keys[2],keys[3],keys[4],"roughnessFactor","metallicFactor",
                                 "channels","absoluteSpecular","adjustments","halo","linearColorFactor",
                                 "expressions","rotation","refraction","baseColorRGBOnly"});
        if (auto* mode=yyjson_obj_get(maps,"baseColorRGBOnly")) {
            require(yyjson_is_true(mode),"Expected true for RGB-only base color");
            paint.expressions.baseColorRGBOnly=true;
        }
        if (auto* color=yyjson_obj_get(maps,"linearColorFactor")) {
            require(yyjson_arr_size(color)==3,"Expected a linear material RGB multiplier");
            for (size_t c=0;c<3;++c) {
                const auto value=scene::json::scalar(yyjson_arr_get(color,c));
                require(value>=0 && value<=65504,"Linear material color exceeds the finite HDR range");
                paint.color[c]=value;
            }
        }
        textureAdjustments(maps,paint);
        layers.read(maps);
        require(yyjson_obj_size(maps)>0,"Expected material map bindings");
        require(!yyjson_obj_get(maps,keys[0]) || !yyjson_obj_get(maps,keys[4]),
                "Choose a roughness or shininess texture");
        constexpr std::array factors{"roughnessFactor","metallicFactor"};
        for (size_t i=0;i<factors.size();++i) if (auto* v=yyjson_obj_get(maps,factors[i])) {
            require(!yyjson_obj_get(maps,keys[i]) && (i || !yyjson_obj_get(maps,keys[4])),
                    "Conflicting scalar texture and factor");
            const auto value=scene::json::scalar(v);
            require(value>=0 && value<=1,"Expected a scalar material factor in [0,1]");
            if (paint.profile.unlit()) continue;
            auto& binding=paint.scalarBindings[i];
            binding.constant=true;
            binding.scale=value;
        }
        for (size_t i=0;i<keys.size();++i) if (auto* map=yyjson_obj_get(maps,keys[i])) {
            scene::json::fields(map,{"index","texCoord","channel","invert","scale","complement","extensions"});
            const auto view=textureView(map,data);
            auto& binding=paint.scalarBindings[i];
            if (auto* value=yyjson_obj_get(map,"channel")) binding.channel=scalarChannel(value);
            if (auto* value=yyjson_obj_get(map,"invert")) {
                require(yyjson_is_bool(value),"Expected a scalar texture inversion flag");
                binding.invert=yyjson_get_bool(value);
            }
            if (auto* value=yyjson_obj_get(map,"scale")) binding.scale=scene::json::scalar(value);
            bool complement{};
            if (auto* value=yyjson_obj_get(map,"complement")) {
                require((i==0 || i==2) && yyjson_is_true(value) && !binding.invert,
                        "Expected scaled glossiness or transparency");
                complement=true;
            }
            require((i==3 || binding.scale>=0) && binding.valid(),"Invalid scalar texture scale");
            if (paint.profile.unlit() && i!=2) continue;
            auto& source=paint.scalarMaps[i];
            source=image(view);
            if (complement) source.sampler.bits|=TextureSampler::complement;
            binding.sampler=source.sampler;
        }
        if (yyjson_obj_get(maps,"expressions") || yyjson_obj_get(maps,"rotation") ||
            yyjson_obj_get(maps,"refraction"))
            layers.expressions=std::move(storage);
    }
    return layers;
}

// Bind the independent inputs after the conventional sockets. This
// keeps the legacy sampler stream range available to the primary maps.
void textureExpressions(const LayerChannels& channels,const Gltf& scene,const cgltf_material& material,
                        Paint& paint,auto& image) {
    if (!channels.expressions) return;
    const auto& data=scene.data();
    auto* maps=yyjson_doc_get_root(channels.expressions.get());
    auto* expressions=yyjson_obj_get(maps,"expressions");
    require(!expressions || (yyjson_is_obj(expressions) && yyjson_obj_size(expressions)>0),
            "Expected material texture expressions");
    std::array<yyjson_val*,textureExpressionTargets.size()> groups{};
    size_t i{},count{};
    yyjson_val *key{},*list{};
    yyjson_obj_foreach(expressions,i,count,key,list) {
        const auto found=std::ranges::find(textureExpressionTargets,scene::json::text(key));
        require(found!=textureExpressionTargets.end(),"Unknown expression target");
        auto& group=groups[size_t(found-textureExpressionTargets.begin())];
        require(!group && yyjson_is_arr(list) && yyjson_arr_size(list),"Expected a unique, nonempty expression");
        group=list;
    }
    auto& program=paint.expressions;
    struct Operand {
        cgltf_texture_view view;
        size_t step;
        bool direct;
    };
    std::vector<Operand> operands;
    std::array<size_t,textureExpressionTargets.size()> offsets{};
    const auto dormant=[&](uint32_t slot) {
        return paint.profile.unlit() && slot!=uint32_t(MaterialMap::Color) &&
               slot!=uint32_t(MaterialMap::Opacity);
    };
    for (uint32_t slot=0;slot<groups.size();++slot) if (auto* group=groups[slot]) {
        offsets[slot]=program.steps.size();
        require(yyjson_arr_size(group)<=TextureExpressions::maxSteps-program.steps.size(),
                "Texture expression exceeds its operation budget");
        yyjson_val* item{};
        yyjson_arr_foreach(group,i,count,item) {
            auto& step=program.steps.emplace_back();
            step.target=slot;
            if (auto* primary=yyjson_obj_get(item,"primary")) {
                scene::json::fields(item,{"primary"});
                require(yyjson_is_true(primary),"Expected primary texture input");
                step.op=TextureStep::primary;
            } else if (auto* mode=yyjson_obj_get(item,"blend")) {
                scene::json::fields(item,{"blend","opacity","isolated","reverse"});
                require(yyjson_is_uint(mode) && yyjson_get_uint(mode)>=TextureStep::firstBlend &&
                        yyjson_get_uint(mode)<=TextureStep::lastBlend,"Invalid texture blend mode");
                step.op=uint32_t(yyjson_get_uint(mode));
                if (auto* opacity=yyjson_obj_get(item,"opacity")) step.opacity=scene::json::scalar(opacity);
                const auto flag=[&](const char* name,uint32_t bit) {
                    if (auto* value=yyjson_obj_get(item,name)) {
                        require(yyjson_is_true(value),"Expected an enabled texture operator");
                        step.op|=bit;
                    }
                };
                flag("isolated",TextureStep::isolated);
                flag("reverse",TextureStep::reverse);
            } else {
                scene::json::fields(item,{"index","texCoord","extensions","affine","direct"});
                auto* direct=yyjson_obj_get(item,"direct");
                require(!direct || yyjson_is_true(direct),"Invalid direct texture coordinate flag");
                if (auto* values=yyjson_obj_get(item,"affine")) {
                    require(yyjson_arr_size(values)==step.affine.size(),"Invalid texture sample affine");
                    for (size_t j=0;j<step.affine.size();++j)
                        step.affine[j]=scene::json::scalar(yyjson_arr_get(values,j));
                }
                // Validate dormant PBR operands without opening their images,
                // or reserving any coordinate on an unlit primitive.
                const auto view=textureView(item,data);
                if (dormant(slot)) continue;
                operands.push_back({view,program.steps.size()-1,direct!=nullptr});
            }
        }
    }
    // Keep sample/image order fixed. If a large stack can spill into
    // direct vertex reads, reserve local slots for all keyed placements
    // first. Static inputs can retain their own affine in the program.
    const size_t used=paint.mapping ? (paint.secondary ? 2+paint.additional.size() : 1) : paint.transforms.size();
    std::vector<bool> moving;
    // An explicitly direct operand also needs a pose row when its
    // material would fit entirely in the shared coordinate table.
    if (paint.animatedCoordinates && (used+operands.size()>maxTextureCoordinates ||
        std::ranges::any_of(operands,&Operand::direct))) {
        moving.resize(program.steps.size());
        const auto index=size_t(&material-data.materials);
        for (const auto& pointer:scene.bindings.pointers) if (pointer.index==index) {
            const animation::Parameter field{0,pointer.target};
            if (!field.textureLayer()) continue;
            const auto group=field.textureIndex();
            require(field.layerStep()<yyjson_arr_size(groups.at(group)),"Missing animated texture operand");
            moving.at(offsets[group]+field.layerStep())=true;
        }
    }
    paint.expressionMaps.resize(operands.size());
    const auto bind=[&](size_t operand,bool animated) {
        const auto& source=operands[operand];
        auto& step=program.steps[source.step];
        auto& input=paint.expressionMaps[operand];
        // Variant layout resolution assigns the final vertex stream.
        // Keep a pose row even if the rest transform is the identity.
        if (animated) step.animatedPlacement.emplace();
        input=image(source.view,maxTextureCoordinates,&step,source.direct);
        if (step.direct()) {
            step.sampler.bits|=input.sampler.bits&255u;
            if (animated) step.animatedPlacement->source=step.vertexStream();
        } else {
            step.animatedPlacement.reset();
            step.sampler=input.sampler;
        }
    };
    if (!moving.empty()) for (size_t j=0;j<operands.size();++j)
        if (moving[operands[j].step]) bind(j,true);
    for (size_t j=0;j<operands.size();++j)
        if (moving.empty() || !moving[operands[j].step]) bind(j,false);
    if (auto* rotation=yyjson_obj_get(maps,"rotation")) {
        require(program.rotated(),"Missing anisotropy angle input");
        scene::json::fields(rotation,{"channel","bias","gain","scale"});
        if (auto* value=yyjson_obj_get(rotation,"channel")) program.rotationChannel=scalarChannel(value);
        if (auto* value=yyjson_obj_get(rotation,"bias")) program.rotationAdjust.bias=scene::json::scalar(value);
        if (auto* value=yyjson_obj_get(rotation,"gain")) program.rotationAdjust.gain=scene::json::scalar(value);
        if (auto* value=yyjson_obj_get(rotation,"scale")) program.rotationScale=scene::json::scalar(value);
    }
    if (auto* control=yyjson_obj_get(maps,"refraction")) {
        scene::json::fields(control,{"mode","filter","iorChannel","filterChannel",
                                     "iorBias","iorGain","filterBias","filterGain"});
        auto& r=program.refraction;
        if (auto* mode=yyjson_obj_get(control,"mode")) {
            require(yyjson_is_uint(mode) && yyjson_get_uint(mode)<=RefractionInputs::fresnelLoss,
                    "Invalid transmission mode");
            r.mode=uint32_t(yyjson_get_uint(mode));
        }
        if (auto* filter=yyjson_obj_get(control,"filter")) {
            require(yyjson_arr_size(filter)==r.filter.size(),"Expected a transmission filter color");
            for (size_t j=0;j<r.filter.size();++j)
                r.filter[j]=scene::json::scalar(yyjson_arr_get(filter,j));
        }
        if (auto* v=yyjson_obj_get(control,"iorChannel")) r.iorChannel=scalarChannel(v);
        if (auto* v=yyjson_obj_get(control,"filterChannel")) r.filterChannel=scalarChannel(v)+1;
        if (auto* v=yyjson_obj_get(control,"iorBias")) r.iorAdjust.bias=scene::json::scalar(v);
        if (auto* v=yyjson_obj_get(control,"iorGain")) r.iorAdjust.gain=scene::json::scalar(v);
        if (auto* v=yyjson_obj_get(control,"filterBias")) r.filterAdjust.bias=scene::json::scalar(v);
        if (auto* v=yyjson_obj_get(control,"filterGain")) r.filterAdjust.gain=scene::json::scalar(v);
    }
    require(!program.empty() && program.valid(),"Invalid material texture expression");
    if (paint.profile.unlit()) {
        std::erase_if(program.steps,[&](const TextureStep& step) { return dormant(step.target); });
        program.rotationChannel=0;
        program.rotationAdjust={};
        program.rotationScale=1;
        program.refraction={};
    }
}

// Bind independently sampled physical layers after the legacy material
// inputs so older sampler slots retain their original UV domains.
void physicalLayers(const cgltf_material& m,const cgltf_data& data,Paint& result,auto& image) {
    auto& p=result.physical;
    auto bind=[&](MaterialMap channel,const cgltf_texture_view& texture) {
        const size_t slot=size_t(channel)-baseMapCount;
        auto& map=result.physicalMaps[slot];
        map=image(texture,maxTextureCoordinates);
        p.samplers[slot]=map.sampler;
    };
    if (m.has_specular) {
        p.mask|=MaterialOptics::specularBit;
        const auto& layer=m.specular;
        std::ranges::copy(layer.specular_color_factor,p.specular.begin());
        p.specular[3]=layer.specular_factor;
        bind(MaterialMap::Specular,layer.specular_texture);
        bind(MaterialMap::SpecularColor,layer.specular_color_texture);
    }
    if (m.has_volume) {
        p.mask|=MaterialOptics::volumeBit;
        const auto& layer=m.volume;
        std::ranges::copy(layer.attenuation_color,p.absorption.begin());
        p.absorption[3]=layer.attenuation_distance;
        p.surface[2]=layer.thickness_factor;
        bind(MaterialMap::Thickness,layer.thickness_texture);
    }
    if (m.has_sheen) {
        p.mask|=MaterialOptics::sheenBit;
        const auto& layer=m.sheen;
        std::ranges::copy(layer.sheen_color_factor,p.sheen.begin());
        p.sheen[3]=layer.sheen_roughness_factor;
        bind(MaterialMap::SheenColor,layer.sheen_color_texture);
        bind(MaterialMap::SheenRoughness,layer.sheen_roughness_texture);
    }
    if (m.has_anisotropy) {
        p.mask|=MaterialOptics::anisotropyBit;
        const auto& layer=m.anisotropy;
        p.surface[0]=layer.anisotropy_strength;
        p.surface[1]=layer.anisotropy_rotation;
        bind(MaterialMap::Anisotropy,layer.anisotropy_texture);
    }
    if (m.has_iridescence) {
        p.mask|=MaterialOptics::iridescenceBit;
        const auto& layer=m.iridescence;
        p.iridescence={layer.iridescence_ior,layer.iridescence_thickness_min,
                       layer.iridescence_thickness_max,layer.iridescence_factor};
        bind(MaterialMap::Iridescence,layer.iridescence_texture);
        bind(MaterialMap::IridescenceThickness,layer.iridescence_thickness_texture);
    }
    if (m.has_diffuse_transmission) {
        p.mask|=MaterialOptics::diffuseBit;
        const auto& layer=m.diffuse_transmission;
        std::ranges::copy(layer.diffuse_transmission_color_factor,p.diffuse.begin());
        p.diffuse[3]=layer.diffuse_transmission_factor;
        bind(MaterialMap::DiffuseTransmission,layer.diffuse_transmission_texture);
        bind(MaterialMap::DiffuseTransmissionColor,layer.diffuse_transmission_color_texture);
    }
    for (const auto& extension:std::span(m.extensions,m.extensions_count)) {
        if (!extension.name) continue;
        const std::string_view name(extension.name);
        const bool retro=name=="KHR_materials_retroreflection";
        if (!retro && name!="KHR_materials_scatter") continue;
        require(extension.data && !(p.mask&(retro ? MaterialOptics::retroreflectionBit : MaterialOptics::transmissionBits)),
                "Duplicate or incompatible physical material layer");
        const auto size=std::char_traits<char>::length(extension.data);
        std::unique_ptr<yyjson_doc,decltype(&yyjson_doc_free)> doc(
            yyjson_read(extension.data,size,0),yyjson_doc_free);
        require(bool(doc),"Malformed physical material extension");
        auto* body=yyjson_doc_get_root(doc.get());
        require(yyjson_is_obj(body),"Expected a physical material object");
        // Check the JSON numbers before conversion to float. A valid
        // anisotropy can round to a singular pole, and a value just
        // outside [0,1] can otherwise round to a legal color or weight.
        const auto weight=[](const yyjson_val* value) {
            const double n=yyjson_get_num(value);
            require(yyjson_is_num(value) && n>=0 && n<=1,"Invalid physical material color or weight");
            return float(n);
        };
        if (retro) {
            p.mask|=MaterialOptics::retroreflectionBit;
            if (auto* factor=yyjson_obj_get(body,"retroreflectionFactor")) p.retroreflection=weight(factor);
            if (auto* map=yyjson_obj_get(body,"retroreflectionTexture"))
                bind(MaterialMap::Retroreflection,textureView(map,data,TextureSchema::Gltf));
            continue;
        }
        p.mask|=MaterialOptics::scatterBit;
        if (auto* color=yyjson_obj_get(body,"multiscatterColorFactor")) {
            require(yyjson_arr_size(color)==3,"Expected a multi-scatter RGB color");
            for (size_t i=0;i<3;++i) p.diffuse[i]=weight(yyjson_arr_get(color,i));
        }
        if (auto* strength=yyjson_obj_get(body,"scatterStrengthFactor")) p.diffuse[3]=weight(strength);
        if (auto* direction=yyjson_obj_get(body,"scatterAnisotropy")) {
            const double g=yyjson_get_num(direction);
            require(yyjson_is_num(direction) && g>-1 && g<1,"Invalid scattering anisotropy");
            const auto pole=std::nextafter(1.f,0.f);
            p.scatterAnisotropy=std::clamp(float(g),-pole,pole);
        }
        if (auto* map=yyjson_obj_get(body,"scatterStrengthTexture"))
            bind(MaterialMap::ScatterStrength,textureView(map,data,TextureSchema::Gltf));
        if (auto* map=yyjson_obj_get(body,"multiscatterColorTexture"))
            bind(MaterialMap::MultiscatterColor,textureView(map,data,TextureSchema::Gltf));
    }
    if (m.has_dispersion) {
        p.mask|=MaterialOptics::dispersionBit;
        p.surface[3]=m.dispersion.dispersion;
    }
    require(!p.mask || !m.has_pbr_specular_glossiness,
            "Physical material layers require the metallic-roughness workflow");
    require(p.valid(),"Invalid glTF physical material factors");
}

Paint surface(Builder& output, Gltf& scene, const Selection& item, const cgltf_material* material, Provenance& origin) {
    origin.files.push_back(scene.file);
    Paint result;
    result.profile = item.profile;
    if (!material) {
        // A missing glTF material has the same white, rough, metallic,
        // single-sided defaults as an explicitly authored empty object.
        require(result.profile.valid(0,false),"Invalid default material profile");
        result.frontOnly=result.profile.model==SurfaceModel::Solid;
        return result;
    }
    const auto& m = *material;
    if (m.unlit) {
        const auto authored=m.double_sided ? SurfaceModel::Unlit : SurfaceModel::UnlitFront;
        require(result.profile==SurfaceProfile{} || result.profile.model==authored,
                "A glTF unlit material conflicts with the selected surface profile");
        result.profile={authored};
    }
    const bool unlit=result.profile.unlit();
    require(!unlit || !m.has_pbr_specular_glossiness,
            "An unlit material cannot also use the specular-glossiness shading model");
    result.animatedCoordinates=!scene.animatedCoordinates.empty() &&
            scene.animatedCoordinates.at(material-scene.data().materials);
    StandaloneCoordinates standalone;
    auto image = [&](const cgltf_texture_view& texture,uint32_t slotLimit=baseMapCount,
                     TextureStep* extra=nullptr,bool direct=false) {
        if (!texture.texture) return Image{};
        Mapping mapping;
        mapping.texcoord=texture.texcoord;
        if (texture.has_transform) {
            const auto& transform=texture.transform;
            if (transform.has_texcoord) mapping.texcoord=transform.texcoord;
            mapping.offset=glm::make_vec2(transform.offset);
            mapping.scale=glm::make_vec2(transform.scale);
            mapping.rotation=transform.rotation;
        }
        require(mapping.texcoord>=0 && std::isfinite(mapping.rotation) &&
                std::isfinite(mapping.offset.x) && std::isfinite(mapping.offset.y) &&
                std::isfinite(mapping.scale.x) && std::isfinite(mapping.scale.y),
                "Invalid glTF texture mapping");
        if (!scene.data().meshes_count) {
            auto source=scene.image(texture,origin);
            source.sampler.bits|=standalone.bind(result,mapping,uint32_t(texture.texcoord),slotLimit,extra,direct)<<8;
            return source;
        }
        // While cooking meshes the first active map occupies UV0.
        // Static maps share equal transforms. Animating a transform
        // requires a distinct socket even if the rest values coincide.
        // Match every additional map to its own vertex stream, even if it
        // uses the same source accessor with a different affine transform.
        uint32_t slot{};
        if (!result.mapping) result.mapping=mapping;
        else if (result.animatedCoordinates || *result.mapping!=mapping) {
            slot=1;
            if (!result.secondary) result.secondary=mapping;
            else if (result.animatedCoordinates || *result.secondary!=mapping) {
                auto& rest=result.additional;
                const auto found=result.animatedCoordinates ? rest.end() : std::ranges::find(rest,mapping);
                slot=uint32_t(found-rest.begin())+2;
                require(slot<(extra ? maxVertexTextureCoordinates : slotLimit),"Too many independent texture inputs");
                if (found==rest.end()) rest.push_back(mapping);
            }
        }
        auto source=scene.image(texture,origin);
        if (extra && (direct || slot>=maxTextureCoordinates)) extra->bindVertexStream(slot);
        else source.sampler.bits|=slot<<8;
        return source;
    };
    std::string omitted;
    const auto effect=[&](bool enabled,std::string_view name) {
        if (!enabled) return;
        if (!omitted.empty()) omitted+=", ";
        omitted+=name;
    };
    for (const auto& extension:std::span(m.extensions,m.extensions_count)) {
        if (extension.name && (std::string_view(extension.name)=="COSMIC_material_maps" ||
                               std::string_view(extension.name)=="KHR_materials_scatter" ||
                               std::string_view(extension.name)=="KHR_materials_retroreflection")) continue;
        if (omitted.size()>512) { omitted+=", ..."; break; }
        const std::string_view label(extension.name ? extension.name : "");
        effect(true,label.empty() || label.size()>128 ? "unnamed material effect" : label);
    }
    if (!omitted.empty()) output.loss(item.name+" omits unsupported material extensions ("+omitted+")");
    // Explicit sheet, fabric and glass profiles carry their own two-sided
    // transport contract. Plain lit glTF keeps the authored winding.
    result.frontOnly=!m.double_sided && !unlit && result.profile.model==SurfaceModel::Solid;
    if (m.alpha_mode == cgltf_alpha_mode_blend) {
        result.blend = true;
        output.noticeFor(item.name,"uses sorted alpha blending. Intersecting surfaces can need separate primitives. "
                         "Transparent geometry casts no opaque shadow.");
    } else if (m.alpha_mode == cgltf_alpha_mode_mask) {
        require(validAlphaCutoff(m.alpha_cutoff),"Invalid alpha cutoff");
        result.cutoff = m.alpha_cutoff;
    }
    require(result.profile.valid(result.cutoff,false,result.blend),"Incompatible profile and material opacity");
    // Exporter round trips can produce the next FP32 value above one.
    // Normalize only this representational boundary and disclose it.
    bool rounded{};
    const auto unit = [&](float& x) {
        if (x==std::nextafter(1.f,2.f)) {
            x=1;
            rounded=true;
        }
        return x>=0 && x<=1;
    };
    if (m.has_pbr_specular_glossiness) {
        // Prefer the authored workflow even when the file supplies a
        // fallback for clients that cannot read this extension.
        const auto& pbr = m.pbr_specular_glossiness;
        auto& spec = result.specGloss.emplace();
        std::ranges::copy(pbr.diffuse_factor,result.color.begin());
        std::ranges::copy(pbr.specular_factor,spec.specular.begin());
        spec.glossiness = pbr.glossiness_factor;
        for (auto& value:spec.specular) require(unit(value),"Invalid glTF specular factor");
        require(unit(spec.glossiness),"Invalid glTF glossiness factor");
        result.base = image(pbr.diffuse_texture);
        result.surface = image(pbr.specular_glossiness_texture);
        // A constant has no preferred sampling domain. When both maps
        // vary independently, preserve the two images until shading.
        if (!pbr.diffuse_texture.texture) result.base.sampler=result.surface.sampler;
        if (!pbr.specular_glossiness_texture.texture) result.surface.sampler=result.base.sampler;
        output.noticeFor(item.name,"uses authored specular-glossiness shading with separate diffuse "
                         "and colored specular reflectance.");
    } else {
        const auto& pbr = m.pbr_metallic_roughness;
        std::ranges::copy(pbr.base_color_factor,result.color.begin());
        result.base = image(pbr.base_color_texture);
        // On unlit materials only the base map and alpha participate. A PBR
        // fallback must not add lighting or consume any extra UV streams.
        if (unlit) {
            for (auto& value:result.color) require(unit(value),"Invalid glTF base color factor");
            const auto channels=scalarMaps(m,scene.data(),result,image);
            textureExpressions(channels,scene,m,result,image);
            simplifyCoordinates(result);
            if (rounded) output.noticeFor(item.name,"rounded a unit material factor down by one FP32 step to 1.");
            return result;
        }
        result.roughness = pbr.roughness_factor;
        result.metallic = pbr.metallic_factor;
        result.surface = image(pbr.metallic_roughness_texture);
    }
    if (m.normal_texture.texture) result.normalScale = m.normal_texture.scale;
    for (auto& value:result.color) require(unit(value),"Invalid glTF base color factor");
    require(unit(result.roughness) && unit(result.metallic) &&
            std::abs(result.normalScale) <= 1024,"Invalid glTF material factor");
    result.normal = image(m.normal_texture);
    const auto channels=scalarMaps(m,scene.data(),result,image);
    if (m.has_clearcoat) {
        const auto& coat=m.clearcoat;
        result.film.coat=coat.clearcoat_factor;
        result.film.roughness=coat.clearcoat_roughness_factor;
        require(unit(result.film.coat) && unit(result.film.roughness),"Invalid clearcoat strength or roughness");
        result.coat=image(coat.clearcoat_texture);
        result.coatRoughness=image(coat.clearcoat_roughness_texture);
        result.coatNormal=image(coat.clearcoat_normal_texture);
        if (coat.clearcoat_normal_texture.texture)
            result.film.normalScale=coat.clearcoat_normal_texture.scale;
        result.film.strengthMap=result.coat.sampler;
        result.film.roughnessMap=result.coatRoughness.sampler;
        result.film.normalMap=result.coatNormal.sampler;
    }
    if (m.has_transmission) {
        result.film.transmission=m.transmission.transmission_factor;
        require(unit(result.film.transmission),"Invalid transmission factor");
        result.transmission=image(m.transmission.transmission_texture);
        result.film.transmissionMap=result.transmission.sampler;
    }
    if (m.has_ior) result.film.ior=m.ior.ior;
    require(result.film.valid(),"Invalid index of refraction or clearcoat normal strength");
    const float strength=m.has_emissive_strength ? m.emissive_strength.emissive_strength : 1.f;
    auto emission=glm::make_vec3(m.emissive_factor);
    require(std::isfinite(strength) && strength>=0 && unit(emission.x) && unit(emission.y) && unit(emission.z),
            "Invalid glTF emission color or strength");
    result.emission=emission*strength;
    // Keep authored maps connected when a multiplier temporarily turns
    // their effect off. Studio can then bring them back without a reimport.
    result.emissive=image(m.emissive_texture);
    if (result.emission!=glm::vec3(0)) {
        require(glm::all(glm::lessThanEqual(result.emission,glm::vec3(65504))),
                "Emission exceeds the HDR renderer's half-float range");
        require(result.profile.model!=SurfaceModel::Emitter && result.profile.model!=SurfaceModel::Glass,
                "An additive emission map cannot override a dedicated mesh light or glass pane");
        output.noticeFor(item.name,"preserves surface emission separately from reflected light. "
                         "This adds no explicitly sampled local light.");
    }
    if (m.occlusion_texture.texture) {
        result.visibilityStrength=m.occlusion_texture.scale;
        require(unit(result.visibilityStrength),"Invalid glTF occlusion strength");
        result.occlusion=image(m.occlusion_texture);
    }
    physicalLayers(m,scene.data(),result,image);
    channels.apply(result);
    textureExpressions(channels,scene,m,result,image);
    simplifyCoordinates(result);
    if (rounded) output.noticeFor(item.name,"rounded a unit material factor down by one FP32 step to 1.");
    return result;
}

std::vector<Part> matchParts(const cgltf_mesh& mesh,const Selection& selection,
                             const SelectedMaterials& selected,const Source& source,std::span<const Paint> paints,
                             std::span<const std::string> current) {
    if (selection.materials.size()!=mesh.primitives_count)
        throw std::invalid_argument(selection.name+" changed primitive count");
    std::vector<Part> parts(mesh.primitives_count);
    const auto material=[&](size_t i) {
        const auto it=selected.find(mesh.primitives[i].material);
        if (it==selected.end()) throw std::invalid_argument(selection.name+" uses a material outside the recipe");
        return it->second;
    };
    const auto assign=[&](size_t primitive,size_t paint,std::vector<size_t>& remaining) {
        const auto& layer=paints[paint];
        parts[remaining.back()]={&mesh.primitives[primitive],layer.mapping,layer.secondary,layer.additional};
        remaining.pop_back();
    };

    // Resolve every exact assignment before matching any changed roles.
    // A changed primitive cannot consume an unchanged sibling's slot.
    std::vector<bool> matched;
    if (!current.empty() && !selection.slotBindings.empty()) {
        require(selection.slotBindings.size()==parts.size() && current.size()==parts.size(),
                "Inconsistent primitive bindings");
        matched.resize(parts.size());
        std::map<std::pair<AssetId,std::string_view>,std::vector<size_t>> roles;
        for (auto i=parts.size();i;--i) if (!selection.slotBindings[i-1].empty())
            roles[{selection.materials[i-1],selection.slotBindings[i-1]}].push_back(i-1);
        for (size_t i=0;i<parts.size();++i) if (!current[i].empty()) {
            const auto paint=material(i);
            const auto entry=roles.find({source.materials[paint].id,current[i]});
            if (entry==roles.end() || entry->second.empty()) continue;
            assign(i,paint,entry->second);
            matched[i]=true;
        }
    }

    // Keep the historical material-ID and occurrence rule for legacy
    // recipes and for slots with no remaining assignment evidence.
    std::unordered_map<AssetId,std::vector<size_t>> slots;
    for (auto i=parts.size();i;--i) if (!parts[i-1].primitive)
        slots[selection.materials[i-1]].push_back(i-1);
    for (size_t i=0;i<parts.size();++i) if (matched.empty() || !matched[i]) {
        const auto paint=material(i);
        auto& remaining=slots[source.materials[paint].id];
        if (remaining.empty()) throw std::invalid_argument(selection.name+" changed primitive materials");
        assign(i,paint,remaining);
    }
    return parts;
}

void describeStaticImport(Builder& output,const cgltf_data& data,const SelectedMeshes& meshes,
                          std::span<const uint8_t> active,std::string_view source) {
    std::vector<uint8_t> included(data.nodes_count);
    uint32_t perspective{}, orthographic{};
    for (size_t i=0; i<active.size(); ++i) {
        if (!active[i]) continue;
        const auto* node=data.nodes+i;
        if (node->camera) {
            if (node->camera->type==cgltf_camera_type_perspective) ++perspective;
            else ++orthographic;
        }
        if (!node->camera && !meshes.find(*node)) continue;
        for (; node && !included[node-data.nodes]; node=node->parent) included[node-data.nodes]=1;
    }
    if (perspective) output.notice(std::string(source)+" contains "+std::to_string(perspective)+
        (perspective==1 ? " perspective camera. " : " perspective cameras. ")+
        "Full scenes retain projection and clipping. An omitted far plane is fitted to imported bounds.");
    if (orthographic) output.notice(std::string(source)+" contains "+std::to_string(orthographic)+
        (orthographic==1 ? " orthographic camera. " : " orthographic cameras. ")+
        "Full scenes retain parallel projection, framing and clip distances.");
    uint32_t tracks{};
    for (const auto& clip:std::span(data.animations,data.animations_count))
        for (const auto& channel:std::span(clip.channels,clip.channels_count))
            if (channel.target_node && included[channel.target_node-data.nodes]) ++tracks;
    if (tracks) output.notice(std::string(source)+" uses the rest pose and omits "+
                               std::to_string(tracks)+(tracks==1 ? " animation channel" : " animation channels")+
                               " during static import.");
}

// Expand EXT_mesh_gpu_instancing into independent editable children of
// the original transform. Child nodes and lights stay on the original node.
void expand(Gltf& gltf, const cgltf_node& node, const Selection& selection,
            scene::Document& doc, scene::ObjectId parent, Provenance& origin,
            std::stop_token stop,bool animated=false) {
    using namespace accessor;
    Hasher ignored; // Transforms depend on buffers but do not change the mesh payload.
    Reader reader{gltf,origin,ignored};
    Stream translation, rotation, scale;
    struct Field {
        std::string_view name;
        ChannelScalar scalar;
        uint32_t rows,columns;
        Stream input;
    };
    std::vector<Field> custom;
    const auto& group=node.mesh_gpu_instancing;
    require(group.attributes_count && group.attributes[0].data,"Missing instance attributes");
    const auto count=group.attributes[0].data->count;
    require(count && doc.lastId<scene::Document::maxObjects &&
            count<scene::Document::maxObjects-doc.lastId,"Invalid or excessive instance count");
    require(selection.materials.empty() || count<=maxEdges/selection.materials.size(),
            "Too many material slots across imported instances");
    const auto first=doc.lastId+1;
    for (const auto& attribute:std::span(group.attributes,group.attributes_count)) {
        const auto key=std::string_view(attribute.name);
        const auto* data=attribute.data;
        require(data && data->count==count,"Inconsistent instance attribute count");
        if (key=="TRANSLATION") translation=reader.read(data,cgltf_type_vec3);
        else if (key=="ROTATION") rotation=reader.read(data,cgltf_type_vec4,Use::InstanceRotation);
        else if (key=="SCALE") scale=reader.read(data,cgltf_type_vec3);
        else {
            require(key.starts_with("_"),"Unknown glTF instance attribute");
            const auto columns=channelColumns(data->type);
            custom.push_back({key,channelScalar(data->component_type),
                              uint32_t(cgltf_num_components(data->type))/columns,columns,
                              reader.read(data,data->type,Use::Custom)});
        }
    }
    for (uint32_t i=0; i<count; ++i) {
        if (!(i&1023)) checkStop(stop);
        glm::mat4 local(1);
        if (rotation.count) {
            const auto* values=rotation.get(i);
            glm::vec4 q;
            for (unsigned j=0; j<4; ++j) q[j]=rotation.component(values+j*rotation.width);
            const auto tolerance=rotation.width==4 ? gltfQuaternionTolerance :
                1.0/(rotation.width==1 ? 127.0 : 32767.0)+1e-6;
            const auto length=glm::length(glm::dvec4(q));
            require(std::abs(length-1)<=tolerance,"Invalid instance rotation quaternion");
            if (rotation.width==4 && std::abs(length-1)>std::numeric_limits<float>::epsilon())
                gltf.roundedRotation=true;
            local=glm::mat4_cast(glm::normalize(glm::quat(q.w,q.x,q.y,q.z)));
        }
        if (scale.count) {
            const auto s=scale.xyz(i);
            for (int j=0; j<3; ++j) local[j]*=s[j];
        }
        if (translation.count) local[3]=glm::vec4(translation.xyz(i),1);
        scene::Object child;
        child.transform.id=++doc.lastId;
        // The first instance of a root owns the assembly controller.
        // Its mesh-local placement never moves siblings or attachments.
        child.transform.parent=animated && !parent && i ? first : parent;
        if (!animated) child.transform.local=local;
        child.name=selection.name;
        child.mesh=scene::Mesh{selection.id,selection.materials};
        if (animated || !custom.empty()) {
            std::vector<scene::InstanceAttribute> fields;
            fields.reserve(custom.size());
            for (const auto& field:custom) {
                const auto& input=field.input;
                auto& entry=fields.emplace_back(std::string(field.name),field.scalar,field.rows,field.columns,input.normalized);
                entry.values.resize(attributes::width(entry.scalar,entry.rows,entry.columns,entry.normalized));
                input.copy(i,entry.rows,entry.columns,entry.values.data());
            }
            std::optional<scene::InstancePose> pose;
            if (animated) pose.emplace(local,!node.skin);
            child.mesh->attributes=scene::InstanceAttributes(std::move(fields),pose);
        }
        doc.objects.push_back(std::move(child));
    }
}

enum class Cameras { Omit, Inactive, Live };

void components(const Gltf& gltf,const cgltf_node& node,scene::Object& object,Cameras cameras,bool localLights,
                Builder* builder,size_t slot,std::span<const AssetId> projections) {
    if (cameras!=Cameras::Omit && node.camera) {
        auto& camera=object.camera.emplace();
        if (cameras==Cameras::Inactive) camera.output=scene::CameraOutput::Disabled;
        auto& projection=camera.projection;
        if (node.camera->type==cgltf_camera_type_perspective) {
            const auto& source=node.camera->data.perspective;
            camera.verticalFovRadians=source.yfov;
            projection.nearClip=source.znear;
            if (source.has_aspect_ratio) projection.aspectRatio=source.aspect_ratio;
            if (source.has_zfar) projection.farClip=source.zfar;
            else {
                projection.farClip=std::max(projection.farClip,2.f*source.znear);
                if (builder && cameras==Cameras::Live) builder->openCameraSlots.push_back(slot);
            }
        } else {
            const auto& source=node.camera->data.orthographic;
            projection={source.znear,source.zfar,2.f*std::abs(source.ymag),std::abs(source.xmag/source.ymag)};
        }
        if (object.name.empty() && node.camera->name) object.name=node.camera->name;
    }
    if (localLights && node.light) {
        const auto& light=*node.light;
        if (object.name.empty() && light.name) object.name=light.name;
        auto& lamp=object.light.emplace();
        lamp.intensity=glm::make_vec3(light.color)*light.intensity;
        lamp.directional=light.type==cgltf_light_type_directional;
        // An omitted cutoff is unbounded, independent of camera or scene size.
        lamp.radius=0;
        lamp.range=light.range;
        bool configured=false;
        for (const auto& ext:std::span(node.extensions,node.extensions_count)) {
            if (!ext.name || std::string_view(ext.name)!="COSMIC_light") continue;
            require(!configured && ext.data,"Invalid or duplicate COSMIC_light");
            configured=true;
            const size_t size=std::char_traits<char>::length(ext.data);
            require(size && size<=MiB,"Oversized COSMIC_light");
            std::unique_ptr<yyjson_doc,decltype(&yyjson_doc_free)> storage(yyjson_read(ext.data,size,0),yyjson_doc_free);
            require(bool(storage),"Malformed COSMIC_light");
            auto* profile=yyjson_doc_get_root(storage.get());
            scene::json::fields(profile,{"emission","radius","spot","kind","projectionMaterial"});
            if (auto* projection=yyjson_obj_get(profile,"projectionMaterial")) {
                const auto index=size_t(yyjson_get_num(projection));
                require(index<projections.size() && projections[index],"Missing selected light projection material");
                lamp.projectionMaterial=projections[index];
            }
            lamp.emission=scene::json::readEmission(yyjson_obj_get(profile,"emission"));
            if (auto* radius=yyjson_obj_get(profile,"radius")) lamp.radius=scene::json::scalar(radius);
            auto* spot=yyjson_obj_get(profile,"spot");
            require(lamp.emission.cone==bool(spot),"Missing or conflicting light beam");
            if (spot) {
                require(light.type==cgltf_light_type_point,"Conflicting light beam types");
                scene::json::fields(spot,{"innerRadians","outerRadians"});
                lamp.innerRadians=scene::json::number(yyjson_obj_get(spot,"innerRadians"));
                lamp.outerRadians=scene::json::number(yyjson_obj_get(spot,"outerRadians"));
            }
            if (auto* kind=yyjson_obj_get(profile,"kind")) {
                using Type=animation::LampType;
                const auto ref=lightKindReference(kind);
                const auto base=Type(uint32_t(ref.x));
                const auto area=ref.w==1 ? LightShape::Sphere : LightShape::Rectangle;
                const auto shape=base==Type::Area ? area : base==Type::Volume ? LightShape::Volume : LightShape::Punctual;
                require(lamp.directional==(base==Type::Directional) && lamp.emission.shape==shape &&
                        lamp.emission.cone==(base==Type::Spot) && light.type!=cgltf_light_type_spot &&
                        (!spot || (lamp.innerRadians==scene::json::number(yyjson_obj_get(kind,"innerRadians")) &&
                                   lamp.outerRadians==scene::json::number(yyjson_obj_get(kind,"outerRadians")))),
                        "Conflicting animated light defaults");
            }
        }
        if (light.type==cgltf_light_type_spot) {
            const auto beam=gltf.bindings.lightCones.at(size_t(&light-gltf.data().lights));
            lamp.innerRadians=beam.x;
            lamp.outerRadians=beam.y;
        }
    }
}

void instances(Gltf& gltf, const SelectedMeshes& selected, std::span<const Selection> rows,
               scene::Document& doc, std::span<const uint8_t> active, bool localLights,
               std::stop_token stop, Builder* builder,bool staticOnly,Cameras cameras,
               std::span<const SkinDecode::Component> mounts,std::span<const AssetId> projections) {
    const auto& model=gltf.data();
    const auto nodes = std::span(model.nodes,model.nodes_count);
    std::vector<scene::ObjectId> ids(nodes.size());
    const auto mounted=[&](size_t node) {
        return !mounts.empty() && std::ranges::binary_search(mounts,node,{},&SkinDecode::Component::source);
    };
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
    size_t slots{}, expanded{};
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (!active[i]) continue;
        const auto& node = nodes[i];
        const auto* match=selected.find(node);
        const bool lamp=localLights && node.light && !mounted(i);
        const bool camera=cameras!=Cameras::Omit && node.camera && !mounted(i);
        if (!match && !lamp && !camera) continue;
        if (match) {
            used.insert(match);
            const auto count=node.has_mesh_gpu_instancing ? node.mesh_gpu_instancing.attributes[0].data->count : 1;
            if (node.has_mesh_gpu_instancing) {
                expanded+=count;
                require(expanded<scene::Document::maxObjects,"Too many expanded mesh instances");
            }
            slots+=match->materials.size()*count;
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
    const auto count = doc.lastId + rows.size() - used.size() + expanded;
    require(count < scene::Document::maxObjects,"No room for imported objects and preview camera");
    doc.objects.reserve(count+1);
    // Preserve local transforms and nested instance identity, including
    // transform-only ancestors of the selected nodes.
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (!ids[i]) continue;
        const auto& node = nodes[i];
        require(!staticOnly || !moving[i],"Scenery cannot follow an animated node or joint");
        require(!node.skin,"Select a rigid mesh instance");
        scene::Object object;
        object.transform.id = ids[i];
        object.nodeFlags=gltf.bindings.restrictions(i);
        object.transform.parent = node.parent ? ids[size_t(node.parent-model.nodes)] : 0;
        cgltf_node_transform_local(&node,glm::value_ptr(object.transform.local));
        if (node.name) object.name = node.name;
        if (!mounted(i)) components(gltf,node,object,cameras,localLights,builder,doc.objects.size(),projections);
        const auto* selection=selected.find(node);
        if (selection) {
            if (!node.has_mesh_gpu_instancing) object.mesh = scene::Mesh{selection->id,selection->materials};
            if (object.name.empty()) object.name = selection->name;
        }
        if (object.name.empty()) object.name = "Node "+std::to_string(i);
        doc.objects.push_back(std::move(object));
        if (node.has_mesh_gpu_instancing && selection) {
            Provenance temporary;
            auto& origin=builder ? builder->meshes[builder->meshes.size()-rows.size()+
                                         size_t(selection-rows.data())].origin : temporary;
            expand(gltf,node,*selection,doc,ids[i],origin,stop);
        }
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
                const SkinDecode* character,bool withScenery) {
    const auto& data = gltf.data();
    const Names meshes(data.meshes,data.meshes_count,gltf.bindings.meshes,&gltf.bindings.aliases);
    const Names materials(data.materials,data.materials_count,gltf.bindings.materials,nullptr,
                          gltf.bindings.materialSlots,gltf.bindings.priorMaterialSlots,gltf.bindings.namedMaterialSlots);
    const auto selectMaterial=[&](const cgltf_material* material,AssetId id) {
        auto row=materials.select(material,id,"Material");
        const auto& keys=gltf.bindings;
        if (!row.binding.empty() && !keys.materialGroups.empty()) {
            const auto index=size_t(material-data.materials);
            if (!keys.materialGroups[index].empty()) {
                row.binding=keys.materialSlots[index];
                row.bindingGroup=keys.materialGroups[index];
                row.bindingDeclaration=keys.materialDeclarations[index];
            }
        }
        return row;
    };
    std::unordered_set<const cgltf_mesh*> requested;
    std::vector<uint8_t> stationary;
    if (withScenery) {
        require(character && options.meshes.empty() && active.size()==data.nodes_count,"Missing character selection");
        stationary.assign(active.begin(),active.end());
        for (const auto& part:character->parts) stationary[part.binding.node]=0;
        for (size_t i=0;i<active.size();++i) {
            const auto& node=data.nodes[i];
            if (stationary[i] && node.mesh && !node.skin) requested.insert(node.mesh);
        }
    }
    for (const auto& name : options.meshes)
        require(requested.insert(meshes.named(name,true)).second,"Duplicate mesh selection");
    // A named mesh can be extracted from a resource-only file. Otherwise
    // only select meshes reachable from the chosen graph, so unrelated
    // resources and their potentially missing files stay untouched.
    const bool filter = character || !requested.empty() || data.scenes_count;
    if (!character && requested.empty() && filter)
        for (size_t i = 0; i < active.size(); ++i)
            if (active[i] && data.nodes[i].mesh) requested.insert(data.nodes[i].mesh);
    Source result{gltf.path};
    // A complete scene retains stationary lights even when it contains skins.
    if ((!character || withScenery) && options.meshes.empty()) {
        for (size_t i=0;i<active.size();++i)
            if (active[i] && data.nodes[i].light) { result.localLights=true; break; }
    }
    if (options.model) {
        options.model->validate();
        result.model=ModelSource{*options.model,options.scene};
    } else if (!character) result.selectionScene=options.scene;
    std::unordered_map<const cgltf_material*,AssetId> bindings;
    std::vector<const cgltf_material*> alternatives;
    std::unordered_set<const cgltf_material*> pending;
    size_t slots{};
    auto append=[&](const cgltf_mesh& mesh,const RigidPoses::Instance* pose=nullptr) {
        const auto first=character ? character->firstMesh : AssetId{1};
        require(result.meshes.size()<maxMeshes && result.meshes.size()<=UINT64_MAX-first,"Insufficient mesh ID range");
        auto row = meshes.select(&mesh,first+result.meshes.size(),"Mesh");
        row.slotBindings=gltf.bindings.primitiveSlots.at(&mesh-data.meshes).keys;
        if (pose) {
            row.select=uint32_t(&mesh-data.meshes);
            row.binding=pose->binding;
            if (pose->node->name && *pose->node->name) row.name=pose->node->name;
        }
        require(mesh.primitives_count && mesh.primitives_count <= maxSections,"Invalid glTF primitive count");
        slots+=mesh.primitives_count;
        require(slots<=maxEdges,"Too many material slots across selected meshes");
        for (const auto& part : std::span(mesh.primitives,mesh.primitives_count)) {
            auto [it,added] = bindings.emplace(part.material,bindings.size()+1);
            if (added) result.materials.push_back(selectMaterial(part.material,it->second));
            row.materials.push_back(it->second);
            for (const auto& mapping:std::span(part.mappings,part.mappings_count)) {
                require(mapping.material && mapping.variant<data.variants_count,"Missing alternative material");
                if (pending.insert(mapping.material).second) alternatives.push_back(mapping.material);
            }
        }
        result.meshes.push_back(std::move(row));
    };
    // Each skin placement can bind the same geometric source to a
    // different inverse bind palette and an independent playback owner.
    if (character)
        for (const auto& part:character->parts) append(*data.nodes[part.binding.node].mesh);
    const RigidPoses poses(gltf,character ? std::span<const uint8_t>(stationary) : active);
    std::unordered_set<std::string_view> emitted;
    for (const auto& mesh:std::span(data.meshes,data.meshes_count)) {
        if (filter && !requested.contains(&mesh)) continue;
        const auto& key=gltf.bindings.meshes[&mesh-data.meshes];
        if (gltf.bindings.aliases.contains(key) && !emitted.insert(key).second) continue;
        const auto group=poses.groups.find(key);
        // Mesh defaults alone are shared by every placement. Retain one
        // selector and stream even in a forest of identical instances.
        if (group==poses.groups.end() || group->second.size()<2 ||
            std::ranges::none_of(group->second,[](const auto& pose){return pose.node->weights_count;})) append(mesh);
        else for (const auto& pose:group->second) append(*pose.node->mesh,&pose);
    }
    // Append alternative-only materials after the regular defaults. Adding
    // a finish to one mesh must not renumber other meshes' default slots.
    for (const auto* material:alternatives) {
        const auto [it,added]=bindings.emplace(material,bindings.size()+1);
        if (added) result.materials.push_back(selectMaterial(material,it->second));
    }
    // A projector may be the only image user in a camera and light rig.
    // Append its material after mesh defaults and variants to keep their IDs stable.
    if (result.localLights) for (const auto& [node,index]:gltf.bindings.projections) {
        if (!active[node]) continue;
        const auto* material=&data.materials[index];
        const auto [it,added]=bindings.emplace(material,bindings.size()+1);
        if (added) result.materials.push_back(selectMaterial(material,it->second));
    }
    if (result.meshes.empty()) {
        result.componentsOnly=options.meshes.empty() && hasImageLight(gltf,options.scene);
        for (size_t i=0;i<active.size();++i) if (active[i] && (data.nodes[i].camera || data.nodes[i].light)) {
            result.componentsOnly=true;
            break;
        }
    }
    require(!result.meshes.empty() || result.componentsOnly,
            "The selected glTF scene has no meshes, cameras or lights");
    require(result.materials.size()<=maxMaterials,"The selected glTF scene exceeds the material limit");
    return result;
}

// Mesh-space transforms for an animated part are applied by the rig.
// Place its assembly once at identity so rest-pose and sampled transforms
// are never applied twice. Attachments inherit the editable actor transform.
template<class Lookup>
static void placeActors(scene::Document& doc,const Source& source,Gltf& gltf,
                        const Lookup& lookup,std::stop_token stop,Builder* builder,
                        Cameras cameras,std::span<const SkinDecode::Component> mounts,
                        std::span<const CharacterTrack> tracks,std::span<const AssetId> projections) {
    const auto& data=gltf.data();
    size_t slots{};
    const auto count=source.actor->parts;
    require(count<scene::Document::maxObjects &&
            doc.lastId<scene::Document::maxObjects-count,"No room for animated model parts");
    std::unordered_map<AssetId,scene::ObjectId> roots;
    roots.reserve(count);
    for (uint32_t i=0;i<count;++i) {
        if (!(i&4095)) checkStop(stop);
        const auto& row=source.meshes[i];
        const auto& part=lookup(i);
        require(part.mesh==row.id && part.node<data.nodes_count,"Missing animated model binding");
        const auto& node=data.nodes[part.node];
        size_t copies=1;
        if (node.has_mesh_gpu_instancing) {
            const auto& group=node.mesh_gpu_instancing;
            require(group.attributes_count && group.attributes[0].data,"Missing instance attributes");
            copies=group.attributes[0].data->count;
        }
        require(copies && copies<scene::Document::maxObjects-doc.lastId &&
                row.materials.size()<=(maxEdges-slots)/copies,"Excessive animated mesh instances");
        slots+=copies*row.materials.size();
        scene::Object object;
        object.transform.id=doc.lastId+1;
        if (part.parent) {
            const auto owner=roots.find(part.parent);
            require(owner!=roots.end(),"Missing parent for a model attachment");
            object.transform.parent=owner->second;
        } else roots.emplace(row.id,object.transform.id);
        if (node.has_mesh_gpu_instancing) {
            const size_t start=doc.objects.size();
            Provenance temporary;
            auto& origin=builder ? builder->meshes[builder->meshes.size()-source.meshes.size()+i].origin : temporary;
            expand(gltf,node,row,doc,object.transform.parent,origin,stop,true);
            if (node.name && *node.name) doc.objects[start].name=node.name;
            continue;
        }
        ++doc.lastId;
        object.name=node.name && *node.name ? node.name : row.name;
        object.mesh=scene::Mesh{row.id,row.materials};
        doc.objects.push_back(std::move(object));
    }
    for (const auto& track:tracks) {
        const auto& node=data.nodes[track.node];
        require(doc.lastId+1<scene::Document::maxObjects,"No room for an animation controller");
        auto& root=doc.objects.emplace_back();
        root.transform.id=++doc.lastId;
        root.name=node.name && *node.name ? node.name : "Animation "+std::to_string(track.node);
        root.mount=scene::ActorMount({track.id,0,glm::mat4(1),scene::ActorNode::Kind::Controller});
        require(roots.emplace(track.id,root.transform.id).second,"Duplicate actor binding");
    }
    // A node with both a mesh and another component has a separate
    // transform for the latter. The skinned mesh ignores its node TRS,
    // but its camera or lamp must still follow that exact transform.
    for (const auto& link:mounts) {
        const auto& node=data.nodes[link.source];
        if (!(node.camera && cameras!=Cameras::Omit) && !(node.light && source.localLights)) continue;
        const auto root=roots.find(link.owner);
        require(root!=roots.end(),"Missing camera or light animation owner");
        require(doc.lastId+1<scene::Document::maxObjects,"No room for an animated component");
        auto& object=doc.objects.emplace_back();
        object.transform.id=++doc.lastId;
        object.transform.parent=root->second;
        if (node.name) object.name=node.name;
        components(gltf,node,object,cameras,source.localLights,builder,doc.objects.size()-1,projections);
        if (object.name.empty()) object.name="Node "+std::to_string(link.source);
        scene::ActorNode binding{link.owner,link.offset};
        if (link.track!=animation::none) binding.kind=scene::ActorNode::Kind::Track;
        cgltf_node_transform_world(&node,glm::value_ptr(binding.rest));
        object.mount=scene::ActorMount(binding);
        if (object.light) object.light->moving=true;
    }
}

static std::vector<AssetId> boundMaterials(const Gltf& gltf,const Source& source) {
    const auto& data=gltf.data();
    const Names finishes(data.materials,data.materials_count,gltf.bindings.materials,nullptr,
                         gltf.bindings.materialSlots,gltf.bindings.priorMaterialSlots,gltf.bindings.namedMaterialSlots);
    std::vector<scene::AssetId> ids(data.materials_count);
    for (const auto& item:source.materials)
        if (const auto* material=finishes.resolve(item)) ids[material-data.materials]=item.id;
    return ids;
}

scene::Document placement(Gltf& gltf,const Source& source,std::stop_token stop,const CharacterMotion* motion) {
    require(source.model.has_value(),"No placement information for this source");
    const auto& data=gltf.data();
    const Names names(data.meshes,data.meshes_count,gltf.bindings.meshes,&gltf.bindings.aliases);
    SelectedMeshes meshes;
    const auto animated=source.actor ? source.actor->parts : 0u;
    const auto rows=std::span(source.meshes).subspan(animated);
    auto nodes=sceneNodes(gltf,{{},source.model->sceneIndex});
    scene::Document doc;
    SkinDecode attached{UINT64_MAX};
    if (source.actor && (data.lights_count || data.cameras_count)) {
        CharacterOptions options;
        options.node=source.actor->node;
        options.withScenery=source.actor->scenery;
        options.firstMesh=source.meshes.empty() ? source.actor->firstTrack : source.meshes.front().id;
        selectParts(gltf,nodes,options,attached,stop);
        require(attached.parts.size()==animated,"The model's motion bindings changed");
        attached.assignTracks(*source.actor);
        uint32_t count{};
        if (!attached.components.empty()) (void)rigIndices(data,attached,nodes,count);
    }
    const auto binding=[&](uint32_t i)->const CharacterPart& {
        const auto* part=motion ? motion->part(source.meshes[i].id) : nullptr;
        require(part && part->node<nodes.size(),"Missing motion for this model");
        return *part;
    };
    for (uint32_t i=0;i<animated;++i) {
        const auto index=binding(i).node;
        require(nodes[index]!=0,"Animated model instance is outside the selected scene");
        nodes[index]=0;
    }
    const RigidPoses poses(gltf,nodes);
    for (const auto& item : rows) {
        checkStop(stop);
        if (const auto* node=poses.resolve(item)) meshes.add(node->mesh,item,node);
        else names.each(item,names.resolve(item),[&](const cgltf_mesh* actual) { meshes.add(actual,item); });
    }
    const auto projections=gltf.bindings.projections.empty() ? std::vector<AssetId>{} : boundMaterials(gltf,source);
    instances(gltf,meshes,rows,doc,nodes,source.localLights,stop,nullptr,source.actor.has_value(),
              Cameras::Inactive,attached.components,projections);
    if (source.actor) placeActors(doc,source,gltf,binding,stop,nullptr,Cameras::Inactive,attached.components,attached.tracks,projections);
    return doc;
}

// The absolute row sums of transpose(M)*M bound the squared length of
// a transformed vector by a diagonal quadratic form. The bound is exact
// for orthogonal axes and conservative under shear. Keep the three axes
// separate so a placement can undo a nonuniform scale in a skin.
static glm::dvec3 chartMetric(const glm::dmat3& basis,double* skew=nullptr) {
    const auto gram=glm::transpose(basis)*basis;
    if (skew) *skew=std::abs(gram[1][0])+std::abs(gram[2][0])+std::abs(gram[2][1]);
    glm::dvec3 result;
    for (int axis=0;axis<3;++axis) {
        const auto v=glm::abs(gram[axis]);
        result[axis]=v.x+v.y+v.z;
        require(std::isfinite(result[axis]),"Non-finite surface chart transform");
    }
    return result;
}

static double largestAxis(glm::dvec3 scale) {
    return std::max({scale.x,scale.y,scale.z});
}

static glm::dmat3 chartAxes(glm::dvec3 metric) {
    glm::dmat3 result(0.);
    for (int i=0;i<3;++i) result[i][i]=std::sqrt(metric[i]);
    return result;
}

// A rotation below a nonuniform scale can produce shear. A diagonal
// bound alone discards cancellation between the columns of the placement,
// potentially treating a scale normal to a tilted plane as a tangent scale.
// Keep a full placement as a common coordinate frame. For shared meshes,
// also bound each placement relative to that frame. Both bounds are valid
// for every triangle, without visiting every triangle for every placement.
struct ChartPlacements {
    glm::dvec3 local{},relative{1.};
    glm::dmat3 frame{1.};
    double skew{},error{};
    size_t count{};

    void include(const glm::dmat3& transform) {
        double value{};
        local=glm::max(local,chartMetric(transform,&value));
        if (value>skew) {
            skew=value;
            frame=transform;
        }
        ++count;
    }

    void measure(const glm::dmat3& transform) {
        if (!skew || count==1 || transform==frame) return;
        // A singular common frame cannot represent another placement.
        // Keep the independent source-space bound in that case.
        if (glm::determinant(frame)==0.) {
            skew=0;
            return;
        }
        const auto mapping=transform*glm::inverse(frame);
        const auto residual=transform-mapping*frame;
        // Bound the residual of the numerical inverse as a separate
        // linear map. A row of either Gram matrix sums three dot products.
        constexpr double limit=std::numeric_limits<double>::max()/4;
        for (int i=0;i<3;++i) {
            if (!(glm::dot(mapping[i],mapping[i])<=limit && glm::dot(residual[i],residual[i])<=limit)) {
                skew=0;
                return;
            }
        }
        error=std::max(error,std::sqrt(largestAxis(chartMetric(residual))));
        relative=glm::max(relative,chartMetric(mapping));
    }
};

// The displacement between adjacent bones can stretch a triangle even
// when each bone is rigid. In a source tangent frame (x along e, y along
// the perpendicular component of f), a and b are the two transformed unit
// axes. The largest eigenvalue of their Gram matrix is squared stretch.
static double faceStretch(glm::dvec3 e,glm::dvec3 f,glm::dvec3 u,glm::dvec3 v) {
    const auto area=glm::length(glm::cross(e,f));
    if (!(area>0) || glm::cross(u,v)==glm::dvec3(0)) return 0;
    const auto x=glm::length(e);
    const auto a=u/x;
    const auto b=(v-a*(glm::dot(e,f)/x))*(x/area);
    const auto xx=glm::dot(a,a),yy=glm::dot(b,b);
    return .5*(xx+yy+std::hypot(xx-yy,2*glm::dot(a,b)));
}

// Charts use the original vertex stream, while a placement acts on the
// result of skinning. The palette already contains ancestor transforms
// and inverse binds. A mesh node is never applied to a skin twice.
static double chartStretch(const Geometry& mesh,const ChartPlacements& placements,const SkinDecode::Part* part,
                           const InfluenceTable* table,const animation::Pose* rest,std::stop_token stop) {
    std::vector<glm::vec3> positions;
    auto metric=placements.count ? placements.local : glm::dvec3(1);
    auto basis=chartAxes(metric);
    auto shared=chartAxes(placements.relative)*placements.frame;
    double rigidSkew{},error=placements.error;
    if (part && part->rigid!=animation::none) {
        const auto rigid=glm::dmat3(rest->palette()[part->rigid]);
        basis*=rigid;
        shared*=rigid;
        if (error) error*=std::sqrt(largestAxis(chartMetric(rigid)));
        metric=chartMetric(basis,&rigidSkew);
    } else if (part) {
        positions.resize(part->binding.vertices);
        for (uint32_t i=0;i<part->binding.vertices;++i) {
            if (!(i&4095)) checkStop(stop);
            auto& p=positions[i];
            p=mesh.vertices[i].position;
            table->transform(part->binding.firstVertex+i,rest->palette(),p,rest->jointBases(),rest->jointOrigins());
            require(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z),
                    "Non-finite character position");
        }
    }
    // A very large scale perpendicular to a planar mesh does not enlarge
    // the surface. Measure tangent stretch unless a uniform bound suffices.
    const auto limit=largestAxis(metric);
    if (positions.empty() && !rigidSkew && !placements.skew && metric.x==metric.y && metric.x==metric.z)
        return limit;
    const auto source=[&](uint32_t i){ return glm::dvec3(mesh.vertices.at(i).position); };
    const auto posed=[&](uint32_t i){ return glm::dvec3(positions.at(i)); };
    double bound{};
    for (size_t section=0;section<mesh.sections.size();++section) {
        if (mesh.topology(section)!=MeshTopology::Triangles) continue;
        const auto range=mesh.sections[section];
        const size_t end=size_t(range.firstIndex)+range.indexCount;
        for (size_t i=range.firstIndex;i<end;i+=3) {
            if (!(i&65535)) checkStop(stop);
            const auto a=mesh.indices[i],b=mesh.indices[i+1],c=mesh.indices[i+2];
            const auto x=source(a),e=source(b)-x,f=source(c)-x;
            auto u=e,v=f;
            if (!positions.empty()) {
                const auto p=posed(a);
                u=posed(b)-p;
                v=posed(c)-p;
            }
            auto stretch=faceStretch(e,f,basis*u,basis*v);
            if (placements.skew) {
                auto projected=faceStretch(e,f,shared*u,shared*v);
                if (error) {
                    const auto motion=positions.empty() ? 1. : std::sqrt(faceStretch(e,f,u,v));
                    const auto length=std::sqrt(projected)+error*motion;
                    projected=length*length;
                }
                stretch=std::min(stretch,projected);
            }
            bound=std::max(bound,stretch);
            if (positions.empty() && bound>=limit) return limit;
        }
    }
    return bound;
}

// A zero rest scale can hide an object until a scale track opens it.
// Measure activating clips separately. Other scale channels in that clip
// may carry the source-unit conversion on an ancestor or a child. Keep
// their signed factors together and leave the actual rig and rest pose
// untouched. Repeated activation poses need only one measurement.
static void chartActivations(animation::Pose& pose,std::stop_token stop,const auto& measure) {
    const auto& rig=pose.rig();
    const auto scales=[](const animation::Channel& c) {
        return c.property==animation::Property::Scale ||
               c.interpolation==animation::Interpolation::TransformCurves;
    };
    const auto dormant=[&](const animation::Channel& c) {
        if (!scales(c)) return false;
        const auto& s=rig.nodes()[c.node].rest.scale;
        return s.x==0 || s.y==0 || s.z==0;
    };
    std::vector<animation::LocalEdit> edits,previous;
    for (const auto& clip:rig.clips()) {
        checkStop(stop);
        if (!std::ranges::any_of(clip.channels,dormant)) continue;
        edits.clear();
        bool opens{};
        for (const auto& c:clip.channels) {
            if (!scales(c)) continue;
            const auto& rest=rig.nodes()[c.node].rest;
            const auto scale=animation::scaleReference(c,stop);
            if (scale==rest.scale) continue;
            opens|=dormant(c) && scale!=glm::vec3(0);
            edits.push_back({c.node,rest});
            edits.back().value.scale=scale;
        }
        if (!opens) continue;
        std::ranges::sort(edits,{},&animation::LocalEdit::node);
        if (std::ranges::equal(previous,edits,[](const auto& a,const auto& b) {
            return a.node==b.node && a.value.scale==b.value.scale;
        })) continue;
        pose.sample({}, {},0,{.edits=edits});
        measure(true);
        previous.swap(edits);
    }
}

// Keep the declared texels per metre independent of the source's local unit.
// This includes ordinary scenery in animated documents and every placement
// expanded from an instance accessor. All instances share the largest need.
static void chartRates(const scene::Document& doc,std::span<Mesh> shapes,float density,
                       const SkinDecode* skin,const animation::Rig* rig,std::stop_token stop) {
    std::optional<animation::Pose> rest;
    std::unordered_map<AssetId,const SkinDecode::Part*> actors;
    if (skin && !skin->parts.empty()) {
        require(rig,"Missing rig for animated chart measurement");
        const auto& table=skin->influences;
        rest.emplace(table.dual.empty() && table.ordered.empty() ? *rig :
                     rig->withJointBases(!table.ordered.empty()));
        for (const auto& part:skin->parts) actors.emplace(part.binding.mesh,&part);
    }
    const auto graph=doc.compile();
    // A partially collapsed pose can still have visible triangles. Keep
    // both measurements, so an animation cannot erase the rest coverage.
    const auto measure=[&](bool preserve) {
        // Keep different collapsed axes separate. Combining the X extent
        // of a horizontal line with the Y extent of a vertical one would
        // manufacture a large surface even though neither has area.
        std::array<std::unordered_map<AssetId,ChartPlacements>,8> placements;
        const auto worldBasis=[&](size_t i) {
            const auto& mesh=*doc.objects[i].mesh;
            auto world=graph->matrices()[i];
            if (const auto* placement=mesh.attributes.pose()) {
                const auto part=actors.find(mesh.asset);
                require(part!=actors.end(),"Missing animated instance binding");
                world*=placement->transform(rest->models()[part->second->binding.rigNode]);
            }
            return glm::dmat3(world);
        };
        const auto collect=[&](bool relative) {
            bool shared{};
            for (size_t i=0;i<doc.objects.size();++i) {
                if (!(i&4095)) checkStop(stop);
                const auto& mesh=doc.objects[i].mesh;
                if (!mesh) continue;
                const auto basis=worldBasis(i);
                unsigned group{};
                for (int j=0;j<3;++j) if (basis[j]==glm::dvec3(0)) group|=1u<<j;
                auto& current=placements[group][mesh->asset];
                if (relative) current.measure(basis);
                else current.include(basis);
                shared|=current.skew && current.count>1;
            }
            return shared;
        };
        if (collect(false)) collect(true);
        const ChartPlacements identity{};
        for (auto& mesh:shapes) {
            checkStop(stop);
            const auto actor=actors.find(mesh.id);
            const auto* part=actor==actors.end() ? nullptr : actor->second;
            const auto stretch=[&](const ChartPlacements& metric) {
                return chartStretch(*mesh.data,metric,part,skin ? &skin->influences : nullptr,
                                    rest ? &*rest : nullptr,stop);
            };
            bool placed{};
            double bound{};
            for (const auto& group:placements) {
                if (group.empty()) continue;
                const auto it=group.find(mesh.id);
                if (it==group.end()) continue;
                placed=true;
                bound=std::max(bound,stretch(it->second));
            }
            if (!placed) bound=stretch(identity);
            // A collapsed chart has no authored world extent. Keep its rate
            // representable with a finite reciprocal, like any tiny placement.
            const double target=std::max(double(std::numeric_limits<float>::min()),
                                         double(density)*std::sqrt(bound));
            float rate=float(target);
            if (rate<target) rate=std::nextafter(rate,std::numeric_limits<float>::infinity());
            require(std::isfinite(rate),"Surface chart scale is outside the representable range");
            mesh.chartDensity=preserve ? std::max(mesh.chartDensity,rate) : rate;
        }
    };
    measure(false);
    if (rest) chartActivations(*rest,stop,measure);
}

std::vector<scene::AssetId> motionMaterials(const Gltf& gltf,const Source& source) {
    return gltf.animatedCoordinates.empty() ? std::vector<AssetId>{} : boundMaterials(gltf,source);
}

void compile(Builder& builder, Gltf& gltf, const Source& source, scene::Document* scene,
             std::span<const uint8_t> active, SkinDecode* skin, bool importCameras,
             const animation::Rig* rig) {
    try {
        builder.sourceNotices.clear();
        const auto& data = gltf.data();
        if (gltf.redundantStride)
            builder.notice(gltf.path+" has redundant byteStride metadata on tightly packed animation or bind data.");
        const Names names(data.meshes,data.meshes_count,gltf.bindings.meshes,&gltf.bindings.aliases);
        const Names finishes(data.materials,data.materials_count,gltf.bindings.materials,nullptr,
                             gltf.bindings.materialSlots,gltf.bindings.priorMaterialSlots,gltf.bindings.namedMaterialSlots);
        const auto positional = [](const Selection& item) {
            return std::holds_alternative<uint32_t>(item.select) && item.binding.empty();
        };
        if ((data.meshes_count>1 && std::ranges::any_of(source.meshes,positional)) ||
            (data.materials_count>1 && std::ranges::any_of(source.materials,positional)))
            builder.notice(source.materials.front().name+" belongs to a source using numeric selectors without saved bindings. "
                           "Verify the selected rows after reordering the source.");
        SelectedMaterials selected;
        std::vector<AssetId> projections;
        if (!gltf.bindings.projections.empty()) projections.resize(data.materials_count);
        std::vector<Paint> paints;
        const size_t first = builder.materials.size();
        for (const auto& item : source.materials) {
            const auto* material = finishes.resolve(item);
            if (material && !projections.empty()) projections[material-data.materials]=item.id;
            require(selected.emplace(material,paints.size()).second,"Duplicate material selection");
            auto& layer = builder.materials.emplace_back();
            layer.id = item.id;
            paints.push_back(surface(builder,gltf,item,material,layer.origin));
        }
        SelectedMeshes meshes;
        require(skin || !source.actor,"Open this library with its character motion");
        require(!skin || ((!skin->parts.empty() || !skin->tracks.empty()) &&
                           source.meshes.size()>=skin->parts.size() && source.actor),
                "Invalid character conversion");
        std::vector<uint8_t> stationary;
        if (skin) {
            stationary.assign(active.begin(),active.end());
            for (const auto& part:skin->parts) stationary[part.binding.node]=0;
            active=stationary;
        }
        // Resolve node overrides against the same selection used during
        // discovery, including on a cold reopen without a scene document.
        std::vector<uint8_t> selectedNodes;
        if (active.empty() && std::ranges::any_of(gltf.morphWidths,[](auto width) { return width!=0; })) {
            selectedNodes=sceneNodes(gltf,{{},source.model ? source.model->sceneIndex : source.selectionScene});
            active=selectedNodes;
        }
        const RigidPoses poses(gltf,active);
        // A single document can bind the same immutable geometry to
        // different meshes, even before a second source is imported.
        if (source.meshes.size()>1 && !builder.shared)
            builder.shared=std::make_unique<Builder::SharedData>();
        const auto resolve=[&](const Selection& item) {
            checkStop(builder.stop);
            const size_t ordinal=&item-source.meshes.data();
            auto* animated=skin && ordinal<skin->parts.size() ? &skin->parts[ordinal] : nullptr;
            const auto* node=animated ? data.nodes+animated->binding.node : poses.resolve(item);
            const auto* mesh=node && !animated ? node->mesh : names.resolve(item,node ? node->mesh : nullptr);
            require(!node || mesh==node->mesh,"An animated mesh changed identity or source order. Review its binding.");
            require(mesh,"Invalid mesh selection");
            return std::tuple{animated,node,mesh};
        };
        std::vector<const cgltf_mesh*> definitions;
        if (data.variants_count || std::ranges::any_of(paints,&Paint::animatedCoordinates)) {
            std::unordered_set<const cgltf_mesh*> unique;
            for (const auto& item:source.meshes) {
                const auto* mesh=std::get<2>(resolve(item));
                if (unique.insert(mesh).second) definitions.push_back(mesh);
            }
        }
        const VariantLayouts layouts(definitions,selected,paints,builder.stop);
        for (const auto& item : source.meshes) {
            const auto [animated,node,mesh]=resolve(item);
            auto parts=matchParts(*mesh,item,selected,source,paints,
                                  gltf.bindings.primitiveSlots.at(mesh-data.meshes).keys);
            layouts.apply(builder,data,source,item,selected,parts);
            const std::span<const float> defaults(mesh->weights,mesh->weights_count);
            auto weights=defaults;
            if (node) {
                if (!animated) meshes.add(mesh,item,node);
                if (node->weights_count) weights={node->weights,node->weights_count};
            } else {
                bool firstPose=true;
                size_t members{};
                names.each(item,mesh,[&](const cgltf_mesh* actual) {
                    meshes.add(actual,item);
                    ++members;
                    const auto found=poses.groups.find(gltf.bindings.meshes[actual-data.meshes]);
                    if (found==poses.groups.end()) return;
                    for (const auto& placement:found->second) {
                        const auto* instance=placement.node;
                        if (instance->mesh!=actual) continue;
                        auto pose=instance->weights_count ?
                            std::span<const float>(instance->weights,instance->weights_count) : defaults;
                        if (std::ranges::all_of(pose,[](float value){ return value==0; })) pose={};
                        if (!firstPose && !std::ranges::equal(weights,pose))
                            throw std::invalid_argument(item.name+" gained independent rest poses. "
                                "Reimport the source to register the new placements.");
                        weights=pose;
                        firstPose=false;
                    }
                });
                if (members>1) builder.noticeFor(item.name,
                    "shares one mesh binding across identical source declarations. Each node remains an independent placement.");
            }
            if (!animated) {
                builder.meshes.push_back(geometry(builder,gltf,item,*mesh,parts,nullptr,weights));
                continue;
            }
            require(item.id==animated->binding.mesh,"Invalid animated mesh ID");
            SkinDecode decoded{skin->limit-skin->used};
            decoded.jointCount=uint32_t(animated->joints.size());
            decoded.morphCount=animated->morphCount;
            decoded.targetOrder=animated->targetOrder;
            decoded.namedTargets=animated->namedTargets;
            std::vector<float> implicitWeights;
            if (decoded.morphCount && weights.empty()) {
                implicitWeights.resize(decoded.morphCount);
                weights=implicitWeights;
            }
            if (decoded.morphCount && mesh->target_names_count) {
                Hasher namesDigest;
                namesDigest.field("Morph targets 1");
                if (decoded.namedTargets) {
                    for (auto slot:decoded.targetOrder)
                        namesDigest.field(std::string_view(mesh->target_names[slot]));
                } else {
                    for (auto* name:std::span(mesh->target_names,mesh->target_names_count))
                        namesDigest.field(std::string_view(name ? name : ""));
                }
                decoded.targetNames=namesDigest.finish();
            }
            auto shape=geometry(builder,gltf,item,*mesh,parts,&decoded,weights);
            skin->append(*animated,std::move(decoded),shape.data->vertices.size());
            builder.meshes.push_back(std::move(shape));
        }
        // Instance transforms can live in their own external buffer.
        // Validate and account for it again on a plain recipe reopen.
        const auto instanced=std::ranges::any_of(std::span(data.nodes,data.nodes_count),[&](const auto& node) {
            return node.has_mesh_gpu_instancing && meshes.declarations.contains(node.mesh);
        });
        const bool actorInstances=skin && std::ranges::any_of(skin->parts,[&](const auto& part) {
            return data.nodes[part.binding.node].has_mesh_gpu_instancing;
        });
        scene::Document checked;
        const bool describe=!skin && !meshes.empty() && (data.animations_count || data.cameras_count);
        const bool measure=builder.density && !source.meshes.empty();
        if (!scene && active.empty() && (source.model || instanced || describe || measure || source.componentsOnly)) {
            selectedNodes=sceneNodes(gltf,{{},source.model ? source.model->sceneIndex : source.selectionScene});
            active=selectedNodes;
        }
        if (describe) describeStaticImport(builder,data,meshes,active,
            std::string_view(source.file).substr(source.file.rfind('/')+1));
        const auto cameras=importCameras ? Cameras::Live :
            source.model || source.componentsOnly ? Cameras::Inactive : Cameras::Omit;
        const auto mounts=skin ? std::span<const SkinDecode::Component>(skin->components) :
                                 std::span<const SkinDecode::Component>{};
        if (scene || source.model || instanced || actorInstances || !mounts.empty() || measure || source.componentsOnly) {
            auto& doc=scene ? *scene : checked;
            instances(gltf,meshes,std::span(source.meshes).subspan(skin ? skin->parts.size() : 0u),
                      doc,active,source.localLights,builder.stop,&builder,skin!=nullptr,cameras,mounts,projections);
            if (skin && (source.model || importCameras || actorInstances || !mounts.empty())) {
                placeActors(doc,source,gltf,[&](uint32_t i)->const CharacterPart& {
                    return skin->parts[i].binding;
                },builder.stop,&builder,cameras,mounts,skin->tracks,projections);
            }
            if (source.componentsOnly && !source.materials.empty()) {
                std::unordered_set<AssetId> used;
                for (const auto& entry:doc.objects)
                    if (entry.light && entry.light->projectionMaterial) used.insert(entry.light->projectionMaterial);
                for (const auto& row:source.materials)
                    require(used.contains(row.id),"Unbound material in a light-only source");
            }
            if (source.componentsOnly && !source.imageLight)
                require(std::ranges::any_of(doc.objects,[](const auto& entry){ return entry.camera || entry.light; }),
                        "Expected a camera or light in this source");
            if (measure) chartRates(doc,std::span(builder.meshes).last(source.meshes.size()),builder.density,
                                    skin,rig,builder.stop);
            else if (!scene) (void)doc.compile();
        }
        if (gltf.usedMeshoptFallback)
            builder.notice(gltf.path+" uses the supplied uncompressed meshopt fallback.");
        if (gltf.roundedRotation)
            builder.notice(gltf.path+" normalizes rounded node or instance rotations to unit quaternions.");
        if (source.model) {
            auto& record=builder.models.emplace_back(*source.model);
            record.file=gltf.file;
            record.imageLight=source.imageLight;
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
