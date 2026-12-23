#include "Detail.h"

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
    require(yyjson_is_num(item) && n >= 0 && n <= double(maxSource) && std::trunc(n) == n,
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
void texture(Value* parent, const char* name) {
    if (auto* item = field(parent,name)) {
        require(yyjson_is_obj(item),"Expected a glTF texture reference");
        natural(field(item,"index"));
        indices(item,{"texCoord"});
        numbers(item,{"scale","strength"});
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

void fields(Value* root) {
    checkJson(root,0);
    indices(root,{"scene"});
    list(root,"extensionsRequired",4096,[](Value* v) { require(yyjson_is_str(v),"Invalid glTF extension name"); });
    if (auto* table=punctual(root)) {
        require(field(table,"lights"),"Missing glTF light table");
        objects(table,"lights",maxMeshes,[](Value* row) {
            const auto type=scene::json::text(field(row,"type"));
            require(type=="point" || type=="spot" || type=="directional","Unknown glTF light type");
            vector(row,"color",3);
            numbers(row,{"intensity","range"});
            if (auto* range=field(row,"range"))
                require(type!="directional" && float(yyjson_get_num(range))>0,"Invalid glTF light range");
            auto* spot=field(row,"spot");
            if (type=="spot") {
                require(yyjson_is_obj(spot),"Missing glTF spotlight cone");
                numbers(spot,{"innerConeAngle","outerConeAngle"});
            } else require(!spot,"Unexpected glTF spotlight cone");
        });
    }
    objects(root,"scenes",maxMeshes,[](Value* row) {
        list(row,"nodes",scene::Document::maxObjects,natural);
    });
    objects(root,"nodes",scene::Document::maxObjects-1,[](Value* row) {
        indices(row,{"mesh","skin","camera"});
        if (auto* reference=punctual(row)) natural(field(reference,"light"));
        list(row,"children",scene::Document::maxObjects,natural);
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
    objects(root,"meshes",maxMeshes,[](Value* row) {
        objects(row,"primitives",maxSections,[](Value* p) {
            indices(p,{"indices","material","mode"});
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
    });
    objects(root,"accessors",1024*1024,accessor);
    objects(root,"materials",maxMeshes,material);
    objects(root,"samplers",maxFiles,[](Value* row) {
        indices(row,{"magFilter","minFilter","wrapS","wrapT"});
    });
    objects(root,"images",maxFiles,[](Value* row) {
        strings(row,{"uri","mimeType"});
        indices(row,{"bufferView"});
    });
    objects(root,"textures",maxMeshes,[](Value* row) { indices(row,{"source","sampler"}); });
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

std::string checkedJson(Bytes input) {
    require(!input.empty() && input.size() <= 96*MiB,"Invalid glTF JSON size");
    size_t available = 384*MiB;
    const yyjson_alc allocator{allocate,resize,[](void*,void* p) { std::free(p); },&available};
    // The non-insitu reader leaves the source bytes untouched.
    auto* raw = const_cast<char*>(reinterpret_cast<const char*>(input.data()));
    std::unique_ptr<yyjson_doc,decltype(&yyjson_doc_free)> tree(
        yyjson_read_opts(raw,input.size(),0,&allocator,nullptr),yyjson_doc_free);
    require(tree && yyjson_is_obj(yyjson_doc_get_root(tree.get())),"Malformed or oversized glTF JSON");
    fields(yyjson_doc_get_root(tree.get()));
    // Expand escaped Unicode (including surrogate pairs) before cgltf
    // interprets the names and URIs. The original source hash stays intact.
    size_t length{};
    std::unique_ptr<char,decltype(&std::free)> json(yyjson_write(tree.get(),0,&length),std::free);
    if (!json) throw std::bad_alloc();
    return {json.get(),length};
}

} // namespace cosmic::content::detail

