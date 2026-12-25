#include "GltfReader.h"

#include <numbers>
#include <unordered_set>

namespace cosmic::content::detail {
namespace {
using Value = yyjson_val;

void checkJson(Value* value, unsigned depth) {
    require(depth < 96,"Excessively nested glTF JSON");
    size_t i{}, count{};
    Value *key{}, *item{};
    if (yyjson_is_obj(value)) {
        // Small objects are common. Avoid an allocation per field.
        std::array<std::string_view,16> fields;
        std::unordered_set<std::string_view> large;
        yyjson_obj_foreach(value,i,count,key,item) {
            const auto field = scene::json::text(key);
            require(!field.contains('\0'),"Embedded null in glTF key");
            if (count <= fields.size()) {
                require(std::find(fields.begin(),fields.begin()+i,field) == fields.begin()+i,"Duplicate glTF field");
                fields[i] = field;
            } else require(large.insert(field).second,"Duplicate glTF field");
            checkJson(item,depth+1);
        }
    } else if (yyjson_is_arr(value)) {
        yyjson_arr_foreach(value,i,count,item) checkJson(item,depth+1);
    } else if (yyjson_is_str(value)) {
        require(!scene::json::text(value).contains('\0'),"Embedded null in glTF string");
    }
}

// cgltf supplies defaults for several ill-typed optional fields. Check
// the fields used for conversion before those values become indistinguishable
// from an author's deliberate choice of index zero, false or opaque.
Value* field(Value* row, const char* name) { return yyjson_obj_get(row,name); }

void natural(Value* item) {
    const auto n = yyjson_get_num(item);
    require(yyjson_is_num(item) && n >= 0 && n <= double(maxBinary) && std::trunc(n) == n,
            "Expected a nonnegative glTF integer");
}
void indices(Value* row, std::initializer_list<const char*> names) {
    for (auto name : names) if (auto* item = field(row,name)) natural(item);
}
void strings(Value* row, std::initializer_list<const char*> names) {
    for (auto name : names)
        if (auto* item = field(row,name)) require(yyjson_is_str(item),"Expected a glTF string");
}
void numbers(Value* row, std::initializer_list<const char*> names) {
    for (auto name : names)
        if (auto* item = field(row,name)) require(yyjson_is_num(item),"Expected a glTF number");
}
void boolean(Value* row, const char* name) {
    if (auto* item = field(row,name)) require(yyjson_is_bool(item),"Expected a glTF boolean");
}
template<class F> void list(Value* row, const char* name, size_t limit, F&& inspect) {
    auto* elements = field(row,name);
    if (!elements) return;
    const auto size = yyjson_arr_size(elements);
    require(size && size <= limit,"Invalid or oversized glTF array");
    size_t i{}, count{};
    Value* item{};
    yyjson_arr_foreach(elements,i,count,item) inspect(item);
}
template<class F> void objects(Value* row, const char* name, size_t limit, F&& inspect) {
    list(row,name,limit,[&](Value* item) {
        require(yyjson_is_obj(item),"Expected a glTF object");
        strings(item,{"name"});
        inspect(item);
    });
}
void vector(Value* row, const char* name, size_t count) {
    if (auto* value = field(row,name)) {
        require(yyjson_arr_size(value) == count,"Wrong glTF vector length");
        list(row,name,count,[](Value* v) { require(yyjson_is_num(v),"Expected a numeric glTF vector"); });
    }
}
void morphWeights(Value* row) {
    list(row,"weights",maxSections,[](Value* value) {
        require(yyjson_is_num(value),"Expected a numeric glTF morph weight");
    });
}
void texture(Value* parent, const char* name) {
    if (auto* item = field(parent,name)) {
        require(yyjson_is_obj(item),"Expected a glTF texture reference");
        natural(field(item,"index"));
        indices(item,{"texCoord"});
        numbers(item,{"scale","strength"});
        if (auto* affine=field(field(item,"extensions"),"COSMIC_texture_basis")) {
            require(yyjson_is_obj(affine) && field(affine,"basis"),"Expected a material UV basis");
            vector(affine,"basis",4);
        }
        if (auto* transform=field(field(item,"extensions"),"KHR_texture_transform")) {
            require(yyjson_is_obj(transform),"Expected a glTF texture transform");
            indices(transform,{"texCoord"});
            vector(transform,"offset",2);
            vector(transform,"scale",2);
            numbers(transform,{"rotation"});
        }
    }
}
void material(Value* row) {
    boolean(row,"doubleSided");
    numbers(row,{"alphaCutoff"});
    vector(row,"emissiveFactor",3);
    if (auto* mode = field(row,"alphaMode")) {
        const auto text = scene::json::text(mode);
        require(text == "OPAQUE" || text == "MASK" || text == "BLEND","Unknown glTF alpha mode");
    }
    texture(row,"normalTexture");
    texture(row,"occlusionTexture");
    texture(row,"emissiveTexture");
    if (auto* unlit=field(field(row,"extensions"),"KHR_materials_unlit"))
        require(yyjson_is_obj(unlit),"Expected a glTF unlit extension object");
    if (auto* emission=field(field(row,"extensions"),"KHR_materials_emissive_strength")) {
        require(yyjson_is_obj(emission),"Expected a glTF emissive strength extension");
        numbers(emission,{"emissiveStrength"});
    }
    if (auto* pbr = field(field(row,"extensions"),"KHR_materials_pbrSpecularGlossiness")) {
        require(yyjson_is_obj(pbr),"Expected a glTF specular-glossiness material");
        vector(pbr,"diffuseFactor",4);
        vector(pbr,"specularFactor",3);
        numbers(pbr,{"glossinessFactor"});
        texture(pbr,"diffuseTexture");
        texture(pbr,"specularGlossinessTexture");
    }
    const auto physical=[&](const char* name,std::initializer_list<const char*> factors,
                            std::initializer_list<const char*> maps,const char* color=nullptr) {
        if (auto* object=field(field(row,"extensions"),name)) {
            require(yyjson_is_obj(object),"Expected a glTF physical material object");
            numbers(object,factors);
            for (auto map:maps) texture(object,map);
            if (color) vector(object,color,3);
        }
    };
    physical("KHR_materials_specular",{"specularFactor"},
             {"specularTexture","specularColorTexture"},"specularColorFactor");
    physical("KHR_materials_volume",{"thicknessFactor","attenuationDistance"},
             {"thicknessTexture"},"attenuationColor");
    physical("KHR_materials_sheen",{"sheenRoughnessFactor"},
             {"sheenColorTexture","sheenRoughnessTexture"},"sheenColorFactor");
    physical("KHR_materials_anisotropy",{"anisotropyStrength","anisotropyRotation"},
             {"anisotropyTexture"});
    physical("KHR_materials_iridescence",{"iridescenceFactor","iridescenceIor","iridescenceThicknessMinimum","iridescenceThicknessMaximum"},
             {"iridescenceTexture","iridescenceThicknessTexture"});
    physical("KHR_materials_retroreflection",{"retroreflectionFactor"},{"retroreflectionTexture"});
    if (auto* ext=field(row,"extensions");field(ext,"KHR_materials_retroreflection"))
        require(!field(ext,"KHR_materials_unlit") && !field(ext,"KHR_materials_pbrSpecularGlossiness"),
                "Incompatible glTF retroreflection workflow");
    physical("KHR_materials_scatter",{"scatterStrengthFactor","scatterAnisotropy"},
             {"scatterStrengthTexture","multiscatterColorTexture"},"multiscatterColorFactor");
    if (auto* ext=field(row,"extensions");field(ext,"KHR_materials_scatter"))
        require(!field(ext,"KHR_materials_diffuse_transmission") && !field(ext,"KHR_materials_unlit") &&
                !field(ext,"KHR_materials_pbrSpecularGlossiness"),"Incompatible glTF scattering workflow");
    physical("KHR_materials_diffuse_transmission",{"diffuseTransmissionFactor"},
             {"diffuseTransmissionTexture","diffuseTransmissionColorTexture"},"diffuseTransmissionColorFactor");
    physical("KHR_materials_dispersion",{"dispersion"},
             {});
    physical("KHR_materials_transmission",{"transmissionFactor"},
             {"transmissionTexture"});
    physical("KHR_materials_clearcoat",{"clearcoatFactor","clearcoatRoughnessFactor"},
             {"clearcoatTexture","clearcoatRoughnessTexture","clearcoatNormalTexture"});
    physical("KHR_materials_ior",{"ior"},
             {});
    if (auto* pbr = field(row,"pbrMetallicRoughness")) {
        require(yyjson_is_obj(pbr),"Expected a glTF metallic-roughness material");
        vector(pbr,"baseColorFactor",4);
        numbers(pbr,{"metallicFactor","roughnessFactor"});
        texture(pbr,"baseColorTexture");
        texture(pbr,"metallicRoughnessTexture");
    }
}
void accessor(Value* row) {
    indices(row,{"componentType","bufferView","byteOffset","count"});
    boolean(row,"normalized");
    strings(row,{"type"});
    if (auto* sparse = field(row,"sparse")) {
        const auto keys = field(sparse,"indices"), values = field(sparse,"values");
        require(yyjson_is_obj(keys) && yyjson_is_obj(values),"Incomplete glTF sparse accessor");
        natural(field(sparse,"count"));
        natural(field(keys,"bufferView"));
        natural(field(values,"bufferView"));
        indices(keys,{"byteOffset","componentType"});
        indices(values,{"byteOffset"});
    }
}

Value* punctual(Value* row) {
    auto* extension=field(field(row,"extensions"),"KHR_lights_punctual");
    require(!extension || yyjson_is_obj(extension),"Expected a glTF lighting extension object");
    return extension;
}

// cgltf retains target extensions but skips the channel's own extension
// object. Preserve these source indices from the checked JSON tree.
void animationBindings(Value* root,SourceBindings& bindings) {
    constexpr auto name="COSMIC_morph_curves";
    constexpr auto transform="COSMIC_transform_curves";
    const auto declarations=[&](const char* key,std::string_view extension) {
        size_t i{},count{};
        Value* value{};
        uint32_t hits{};
        yyjson_arr_foreach(field(root,key),i,count,value)
            if (yyjson_is_str(value) && scene::json::text(value)==extension) ++hits;
        return hits;
    };
    const auto check=[&](std::string_view extension,bool active) {
        require(declarations("extensionsUsed",extension)==uint32_t(active) &&
                declarations("extensionsRequired",extension)==uint32_t(active),
                "Private animation data must be declared once as a used and required glTF extension");
    };
    const auto view=[&](Value* entry) {
        require(yyjson_obj_size(entry)==1,"Invalid animation extension body");
        auto* index=field(entry,"bufferView");
        natural(index);
        const auto result=uint32_t(yyjson_get_num(index));
        require(result<yyjson_arr_size(field(root,"bufferViews")),"Invalid animation extension buffer view");
        return result;
    };
    constexpr auto pointer="KHR_animation_pointer";
    constexpr auto scalar="COSMIC_parameter_curves";
    constexpr auto visibility="COSMIC_node_visibility";
    bool weights{},transforms{},properties{},hasVisibility{};
    size_t i{},clips{};
    Value* clip{};
    yyjson_arr_foreach(field(root,"animations"),i,clips,clip) {
        size_t j{},channels{};
        Value* channel{};
        yyjson_arr_foreach(field(clip,"channels"),j,channels,channel) {
            auto* target=field(channel,"target");
            auto* misplaced=field(target,"extensions");
            require(!field(misplaced,name) && !field(misplaced,transform) && !field(misplaced,scalar),"Curves must be attached to a channel");
            auto* extensions=field(channel,"extensions");
            auto* address=field(misplaced,pointer);
            const auto path=scene::json::text(field(target,"path"));
            require(!field(extensions,pointer) && bool(address)==(path=="pointer"),
                    "Animation pointer must be attached to a pointer target");
            if (address) {
                require(!field(target,"node"),"An animation pointer cannot specify a target node");
                bindings.pointers.push_back(animationPointer(root,uint32_t(i),uint32_t(j),
                    scene::json::text(field(address,"pointer"))));
            }
            auto* weight=field(extensions,name);
            auto* local=field(extensions,transform);
            if (auto* property=field(extensions,scalar)) {
                require(!weight && !local && address &&
                        animation::Parameter{0,bindings.pointers.back().target}.parameterCurves(),
                        "Invalid animation curve property");
                bindings.curves.push_back({uint32_t(i),uint32_t(j),view(property),false,true});
                properties=true;
                continue;
            }
            if (!weight && !local) continue;
            require((!weight || !local) &&
                    scene::json::text(field(target,"path"))==(weight ? "weights" : "translation"),
                    "Invalid animation curve property");
            natural(field(target,"node"));
            bindings.curves.push_back({uint32_t(i),uint32_t(j),view(weight ? weight : local),local!=nullptr});
            weights|=weight!=nullptr;
            transforms|=local!=nullptr;
        }
    }
    if (!bindings.pointers.empty() || declarations("extensionsRequired",pointer))
        require(!bindings.pointers.empty() && declarations("extensionsUsed",pointer)==1,
                "Missing glTF animation pointer or declaration");
    check(name,weights);
    check(transform,transforms);
    check(scalar,properties);
    constexpr auto normals="COSMIC_morph_normals";
    constexpr auto dual="COSMIC_dual_quaternion";
    constexpr auto ordered="COSMIC_ordered_skin";
    constexpr auto associates="COSMIC_associate_skin";
    size_t meshes{};
    Value* mesh{};
    yyjson_arr_foreach(field(root,"meshes"),i,meshes,mesh) {
        if (auto* entry=field(field(mesh,"extensions"),normals))
            bindings.morphNormals.emplace_back(uint32_t(i),view(entry));
        size_t primitiveCount{},index{};
        Value* primitive{};
        yyjson_arr_foreach(field(mesh,"primitives"),index,primitiveCount,primitive) {
            if (auto* entry=field(field(primitive,"extensions"),dual))
                bindings.dualWeights.push_back({uint32_t(i),uint32_t(index),view(entry)});
            if (auto* entry=field(field(primitive,"extensions"),ordered))
                bindings.orderedWeights.push_back({uint32_t(i),uint32_t(index),view(entry)});
        }
    }
    check(normals,!bindings.morphNormals.empty());
    check(ordered,!bindings.orderedWeights.empty());
    size_t skins{};
    Value* skin{};
    yyjson_arr_foreach(field(root,"skins"),i,skins,skin) {
        auto* extensions=field(skin,"extensions");
        if (auto* entry=field(extensions,dual))
            bindings.dualBinds.emplace_back(uint32_t(i),view(entry));
        if (auto* entry=field(extensions,associates))
            bindings.associateBinds.emplace_back(uint32_t(i),view(entry));
    }
    check(associates,!bindings.associateBinds.empty());
    require(bindings.associateBinds.empty() || !bindings.orderedWeights.empty(),
            "Associate bindings require ordered skin operations");
    size_t nodes{};
    Value* node{};
    uint8_t present=0;
    yyjson_arr_foreach(field(root,"nodes"),i,nodes,node) {
        auto* extensions=field(node,"extensions");
        if (auto* entry=field(extensions,dual))
            bindings.dualRest.emplace_back(uint32_t(i),view(entry));
        if (auto* projection=field(field(extensions,"COSMIC_light"),"projectionMaterial")) {
            natural(projection);
            require(field(extensions,"KHR_lights_punctual") &&
                    yyjson_get_num(projection)<double(yyjson_arr_size(field(root,"materials"))),
                    "Missing light or material for a projection");
            bindings.projections.emplace_back(uint32_t(i),uint32_t(yyjson_get_num(projection)));
        }
        if (auto* property=field(extensions,visibility)) {
            auto* initial=field(property,"value");
            auto* inherit=field(property,"inherit");
            require(!field(extensions,"KHR_node_visibility") && yyjson_is_num(initial) &&
                    std::isfinite(float(yyjson_get_num(initial))) &&
                    (!inherit || yyjson_is_bool(inherit)) && yyjson_obj_size(property)==(inherit ? 2u : 1u),
                    "Invalid or conflicting node visibility");
            hasVisibility=true;
            if (bindings.nodeFlags.empty()) bindings.nodeFlags.resize(nodes);
            if (yyjson_get_num(initial)==0) bindings.nodeFlags[i]|=scene::Object::hidden;
            if (yyjson_is_false(inherit)) bindings.nodeFlags[i]|=scene::Object::independentVisibility;
        }
        for (const auto& property:nodeProperties) {
            auto* values=field(extensions,property.extension);
            if (!values) continue;
            const auto bit=animation::Parameter{0,property.target}.nodeBit();
            present|=bit;
            require(yyjson_is_obj(values),"Expected a glTF node extension object");
            boolean(values,property.name);
            if (yyjson_is_false(field(values,property.name))) {
                if (bindings.nodeFlags.empty()) bindings.nodeFlags.resize(nodes);
                bindings.nodeFlags[i]|=bit;
            }
        }
    }
    for (const auto& property:nodeProperties)
        if (declarations("extensionsRequired",property.extension))
            require((present&animation::Parameter{0,property.target}.nodeBit()) &&
                    declarations("extensionsUsed",property.extension)==1,
                    "Missing required glTF node property");
    check(visibility,hasVisibility);
    check(dual,!bindings.dualWeights.empty() || !bindings.dualBinds.empty() || !bindings.dualRest.empty());
}

void fields(Value* root,std::vector<glm::dvec2>& lightCones,SourceBindings::CodecImages& codecImages) {
    checkJson(root,0);
    indices(root,{"scene"});
    std::array<bool,std::size(textureCodecs)> required{},present{};
    list(root,"extensionsRequired",4096,[&](Value* v) {
        require(yyjson_is_str(v),"Invalid glTF extension name");
        for (size_t i=0;i<required.size();++i)
            if (scene::json::text(v)==textureCodecs[i].name) required[i]=true;
    });
    if (auto* table=punctual(root)) {
        require(field(table,"lights"),"Missing glTF light table");
        objects(table,"lights",maxMeshes,[&](Value* row) {
            const auto type=scene::json::text(field(row,"type"));
            require(type=="point" || type=="spot" || type=="directional","Unknown glTF light type");
            // Check the source domain before cgltf rounds to binary32. A
            // tiny negative intensity can become -0, or a color above one
            // can round down to one and pass the storage checks.
            if (auto* color=field(row,"color"))
                require(yyjson_arr_size(color)==3,"Wrong glTF light color length");
            list(row,"color",3,[](Value* v) {
                const auto n=yyjson_get_num(v);
                require(yyjson_is_num(v) && n>=0 && n<=1,"Invalid glTF light color");
            });
            numbers(row,{"intensity","range"});
            if (auto* intensity=field(row,"intensity"))
                require(yyjson_get_num(intensity)>=0,"Invalid glTF light intensity");
            if (auto* range=field(row,"range")) {
                require(type!="directional","Remove the range property from the glTF directional light");
                require(float(yyjson_get_num(range))>0,"A glTF point or spot light needs a positive range");
            }
            auto& cone=lightCones.emplace_back(0.);
            auto* spot=field(row,"spot");
            if (type=="spot") {
                require(yyjson_is_obj(spot),"Missing glTF spotlight cone");
                numbers(spot,{"innerConeAngle","outerConeAngle"});
                const auto* inner=field(spot,"innerConeAngle");
                const auto* outer=field(spot,"outerConeAngle");
                cone={inner ? yyjson_get_num(inner) : 0.,outer ? yyjson_get_num(outer) : std::numbers::pi/4};
                // Validate before narrowing. A valid soft edge can be below one
                // binary32 ULP. Equal and reversed source angles remain invalid.
                require(cone.x>=0 && cone.x<cone.y && cone.y<=std::numbers::pi/2,
                        "Invalid glTF spotlight cone");
            } else require(!spot,"Unexpected glTF spotlight cone");
        });
    }
    objects(root,"scenes",maxMeshes,[](Value* row) {
        list(row,"nodes",scene::Document::maxObjects,natural);
    });
    objects(root,"cameras",maxMeshes,[](Value* row) {
        auto* type=field(row,"type");
        require(yyjson_is_str(type),"Missing glTF camera projection");
        const auto label=scene::json::text(type);
        const auto perspective=field(row,"perspective"), ortho=field(row,"orthographic");
        if (label=="perspective") {
            require(!ortho && yyjson_is_obj(perspective) && field(perspective,"yfov") && field(perspective,"znear"),
                    "Invalid perspective camera");
            numbers(perspective,{"yfov","znear","zfar","aspectRatio"});
        } else {
            require(label=="orthographic" && !perspective && yyjson_is_obj(ortho) && field(ortho,"xmag") &&
                    field(ortho,"ymag") && field(ortho,"znear") && field(ortho,"zfar"),"Invalid orthographic camera");
            numbers(ortho,{"xmag","ymag","znear","zfar"});
        }
    });
    const auto nodeCount=yyjson_arr_size(field(root,"nodes"));
    require(nodeCount<scene::Document::maxObjects,"Too many glTF nodes");
    std::vector<bool> parented(nodeCount);
    objects(root,"nodes",scene::Document::maxObjects-1,[&](Value* row) {
        indices(row,{"mesh","skin","camera"});
        if (field(row,"weights")) {
            require(field(row,"mesh"),"Morph weights require an instanced mesh");
            morphWeights(row);
        }
        if (auto* instances=field(field(row,"extensions"),"EXT_mesh_gpu_instancing")) {
            auto* attributes=field(instances,"attributes");
            require(field(row,"mesh") && yyjson_obj_size(attributes)>0,"Invalid instancing attributes");
            size_t i{}, count{};
            Value *key{}, *value{};
            yyjson_obj_foreach(attributes,i,count,key,value) natural(value);
        }
        if (auto* reference=punctual(row)) natural(field(reference,"light"));
        list(row,"children",scene::Document::maxObjects,[&](Value* item) {
            natural(item);
            const auto child=size_t(yyjson_get_num(item));
            require(child<nodeCount,"Invalid glTF child index");
            if (parented[child])
                throw std::invalid_argument("glTF node "+std::to_string(child)+
                    " appears more than once in child lists. Create a separate node for each instance of the same mesh.");
            parented[child]=true;
        });
        vector(row,"translation",3);
        vector(row,"rotation",4);
        vector(row,"scale",3);
        vector(row,"matrix",16);
    });
    objects(root,"skins",maxMeshes,[](Value* row) {
        indices(row,{"skeleton","inverseBindMatrices"});
        require(field(row,"joints"),"Missing glTF skin joints");
        list(row,"joints",maxMeshes,natural);
    });
    objects(root,"animations",maxMeshes,[](Value* row) {
        require(field(row,"channels") && field(row,"samplers"),"Missing glTF animation data");
        objects(row,"samplers",1024*1024,[](Value* entry) {
            natural(field(entry,"input"));
            natural(field(entry,"output"));
            if (auto* mode = field(entry,"interpolation")) {
                const auto kind = scene::json::text(mode);
                require(kind=="STEP" || kind=="LINEAR" || kind=="CUBICSPLINE","Unknown glTF interpolation");
            }
        });
        objects(row,"channels",1024*1024,[](Value* entry) {
            natural(field(entry,"sampler"));
            auto* target=field(entry,"target");
            require(yyjson_is_obj(target) && yyjson_is_str(field(target,"path")),"Invalid glTF channel target");
            indices(target,{"node"});
        });
    });
    auto* variantTable=field(field(root,"extensions"),"KHR_materials_variants");
    const auto variantCount=yyjson_arr_size(field(variantTable,"variants"));
    if (variantTable) {
        require(variantCount,"Missing material variants");
        objects(variantTable,"variants",maxMaterials,[](Value* variant) {
            require(yyjson_is_str(field(variant,"name")),"Missing material variant name");
        });
    }
    const auto materialCount=yyjson_arr_size(field(root,"materials"));
    size_t variantUses{};
    objects(root,"meshes",maxMeshes,[&](Value* row) {
        morphWeights(row);
        objects(row,"primitives",maxSections,[&](Value* p) {
            indices(p,{"indices","material","mode"});
            if (auto* set=field(field(p,"extensions"),"KHR_materials_variants")) {
                require(variantCount && field(set,"mappings"),"Missing material variant mappings");
                std::unordered_set<uint32_t> assigned;
                objects(set,"mappings",variantCount,[&](Value* mapping) {
                    auto* target=field(mapping,"material");
                    natural(target);
                    require(yyjson_get_num(target)<double(materialCount) && field(mapping,"variants"),
                            "Missing or invalid alternative material");
                    list(mapping,"variants",variantCount,[&](Value* variant) {
                        natural(variant);
                        const auto i=uint32_t(yyjson_get_num(variant));
                        require(i<variantCount && assigned.insert(i).second && ++variantUses<=maxEdges,
                                "Invalid or duplicate material variant mapping");
                    });
                });
            }
            objects(p,"targets",maxSections,[](Value* target) {
                size_t i{}, count{};
                Value *key{}, *value{};
                yyjson_obj_foreach(target,i,count,key,value) natural(value);
            });
            auto* attributes = field(p,"attributes");
            require(yyjson_is_obj(attributes),"Missing glTF primitive attributes");
            size_t i{}, count{};
            Value *key{}, *value{};
            yyjson_obj_foreach(attributes,i,count,key,value) natural(value);
        });
    });
    objects(root,"buffers",maxFiles,[](Value* row) {
        strings(row,{"uri"});
        natural(field(row,"byteLength"));
    });
    objects(root,"bufferViews",1024*1024,[](Value* row) {
        natural(field(row,"buffer"));
        natural(field(row,"byteLength"));
        indices(row,{"byteOffset","byteStride","target"});
        auto* ext=field(field(row,"extensions"),"EXT_meshopt_compression");
        auto* khr=field(field(row,"extensions"),"KHR_meshopt_compression");
        require(!(ext && khr),"Ambiguous meshopt compression version");
        if (auto* codec=ext ? ext : khr) {
            for (auto name:{"buffer","byteLength","byteStride","count"}) natural(field(codec,name));
            indices(codec,{"byteOffset"});
            strings(codec,{"mode","filter"});
            require(field(codec,"mode"),"Missing meshopt mode");
            if (auto* filter=field(codec,"filter")) {
                const auto type=scene::json::text(filter);
                require(type=="NONE" || type=="OCTAHEDRAL" || type=="QUATERNION" || type=="EXPONENTIAL" ||
                        (khr && type=="COLOR"),"Unsupported meshopt filter");
            }
        }
    });
    objects(root,"accessors",1024*1024,accessor);
    // A material library can have a separate sampler and texture for
    // every choice on one primitive, all referencing the same image.
    objects(root,"materials",maxMaterials,material);
    objects(root,"samplers",maxMaterials,[](Value* row) {
        indices(row,{"magFilter","minFilter","wrapS","wrapT"});
    });
    objects(root,"images",maxFiles,[](Value* row) {
        strings(row,{"uri","mimeType"});
        indices(row,{"bufferView"});
    });
    // cgltf exposes only a subset of the alternative image properties.
    // Resolve every codec against the same source table before opening
    // any URI. An unavailable fallback must not become a dependency.
    const auto images=yyjson_arr_size(field(root,"images"));
    size_t texture{};
    objects(root,"textures",maxMaterials,[&](Value* row) {
        indices(row,{"source","sampler"});
        bool chosen{},forced{};
        for (size_t i=0;i<required.size();++i) {
            auto* codec=field(field(row,"extensions"),textureCodecs[i].name);
            if (!codec) continue;
            present[i]=true;
            require(yyjson_is_obj(codec),"Invalid glTF texture codec");
            auto* index=field(codec,"source");
            natural(index);
            const auto source=uint32_t(yyjson_get_num(index));
            require(source<images,"Unknown glTF texture extension image");
            if (chosen && (forced || !required[i])) continue;
            codecImages.insert_or_assign(texture,SourceBindings::CodecImage{source,textureCodecs[i].mime});
            chosen=true;
            forced=required[i];
        }
        ++texture;
    });
    for (size_t i=0;i<required.size();++i)
        require(!required[i] || present[i],"Missing required compressed glTF texture");
}

// cgltf resolves Draco's unique IDs as glTF accessor indices. Preserve
// the IDs separately and let the parser resolve the real accessor for
// each compressed semantic. Only the private JSON copy is normalized.
void dracoBindings(Value* root,SourceBindings& bindings) {
    objects(root,"meshes",maxMeshes,[&](Value* mesh) {
        objects(mesh,"primitives",maxSections,[&](Value* part) {
            auto* codec=field(field(part,"extensions"),"KHR_draco_mesh_compression");
            if (!codec) return;
            natural(field(codec,"bufferView"));
            auto* attributes=field(codec,"attributes");
            require(yyjson_obj_size(attributes)>0 && yyjson_obj_size(attributes)<=255,
                    "Missing or excessive Draco attributes");
            auto& ids=bindings.dracoIds.emplace_back();
            size_t i{}, count{};
            Value *key{}, *value{};
            yyjson_obj_foreach(attributes,i,count,key,value) {
                const auto n=yyjson_get_num(value);
                require(yyjson_is_num(value) && n>=0 && n<=UINT32_MAX && std::trunc(n)==n,
                        "Invalid Draco attribute ID");
                auto* accessor=field(field(part,"attributes"),yyjson_get_str(key));
                require(accessor,"Missing glTF accessor for a Draco attribute");
                ids.push_back(uint32_t(n));
                require(yyjson_set_uint(value,uint64_t(yyjson_get_num(accessor))),"Invalid Draco attribute");
            }
        });
    });
}

// Limit temporary parser memory separately from the retained mesh data.
// This also limits an input full of tiny tokens before traversing its tree.
void* allocate(void* context, size_t bytes) {
    auto& left = *static_cast<size_t*>(context);
    if (bytes > left) return nullptr;
    left -= bytes;
    return std::malloc(bytes);
}
void* resize(void* context, void* start, size_t old, size_t bytes) {
    auto& left = *static_cast<size_t*>(context);
    if (bytes > left+old) return nullptr;
    auto* result = std::realloc(start,bytes);
    if (result) left = left+old-bytes;
    return result;
}
} // namespace

std::string checkedJson(Bytes input, SourceBindings& bindings, EmbeddedUris* resources,BindingHistory previous) {
    require(!input.empty() && input.size()<=maxSource,"Invalid glTF JSON size");
    // Reserve room for the reader's private source copy separately from
    // the token tree. Grow that tree with the number of tokens, never
    // with the number of encoded texels in a single string.
    size_t available=384*MiB+input.size()+YYJSON_PADDING_SIZE;
    const yyjson_alc allocator{allocate,resize,[](void*,void* p) { std::free(p); },&available};
    // The non-insitu reader leaves the source bytes untouched.
    auto* raw = const_cast<char*>(reinterpret_cast<const char*>(input.data()));
    std::unique_ptr<yyjson_doc,decltype(&yyjson_doc_free)> tree(
        yyjson_read_opts(raw,input.size(),YYJSON_READ_STOP_WHEN_DONE,&allocator,nullptr),yyjson_doc_free);
    require(tree && yyjson_is_obj(yyjson_doc_get_root(tree.get())),"Malformed or oversized glTF JSON");
    for (auto c:input.subspan(yyjson_doc_get_read_size(tree.get())))
        require(c==' ' || c=='\n' || c=='\r' || c=='\t',"Trailing content after glTF JSON");
    auto* root=yyjson_doc_get_root(tree.get());
    std::vector<glm::dvec2> lightCones;
    SourceBindings::CodecImages codecImages;
    fields(root,lightCones,codecImages);
    size_t metadata=input.size();
    const auto visit=[&](const char* name,auto&& process) {
        size_t i{},count{};
        Value* row{};
        yyjson_arr_foreach(field(root,name),i,count,row) {
            if (auto* text=field(row,"uri")) {
                const auto uri=scene::json::text(text);
                if (uri.starts_with("data:")) process(text,i,uri);
            }
        }
    };
    const auto account=[&](Value*,size_t,std::string_view uri) {
        require(uri.size()<=metadata,"Invalid glTF URI length");
        metadata-=uri.size();
    };
    visit("images",account);
    visit("buffers",account);
    require(metadata<=96*MiB,"Invalid glTF metadata size");
    // Binding identities cover the original URI strings, including for
    // inspection requests that need no copy for cgltf.
    bindings=sourceBindings(root,previous);
    bindings.lightCones=std::move(lightCones);
    bindings.codecImages=std::move(codecImages);
    dracoBindings(root,bindings);
    animationBindings(root,bindings);
    if (!resources) return {};
    const auto retain=[&](const char* name,auto& target) {
        visit(name,[&](Value* text,size_t index,std::string_view uri) {
            target.emplace(index,uri);
            require(yyjson_set_str(text,"data:"),"Invalid data URI");
        });
    };
    retain("images",resources->images);
    retain("buffers",resources->buffers);
    // Expand escaped Unicode (including surrogate pairs) before cgltf
    // interprets the names and URIs. The original source hash stays intact.
    size_t length{};
    std::unique_ptr<char,decltype(&std::free)> json(yyjson_write(tree.get(),0,&length),std::free);
    if (!json) throw std::bad_alloc();
    return {json.get(),length};
}

} // namespace cosmic::content::detail

