#include "SourceDocument.hpp"
#include <Assets/SceneCache.hpp>
#include <Content/Detail.h>
#include <Platform/PublishFile.hpp>

#include <algorithm>
#include <iostream>
#include <sstream>

namespace cosmic::authoring {
namespace {
namespace fs=std::filesystem;
using namespace cache;
using scene::json::require;
using scene::json::allocated;
using content::detail::Source;
using content::detail::Selection;
using content::SurfaceModel;
using Val=yyjson_mut_val;

// Cache v3 stores world matrices, absolute triangle indices and one
// binding per primitive per instance. It has no parent tree or scripts.
struct StaticCache {
    Header header;
    std::vector<Surface> surfaces;
    std::vector<MeshAsset> meshes;
    std::vector<MeshPrimitive> sections;
    std::vector<Instance> instances;
    std::vector<uint32_t> bindings;
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    std::ifstream input;
    std::streamoff pixels{};
    fs::file_time_type modified;
    std::vector<const Instance*> defaults;

    template<class T> void read(std::vector<T>& data,size_t count) {
        data.resize(count);
        input.read(reinterpret_cast<char*>(data.data()),std::streamsize(sizeof(T)*count));
    }

    explicit StaticCache(const fs::path& file) {
        using namespace content::detail;
        require(fs::is_regular_file(fs::symlink_status(file)),"Expected a regular .cscene file");
        modified=fs::last_write_time(file);
        input.exceptions(std::ios::failbit|std::ios::badbit);
        input.open(file,std::ios::binary);
        auto& h=header;
        input.read(reinterpret_cast<char*>(&h),sizeof(h));
        require(h.magic==signature && fileSize(h)==fs::file_size(file) && fileSize(h)<=maxInput,
                "Invalid .cscene version or length");
        require(h.materials && h.materials<=maxMaterials && h.meshes && h.meshes<=maxMeshes &&
                h.primitives && h.primitives<=maxSections && h.instances && h.instances<scene::Document::maxObjects &&
                h.bindings && uint64_t(h.bindings)*sizeof(uint32_t)<=64*MiB,"Invalid cache counts");
        require(h.vertices && h.indices && h.indices%3==0 &&
                uint64_t(h.vertices)*sizeof(Vertex)+uint64_t(h.indices)*sizeof(uint32_t)<=maxSource,
                "Invalid or oversized cache geometry");
        read(surfaces,h.materials);
        read(meshes,h.meshes);
        read(sections,h.primitives);
        read(instances,h.instances);
        read(bindings,h.bindings);
        validate();
        read(vertices,h.vertices);
        read(indices,h.indices);
        pixels=input.tellg();
        for (auto index:indices) require(index<h.vertices,"Invalid cache vertex index");
        for (const auto& v:vertices) {
            const auto finite=[](const auto& vector) {
                return !glm::any(glm::isnan(vector)) && !glm::any(glm::isinf(vector));
            };
            require(finite(v.position) && finite(v.normal) && finite(v.uv) && finite(v.uv1),
                    "Nonfinite cache vertex");
        }
    }

    void validate() {
        for (auto kind:surfaces) require(kind<=Surface::blend,"Unknown cache surface");
        uint64_t parts=0,triangles=0,assignments=0;
        for (const auto& mesh:meshes) {
            require(mesh.firstPrimitive<=sections.size() && mesh.primitiveCount &&
                    mesh.primitiveCount<=sections.size()-mesh.firstPrimitive && mesh.uvChannels<=2,
                    "Invalid cache primitive span or UV count");
            parts+=mesh.primitiveCount;
            require(parts<=content::detail::maxSections,"Too many referenced cache primitives");
            for (const auto& section:std::span(sections).subspan(mesh.firstPrimitive,mesh.primitiveCount)) {
                const auto range=section.range;
                require(range.firstIndex<=header.indices && range.indexCount && range.indexCount%3==0 &&
                        range.indexCount<=header.indices-range.firstIndex,"Invalid cache triangle range");
                triangles+=range.indexCount/3;
                require(triangles<=content::detail::maxSource/12,"Too many referenced cache triangles");
            }
        }
        for (auto index:bindings) require(index<surfaces.size(),"Invalid cache material binding");
        defaults.resize(meshes.size());
        for (const auto& node:instances) {
            require(node.mesh<meshes.size() && node.firstBinding<=bindings.size() &&
                    meshes[node.mesh].primitiveCount<=bindings.size()-node.firstBinding,
                    "Invalid cache instance or binding range");
            require(std::ranges::find(node.name,'\0')!=node.name.end(),"Unterminated cache object name");
            if (!defaults[node.mesh]) defaults[node.mesh]=&node;
            assignments+=meshes[node.mesh].primitiveCount;
            require(assignments<=64*content::detail::MiB/sizeof(uint32_t),"Cache instance bindings exceed scene budget");
        }
        require(std::ranges::find(defaults,nullptr)==defaults.end(),"Cache contains a mesh with no instance or material bindings");
    }

    std::span<const uint32_t> materials(const Instance& node) const {
        return std::span(bindings).subspan(node.firstBinding,meshes[node.mesh].primitiveCount);
    }

    void texture(SourceDocument& out,Selection& item,uint32_t index,const CacheOptions& options) {
        const auto kind=surfaces[index];
        std::vector<uint8_t> color,maps;
        input.seekg(pixels+std::streamoff(index)*std::streamoff(colorBytes));
        read(color,colorBytes);
        input.seekg(pixels+std::streamoff(surfaces.size()*colorBytes)+std::streamoff(index)*std::streamoff(surfaceBytes));
        read(maps,surfaceBytes);
        auto* material=out.object(out.materials);
        out.text(material,"name",item.name);
        switch (kind) {
        case Surface::opaque: break;
        case Surface::glass: item.profile.model=SurfaceModel::Glass; break;
        case Surface::unlit:
        case Surface::emitter:
            item.profile.model=SurfaceModel::Emitter;
            item.profile.weight=options.emitterNits;
            break;
        case Surface::textile: item.profile.model=SurfaceModel::Textile; break;
        case Surface::leaf: item.profile.model=SurfaceModel::Foliage; break;
        case Surface::decal:
            // Cache alpha is transmittance. glTF BLEND uses straight opacity.
            for (size_t a=3;a<color.size();a+=4)
                color[a]=uint8_t(std::lround((255-color[a])*options.decalOpacity));
            [[fallthrough]];
        case Surface::blend:
            out.text(material,"alphaMode","BLEND");
            break;
        }
        const auto images=out.standardMaps(color,colorSize,maps,surfaceSize);
        auto* pbr=out.object(material,"pbrMetallicRoughness");
        out.bind(pbr,"baseColorTexture",images.color);
        out.bind(pbr,"metallicRoughnessTexture",images.metalRough);
        out.bind(material,"normalTexture",images.normal);
    }
};

// A cache index addresses the entire vertex buffer. Rebase each
// primitive to a compact local stream without splitting shared corners.
struct Remap {
    std::vector<uint32_t> local;
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<glm::vec2> secondary;

    explicit Remap(size_t count) : local(count,UINT32_MAX) {}

    void write(SourceDocument& out,Val* list,const StaticCache& source,MeshRange range,uint32_t material,bool uv1) {
        vertices.clear();
        indices.clear();
        const auto corners=std::span(source.indices).subspan(range.firstIndex,range.indexCount);
        for (auto v:corners) {
            if (local[v]==UINT32_MAX) {
                local[v]=uint32_t(vertices.size());
                vertices.push_back(source.vertices[v]);
            }
            indices.push_back(local[v]);
        }
        for (auto v:corners) local[v]=UINT32_MAX;
        auto* attributes=out.primitive(list,vertices,indices,material);
        if (uv1) {
            secondary.clear();
            for (const auto& v:vertices) secondary.push_back(v.uv1);
            out.number(attributes,"TEXCOORD_1",out.accessor(std::as_bytes(std::span(secondary)),
                uint32_t(secondary.size()),"VEC2",5126));
        }
    }
};

void layout(SourceDocument& out,Source& recipe,scene::Document& scene,const StaticCache& source) {
    Remap remap(source.vertices.size());
    std::vector<Val*> definitions;
    size_t partCount{};
    for (size_t i=0;i<source.meshes.size();++i) {
        const auto& mesh=source.meshes[i];
        auto& item=recipe.meshes.emplace_back();
        item.id=i+1;
        item.name="Mesh "+std::to_string(item.id);
        item.select=item.name;
        auto* definition=out.object(out.meshes);
        definitions.push_back(definition);
        out.text(definition,"name",item.name);
        auto* parts=out.array(definition,"primitives");
        uint32_t section=mesh.firstPrimitive;
        for (auto material:source.materials(*source.defaults[i])) {
            item.materials.push_back(recipe.materials.at(material).id);
            remap.write(out,parts,source,source.sections[section++].range,material,mesh.uvChannels==2);
            ++partCount;
        }
    }

    // Cosmic allows per-instance overrides. The glTF representation
    // needs a separate mesh declaration for each distinct set, with
    // geometry accessors shared across all its variants.
    std::map<std::vector<uint32_t>,size_t> variants;
    for (const auto& node:source.instances) {
        const auto bindings=source.materials(node);
        auto& object=scene.objects.emplace_back();
        object.transform={++scene.lastId,0,node.world};
        object.name=node.name.data();
        if (object.name.empty()) object.name="Object "+std::to_string(scene.lastId);
        auto& mesh=object.mesh.emplace();
        mesh.asset=recipe.meshes[node.mesh].id;
        mesh.materials.reserve(bindings.size());
        for (auto i:bindings) mesh.materials.push_back(recipe.materials[i].id);

        size_t variant=node.mesh;
        if (!std::ranges::equal(bindings,source.materials(*source.defaults[node.mesh]))) {
            std::vector<uint32_t> key{node.mesh};
            key.insert(key.end(),bindings.begin(),bindings.end());
            auto [entry,fresh]=variants.try_emplace(std::move(key),definitions.size()+variants.size());
            variant=entry->second;
            if (fresh) {
                partCount+=bindings.size();
                require(variant<content::detail::maxMeshes && partCount<=content::detail::maxSections,
                        "Cache binding variants exceed glTF mesh or section budgets");
                auto* copy=out.object(out.meshes);
                out.text(copy,"name","Variant "+std::to_string(variant+1));
                auto* original=yyjson_mut_obj_get(definitions[node.mesh],"primitives");
                auto* parts=allocated(yyjson_mut_val_mut_copy(out.doc,original));
                allocated(yyjson_mut_obj_add_val(out.doc,copy,"primitives",parts));
                size_t section{},count{};
                Val* part{};
                yyjson_mut_arr_foreach(parts,section,count,part)
                    allocated(yyjson_mut_set_uint(yyjson_mut_obj_get(part,"material"),bindings[section]));
            }
        }
        auto* instance=out.object(out.nodes);
        out.text(instance,"name",object.name);
        out.number(instance,"mesh",variant);
        out.floats(instance,"matrix",{&node.world[0][0],16});
        out.number(out.object(instance,"extras"),"cacheSourceId",node.sourceId);
        out.index(out.roots,scene.objects.size()-1);
    }
    (void)scene.compile();
}

std::string notes(const StaticCache& source,const CacheOptions& options) {
    std::ostringstream report;
    report.imbue(std::locale::classic());
    report<<"Converted "<<source.instances.size()<<" static instances, "<<source.meshes.size()
          <<" shared meshes and "<<source.surfaces.size()<<" materials.\n"
          <<"Open Scene.scene.json with Scene.library.json to retain the surface profiles and per-instance bindings.\n"
          <<"The cache provides world poses only. All instances are roots. A preview camera was added.\n"
          <<"Gameplay, runtime decoration, lights and environment maps are outside this cache.\n"
          <<"The editable glTF keeps the original texture sizes. The working library uses "
          <<options.textureSize<<" pixels per side.\n";
    const auto has=[&](Surface kind) { return std::ranges::contains(source.surfaces,kind); };
    if (has(Surface::glass)) report<<"Glass uses the library's default pane profile.\n";
    if (has(Surface::unlit) || has(Surface::emitter))
        report<<"The cache has no light power. Unlit and emitting surfaces use an editable "
              <<options.emitterNits<<" nit mesh emitter.\n";
    if (has(Surface::decal)) report<<"Legacy decals use sorted alpha blending with opacity "<<options.decalOpacity
        <<". Overlapping geometry may need adjustment.\n";
    if (has(Surface::leaf) || has(Surface::textile))
        report<<"Foliage and textile surfaces use default thickness and transmission settings.\n";
    return report.str();
}
} // namespace

void convertCache(const fs::path& input,const fs::path& destination,const CacheOptions& options) {
    content::detail::validateOptions(options.textureSize,options.chartDensity);
    require(options.workers>=1 && options.workers<=8 && options.emitterNits>=0 && options.emitterNits<=100000 &&
            options.decalOpacity>=0 && options.decalOpacity<=1,"Invalid cache conversion options");
    SourceDocument out(destination);
    content::detail::Recipe recipe;
    recipe.size=options.textureSize;
    recipe.density=options.chartDensity;
    auto& source=recipe.sources.emplace_back();
    source.file="Source.gltf";
    scene::Document scene;
    std::string report;
    {
        StaticCache cache(input);
        for (size_t i=0;i<cache.surfaces.size();++i) {
            auto& item=source.materials.emplace_back();
            item.id=cache.meshes.size()+i+1;
            item.name="Surface "+std::to_string(i+1);
            item.select=item.name;
        }
        layout(out,source,scene,cache);
        for (uint32_t i=0;i<source.materials.size();++i)
            cache.texture(out,source.materials[i],i,options);
        require(fs::last_write_time(input)==cache.modified && fs::file_size(input)==fileSize(cache.header),
                "Cache changed during conversion");
        report=notes(cache,options);
    }
    out.publish([&](const fs::path& folder) {
        const auto libraryPath=folder/"Scene.library.json";
        platform::writeNew(libraryPath,recipe.encode());
        auto library=content::Library::open(libraryPath,{},options.workers);
        for (const auto& warning:library->warnings()) report+=warning+"\n";
        for (const auto& object:scene.objects)
            if (object.mesh) library->catalog().validate(*object.mesh);
        content::detail::frameScene(scene,*library,{});
        scene.saveNew(folder/"Scene.scene.json");
        platform::writeNew(folder/"Conversion.txt",report);
    });
    std::cout<<report;
}
} // namespace cosmic::authoring
