#include "GltfReader.h"
#include "ChannelIO.h"
#include "Revision.hpp"
#include "SkinDecode.h"

#include <Core/Diagnostics.hpp>
#include <Core/Utf8.h>
#include <Platform/FilePath.h>
#include <Platform/PublishFile.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <fstream>
#include <limits>
#include <numeric>
#include <random>
#include <unordered_set>

namespace cosmic::content {
namespace detail {

namespace {
// Keep imported labels on one line. The IDs remain unambiguous when a
// display name has to be shortened to fit a tool's diagnostic buffer.
std::string surfaceLabel(const scene::Asset& item) {
    auto name = std::string_view(item.name);
    size_t bytes = std::min<size_t>(64,name.size());
    while (bytes < name.size() && (uint8_t(name[bytes]) & 0xc0) == 0x80) --bytes;
    std::string result = std::to_string(item.id)+" '";
    for (char c : name.substr(0,bytes))
        result += uint8_t(c) < 32 || c == 127 || c == '\'' ? '?' : c;
    return result+(bytes == name.size() ? "'" : "...'");
}

// Keep concurrent projection work bounded independently of a full import.
// Larger meshes run alone. All waves share the cooked byte allowance and
// the same 1 GiB scratch ceiling. Neither limit depends on worker count.
constexpr uint64_t projectionWave = 64*MiB, maxChartWork = 4*projectionWave;

struct ProjectionLimit final : std::length_error {
    size_t part;
    explicit ProjectionLimit(size_t slot)
        : std::length_error("Oversized surface projection. Reduce chart density or split the primitive."), part(slot) {}
};

struct ProjectionWork final : std::length_error {
    size_t part;
    explicit ProjectionWork(size_t slot)
        : std::length_error("Surface chart work limit exceeded at the requested world density."), part(slot) {}
};

unsigned checkedCount(unsigned workers) {
    require(workers > 0 && workers <= 8,"Use between 1 and 8 content workers");
    return workers;
}

template<class T> void checkOrigin(const T& item, size_t count) {
    require(item.data && !item.origin.files.empty(),"Incomplete asset");
    for (auto file : item.origin.files)
        require(file > 0 && file < count,"Missing source dependency");
}
} // namespace

void Builder::notice(std::string message) {
    require(warnings.size() < maxMessages,"Too many content import diagnostics");
    warnings.push_back(std::move(message));
}

void Builder::noticeFor(std::string_view asset,std::string_view reason) {
    // Keep distinct reasons per source. Repeated informational messages
    // should not exhaust the catalog limit on a large, valid model.
    auto& repeat=sourceNotices.try_emplace(std::string(reason)).first->second;
    if (++repeat.count<=2) {
        repeat.last=warnings.size();
        notice(std::string(asset)+" "+std::string(reason));
        repeat.length=warnings.back().size();
        return;
    }
    auto& last=warnings.at(repeat.last);
    last.resize(repeat.length);
    last+=" (Applies to "+std::to_string(repeat.count)+" resources in this source.)";
}

void Builder::loss(std::string message) {
    if (!approximate) throw std::invalid_argument(message+" (requires explicit approximation)");
    notice(std::move(message));
}

void checkSize(uint64_t& used, uint64_t count) {
    if (used>maxCooked || count>maxCooked-used)
        throw std::invalid_argument("Geometry and working texture storage exceeded. "+std::to_string(used)+
            " bytes reserved, "+std::to_string(count)+" additional bytes requested, "+
            std::to_string(maxCooked)+" bytes available.");
    used+=count;
}

void chargeImage(uint64_t& used,uint64_t count) {
    if (used>maxInput || count>maxInput-used)
        throw std::invalid_argument("Encoded image storage exceeded. "+std::to_string(used)+
            " bytes reserved, "+std::to_string(count)+" additional bytes requested, "+
            std::to_string(maxInput)+" bytes available.");
    used+=count;
}

// Check imported data, including cooked inputs, before passing it on to
// chart generation, bounds calculations or the device. Bound the total
// number of triangle/texel overlap tests, including highly scaled meshes.
uint64_t validateShape(const Geometry& mesh, float density, Bounds& bounds, std::stop_token stop) {
    uint64_t chartWork{};
    // Local coordinates are in the author's units. A large value can be
    // paired with a small node transform. Test the stored values for
    // finiteness here, and projected coordinates at their use.
    constexpr float largest=std::numeric_limits<float>::max();
    const auto finite=[](auto value) {
        return glm::all(glm::lessThanEqual(glm::abs(value),decltype(value)(largest)));
    };
    require(!mesh.vertices.empty() && mesh.vertices.size() <= UINT32_MAX &&
            (mesh.colors.empty() || mesh.colors.size()==mesh.vertices.size()) &&
            (mesh.topologies.empty() || mesh.topologies.size()==mesh.sections.size()) &&
            (mesh.tangents.empty() || mesh.tangents.size()==mesh.vertices.size()) &&
            mesh.uvStride()<=maxVertexTextureCoordinates-2 && mesh.additionalUV.size()==mesh.uvStride()*mesh.vertices.size() &&
            !mesh.indices.empty() && mesh.indices.size() <= UINT32_MAX &&
            !mesh.sections.empty() && mesh.sections.size() <= maxSections,"Invalid imported mesh dimensions");
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        if (!(i&65535)) checkStop(stop);
        const auto& v = mesh.vertices[i];
        if (!mesh.colors.empty())
            require(glm::all(glm::greaterThanEqual(mesh.colors[i],glm::vec4(0))) &&
                    glm::all(glm::lessThanEqual(mesh.colors[i],glm::vec4(1))),"Invalid linear vertex color");
        if (!mesh.tangents.empty()) {
            const auto t=mesh.tangents[i];
            require(t==glm::vec4(0) || (std::abs(t.w)==1 && std::isfinite(glm::dot(t,t))),
                    "Invalid imported tangent");
        }
        for (size_t j=0;j<mesh.uvStride();++j)
            require(finite(mesh.additionalUV[i*mesh.uvStride()+j]),
                    "Invalid additional texture coordinates");
        const auto n = glm::dot(v.normal,v.normal);
        require(n>1e-20f && std::isfinite(n) && finite(v.position) && finite(v.uv) && finite(v.uv1),
                "Invalid vertex position, normal or UV");
    }
    size_t cursor{}, tiles{};
    bounds = {glm::vec3(largest),glm::vec3(-largest)};
    for (const auto& section : mesh.sections) {
        const auto mode=mesh.topology(size_t(&section-mesh.sections.data()));
        require(section.firstIndex == cursor && validElements(mode,section.indexCount) &&
                section.indexCount <= mesh.indices.size()-cursor,"Invalid mesh section");
        glm::vec3 lo(largest), hi(-largest);
        for (size_t i = cursor; i < cursor+section.indexCount; ++i) {
            if (!(i&65535)) checkStop(stop);
            const auto v = mesh.indices[i];
            require(v < mesh.vertices.size(),"Out of range mesh vertex");
            const auto p = mesh.vertices[v].position;
            lo = glm::min(lo,p);
            hi = glm::max(hi,p);
        }
        bounds.lower = glm::min(bounds.lower,lo);
        bounds.upper = glm::max(bounds.upper,hi);
        if (density && mode==MeshTopology::Triangles) {
            lo *= density;
            hi *= density;
            require(glm::all(glm::lessThan(glm::max(glm::abs(lo),glm::abs(hi)),glm::vec3(8e6f))),
                    "Reduce chart density for this geometry");
            const auto span = (glm::uvec3(glm::floor(hi)-glm::floor(lo))+SurfaceAtlas::pageSide) /
                              SurfaceAtlas::pageSide;
            for (int i = 0; i < 3; ++i) {
                const size_t count = size_t(span[i])*span[(i+1)%3];
                if (count>16*MiB || count>32*MiB-tiles)
                    throw ProjectionLimit(size_t(&section-mesh.sections.data()));
                tiles += count;
            }
        }
        cursor += section.indexCount;
    }
    require(cursor == mesh.indices.size(),"Incomplete mesh sections");
    if (!mesh.channels.empty()) validateChannels(mesh,stop);
    if (!density) return 0;
    for (size_t slot=0;slot<mesh.sections.size();++slot) {
        if (mesh.topology(slot)!=MeshTopology::Triangles) continue;
        const auto part=mesh.sections[slot];
        const auto end=size_t(part.firstIndex)+part.indexCount;
        for (size_t i=part.firstIndex;i<end;i+=3) {
            if (!(i&65535)) checkStop(stop);
            const auto a = mesh.indices[i], b = mesh.indices[i+1], c = mesh.indices[i+2];
            const auto p = mesh.vertices[a].position*density;
            const auto q = mesh.vertices[b].position*density;
            const auto r = mesh.vertices[c].position*density;
            const auto lo = glm::floor(glm::min(p,glm::min(q,r)));
            const auto hi = glm::floor(glm::max(p,glm::max(q,r)));
            glm::vec3 face;
            const int axis = SurfaceAtlas::projectionAxis(p,q,r,face);
            if (axis < 0) continue;
            const auto extent = glm::uvec3(hi-lo)+1u;
            chartWork += uint64_t(extent[(axis+1)%3])*extent[(axis+2)%3];
            if (chartWork>maxChartWork) throw ProjectionWork(slot);
        }
    }
    return chartWork;
}

LibraryPtr Builder::finish(scene::AssetCatalog catalog) {
    checkStop(stop);
    validateOptions(size,density);
    finishMotion(*this);
    finishWorking(*this);
    if (!variants.empty()) {
        // Variant choices are authored per instance, independently of
        // physical geometry aliasing. Include them in the pack catalog.
        std::vector<scene::Asset> entries(catalog.entries().begin(),catalog.entries().end());
        for (auto& entry:entries) if (entry.kind==scene::AssetKind::Mesh) {
            const auto group=variants.find(entry.id);
            if (group==variants.end()) continue;
            entry.variantGroup=group->second.group;
            entry.variants=std::move(group->second.entries);
            variants.erase(group);
        }
        require(variants.empty(),"No selected mesh for variant bindings");
        catalog=scene::AssetCatalog::fromEntries(std::move(entries));
    }
    require((meshes.empty() || !materials.empty()) && meshes.size()<=maxMeshes && materials.size()<=maxMaterials &&
            meshes.size()+materials.size() == catalog.entries().size(),"Invalid content resource table");
    require(sources.size() >= 2 && sources.size() <= maxFiles,"Invalid dependency table");
    uint64_t total{};
    std::unordered_set<std::string_view> names;
    for (const auto& source : sources) {
        validatePath(source.path);
        require(source.size && source.size <= maxBinary && source.size <= maxInput-total &&
                names.emplace(source.path).second,"Invalid or duplicate content file");
        total += source.size;
    }
    std::unordered_set<AssetId> lightIds;
    for (const auto& light:imageLights) {
        require(light.id && lightIds.insert(light.id).second,"Invalid or duplicate image light ID");
        for (const auto& face:light.faces) {
            stats.payloadBytes+=face.encoded.size();
            stats.cookedBytes+=face.encoded.size();
        }
    }
    std::ranges::sort(meshes,{},&Mesh::id);
    std::ranges::sort(materials,{},&Material::id);
    const auto assets = catalog.entries();
    uint64_t chartWork{}, validationBytes{};
    std::vector<size_t> pendingCharts, changed;
    std::unordered_map<const Geometry*,size_t> owners;
    std::vector<std::pair<size_t,size_t>> aliases;
    size_t index{};
    for (auto& mesh : meshes) {
        checkStop(stop);
        const auto& asset = assets[index++];
        require(asset.id == mesh.id && asset.kind == scene::AssetKind::Mesh &&
                asset.slots == mesh.materials.size(),"Mesh does not match the catalog");
        checkOrigin(mesh,sources.size());
        require(mesh.materials.size() == mesh.data->sections.size(),"Incorrect material slot count");
        for (auto id : mesh.materials)
            require(catalog.find(scene::AssetKind::Material,id),"Missing default material");
        for (const auto& variant:asset.variants) for (const auto& choice:variant.choices)
            require(mesh.materials.at(choice.slot)==choice.original,"Wrong default material for variant");
        if (!density || !mesh.chartDensity) mesh.chartDensity = density;
        if (shared) {
            auto [owner,inserted] = owners.emplace(mesh.data.get(),index-1);
            if (!inserted) {
                aliases.emplace_back(index-1,owner->second);
                mesh.storage = meshes[owner->second].storage;
                continue;
            }
        }
        mesh.storage = {uint32_t(index-1),stats.geometryStreams++};
    }
    const size_t length = size_t(size)*size*4;
    std::unordered_map<const Pixels*,Storage> pixelOwners;
    std::unordered_set<const uint8_t*> imageOwners;
    uint32_t layerIndex = 0;
    for (auto& material : materials) {
        const auto& asset = assets[index++];
        require(asset.id == material.id && asset.kind == scene::AssetKind::Material,
                "Material does not match the catalog");
        checkOrigin(material,sources.size());
        require(material.data->validImages(length) && material.data->valid(),"Invalid imported layer");
        material.storage = {layerIndex++,stats.pixelStreams};
        auto [owner,inserted] = pixelOwners.emplace(material.data.get(),material.storage);
        if (!inserted) {
            material.storage = owner->second;
            continue;
        }
        ++stats.pixelStreams;
        stats.payloadBytes += material.data->workingBytes();
        for (const auto& map:material.data->native.maps)
            if (!map.encoded.empty() && imageOwners.insert(map.encoded.data()).second)
                stats.payloadBytes += map.encoded.size();
    }
    // An immutable mesh can have different placements and material bindings
    // across sources. Use the highest world-space requirement and keep cards
    // if any alias needs lighting. A later lit binding can populate a mesh
    // that previously had only unlit materials.
    std::vector<uint8_t> capture(meshes.size());
    for (auto& mesh : meshes) {
        const auto owner = mesh.storage.owner;
        meshes[owner].chartDensity = std::max(meshes[owner].chartDensity,mesh.chartDensity);
        if (!density || capture[owner]) continue;
        for (auto id : mesh.materials) {
            const auto layer = std::ranges::lower_bound(materials,id,{},&Material::id);
            require(layer != materials.end() && layer->id == id,"Missing chart material");
            if (!layer->data->profile.unlit()) {
                capture[owner] = 1;
                break;
            }
        }
    }
    for (size_t i = 0; i < meshes.size(); ++i) {
        checkStop(stop);
        auto& mesh = meshes[i];
        if (mesh.storage.owner != i) {
            mesh.chartDensity = meshes[mesh.storage.owner].chartDensity;
            mesh.charts.reset();
            continue;
        }
        const auto* old = previous && previous->chartDensity() == density ? previous->mesh(mesh.id) : nullptr;
        if (old && old->data == mesh.data && old->chartDensity == mesh.chartDensity &&
            (!density || (old->charts && bool(old->charts->texels) == bool(capture[i])))) {
            mesh.chartTests = old->chartTests;
            mesh.bounds = old->bounds;
            mesh.charts = old->charts;
        } else {
            if (!stats.packed) mesh.charts.reset();
            validationBytes += mesh.cookedBytes();
            changed.push_back(i);
            if (density && !mesh.charts) pendingCharts.push_back(i);
        }
    }
    // Report the same primitive and material for limits discovered before
    // and during baking, even when validation workers finish out of order.
    auto chartError = [&](size_t at,size_t part,const std::length_error& error) {
        const auto& mesh=meshes[at];
        if (part>=mesh.materials.size()) return std::length_error(error);
        const auto* material=catalog.find(scene::AssetKind::Material,mesh.materials[part]);
        if (!material) return std::length_error(error);
        return std::length_error("Mesh "+surfaceLabel(assets[at])+", primitive "+std::to_string(part+1)+
            " using material "+surfaceLabel(*material)+". "+error.what());
    };
    // Validate independent large meshes in parallel. Small cooked packs
    // and unchanged libraries do not need a worker team for validation.
    std::vector<std::string> uncached(meshes.size());
    const auto validate = [&](size_t i) {
        auto& mesh = meshes[changed[i]];
        try {
            const bool projected = mesh.charts ? mesh.charts->texels != 0 : capture[changed[i]] != 0;
            mesh.chartTests = validateShape(*mesh.data,projected ? mesh.chartDensity : 0.f,mesh.bounds,stop);
        } catch (const ProjectionWork& error) {
            // The complete vertex stream, index partition and bounds have
            // already passed validation. A valid large source can use the
            // renderer's uncached path without downsampling any geometry.
            if (stats.packed || mesh.charts) throw chartError(changed[i],error.part,error);
            capture[changed[i]] = 0;
            mesh.chartTests = 0;
            uncached[changed[i]] = chartError(changed[i],error.part,error).what();
        } catch (const ProjectionLimit& error) {
            throw chartError(changed[i],error.part,error);
        }
        if (mesh.charts) mesh.charts->validate(mesh.data->sections,mesh.chartDensity,stop,mesh.data->topologies);
    };
    if (validationBytes >= 64*MiB && changed.size() > 1) {
        std::ranges::sort(changed,[&](size_t a, size_t b) {
            return meshes[a].cookedBytes() > meshes[b].cookedBytes();
        });
        run(changed.size(),validate);
    } else for (size_t i = 0; i < changed.size(); ++i) validate(i);
    for (auto [copy,owner] : aliases) {
        meshes[copy].chartTests = meshes[owner].chartTests;
        meshes[copy].bounds = meshes[owner].bounds;
    }
    for (size_t i = 0; i < meshes.size(); ++i) if (meshes[i].storage.owner == i) {
        if (!uncached[i].empty()) {
            auto message = uncached[i]+" This mesh uses uncached direct lighting. Indirect lighting can differ.";
            if (std::ranges::find(warnings,message) == warnings.end()) notice(std::move(message));
        }
        chartWork += meshes[i].chartTests;
        require(chartWork <= maxChartWork,"Surface chart work limit exceeded. Split the library");
    }
    // Independent charts use local index offsets. Only a renderer upload
    // needs to combine these immutable pieces into a single address space.
    std::ranges::sort(pendingCharts,[&](size_t a, size_t b) {
        return meshes[a].chartTests == meshes[b].chartTests ? a < b : meshes[a].chartTests > meshes[b].chartTests;
    });
    // Limit live projection data independently of final chart storage.
    // A highly layered primitive can need much more working memory than
    // its two-word samples suggest. All workers share the ceiling.
    TrackingResource scratch(1024*MiB);
    auto available = [&] {
        uint64_t left = maxCharts;
        for (size_t i=0;i<meshes.size();++i) {
            const auto& mesh=meshes[i];
            if (mesh.storage.owner!=i || !mesh.charts) continue;
            require(mesh.charts->bytes() <= left,"Cooked chart budget exceeded");
            left -= mesh.charts->bytes();
        }
        return left;
    };
    SurfaceAtlas::BakeBudget budget{scratch,available()};
    auto bakeMesh = [&](size_t i) {
        checkStop(stop);
        auto& mesh = meshes[pendingCharts[i]];
        if (mesh.charts) return;
        std::vector<SurfaceAtlas::Request> charts;
        charts.reserve(mesh.data->sections.size());
        for (auto part : mesh.data->sections)
            charts.push_back({part,mesh.chartDensity,bool(capture[pendingCharts[i]]),mesh.data->topology(charts.size())});
        auto atlas = std::make_shared<SurfaceAtlas>();
        try {
            atlas->append(mesh.data->vertices,mesh.data->indices,charts,stop,&budget);
        } catch (const std::length_error& error) {
            // Each completed primitive publishes exactly one range. Keep
            // attribution local to this job even when workers finish out
            // of order. Allocation failure and cancellation pass through.
            throw chartError(pendingCharts[i],atlas->ranges.size(),error);
        }
        mesh.charts = std::move(atlas);
    };
    try {
        for (size_t first = 0; first < pendingCharts.size();) {
            size_t end = first;
            uint64_t work{};
            do { work += meshes[pendingCharts[end++]].chartTests; }
            while (end < pendingCharts.size() && work+meshes[pendingCharts[end]].chartTests <= projectionWave);
            run(end-first,[&](size_t i) { bakeMesh(first+i); });
            first = end;
        }
    } catch (const std::bad_alloc&) {
        if (pendingCharts.size() < 2 || loader.limit == 1 || !scratch.stats().failures) throw;
        // All workers have joined this batch. If simultaneous jobs ran
        // out of scratch, retain completed work and finish one at a time.
        budget.available = available();
        for (size_t i = 0; i < pendingCharts.size(); ++i) bakeMesh(i);
    }
    for (auto [copy,owner] : aliases) meshes[copy].charts = meshes[owner].charts;
    // Keep the logical size visible alongside physical payload bytes.
    // When an edit actually splits a pixel stream it is charged anew.
    for (size_t i = 0; i < meshes.size(); ++i) {
        if (meshes[i].storage.owner == i) stats.payloadBytes += meshes[i].cookedBytes();
        stats.cookedBytes += meshes[i].cookedBytes();
    }
    for (const auto& layer : materials) stats.cookedBytes += layer.data->bytes();
    stats.chartsBaked = uint32_t(std::ranges::count_if(pendingCharts,[&](size_t i) { return capture[i] != 0; }));
    stats.chartBytes = maxCharts-available();
    stats.resourceBytes = used+encodedBytes;
    stats.chartScratchPeak = scratch.stats().peakBytes;
    checkStop(stop);
    return LibraryPtr(new Library(std::move(catalog),std::move(*this)));
}

static void registerSource(const Source& source, std::vector<scene::Asset>& entries) {
    for (const auto& mesh : source.meshes)
        entries.push_back({scene::AssetKind::Mesh,mesh.id,mesh.name,"import/mesh/"+std::to_string(mesh.id),
                           uint32_t(mesh.materials.size())});
    for (const auto& material : source.materials)
        entries.push_back({scene::AssetKind::Material,material.id,material.name,
                           "import/material/"+std::to_string(material.id)});
}

scene::AssetCatalog configure(Builder& output, const Recipe& recipe) {
    validateOptions(recipe.size,recipe.density);
    output.size = recipe.size;
    output.density = recipe.density;
    output.approximate = recipe.approximate;
    std::vector<scene::Asset> entries;
    std::unordered_set<std::string_view> names;
    for (const auto& source : recipe.sources) {
        require(names.insert(source.file).second,"Duplicate library source");
        registerSource(source,entries);
    }
    return scene::AssetCatalog::fromEntries(std::move(entries));
}

// Select motion from the same scene graph and input bytes as geometry.
// A named extraction stays explicit. A full model carries all reachable
// deformers and animated mesh placements, including rigid TRS animation.
static Source discoverScene(Builder& output,const Gltf& gltf,const SourceSelection& selection,
                            std::span<const uint8_t> active,AssetId first,SkinDecode& skin) {
    const auto& data=gltf.data();
    if (selection.meshes.empty() && (data.skins_count || data.animations_count)) {
        CharacterOptions options;
        options.withScenery=true;
        options.firstMesh=first;
        selectParts(gltf,active,options,skin,output.stop);
    }
    const bool animated=!skin.parts.empty() || !skin.tracks.empty();
    auto source=discover(gltf,selection,active,animated ? &skin : nullptr,animated);
    if (!source.model) source.selectionScene=selection.scene;
    if (animated) {
        source.actor=Source::Actor{{},uint32_t(skin.parts.size()),true};
        skin.allocateTracks(source);
    }
    return source;
}

static void compileScene(Builder& output,Gltf& gltf,const Source& source,scene::Document* document,
                         std::span<const uint8_t> active,SkinDecode& skin,bool cameras=false) {
    if (!source.actor) {
        compile(output,gltf,source,document,active,nullptr,cameras);
        return;
    }
    const auto& actor=*source.actor;
    skin.assignTracks(actor);
    require(actor.parts==skin.parts.size() && source.meshes.size()>=actor.parts,
            "The number of animated meshes changed. Review the character binding before replacing the rig.");
    for (size_t i=0;i<actor.parts;++i)
        require(skin.parts[i].binding.mesh==source.meshes[i].id,"The animation part IDs do not match the mesh bindings");
    auto rig=decodeMotion(gltf,source,skin,active,output.stop);
    compile(output,gltf,source,document,active,&skin,cameras,&rig);
    appendMotion(output,std::move(skin),std::move(rig));
}

static void compileSources(Builder& output, Files& files, const Recipe& recipe) {
    for (const auto& source : recipe.sources) {
        Gltf gltf(files,source.file,source.materials);
        if (source.imageLight) readImageLight(output,gltf,source);
        if (!source.actor) {
            compile(output,gltf,source);
            continue;
        }
        CharacterOptions options;
        options.node=source.actor->node;
        options.withScenery=source.actor->scenery;
        options.firstMesh=source.meshes.empty() ? source.actor->firstTrack : source.meshes.front().id;
        const auto active=sceneNodes(gltf,{{},source.model ? source.model->sceneIndex : source.selectionScene});
        SkinDecode skin{remainingMotion(output)};
        selectParts(gltf,active,options,skin,output.stop);
        compileScene(output,gltf,source,nullptr,active,skin);
    }
}

// Suppress the gallery lighting in a new project with an authored rig.
// Directional lights remain editable on their nodes, including when a
// model is later placed in another environment or its root is rotated.
static void importLighting(scene::Document& scene) {
    if (!std::ranges::any_of(scene.objects,[](const auto& item){return bool(item.light);})) return;
    auto& env=scene.environment.emplace();
    env.sunLux=env.skyLux=0;
    env.metering=scene::MeterMode::Automatic;
}

void frameScene(scene::Document& scene,const Library& library,
                std::span<const size_t> openCameraSlots,std::stop_token stop) {
    const auto graph=scene.compile();
    std::unordered_map<AssetId,Bounds> bounds;
    for (const auto& mesh:library.meshes()) bounds.emplace(mesh.id,mesh.bounds);
    // Skinning can move a mesh far beyond its source-space box. Sample
    // the rest palette once for the complete library before fitting a view.
    std::optional<animation::Pose> rest;
    if (const auto& motion=library.motion()) {
        const auto& pose=rest.emplace(motion->rig());
        for (const auto& part:motion->parts())
            bounds.at(part.mesh)=motion->partBounds(*library.mesh(part.mesh),part,pose.palette(),stop,
                                                   pose.weights(),pose.jointBases(),pose.jointOrigins());
    }
    glm::vec3 lo(std::numeric_limits<float>::max()), hi(-lo);
    for (uint32_t slot = 0; slot < graph->size(); ++slot) {
        if (auto& component = scene.objects[slot].mesh) {
            const auto& box = bounds.at(component->asset);
            auto world=graph->matrices()[slot];
            if (const auto* placement=component->attributes.pose()) {
                const auto* part=rest ? library.motion()->part(component->asset) : nullptr;
                require(part,"Missing animated instance binding");
                world*=placement->transform(rest->models()[part->rigNode]);
            }
            for (int i = 0; i < 8; ++i) {
                const auto p = glm::mix(box.lower,box.upper,glm::bvec3(i&1,i&2,i&4));
                const auto v = glm::vec3(world*glm::vec4(p,1));
                lo = glm::min(lo,v);
                hi = glm::max(hi,v);
            }
        }
    }
    if (bounds.empty()) {
        for (uint32_t slot=0;slot<graph->size();++slot) {
            const auto& item=scene.objects[slot];
            if (!item.camera && !item.light) continue;
            auto world=graph->matrices()[slot];
            if (item.mount) world*=item.mount->rest;
            lo=glm::min(lo,glm::vec3(world[3]));
            hi=glm::max(hi,glm::vec3(world[3]));
        }
    }
    if (bounds.empty() && scene.environment && scene.environment->skyModel==scene::SkyModel::ImageBased &&
        glm::any(glm::greaterThan(lo,hi))) {
        // An environment at infinity has no object bounds. View it along
        // the glTF default forward axis without fabricating a mesh or sun.
        scene.objects.push_back({{++scene.lastId,0,glm::mat4(1)},"Preview camera",{},scene::Camera{}});
        return;
    }
    require(glm::all(glm::lessThanEqual(lo,hi)),"No scene objects to frame");
    const auto center = lo*.5f+hi*.5f;
    const auto radius = glm::length(hi-lo)*.5f;
    if (!openCameraSlots.empty()) {
        for (auto slot:openCameraSlots) {
            auto& projection=scene.objects.at(slot).camera.value().projection;
            const auto& component=scene.objects.at(slot);
            auto world=graph->matrices()[slot];
            if (component.mount) world*=component.mount->rest;
            const auto eye=glm::vec3(world[3]);
            projection.farClip=std::max(projection.farClip,glm::length(eye-center)+2.f*radius);
        }
        return;
    }
    scene::Camera camera;
    // A sphere fits inside a cone at r/sin(halfFov). Preserve that framing
    // on portrait outputs as well. Leave room to orbit on either side.
    camera.projection.aspectRatio=1;
    const float distance=radius>0 ? 1.12f*radius/std::sin(.5f*camera.verticalFovRadians) : .25f;
    camera.projection.nearClip=std::clamp(camera.projection.nearClip,distance*.001f,distance*.05f);
    camera.projection.farClip=std::max(camera.projection.farClip,distance+2.f*radius);
    const auto back = glm::normalize(glm::vec3(.48f,.32f,1.f));
    const auto right = glm::normalize(glm::cross(glm::vec3(0,1,0),back));
    const glm::mat4 pose{glm::vec4(right,0),glm::vec4(glm::cross(back,right),0),
                         glm::vec4(back,0),glm::vec4(center+back*distance,1)};
    scene.objects.push_back({{++scene.lastId,0,pose},"Preview camera",{},camera});
}
} // namespace detail

using namespace detail;

Digest Digest::compute(std::string_view input) {
    return detail::hash(detail::bytes(input));
}

Digest Digest::readFile(const fs::path& source,uint64_t expectedBytes) {
    const auto path=platform::fileIoPath(source);
    require(expectedBytes<=maxInput && fs::is_regular_file(fs::symlink_status(path)) &&
            fs::file_size(path)==expectedBytes,"Source file is missing, linked or changed size");
    const auto modified=fs::last_write_time(path);
    std::ifstream input(path,std::ios::binary);
    if (!input) throw std::runtime_error("Cannot verify source file");
    Hasher hasher;
    std::array<char,64*1024> buffer;
    while (expectedBytes) {
        const auto count=std::min<uint64_t>(expectedBytes,buffer.size());
        if (!input.read(buffer.data(),std::streamsize(count)))
            throw std::runtime_error("Source became unreadable during verification");
        hasher.raw(buffer.data(),size_t(count));
        expectedBytes-=count;
    }
    require(input.peek()==std::char_traits<char>::eof() && !input.bad() &&
            fs::last_write_time(path)==modified,"Source changed during verification");
    return hasher.finish();
}

void inspectBindings(std::span<const uint8_t> json,std::span<char> meshes,std::span<char> materials) {
    SourceBindings keys;
    (void)checkedJson(json,keys,nullptr,{{},materials});
    const auto meshSize=keys.meshes.size()*64,materialSize=keys.materials.size()*64;
    size_t slots{};
    for (const auto& table:keys.primitiveSlots) slots+=table.count;
    // The first four tables retain their previous layout. New callers
    // can request two evidence tables and pass selected prior pairs after
    // the output region. Absence of the extra rows means a fresh discovery.
    const bool evidence=materials.size()>=6*materialSize &&
        (materials.size()-6*materialSize)%128==0 && (materials.size()-6*materialSize)/128<=maxMaterials;
    require((meshes.size()==meshSize || meshes.size()==meshSize+slots*64) &&
            (materials.size()==materialSize || materials.size()==4*materialSize || evidence),
            "Incorrect glTF binding table length");
    auto emit=[](std::span<char>& out,size_t count,const std::vector<std::string>& values) {
        require(values.empty() || values.size()==count,"Inconsistent glTF binding count");
        for (size_t i=0;i<count;++i) {
            if (values.empty() || values[i].empty()) std::fill_n(out.begin(),64,'\0');
            else {
                require(values[i].size()==64,"Invalid glTF binding identity");
                std::ranges::copy(values[i],out.begin());
            }
            out=out.subspan(64);
        }
    };
    emit(meshes,keys.meshes.size(),keys.meshes);
    // Optional rows support migration from recipes with duplicate slot
    // defaults. Never open external URIs to recover these identities.
    if (!meshes.empty())
        for (const auto& table:keys.primitiveSlots) emit(meshes,table.count,table.keys);
    emit(materials,keys.materials.size(),keys.materials);
    if (!materials.empty()) {
        emit(materials,keys.materials.size(),keys.materialSlots);
        emit(materials,keys.materials.size(),keys.priorMaterialSlots);
        emit(materials,keys.materials.size(),keys.namedMaterialSlots);
        if (evidence) {
            emit(materials,keys.materials.size(),keys.materialGroups);
            emit(materials,keys.materials.size(),keys.materialDeclarations);
        }
    }
}

std::string Digest::hex() const {
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(bytes.size()*2);
    for (auto byte : bytes) {
        result.push_back(digits[byte>>4]);
        result.push_back(digits[byte&15]);
    }
    return result;
}

Library::Library(scene::AssetCatalog catalog, Builder&& builder)
    : metrics(builder.stats), data(std::make_shared<const Data>(std::move(catalog),std::move(builder))) {}

Library::Data::Data(scene::AssetCatalog catalog, Builder&& builder)
    : assets(std::move(catalog)), shapes(std::move(builder.meshes)), layers(std::move(builder.materials)),
      sources(std::move(builder.sources)), models(std::move(builder.models)), imageLights(std::move(builder.imageLights)),
      motion(std::move(builder.motion)), messages(std::move(builder.warnings)), size(builder.size),
      density(builder.density), approximate(builder.approximate),
      packHash(builder.packHash), packBytes(builder.packBytes) {
    Hasher h;
    h.field("Cosmic content 1");
    for (const auto& file : sources) {
        h.field(file.path);
        h.scalar(file.size);
        h.field(file.digest);
    }
    fingerprint = h.finish();

    // A compact reverse index lets a tool page the users of a changed
    // file without scanning every mesh or crossing the C ABI per asset.
    offsets.resize(sources.size()+1);
    auto visit = [&](auto emit) {
        uint32_t index = 0;
        auto add = [&](const auto& asset) {
            emit(0,index);
            for (auto file : asset.origin.files) emit(file,index);
            ++index;
        };
        for (const auto& mesh : shapes) add(mesh);
        for (const auto& material : layers) add(material);
    };
    std::vector<uint32_t> last(sources.size(),UINT32_MAX);
    uint32_t edges = 0;
    visit([&](uint32_t file, uint32_t index) {
        require(last[file] != index && ++edges <= maxEdges,"Duplicate or excessive asset dependencies");
        last[file] = index;
        ++offsets[file+1];
    });
    std::partial_sum(offsets.begin(),offsets.end(),offsets.begin());
    consumers.resize(edges);
    auto next = offsets;
    visit([&](uint32_t file, uint32_t index) { consumers[next[file]++] = index; });
}

std::span<const uint32_t> Library::sourceUsers(uint32_t file) const {
    if (file >= files().size()) throw std::out_of_range("Unknown source file");
    const auto& offsets = data->offsets;
    return std::span(data->consumers).subspan(offsets[file],offsets[file+1]-offsets[file]);
}

const Mesh* Library::mesh(AssetId id) const noexcept {
    const auto& shapes = data->shapes;
    const auto it = std::ranges::lower_bound(shapes,id,{},&Mesh::id);
    return it != shapes.end() && it->id == id ? &*it : nullptr;
}

const Material* Library::material(AssetId id) const noexcept {
    const auto& layers = data->layers;
    const auto it = std::ranges::lower_bound(layers,id,{},&Material::id);
    return it != layers.end() && it->id == id ? &*it : nullptr;
}

bool Library::sameLayout(const Library& other) const noexcept {
    if (data == other.data) return true;
    if (!std::ranges::equal(catalog().entries(),other.catalog().entries())) return false;
    for (size_t i = 0; i < meshes().size(); ++i)
        if (meshes()[i].materials != other.meshes()[i].materials) return false;
    return true;
}

LibraryPtr Library::open(const fs::path& input, LibraryPtr previous, unsigned workers, std::stop_token stop) {
    return Loader(workers).open(input,std::move(previous),stop);
}

Loader::Loader(unsigned workers,uint64_t motionLimitBytes)
    : limit(checkedCount(workers)), motionBudget(std::min(motionLimitBytes,maxCooked)) {}

LibraryPtr Loader::open(const fs::path& input, LibraryPtr previous, std::stop_token stop) {
    checkStop(stop);
    const auto path = fs::absolute(input);
    if (path.extension() == ".cpack") return loadPack(path,previous,stop);
    require(path.extension() == ".json","Expected a .json library recipe or a .cpack");
    // Checksums protect cooked bytes. They do not prove that a public
    // pack was produced from the declared source files.
    if (previous && previous->stats().packed) previous.reset();
    return openSource(path,std::move(previous),stop);
}

LibraryPtr Loader::openSource(const fs::path& path, LibraryPtr previous, std::stop_token stop) {
    Builder output(stop,*this);
    output.previous = std::move(previous);
    Files files(output,path.parent_path());
    const auto recipe = Recipe::decode(*files.read(files.add(pathToUtf8(path.filename()),maxRecipe)));
    if (recipe.sources.size() > 1) output.shared = std::make_unique<Builder::SharedData>();
    auto catalog = configure(output,recipe);
    compileSources(output,files,recipe);
    output.stats.bytesRead = files.bytesRead();
    output.stats.hashOnlyBytes = files.hashOnlyBytes();
    auto library = output.finish(std::move(catalog));
    files.verify(library->files());
    return library;
}

LibraryPtr prepareRevision(const fs::path& path, std::string_view encoded, LibraryPtr previous,
                           unsigned workers, std::stop_token stop, uint64_t motionLimitBytes) {
    checkStop(stop);
    require(previous && !previous->stats().packed && path.extension()==".json" &&
            !previous->files().empty(),"Choose an editable library");
    const auto filename=pathToUtf8(path.filename());
    require(filename==previous->files().front().path,"Library filename changed");
    const auto recipe=Recipe::decode(encoded);
    Loader loader(workers,motionLimitBytes);
    Builder output(stop,loader);
    output.previous=std::move(previous);
    output.sources.push_back({filename,encoded.size(),Digest::compute(encoded)});
    Files files(output,path.parent_path());
    if (recipe.sources.size()>1) output.shared=std::make_unique<Builder::SharedData>();
    auto catalog=configure(output,recipe);
    compileSources(output,files,recipe);
    output.stats.bytesRead=files.bytesRead();
    output.stats.hashOnlyBytes=files.hashOnlyBytes();
    auto library=output.finish(std::move(catalog));
    files.verify(library->files());
    return library;
}

// Assign stable IDs once for both the command-line composer and the live
// editor. A named resource may be selected even when it has no instances.
static scene::AssetCatalog appendSource(Builder& output, Files& files, Recipe& recipe,
                                        const scene::AssetCatalog& catalog, const std::string& name,
                                        const SourceSelection& selection, scene::Document* objects = nullptr) {
    Gltf gltf(files,name);
    const auto active = sceneNodes(gltf,selection);
    // IDs are independent per kind. Preserve sparse, user-assigned IDs
    // and all previous overrides, including slots on multi-part meshes.
    AssetId meshBase{}, materialBase=recipe.lastMaterial;
    const auto old = catalog.entries();
    for (const auto& asset : old) {
        auto& base = asset.kind == scene::AssetKind::Mesh ? meshBase : materialBase;
        base = std::max(base,asset.id);
    }
    for (const auto& source:recipe.sources) if (source.actor && source.actor->tracks)
        meshBase=std::max(meshBase,source.actor->firstTrack+(source.actor->tracks-1));
    require(meshBase<UINT64_MAX,"Asset ID space exhausted");
    SkinDecode skin{remainingMotion(output)};
    auto& source=recipe.sources.emplace_back(discoverScene(output,gltf,selection,active,meshBase+1,skin));
    require(source.meshes.size() <= maxMeshes-output.meshes.size() &&
            source.materials.size() <= maxMaterials-output.materials.size(),"Too many assets in combined library");
    require(source.meshes.size() <= UINT64_MAX-meshBase &&
            source.materials.size() <= UINT64_MAX-materialBase,"Asset ID space exhausted");
    for (auto& item : source.meshes) {
        // A rig is selected with its final IDs so parent links and
        // skin palette ownership stay stable when sources are appended.
        if (!source.actor) item.id += meshBase;
        for (auto& slot : item.materials) slot += materialBase;
    }
    for (auto& item : source.materials) item.id += materialBase;
    std::vector<scene::Asset> entries(old.begin(),old.end());
    registerSource(source,entries);
    auto next = scene::AssetCatalog::fromEntries(std::move(entries));
    if (selection.meshes.empty()) source.imageLight=readImageLight(output,gltf,source);
    compileScene(output,gltf,source,objects,active,skin);
    gltf.recordDependencies(source);
    return next;
}

LibraryPtr Loader::addSource(const fs::path& input, const fs::path& relativeModel,
                             const fs::path& newRecipe, const SourceSelection& selection,
                             LibraryPtr previous, std::stop_token stop) {
    checkStop(stop);
    const auto path = fs::absolute(input);
    const auto next = fs::absolute(newRecipe);
    const auto root = path.parent_path();
    require(path.extension() == ".json" && next.extension() == ".json" &&
            fs::equivalent(platform::fileIoPath(root),platform::fileIoPath(next.parent_path())) &&
            !fs::exists(platform::fileIoPath(next)),
            "Choose a new JSON recipe next to the original recipe");
    const auto filename = pathToUtf8(next.filename());
    validatePath(filename);
    const auto relative = relativeModel.generic_u8string();
    const std::string name(relative.begin(),relative.end());
    validatePath(name);

    // The old recipe is an input to this command only. Index zero of the
    // resulting library must describe exactly what a future open will see.
    Builder original(stop,*this);
    Files prior(original,root);
    auto recipe = Recipe::decode(*prior.read(prior.add(pathToUtf8(path.filename()),maxRecipe)));
    require(recipe.sources.size()+1 < maxFiles &&
            std::ranges::none_of(recipe.sources,[&](const auto& source) { return source.file == name; }),
            "Duplicate source or too many files");
    Builder output(stop,*this);
    if (previous && !previous->stats().packed) output.previous = std::move(previous);
    output.sources.emplace_back();
    output.shared = std::make_unique<Builder::SharedData>();
    Files files(output,root);
    auto catalog = configure(output,recipe);
    compileSources(output,files,recipe);
    catalog = appendSource(output,files,recipe,catalog,name,selection);
    const auto encoded = recipe.encode();
    output.sources[0] = {filename,encoded.size(),hash(bytes(encoded))};
    output.stats.bytesRead = prior.bytesRead()+files.bytesRead();
    output.stats.hashOnlyBytes = files.hashOnlyBytes();
    auto library = output.finish(std::move(catalog));
    prior.verify(original.sources);
    files.verify(library->files());
    checkStop(stop);
    platform::writeNew(next,encoded);
    return library;
}

namespace {
struct StagingFolder {
    const fs::path& directory;
    bool active = true;
    ~StagingFolder() {
        std::error_code ignored;
        if (active) fs::remove_all(directory,ignored);
    }
};
} // namespace

static void verifyFiles(Builder& output, Files& reader, std::span<const File> files, const char* changed) {
    const auto begin=uint32_t(output.sources.size());
    require(begin<=files.size(),changed);
    output.sources.reserve(files.size());
    std::vector<uint32_t> indices;
    indices.reserve(files.size()-begin);
    for (uint32_t i = begin; i < files.size(); ++i) {
        const auto id = reader.add(files[i].path,maxBinary);
        require(id == i && output.sources[id].size == files[i].size,changed);
        indices.push_back(id);
    }
    // Register the original file order before dispatch. Long streams start
    // first. No worker grows the tables or modifies another file's entry.
    std::ranges::sort(indices,[&](auto a, auto b) { return files[a].size > files[b].size; });
    output.run(indices.size(),[&](size_t index) {
        const auto id = indices[index];
        reader.read(id,Files::Need::Digest);
        require(output.sources[id].digest == files[id].digest,changed);
    });
}

// Exact revision. Verify the actual recipe and every file digest before
// exposing anything from the private cache. File registration preserves
// the accepted dependency order. The worker batch uses one read buffer
// per job for large resources. A mismatch falls back to fresh selection.
LibraryPtr Loader::restoreSource(const fs::path& path, const LibraryPtr& previous,
                                 CacheIndex& index, std::stop_token stop) {
    Builder output(stop,*this);
    output.previous = previous;
    Files reader(output,path.parent_path());
    const auto files = previous->files();
    try {
        const auto& original = files.front();
        auto encoded = reader.read(reader.add(pathToUtf8(path.filename()),maxRecipe));
        const auto& control = output.sources.front();
        require(control.path == original.path && control.size == original.size && control.digest == original.digest,
                "The source recipe changed");
        const auto recipe = Recipe::decode(*encoded);
        // The pixel and geometry cache does not include per-source motion.
        // Recreate the rig from verified files even if all streams match.
        require(std::ranges::none_of(recipe.sources,[](const auto& source){return source.actor.has_value();}),
                "Animated libraries require motion from the source");
        auto catalog = configure(output,recipe);
        require(recipe.density == previous->chartDensity() &&
                std::ranges::equal(catalog.entries(),previous->catalog().entries(),&scene::Asset::sameDeclaration),"Inconsistent cached settings");
        output.models.reserve(index.placements.size());
        for (const auto& source : recipe.sources) {
            if (!source.model) continue;
            require(output.models.size() < index.placements.size(),"Missing cached model record");
            const auto& item = index.placements[output.models.size()];
            require(item.file < files.size() && files[item.file].path == source.file &&
                    item.objects > source.meshes.size() && (item.objects>1 || source.imageLight),"Inconsistent cached model record");
            auto& record = output.models.emplace_back(*source.model);
            record.file = item.file;
            record.imageLight = source.imageLight;
            record.meshes = uint32_t(source.meshes.size());
            record.materials = uint32_t(source.materials.size());
            record.objects = item.objects;
        }
        require(output.models.size() == index.placements.size(),"Unexpected cached model record");
        verifyFiles(output,reader,files,"The source inputs changed");

        // Match conversion's accounting. Charge each immutable stream
        // once before recalculating the working grid.
        uint32_t meshIndex{};
        for (const auto& mesh : previous->meshes())
            if (mesh.storage.owner==meshIndex++) checkSize(output.used,mesh.data->bytes());
        const auto geometry=output.used;
        uint32_t layerIndex{};
        for (const auto& layer : previous->materials())
            if (layer.storage.owner==layerIndex++) {
                checkSize(output.used,layer.data->workingBytes());
                output.retainImages(layer.data->native,true);
            }
        if (previous->meshes().size()>1) output.shared = std::make_unique<Builder::SharedData>();
        const auto side=previous->textureSize();
        const auto planes=(output.used-geometry)/(uint64_t(side)*side*4);
        require(side==workingSide(recipe.size,geometry,planes),"Inconsistent cached working layers");
        output.size=side;
        output.imageLights.assign(previous->imageLights().begin(),previous->imageLights().end());
        for (const auto& light:output.imageLights)
            for (const auto& face:light.faces) chargeImage(output.encodedBytes,face.encoded.size());
        output.warnings.assign(previous->warnings().begin(),previous->warnings().end());
        output.meshes.assign(previous->meshes().begin(),previous->meshes().end());
        output.materials.assign(previous->materials().begin(),previous->materials().end());
        output.stats.meshesReused = uint32_t(output.meshes.size());
        output.stats.materialsReused = uint32_t(output.materials.size());
        output.stats.bytesRead = reader.bytesRead();
        output.stats.hashOnlyBytes = reader.hashOnlyBytes();
        // The validated cache contains derived variant layouts. Recipe
        // selectors describe the base slots and all participating materials.
        auto library = output.finish(previous->catalog());
        reader.verify(library->files());
        return library;
    } catch (const std::exception&) {
        // Count completed source reads even on a failed fast path.
        index.extraReads = reader.bytesRead();
        index.extraHashOnly = reader.hashOnlyBytes();
        throw;
    }
}

// A library addition never changes the meaning of an existing source.
// Compare the recipe before using the dependency index, then verify every
// previous input by content. Do not rely on sizes or write times for reuse.
static void retainInputs(Builder& output, Files& reader, const Library& current, const Recipe& recipe) {
    const auto files = current.files();
    const auto& original = files.front();
    const auto& loaded = output.sources.front();
    require(loaded.path == original.path && loaded.size == original.size && loaded.digest == original.digest,
            "The recipe changed. Reload the library before adding a source");
    require(recipe.sources.size()+1 < maxFiles,"Too many library sources");
    verifyFiles(output,reader,files,"An existing source changed. Reload the library before adding a source");

    output.size = recipe.size;
    output.density = recipe.density;
    output.approximate = recipe.approximate;
    output.warnings.assign(current.warnings().begin(),current.warnings().end());
    output.models.assign(current.models().begin(),current.models().end());
    output.imageLights.assign(current.imageLights().begin(),current.imageLights().end());
    for (const auto& light:output.imageLights)
        for (const auto& face:light.faces) chargeImage(output.encodedBytes,face.encoded.size());
    output.motion=current.motion();
    output.meshes.assign(current.meshes().begin(),current.meshes().end());
    output.materials.assign(current.materials().begin(),current.materials().end());
    output.stats.meshesReused = uint32_t(output.meshes.size());
    output.stats.materialsReused = uint32_t(output.materials.size());
    output.shared = std::make_unique<Builder::SharedData>();
    // Seed canonical owners before registering the new source.
    for (auto& mesh : output.meshes) {
        const auto [owner,added] = output.shared->geometry.try_emplace(mesh.origin.inputs.bytes,mesh.data);
        if (added) checkSize(output.used,mesh.data->bytes());
        mesh.data = owner->second;
    }
    for (auto& layer : output.materials) {
        const auto [owner,added] = output.shared->pixels.try_emplace(layer.origin.inputs.bytes,layer.data);
        if (added) output.retainImages(layer.data->native,true);
        layer.data = owner->second;
    }
}

StagedSource Loader::stageSource(const fs::path& input, LibraryPtr current, const fs::path& external,
                                  const fs::path& target, const SourceSelection& selection, std::stop_token stop) {
    checkStop(stop);
    require(current && !current->stats().packed && !current->files().empty(),
            "Choose a project with an editable source library");
    const auto path = fs::absolute(input);
    const auto root = path.parent_path();
    const auto model = fs::absolute(external);
    const auto stage = fs::absolute(target);
    const auto filename = pathToUtf8(path.filename());
    const auto mount = pathToUtf8(stage.filename());
    const auto name = mount+"/"+pathToUtf8(model.filename());
    validatePath(filename);
    validatePath(mount);
    validatePath(name);
    const auto stageIo=platform::fileIoPath(stage,true);
    require(path.extension() == ".json" && fs::is_directory(stageIo.parent_path()) &&
            !fs::equivalent(platform::fileIoPath(root),stageIo.parent_path()) &&
            !fs::exists(platform::fileIoPath(root/stage.filename())),
            "Use a new source folder in a private staging area");
    const auto live = current->files();
    Builder output(stop,*this);
    output.previous = current;
    Files earlier(output,root);
    auto recipe = Recipe::decode(*earlier.read(earlier.add(filename,maxRecipe)));
    retainInputs(output,earlier,*current,recipe);

    // The mirror holds exactly the bytes read by the importer. Never open
    // a user-provided path for writing or merge a pre-existing directory.
    checkStop(stop);
    if (!fs::create_directory(stageIo)) throw std::runtime_error("Cannot stage a new source");
    StagingFolder cleanup{stageIo};
    Files addition(output,model.parent_path(),stage.parent_path(),mount+"/");
    scene::Document objects;
    // A legacy project's approximation setting covers its existing assets.
    // A newly dropped or staged source must pass a strict import on its own.
    output.approximate = false;
    auto catalog = appendSource(output,addition,recipe,current->catalog(),name,selection,&objects);
    output.approximate = recipe.approximate;
    (void)objects.compile();
    auto encoded = recipe.encode();
    output.sources[0] = {filename,encoded.size(),hash(bytes(encoded))};
    output.stats.bytesRead = earlier.bytesRead()+addition.bytesRead();
    output.stats.hashOnlyBytes = earlier.hashOnlyBytes()+addition.hashOnlyBytes();
    auto library = output.finish(std::move(catalog));
    earlier.verify(live);
    addition.verify(library->files());
    checkStop(stop);
    cleanup.active = false;
    return {std::move(library),std::move(encoded),std::move(objects)};
}

// Count children only in directories containing selected files. resolve()
// checks every path component for links, and verify() rechecks each file.
// This catches unexpected files, folders and aliases without descending
// into an unrecognized subtree. Folder keys borrow stable file paths.
static void verifyMount(const fs::path& target, std::span<const File> inputs, std::stop_token stop) {
    std::unordered_map<std::string_view,size_t> children;
    for (const auto& file : inputs) {
        std::string_view path=file.path;
        while (true) {
            const auto slash=path.rfind('/');
            if (slash==path.npos) break;
            path=path.substr(0,slash);
            auto [entry,created]=children.try_emplace(path);
            ++entry->second;
            if (!created) break;
            require(children.size()<=4*maxFiles,"Too many model subdirectories");
        }
    }
    for (const auto& [directory,expected] : children) {
        checkStop(stop);
        size_t count{};
        // Enumeration appends a wildcard to the directory name. Use the
        // same long-path boundary as the file reads, after joining the
        // complete logical path and normalizing its separators.
        auto folder=target.parent_path()/pathFromUtf8(directory);
        for ([[maybe_unused]] const auto& entry : fs::directory_iterator(platform::fileIoPath(folder.make_preferred(),true)))
            require(++count<=expected,"Unexpected file or directory in model staging");
        require(count==expected,"Incomplete staged model directory");
    }
}

void verifyRevision(const fs::path& path, LibraryPtr candidate, unsigned workers, std::stop_token stop) {
    checkStop(stop);
    require(candidate && !candidate->stats().packed && !candidate->files().empty() &&
            pathToUtf8(path.filename())==candidate->files().front().path,"Invalid source revision");
    Loader loader(workers);
    Builder output(stop,loader);
    output.previous=candidate;
    output.sources.push_back(candidate->files().front());
    Files files(output,path.parent_path());
    verifyFiles(output,files,candidate->files(),"Library inputs changed during review");
    files.verify(candidate->files());
}

void Loader::verifyAddition(const fs::path& recipe, LibraryPtr current, LibraryPtr proposed,
                            const fs::path& target, std::stop_token stop) {
    checkStop(stop);
    require(current && proposed && !current->stats().packed && !proposed->stats().packed &&
            !current->files().empty() && proposed->files().size()>current->files().size(),
            "Invalid library addition");
    const auto path=fs::absolute(recipe);
    const auto stage=fs::absolute(target);
    const auto prior=current->files(), next=proposed->files();
    require(pathToUtf8(path.filename())==prior.front().path && prior.front().path==next.front().path &&
            !fs::exists(platform::fileIoPath(path.parent_path()/stage.filename())),"Library or destination changed");
    for (size_t i=1; i<prior.size(); ++i)
        require(prior[i].path==next[i].path && prior[i].size==next[i].size && prior[i].digest==next[i].digest,
                "Model preview replaced an existing dependency");
    const auto mount=pathToUtf8(stage.filename());
    validatePath(mount);
    const auto prefix=mount+"/";
    for (const auto& file : next.subspan(prior.size()))
        require(file.path.starts_with(prefix),"Staged file outside model mount");
    Builder output(stop,*this);
    output.previous=std::move(proposed);
    Files existing(output,path.parent_path());
    verifyFiles(output,existing,prior,"Existing project files changed during model review");
    Files added(output,stage.parent_path());
    verifyFiles(output,added,next,"Prepared model files changed during review");
    verifyMount(stage,next.subspan(prior.size()),stop);
    existing.verify(prior);
    added.verify(next);
}

scene::Prefab Loader::readModel(const fs::path& input, const Library& accepted,
                                 uint32_t index, std::stop_token stop) {
    checkStop(stop);
    require(!accepted.stats().packed && index<accepted.models().size(),"Unknown editable model");
    const auto& model=accepted.models()[index];
    const auto prior=accepted.files();
    require(model.file && model.file<prior.size(),"Missing model source");
    const auto path=fs::absolute(input);
    Builder output(stop,*this);
    Files files(output,path.parent_path());
    const auto verify=[&](uint32_t local, uint32_t acceptedIndex) {
        const auto& before=prior[acceptedIndex];
        const auto& after=output.sources.at(local);
        require(before.path==after.path && before.size==after.size && before.digest==after.digest,
                "Model or recipe changed. Reload the library before placing the model");
    };
    const auto recipeFile=files.add(pathToUtf8(path.filename()),maxRecipe);
    auto bytes=files.read(recipeFile);
    verify(recipeFile,0);
    const auto recipe=Recipe::decode(*bytes);
    const auto entry=std::ranges::find(recipe.sources,prior[model.file].path,&Source::file);
    require(entry!=recipe.sources.end() && entry->model && entry->model->info==model.info &&
            entry->model->sceneIndex==model.sceneIndex && entry->imageLight==model.imageLight,"Lost model placement metadata");
    // Parse the hierarchy without opening any material dependencies.
    // The accepted library already owns their validated runtime payloads.
    Gltf gltf(files,entry->file,entry->materials);
    verify(gltf.file,model.file);
    auto doc=placement(gltf,*entry,stop,accepted.motion().get());
    // GPU instance transforms may be stored in dedicated sidecars. Do
    // not let an edit bypass review on the hierarchy-only placement path.
    if (output.sources.size()>2) {
        std::unordered_map<std::string_view,uint32_t> indices;
        for (uint32_t i=0; i<prior.size(); ++i) indices.emplace(prior[i].path,i);
        for (uint32_t i=2; i<output.sources.size(); ++i) {
            const auto found=indices.find(output.sources[i].path);
            require(found!=indices.end(),"A mesh instance depends on a file outside the accepted model");
            verify(i,found->second);
        }
    }
    require(doc.objects.size()+1==model.objects,"Model node count changed");
    auto result=scene::Prefab::fromModel(model.info,std::move(doc),model.imageLight);
    files.verify(output.sources);
    return result;
}

LibraryPtr createProject(const fs::path& input, const fs::path& destination,
                         const ImportOptions& options, std::stop_token stop) {
    checkStop(stop);
    validateOptions(options.textureSize,options.chartDensity);
    const auto path = fs::absolute(input);
    const auto output = fs::absolute(destination);
    require(!output.filename().empty() && !fs::exists(platform::fileIoPath(output)) &&
            fs::is_directory(platform::fileIoPath(output.parent_path())),
            "Choose a new project directory inside an existing folder");
    const auto name = "Source/"+pathToUtf8(path.filename());
    Loader loader(options.workers);
    Builder builder(stop,loader);
    builder.sources.emplace_back(); // Game.library.json
    auto staging = output;
    staging += ".importing-"+std::to_string(std::random_device{}());
    const auto stagingIo=platform::fileIoPath(staging,true);
    if (!fs::create_directory(stagingIo)) throw std::runtime_error("Cannot stage import");
    StagingFolder cleanup{stagingIo};
    Files files(builder,path.parent_path(),staging);
    scene::Document scene;
    std::string encoded;
    auto catalog = [&] {
        // Use the same parse and bytes for selection, provenance and
        // conversion. Drop the source buffers before baking the charts.
        Gltf gltf(files,name);
        const auto active = sceneNodes(gltf,options.selection);
        Recipe recipe{options.textureSize,options.chartDensity,options.approximate};
        SkinDecode skin{remainingMotion(builder)};
        recipe.sources.push_back(discoverScene(builder,gltf,options.selection,active,1,skin));
        auto result = configure(builder,recipe);
        const bool fullScene=options.selection.meshes.empty() && !options.selection.model;
        auto& current=recipe.sources.front();
        if (options.selection.meshes.empty()) current.imageLight=readImageLight(builder,gltf,current);
        compileScene(builder,gltf,current,&scene,active,skin,fullScene);
        gltf.recordDependencies(current);
        encoded = recipe.encode();
        builder.sources[0] = {"Game.library.json",encoded.size(),hash(bytes(encoded))};
        if (options.selection.meshes.empty()) importLighting(scene);
        if (current.imageLight) scene.environment=scene::EnvironmentSettings::imageBased(current.imageLight);
        return result;
    }();
    builder.stats.bytesRead = files.bytesRead();
    auto library = builder.finish(std::move(catalog));
    if (!builder.openCameraSlots.empty() ||
        std::ranges::none_of(scene.objects,[](const auto& object) {
            return object.camera && object.camera->output!=scene::CameraOutput::Disabled;
        }))
        frameScene(scene,*library,builder.openCameraSlots,stop);
    scene.saveNew(staging/"Game.scene.json");
    platform::writeNew(staging/"Game.library.json",encoded);
    files.verify(library->files());
    checkStop(stop);
    platform::publishNewDirectory(staging,output);
    cleanup.active = false;
    return library;
}

} // namespace cosmic::content
