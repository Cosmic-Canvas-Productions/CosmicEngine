#include "Detail.h"

#include <Core/Utf8.h>
#include <set>

namespace cosmic::content::detail {
namespace {
using namespace scene::json;

std::string checkedDigest(yyjson_val* value) {
    const auto key = text(value);
    require(key.size()==64 && key.find_first_not_of("0123456789abcdef")==key.npos,
            "Expected a lowercase 256-bit digest");
    return std::string(key);
}

void readDependencies(yyjson_val* item, Source& source) {
    if (auto* list = yyjson_obj_get(item,"dependencies")) {
        require(yyjson_is_arr(list) && yyjson_arr_size(list)<maxFiles,"Invalid source dependency list");
        auto& dependencies = source.dependencies.emplace();
        std::set<std::string_view> unique;
        size_t i{}, count{};
        yyjson_val* entry{};
        yyjson_arr_foreach(list,i,count,entry) {
            const auto path = text(entry);
            validatePath(path);
            require(unique.insert(path).second,"Duplicate source dependency");
            dependencies.emplace_back(path);
        }
    }
    if (auto* stamp = yyjson_obj_get(item,"dependencySourceSha256")) {
        require(source.dependencies.has_value(),"Dependency stamp without a source dependency list");
        source.dependencySourceSha256 = checkedDigest(stamp);
    }
}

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
    } else if (model == "unlit") {
        fields(surface,{"model","doubleSided"});
        auto* both=yyjson_obj_get(surface,"doubleSided");
        require(!both || yyjson_is_bool(both),"Expected a boolean unlit doubleSided setting");
        result.model = both && !yyjson_get_bool(both) ? SurfaceModel::UnlitFront : SurfaceModel::Unlit;
    } else throw std::invalid_argument("Unknown material surface model");
    require(result.valid(0,false),"Invalid material surface parameters");
    return result;
}

void emitSurface(yyjson_mut_doc* doc, yyjson_mut_val* row, SurfaceProfile profile) {
    if (profile == SurfaceProfile{}) return;
    auto* entry = allocated(yyjson_mut_obj_add_obj(doc,row,"surface"));
    auto model = [&](const char* name) { allocated(yyjson_mut_obj_add_str(doc,entry,"model",name)); };
    switch (profile.model) {
    case SurfaceModel::Unlit:
    case SurfaceModel::UnlitFront:
        model("unlit");
        if (profile.model==SurfaceModel::UnlitFront) allocated(yyjson_mut_obj_add_bool(doc,entry,"doubleSided",false));
        break;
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
        if (mesh) fields(row,{"id","name","select","materials","binding","slotBindings"});
        else fields(row,{"id","name","select","surface","binding","bindingEvidence"});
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
        if (auto* binding = yyjson_obj_get(row,"binding")) {
            require(std::holds_alternative<uint32_t>(item.select),"Only numeric selectors support bindings");
            item.binding = checkedDigest(binding);
        }
        if (auto* evidence=yyjson_obj_get(row,"bindingEvidence")) {
            require(!item.binding.empty() && yyjson_is_arr(evidence) && yyjson_arr_size(evidence)==2,
                    "Expected the material group and declaration digests");
            item.bindingGroup=checkedDigest(yyjson_arr_get(evidence,0));
            item.bindingDeclaration=checkedDigest(yyjson_arr_get(evidence,1));
        }
        if (mesh) {
            auto* slots = yyjson_obj_get(row,"materials");
            const auto length = yyjson_arr_size(slots);
            require(length && length <= maxSections,"Invalid mesh binding list");
            item.materials.reserve(length);
            yyjson_val* value{};
            size_t j{}, end{};
            yyjson_arr_foreach(slots,j,end,value) item.materials.push_back(readId(value));
            if (auto* roles=yyjson_obj_get(row,"slotBindings")) {
                require(yyjson_is_arr(roles) && yyjson_arr_size(roles)==length,
                        "Invalid primitive slot binding table");
                item.slotBindings.reserve(length);
                yyjson_arr_foreach(roles,j,end,value)
                    item.slotBindings.push_back(yyjson_is_null(value) ? std::string{} : checkedDigest(value));
            }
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
    if (!item.binding.empty()) allocated(yyjson_mut_obj_add_str(doc,row,"binding",item.binding.c_str()));
    if (!item.bindingGroup.empty()) {
        auto* evidence=allocated(yyjson_mut_obj_add_arr(doc,row,"bindingEvidence"));
        allocated(yyjson_mut_arr_add_str(doc,evidence,item.bindingGroup.c_str()));
        allocated(yyjson_mut_arr_add_str(doc,evidence,item.bindingDeclaration.c_str()));
    }
    emitSurface(doc,row,item.profile);
    if (!item.materials.empty()) {
        auto* array = allocated(yyjson_mut_obj_add_arr(doc,row,"materials"));
        for (auto id : item.materials) addId(doc,array,nullptr,id);
        if (!item.slotBindings.empty()) {
            require(item.slotBindings.size()==item.materials.size(),"Inconsistent primitive bindings");
            auto* roles=allocated(yyjson_mut_obj_add_arr(doc,row,"slotBindings"));
            for (const auto& role:item.slotBindings) {
                if (role.empty()) allocated(yyjson_mut_arr_add_null(doc,roles));
                else allocated(yyjson_mut_arr_add_str(doc,roles,role.c_str()));
            }
        }
    }
}
} // namespace

void validateOptions(uint32_t size, float density) {
    require(size >= 4 && size <= ImportOptions::maximumTextureSize,"Working texture size must be 4 to 8192");
    require(density == 0 || (density >= .125f && density <= 256),
            "Use zero or 0.125 to 256 chart texels per metre");
}

Recipe Recipe::decode(std::string_view input) {
    require(!input.empty() && input.size() <= maxRecipe,"Invalid content recipe size");
    std::unique_ptr<yyjson_doc,decltype(&yyjson_doc_free)> tree(
        yyjson_read(input.data(),input.size(),0),yyjson_doc_free);
    require(bool(tree),"Malformed content recipe JSON");
    auto* root = yyjson_doc_get_root(tree.get());
    fields(root,{"cosmicLibrary","textureSize","chartDensity","approximate","sources","lastMaterial"});
    auto* version = yyjson_obj_get(root,"cosmicLibrary");
    const auto format=yyjson_get_uint(version);
    require(yyjson_is_uint(version) && (format==1 || format==2),"Unsupported content recipe version");
    auto* side = yyjson_obj_get(root,"textureSize");
    auto* rate = yyjson_obj_get(root,"chartDensity");
    auto* approximate = yyjson_obj_get(root,"approximate");
    require(yyjson_is_uint(side) && yyjson_get_uint(side) <= ImportOptions::maximumTextureSize &&
            yyjson_is_num(rate) && yyjson_get_num(rate) >= 0 && yyjson_get_num(rate) <= 256 &&
            (yyjson_get_num(rate) == 0 || yyjson_get_num(rate) >= .125) &&
            (!approximate || yyjson_is_bool(approximate)),"Invalid content recipe settings");
    Recipe result{uint32_t(yyjson_get_uint(side)),float(yyjson_get_num(rate)),yyjson_get_bool(approximate)};
    if (auto* last=yyjson_obj_get(root,"lastMaterial")) result.lastMaterial=readId(last);
    validateOptions(result.size,result.density);
    auto* list = yyjson_obj_get(root,"sources");
    require(yyjson_arr_size(list) && yyjson_arr_size(list) < maxFiles,"Invalid content source list");
    size_t i{}, count{}, shapes{}, layers{};
    yyjson_val* item{};
    yyjson_arr_foreach(list,i,count,item) {
        if (format==2) fields(item,{"file","meshes","materials","model","localLights","selectionScene","character","componentsOnly",
                                    "dependencies","dependencySourceSha256","imageLight"});
        else fields(item,{"file","meshes","materials","localLights","selectionScene","character","componentsOnly","dependencies","dependencySourceSha256","imageLight"});
        auto& source = result.sources.emplace_back();
        if (auto* model=yyjson_obj_get(item,"model")) source.model=readModel(model);
        if (auto* selected=yyjson_obj_get(item,"selectionScene")) {
            require(!source.model && yyjson_is_uint(selected) && yyjson_get_uint(selected)<maxMeshes,
                    "Invalid or redundant source scene selection");
            source.selectionScene=uint32_t(yyjson_get_uint(selected));
        }
        if (auto* animated=yyjson_obj_get(item,"character")) {
            require(yyjson_is_obj(animated),"Invalid model motion selection");
            fields(animated,{"node","parts","scenery","firstTrack","tracks"});
            auto* parts=yyjson_obj_get(animated,"parts");
            auto* scenery=yyjson_obj_get(animated,"scenery");
            require(yyjson_is_uint(parts) && yyjson_get_uint(parts)<=maxMeshes &&
                    yyjson_is_bool(scenery),"Invalid character part count or scenery setting");
            auto& actor=source.actor.emplace();
            actor.parts=uint32_t(yyjson_get_uint(parts));
            actor.scenery=yyjson_get_bool(scenery);
            auto* tracks=yyjson_obj_get(animated,"tracks");
            auto* first=yyjson_obj_get(animated,"firstTrack");
            if (tracks || first) {
                require(yyjson_is_uint(tracks) && yyjson_get_uint(tracks)>0 &&
                        yyjson_get_uint(tracks)<=scene::Document::maxObjects && actor.scenery,
                        "Invalid transform controller count");
                actor.tracks=uint32_t(yyjson_get_uint(tracks));
                actor.firstTrack=readId(first);
                require(actor.tracks-1<=UINT64_MAX-actor.firstTrack,"Invalid controller ID range");
            }
            require(actor.tracks || actor.parts,"No animation targets");
            if (auto* node=yyjson_obj_get(animated,"node")) {
                require(yyjson_is_uint(node) && yyjson_get_uint(node)<scene::Document::maxObjects,
                        "Invalid character mesh node");
                actor.node=uint32_t(yyjson_get_uint(node));
            }
        }
        if (auto* only=yyjson_obj_get(item,"componentsOnly")) {
            require(yyjson_is_true(only),"Expected a camera or light source declaration");
            source.componentsOnly=true;
        }
        if (auto* sky=yyjson_obj_get(item,"imageLight")) source.imageLight=readId(sky);
        if (auto* lights=yyjson_obj_get(item,"localLights")) {
            require(yyjson_is_bool(lights),"Expected a boolean localLights setting");
            source.localLights=yyjson_get_bool(lights);
        }
        source.file = text(yyjson_obj_get(item,"file"));
        validatePath(source.file);
        readDependencies(item,source);
        source.meshes = selections(yyjson_obj_get(item,"meshes"),true,shapes);
        source.materials = selections(yyjson_obj_get(item,"materials"),false,layers);
        require(!source.actor || source.actor->parts<=source.meshes.size(),"Missing animated mesh rows");
        require(source.componentsOnly ? (source.meshes.empty() && (source.materials.empty() || source.localLights)) :
                !source.materials.empty(),
                "Expected complete resource selections or a camera and light source");
    }
    require(!shapes || layers,"A geometry library needs materials for its meshes");
    std::vector<std::pair<AssetId,AssetId>> ranges;
    for (const auto& source:result.sources) {
        for (const auto& row:source.meshes) ranges.emplace_back(row.id,row.id);
        if (source.actor && source.actor->tracks)
            ranges.emplace_back(source.actor->firstTrack,source.actor->firstTrack+(source.actor->tracks-1));
    }
    std::ranges::sort(ranges);
    for (size_t j=1;j<ranges.size();++j)
        require(ranges[j-1].second<ranges[j].first,"Overlapping mesh and controller asset IDs");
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
    if (lastMaterial) addId(doc,root,"lastMaterial",lastMaterial);
    auto* list = allocated(yyjson_mut_obj_add_arr(doc,root,"sources"));
    for (const auto& source : sources) {
        auto* item = allocated(yyjson_mut_arr_add_obj(doc,list));
        allocated(yyjson_mut_obj_add_str(doc,item,"file",source.file.c_str()));
        if (source.dependencies) {
            auto* deps = allocated(yyjson_mut_obj_add_arr(doc,item,"dependencies"));
            for (const auto& path : *source.dependencies)
                allocated(yyjson_mut_arr_add_str(doc,deps,path.c_str()));
            if (!source.dependencySourceSha256.empty())
                allocated(yyjson_mut_obj_add_str(doc,item,"dependencySourceSha256",source.dependencySourceSha256.c_str()));
        }
        if (source.model) writeModel(doc,item,*source.model);
        if (source.actor) {
            auto* animated=allocated(yyjson_mut_obj_add_obj(doc,item,"character"));
            allocated(yyjson_mut_obj_add_uint(doc,animated,"parts",source.actor->parts));
            if (source.actor->tracks) {
                addId(doc,animated,"firstTrack",source.actor->firstTrack);
                allocated(yyjson_mut_obj_add_uint(doc,animated,"tracks",source.actor->tracks));
            }
            allocated(yyjson_mut_obj_add_bool(doc,animated,"scenery",source.actor->scenery));
            if (source.actor->node) allocated(yyjson_mut_obj_add_uint(doc,animated,"node",*source.actor->node));
        }
        if (source.selectionScene) allocated(yyjson_mut_obj_add_uint(doc,item,"selectionScene",*source.selectionScene));
        if (source.componentsOnly) allocated(yyjson_mut_obj_add_bool(doc,item,"componentsOnly",true));
        if (source.imageLight) addId(doc,item,"imageLight",source.imageLight);
        if (source.localLights) allocated(yyjson_mut_obj_add_bool(doc,item,"localLights",true));
        auto* meshes = allocated(yyjson_mut_obj_add_arr(doc,item,"meshes"));
        for (const auto& selection : source.meshes) emit(doc,meshes,selection);
        auto* materials = allocated(yyjson_mut_obj_add_arr(doc,item,"materials"));
        for (const auto& selection : source.materials) emit(doc,materials,selection);
    }
    return scene::json::encode(doc,sources.size(),maxRecipe);
}

} // namespace cosmic::content::detail
