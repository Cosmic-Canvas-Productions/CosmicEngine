#include "Detail.h"

#include <Core/Utf8.h>
#include <set>

namespace cosmic::content::detail {
namespace {
using namespace scene::json;

static bool validateModels(const std::vector<Source>& sources) {
    std::set<scene::PrefabInfo::Id> identities;
    scene::PrefabInfo::Id project{};
    for (const auto& source : sources) {
        if (!source.model) continue;
        const auto& info=source.model->info;
        info.validate();
        if (identities.empty()) project=info.project;
        require(info.project==project && identities.insert(info.id).second,
                "Model identities must be unique within one project");
    }
    return !identities.empty();
}

static ModelSource readModel(yyjson_val* entry) {
    fields(entry,{"project","id","name","scene"});
    ModelSource result;
    result.info={scene::PrefabInfo::parseId(text(yyjson_obj_get(entry,"project"))),
                 scene::PrefabInfo::parseId(text(yyjson_obj_get(entry,"id"))),
                 std::string(text(yyjson_obj_get(entry,"name")))};
    if (auto* chosen=yyjson_obj_get(entry,"scene")) {
        require(yyjson_is_uint(chosen) && yyjson_get_uint(chosen)<=UINT32_MAX,"Invalid model scene index");
        result.sceneIndex=uint32_t(yyjson_get_uint(chosen));
    }
    return result;
}

static void writeModel(yyjson_mut_doc* doc, yyjson_mut_val* item, const ModelSource& model) {
    auto* entry=allocated(yyjson_mut_obj_add_obj(doc,item,"model"));
    addUuid(doc,entry,"project",model.info.project);
    addUuid(doc,entry,"id",model.info.id);
    allocated(yyjson_mut_obj_add_str(doc,entry,"name",model.info.name.c_str()));
    if (model.sceneIndex) allocated(yyjson_mut_obj_add_uint(doc,entry,"scene",*model.sceneIndex));
}

SurfaceProfile readSurface(yyjson_val* surface) {
    SurfaceProfile result;
    const auto model = text(yyjson_obj_get(surface,"model"));
    auto number = [surface](const char* name, float fallback) {
        auto* value = yyjson_obj_get(surface,name);
        if (!value) return fallback;
        require(yyjson_is_num(value),"Expected a numeric surface parameter");
        return float(yyjson_get_num(value));
    };
    if (model == "solid") {
        fields(surface,{"model","wettable"});
        result.weight = number("wettable",1);
    } else if (model == "glass") {
        fields(surface,{"model","ior","opticalDepth"});
        result.model = SurfaceModel::Glass;
        result.ior = number("ior",result.ior);
        result.opticalDepth = number("opticalDepth",0);
    } else if (model == "textile") {
        fields(surface,{"model","transmission"});
        result.model = SurfaceModel::Textile;
        result.weight = number("transmission",1);
    } else if (model == "foliage") {
        fields(surface,{"model","thickness"});
        result.model = SurfaceModel::Foliage;
        result.weight = number("thickness",1);
    } else if (model == "emitter") {
        fields(surface,{"model","nits"});
        result.model = SurfaceModel::Emitter;
        result.weight = number("nits",1000);
    } else throw std::invalid_argument("Unknown material surface model");
    require(result.valid(0,false),"Invalid material surface parameters");
    return result;
}

void emitSurface(yyjson_mut_doc* doc, yyjson_mut_val* row, SurfaceProfile profile) {
    if (profile == SurfaceProfile{}) return;
    auto* entry = allocated(yyjson_mut_obj_add_obj(doc,row,"surface"));
    auto model = [&](const char* name) { allocated(yyjson_mut_obj_add_str(doc,entry,"model",name)); };
    switch (profile.model) {
    case SurfaceModel::Solid:
        model("solid");
        allocated(yyjson_mut_obj_add_real(doc,entry,"wettable",profile.weight));
        break;
    case SurfaceModel::Glass:
        model("glass");
        allocated(yyjson_mut_obj_add_real(doc,entry,"ior",profile.ior));
        allocated(yyjson_mut_obj_add_real(doc,entry,"opticalDepth",profile.opticalDepth));
        break;
    case SurfaceModel::Textile:
        model("textile");
        allocated(yyjson_mut_obj_add_real(doc,entry,"transmission",profile.weight));
        break;
    case SurfaceModel::Foliage:
        model("foliage");
        allocated(yyjson_mut_obj_add_real(doc,entry,"thickness",profile.weight));
        break;
    case SurfaceModel::Emitter:
        model("emitter");
        allocated(yyjson_mut_obj_add_real(doc,entry,"nits",profile.weight));
        break;
    }
}

std::vector<Selection> selections(yyjson_val* list, bool mesh, size_t& total) {
    const auto count = yyjson_arr_size(list);
    require(yyjson_is_arr(list) && count <= (mesh ? maxMeshes : maxMaterials)-total,
            "Missing or oversized resource list");
    total += count;
    std::vector<Selection> result;
    result.reserve(count);
    size_t i{}, n{};
    yyjson_val* row{};
    yyjson_arr_foreach(list,i,n,row) {
        if (mesh) fields(row,{"id","name","select","materials"});
        else fields(row,{"id","name","select","surface"});
        auto& item = result.emplace_back();
        if (auto* surface = yyjson_obj_get(row,"surface")) item.profile = readSurface(surface);
        item.id = readId(yyjson_obj_get(row,"id"));
        const auto name = text(yyjson_obj_get(row,"name"));
        require(item.id && !name.empty() && name.size() <= 1024 && validUtf8(name),"Invalid resource ID or name");
        item.name = name;
        auto* selector = yyjson_obj_get(row,"select");
        if (yyjson_is_str(selector)) {
            const auto key = text(selector);
            require(!key.empty() && key.size() <= 1024 && validUtf8(key),"Invalid glTF resource name");
            item.select.emplace<std::string>(key);
        } else if (yyjson_is_uint(selector) && yyjson_get_uint(selector) < UINT32_MAX) {
            item.select = uint32_t(yyjson_get_uint(selector));
        } else require(!mesh && yyjson_is_null(selector),"Expected a glTF resource name or index");
        if (mesh) {
            auto* slots = yyjson_obj_get(row,"materials");
            const auto length = yyjson_arr_size(slots);
            require(length && length <= maxSections,"Invalid mesh binding list");
            item.materials.reserve(length);
            yyjson_val* value{};
            size_t j{}, end{};
            yyjson_arr_foreach(slots,j,end,value) item.materials.push_back(readId(value));
        }
    }
    return result;
}

void emit(yyjson_mut_doc* doc, yyjson_mut_val* list, const Selection& item) {
    auto* row = allocated(yyjson_mut_arr_add_obj(doc,list));
    addId(doc,row,"id",item.id);
    allocated(yyjson_mut_obj_add_str(doc,row,"name",item.name.c_str()));
    if (const auto* key = std::get_if<std::string>(&item.select))
        allocated(yyjson_mut_obj_add_str(doc,row,"select",key->c_str()));
    else if (const auto* index = std::get_if<uint32_t>(&item.select))
        allocated(yyjson_mut_obj_add_uint(doc,row,"select",*index));
    else allocated(yyjson_mut_obj_add_null(doc,row,"select"));
    emitSurface(doc,row,item.profile);
    if (!item.materials.empty()) {
        auto* array = allocated(yyjson_mut_obj_add_arr(doc,row,"materials"));
        for (auto id : item.materials) addId(doc,array,nullptr,id);
    }
}
} // namespace

void validateOptions(uint32_t size, float density) {
    require(size >= 4 && size <= 4096,"Texture size must be 4 to 4096");
    require(density == 0 || (density >= .125f && density <= 256),
            "Use zero or 0.125 to 256 chart texels per metre");
}

Recipe Recipe::decode(std::string_view input) {
    require(!input.empty() && input.size() <= maxRecipe,"Invalid content recipe size");
    std::unique_ptr<yyjson_doc,decltype(&yyjson_doc_free)> tree(
        yyjson_read(input.data(),input.size(),0),yyjson_doc_free);
    require(bool(tree),"Malformed content recipe JSON");
    auto* root = yyjson_doc_get_root(tree.get());
    fields(root,{"cosmicLibrary","textureSize","chartDensity","approximate","sources"});
    auto* version = yyjson_obj_get(root,"cosmicLibrary");
    const auto format=yyjson_get_uint(version);
    require(yyjson_is_uint(version) && (format==1 || format==2),"Unsupported content recipe version");
    auto* side = yyjson_obj_get(root,"textureSize");
    auto* rate = yyjson_obj_get(root,"chartDensity");
    auto* approximate = yyjson_obj_get(root,"approximate");
    require(yyjson_is_uint(side) && yyjson_get_uint(side) <= 4096 &&
            yyjson_is_num(rate) && yyjson_get_num(rate) >= 0 && yyjson_get_num(rate) <= 256 &&
            (yyjson_get_num(rate) == 0 || yyjson_get_num(rate) >= .125) &&
            (!approximate || yyjson_is_bool(approximate)),"Invalid content recipe settings");
    Recipe result{uint32_t(yyjson_get_uint(side)),float(yyjson_get_num(rate)),yyjson_get_bool(approximate)};
    validateOptions(result.size,result.density);
    auto* list = yyjson_obj_get(root,"sources");
    require(yyjson_arr_size(list) && yyjson_arr_size(list) < maxFiles,"Invalid content source list");
    size_t i{}, count{}, shapes{}, layers{};
    yyjson_val* item{};
    yyjson_arr_foreach(list,i,count,item) {
        if (format==2) fields(item,{"file","meshes","materials","model","localLights"});
        else fields(item,{"file","meshes","materials","localLights"});
        auto& source = result.sources.emplace_back();
        if (auto* model=yyjson_obj_get(item,"model")) source.model=readModel(model);
        if (auto* lights=yyjson_obj_get(item,"localLights")) {
            require(yyjson_is_bool(lights),"Expected a boolean localLights setting");
            source.localLights=yyjson_get_bool(lights);
        }
        source.file = text(yyjson_obj_get(item,"file"));
        validatePath(source.file);
        source.meshes = selections(yyjson_obj_get(item,"meshes"),true,shapes);
        source.materials = selections(yyjson_obj_get(item,"materials"),false,layers);
        require(!source.materials.empty(),"Each source needs one or more material selections");
    }
    require(shapes && layers,"A content library needs meshes and materials");
    require(validateModels(result.sources)==(format==2),"Version 2 requires model placement metadata");
    return result;
}

std::string Recipe::encode() const {
    std::unique_ptr<yyjson_mut_doc,decltype(&yyjson_mut_doc_free)> tree(
        allocated(yyjson_mut_doc_new(nullptr)),yyjson_mut_doc_free);
    auto* doc = tree.get();
    auto* root = allocated(yyjson_mut_obj(doc));
    yyjson_mut_doc_set_root(doc,root);
    allocated(yyjson_mut_obj_add_uint(doc,root,"cosmicLibrary",validateModels(sources) ? 2 : 1));
    allocated(yyjson_mut_obj_add_uint(doc,root,"textureSize",size));
    allocated(yyjson_mut_obj_add_real(doc,root,"chartDensity",density));
    allocated(yyjson_mut_obj_add_bool(doc,root,"approximate",approximate));
    auto* list = allocated(yyjson_mut_obj_add_arr(doc,root,"sources"));
    for (const auto& source : sources) {
        auto* item = allocated(yyjson_mut_arr_add_obj(doc,list));
        allocated(yyjson_mut_obj_add_str(doc,item,"file",source.file.c_str()));
        if (source.model) writeModel(doc,item,*source.model);
        if (source.localLights) allocated(yyjson_mut_obj_add_bool(doc,item,"localLights",true));
        auto* meshes = allocated(yyjson_mut_obj_add_arr(doc,item,"meshes"));
        for (const auto& selection : source.meshes) emit(doc,meshes,selection);
        auto* materials = allocated(yyjson_mut_obj_add_arr(doc,item,"materials"));
        for (const auto& selection : source.materials) emit(doc,materials,selection);
    }
    return scene::json::encode(doc,sources.size(),maxRecipe);
}

} // namespace cosmic::content::detail
