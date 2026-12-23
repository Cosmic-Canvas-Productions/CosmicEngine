#include "GltfReader.h"
#include "Revision.hpp"

#include <Core/Diagnostics.hpp>
#include <Core/Utf8.h>
#include <Platform/PublishFile.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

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

void Builder::loss(std::string message) {
    if (!approximate) throw std::invalid_argument(message+" (requires explicit approximation)");
    require(warnings.size() < maxMessages,"Too many unsupported material or attribute features");
    warnings.push_back(std::move(message));
}

void checkSize(uint64_t& used, uint64_t count) {
    require(count <= maxCooked-used,"Cooked resource budget exceeded");
    used += count;
}

// Check imported data, including cooked inputs, before passing it on to
// chart generation, bounds calculations or the device. Bound the total
// number of triangle/texel overlap tests, including highly scaled meshes.
uint64_t validateShape(const Geometry& mesh, float density, Bounds& bounds, std::stop_token stop) {
    uint64_t chartWork{};
    require(!mesh.vertices.empty() && mesh.vertices.size() <= UINT32_MAX &&
            !mesh.indices.empty() && mesh.indices.size() <= UINT32_MAX &&
            !mesh.sections.empty() && mesh.sections.size() <= maxSections,"Invalid imported mesh dimensions");
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        if (!(i&65535)) checkStop(stop);
        const auto& v = mesh.vertices[i];
        const auto n = glm::dot(v.normal,v.normal);
        require(n > 1e-20f && std::isfinite(n) &&
                glm::all(glm::lessThan(glm::abs(v.position),glm::vec3(1e7f))) &&
                glm::all(glm::lessThan(glm::abs(v.uv),glm::vec2(1e7f))) &&
                glm::all(glm::lessThan(glm::abs(v.uv1),glm::vec2(1e7f))),
                "Invalid vertex position, normal or UV");
    }
    size_t cursor{}, tiles{};
    bounds = {glm::vec3(1e8f),glm::vec3(-1e8f)};
    for (const auto& section : mesh.sections) {
        require(section.firstIndex == cursor && section.indexCount && section.indexCount%3 == 0 &&
                section.indexCount <= mesh.indices.size()-cursor,"Invalid mesh section");
        glm::vec3 lo(1e8f), hi(-1e8f);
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
        if (density) {
            lo *= density;
            hi *= density;
            require(glm::all(glm::lessThan(glm::max(glm::abs(lo),glm::abs(hi)),glm::vec3(8e6f))),
                    "Reduce chart density for this geometry");
            const auto span = (glm::uvec3(glm::floor(hi)-glm::floor(lo))+SurfaceAtlas::pageSide) /
                              SurfaceAtlas::pageSide;
            for (int i = 0; i < 3; ++i) {
                const size_t count = size_t(span[i])*span[(i+1)%3];
                require(count <= 16*MiB && count <= 32*MiB-tiles,"Oversized surface projection");
                tiles += count;
            }
        }
        cursor += section.indexCount;
    }
    require(cursor == mesh.indices.size(),"Incomplete mesh sections");
    if (!density) return 0;
    for (size_t i = 0; i < cursor; i += 3) {
        if (!(i&65535)) checkStop(stop);
        const auto a = mesh.indices[i], b = mesh.indices[i+1], c = mesh.indices[i+2];
        const auto p = mesh.vertices[a].position*density;
        const auto q = mesh.vertices[b].position*density;
        const auto r = mesh.vertices[c].position*density;
        const auto lo = glm::floor(glm::min(p,glm::min(q,r)));
        const auto hi = glm::floor(glm::max(p,glm::max(q,r)));
        const auto area = glm::abs(glm::cross(q-p,r-p));
        const int axis = area.x >= std::max(area.y,area.z) ? 0 : area.y >= area.z ? 1 : 2;
        if (area[axis] < 1e-12f) continue;
        const auto extent = glm::uvec3(hi-lo)+1u;
        chartWork += uint64_t(extent[(axis+1)%3])*extent[(axis+2)%3];
        require(chartWork <= 64*MiB,"Surface chart work limit exceeded. Reduce chart density");
    }
    return chartWork;
}

LibraryPtr Builder::finish(scene::AssetCatalog catalog) {
    checkStop(stop);
    validateOptions(size,density);
    require(!meshes.empty() && meshes.size() <= maxMeshes && !materials.empty() && materials.size() <= maxMaterials &&
            meshes.size()+materials.size() == catalog.entries().size(),"Invalid content resource table");
    require(sources.size() >= 2 && sources.size() <= maxFiles,"Invalid dependency table");
    uint64_t total{};
    std::unordered_set<std::string_view> names;
    for (const auto& source : sources) {
        validatePath(source.path);
        require(source.size && source.size <= maxSource && source.size <= maxInput-total &&
                names.emplace(source.path).second,"Invalid or duplicate content file");
        total += source.size;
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
        if (shared) {
            auto [owner,inserted] = owners.emplace(mesh.data.get(),index-1);
            if (!inserted) {
                aliases.emplace_back(index-1,owner->second);
                mesh.storage = meshes[owner->second].storage;
                continue;
            }
        }
        mesh.storage = {uint32_t(index-1),stats.geometryStreams++};
        const auto* old = previous && previous->chartDensity() == density ? previous->mesh(mesh.id) : nullptr;
        if (old && old->data == mesh.data) {
            mesh.chartTests = old->chartTests;
            mesh.bounds = old->bounds;
            mesh.charts = old->charts;
        } else {
            validationBytes += mesh.cookedBytes();
            changed.push_back(index-1);
            if (density && !mesh.charts) pendingCharts.push_back(index-1);
        }
    }
    const size_t length = size_t(size)*size*4;
    std::unordered_map<const Pixels*,Storage> pixelOwners;
    uint32_t layerIndex = 0;
    for (auto& material : materials) {
        const auto& asset = assets[index++];
        require(asset.id == material.id && asset.kind == scene::AssetKind::Material,
                "Material does not match the catalog");
        checkOrigin(material,sources.size());
        require(material.data->color.size() == length && material.data->surface.size() == length &&
                material.data->profile.valid(material.data->cutoff,material.data->decal),"Invalid imported layer");
        material.storage = {layerIndex++,stats.pixelStreams};
        if (shared) {
            auto [owner,inserted] = pixelOwners.emplace(material.data.get(),material.storage);
            if (!inserted) {
                material.storage = owner->second;
                continue;
            }
        }
        ++stats.pixelStreams;
        stats.payloadBytes += material.data->bytes();
    }
    // Validate independent large meshes in parallel. Small cooked packs
    // and unchanged libraries do not need a worker team for validation.
    const auto validate = [&](size_t i) {
        auto& mesh = meshes[changed[i]];
        mesh.chartTests = validateShape(*mesh.data,density,mesh.bounds,stop);
        if (mesh.charts) mesh.charts->validate(mesh.data->sections,density,stop);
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
    for (const auto& mesh : meshes) {
        chartWork += mesh.chartTests;
        require(chartWork <= 64*MiB,"Surface chart work limit exceeded. Reduce chart density");
    }
    // Independent charts use local index offsets. Only a renderer upload
    // needs to combine these immutable pieces into a single address space.
    std::ranges::sort(pendingCharts,[&](size_t a, size_t b) {
        return meshes[a].chartTests > meshes[b].chartTests;
    });
    // Limit live projection data independently of final chart storage.
    // A highly layered primitive can need much more working memory than
    // its two-word samples suggest. All workers share the ceiling.
    TrackingResource scratch(1024*MiB);
    auto available = [&] {
        uint64_t left = maxCharts;
        for (const auto& mesh : meshes) if (mesh.charts) {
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
        for (auto part : mesh.data->sections) charts.push_back({part,density});
        auto atlas = std::make_shared<SurfaceAtlas>();
        try {
            atlas->append(mesh.data->vertices,mesh.data->indices,charts,stop,&budget);
        } catch (const std::length_error& error) {
            // Each completed primitive publishes exactly one range. Keep
            // attribution local to this job even when workers finish out
            // of order. Allocation failure and cancellation pass through.
            const auto part = atlas->ranges.size();
            if (part >= mesh.materials.size()) throw;
            const auto& asset = assets[pendingCharts[i]];
            const auto* material = catalog.find(scene::AssetKind::Material,mesh.materials[part]);
            if (!material) throw;
            throw std::length_error("Mesh "+surfaceLabel(asset)+", primitive "+std::to_string(part+1)+
                " using material "+surfaceLabel(*material)+". "+error.what());
        }
        mesh.charts = std::move(atlas);
    };
    try {
        run(pendingCharts.size(),bakeMesh);
    } catch (const std::bad_alloc&) {
        if (pendingCharts.size() < 2 || loader.limit == 1 || !scratch.stats().failures) throw;
        // All workers have joined this batch. If simultaneous jobs ran
        // out of scratch, retain completed work and finish one at a time.
        budget.available = available();
        for (size_t i = 0; i < pendingCharts.size(); ++i) bakeMesh(i);
    }
    for (auto [copy,owner] : aliases) meshes[copy].charts = meshes[owner].charts;
    // Charge all logical slots even when an alias can share its data.
    // Detaching objects on a later edit must still respect these limits.
    for (size_t i = 0; i < meshes.size(); ++i)
        if (meshes[i].storage.owner == i) stats.payloadBytes += meshes[i].cookedBytes();
    stats.chartsBaked = uint32_t(pendingCharts.size());
    stats.chartBytes = maxCharts-available();
    stats.chartScratchPeak = scratch.stats().peakBytes;
    stats.cookedBytes = stats.chartBytes+used;
    checkStop(stop);
    return LibraryPtr(new Library(std::move(catalog),std::move(*this)));
}

static void registerSource(Builder& output, const Source& source, std::vector<scene::Asset>& entries) {
    for (const auto& mesh : source.meshes)
        entries.push_back({scene::AssetKind::Mesh,mesh.id,mesh.name,"import/mesh/"+std::to_string(mesh.id),
                           uint32_t(mesh.materials.size())});
    for (const auto& material : source.materials)
        entries.push_back({scene::AssetKind::Material,material.id,material.name,
                           "import/material/"+std::to_string(material.id)});
    checkSize(output.used,uint64_t(output.size)*output.size*8*source.materials.size());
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
        registerSource(output,source,entries);
    }
    return scene::AssetCatalog::fromEntries(std::move(entries));
}

static void compileSources(Builder& output, Files& files, const Recipe& recipe) {
    for (const auto& source : recipe.sources) {
        Gltf gltf(files,source.file);
        compile(output,gltf,source);
    }
}

// Only a new full-scene import owns the level environment. Reusable
// model placements never change the receiving level's sun or camera.
static void importLighting(Builder& output, const cgltf_data& data, std::span<const uint8_t> active,
                           scene::Document& scene) {
    const cgltf_node* sun=nullptr;
    bool lit=false;
    for (size_t i=0;i<active.size();++i) {
        const auto& node=data.nodes[i];
        if (!active[i] || !node.light) continue;
        lit=true;
        if (node.light->type!=cgltf_light_type_directional) continue;
        if (sun) {
            output.loss("Only the first directional light can become the scene sun");
            break;
        }
        sun=&node;
    }
    if (!lit) return;
    auto& env=scene.environment.emplace();
    // Do not overwhelm an authored rig with the gallery's daylight.
    env.sunLux=env.skyLux=0;
    env.metering=scene::MeterMode::Automatic;
    if (!sun) return;
    glm::mat4 world;
    cgltf_node_transform_world(sun,glm::value_ptr(world));
    env.sunDirection=glm::normalize(glm::vec3(world[2]));
    const auto rgb=glm::make_vec3(sun->light->color);
    const float peak=glm::max(rgb.r,glm::max(rgb.g,rgb.b));
    // The renderer normalizes chromaticity to unit luminance. Restore
    // the brightness of white multiplied by the source's linear RGB.
    env.sunColor=peak>0 ? rgb/peak : glm::vec3(1);
    env.sunLux=sun->light->intensity*glm::dot(rgb,glm::vec3(.2126f,.7152f,.0722f));
}

void frameScene(scene::Document& scene, std::span<const Mesh> meshes) {
    const auto graph = scene.compile();
    std::unordered_map<AssetId,Bounds> bounds;
    for (const auto& mesh : meshes) bounds.emplace(mesh.id,mesh.bounds);
    glm::vec3 lo(std::numeric_limits<float>::max()), hi(-lo);
    for (uint32_t slot = 0; slot < graph->size(); ++slot) {
        if (auto& component = scene.objects[slot].mesh) {
            const auto& box = bounds.at(component->asset);
            for (int i = 0; i < 8; ++i) {
                const auto p = glm::mix(box.lower,box.upper,glm::bvec3(i&1,i&2,i&4));
                const auto v = glm::vec3(graph->matrices()[slot]*glm::vec4(p,1));
                lo = glm::min(lo,v);
                hi = glm::max(hi,v);
            }
        }
    }
    require(glm::all(glm::lessThanEqual(lo,hi)),"No renderable mesh instances");
    const auto center = (lo+hi)*.5f;
    const auto distance = std::max(.25f,glm::length(hi-lo)*1.12f);
    const auto back = glm::normalize(glm::vec3(.48f,.32f,1.f));
    const auto right = glm::normalize(glm::cross(glm::vec3(0,1,0),back));
    const glm::mat4 pose{glm::vec4(right,0),glm::vec4(glm::cross(back,right),0),
                         glm::vec4(back,0),glm::vec4(center+back*distance,1)};
    scene.objects.push_back({{++scene.lastId,0,pose},"Preview camera",{},scene::Camera{}});
}
} // namespace detail

using namespace detail;

Digest Digest::compute(std::string_view input) {
    return detail::hash(detail::bytes(input));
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
      sources(std::move(builder.sources)), models(std::move(builder.models)),
      messages(std::move(builder.warnings)), size(builder.size),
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

Loader::Loader(unsigned workers) : limit(checkedCount(workers)) {}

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
                           unsigned workers, std::stop_token stop) {
    checkStop(stop);
    require(previous && !previous->stats().packed && path.extension()==".json" &&
            !previous->files().empty(),"Choose an editable library");
    const auto filename=pathToUtf8(path.filename());
    require(filename==previous->files().front().path,"Library filename changed");
    const auto recipe=Recipe::decode(encoded);
    Loader loader(workers);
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
    auto& source = recipe.sources.emplace_back(discover(gltf,selection,active));
    require(source.meshes.size() <= maxMeshes-output.meshes.size() &&
            source.materials.size() <= maxMaterials-output.materials.size(),"Too many assets in combined library");
    // IDs are independent per kind. Preserve sparse, user-assigned IDs
    // and all previous overrides, including slots on multi-part meshes.
    AssetId meshBase{}, materialBase{};
    const auto old = catalog.entries();
    for (const auto& asset : old) {
        auto& base = asset.kind == scene::AssetKind::Mesh ? meshBase : materialBase;
        base = std::max(base,asset.id);
    }
    require(source.meshes.size() <= UINT64_MAX-meshBase &&
            source.materials.size() <= UINT64_MAX-materialBase,"Asset ID space exhausted");
    for (auto& item : source.meshes) {
        item.id += meshBase;
        for (auto& slot : item.materials) slot += materialBase;
    }
    for (auto& item : source.materials) item.id += materialBase;
    std::vector<scene::Asset> entries(old.begin(),old.end());
    registerSource(output,source,entries);
    auto next = scene::AssetCatalog::fromEntries(std::move(entries));
    compile(output,gltf,source,objects,active);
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
            fs::equivalent(root,next.parent_path()) && !fs::exists(next),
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
        const auto id = reader.add(files[i].path,maxSource);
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
        auto catalog = configure(output,recipe);
        require(recipe.size == previous->textureSize() && recipe.density == previous->chartDensity() &&
                std::ranges::equal(catalog.entries(),previous->catalog().entries()),"Inconsistent cached settings");
        output.models.reserve(index.placements.size());
        for (const auto& source : recipe.sources) {
            if (!source.model) continue;
            require(output.models.size() < index.placements.size(),"Missing cached model record");
            const auto& item = index.placements[output.models.size()];
            require(item.file < files.size() && files[item.file].path == source.file &&
                    item.objects > source.meshes.size(),"Inconsistent cached model record");
            auto& record = output.models.emplace_back(*source.model);
            record.file = item.file;
            record.meshes = uint32_t(source.meshes.size());
            record.materials = uint32_t(source.materials.size());
            record.objects = item.objects;
        }
        require(output.models.size() == index.placements.size(),"Unexpected cached model record");
        verifyFiles(output,reader,files,"The source inputs changed");

        // configure() charged every logical image. finish() checks the
        // chart budget and carries forward validated bounds and ranges.
        for (const auto& mesh : previous->meshes()) checkSize(output.used,mesh.data->bytes());
        if (recipe.sources.size() > 1) output.shared = std::make_unique<Builder::SharedData>();
        output.warnings.assign(previous->warnings().begin(),previous->warnings().end());
        output.meshes.assign(previous->meshes().begin(),previous->meshes().end());
        output.materials.assign(previous->materials().begin(),previous->materials().end());
        output.stats.meshesReused = uint32_t(output.meshes.size());
        output.stats.materialsReused = uint32_t(output.materials.size());
        output.stats.bytesRead = reader.bytesRead();
        output.stats.hashOnlyBytes = reader.hashOnlyBytes();
        auto library = output.finish(std::move(catalog));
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
    output.meshes.assign(current.meshes().begin(),current.meshes().end());
    output.materials.assign(current.materials().begin(),current.materials().end());
    output.stats.meshesReused = uint32_t(output.meshes.size());
    output.stats.materialsReused = uint32_t(output.materials.size());
    // finish accounts for every logical chart again, including aliases.
    checkSize(output.used,current.stats().cookedBytes-current.stats().chartBytes);
    output.shared = std::make_unique<Builder::SharedData>();
    // The old library might have had just one source, without a shared
    // table. Canonicalize it now so a cold open uses the same stream layout.
    for (auto& mesh : output.meshes) {
        const auto owner = output.shared->geometry.try_emplace(mesh.origin.inputs.bytes,mesh.data).first;
        mesh.data = owner->second;
    }
    for (auto& layer : output.materials) {
        const auto owner = output.shared->pixels.try_emplace(layer.origin.inputs.bytes,layer.data).first;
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
    require(path.extension() == ".json" && fs::is_directory(stage.parent_path()) &&
            !fs::equivalent(root,stage.parent_path()) && !fs::exists(root/stage.filename()),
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
    if (!fs::create_directory(stage)) throw std::runtime_error("Cannot stage a new source");
    StagingFolder cleanup{stage};
    Files addition(output,model.parent_path(),stage.parent_path(),mount+"/");
    scene::Document objects;
    auto catalog = appendSource(output,addition,recipe,current->catalog(),name,selection,&objects);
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
        for ([[maybe_unused]] const auto& entry : fs::directory_iterator(target.parent_path()/pathFromUtf8(directory)))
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
            !fs::exists(path.parent_path()/stage.filename()),"Library or destination changed");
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
            entry->model->sceneIndex==model.sceneIndex,"Lost model placement metadata");
    // Parse the hierarchy without opening any material dependencies.
    // The accepted library already owns their validated runtime payloads.
    Gltf gltf(files,entry->file);
    verify(gltf.file,model.file);
    auto doc=placement(gltf,*entry,stop);
    require(doc.objects.size()+1==model.objects,"Model node count changed");
    auto result=scene::Prefab::fromModel(model.info,std::move(doc));
    files.verify(output.sources);
    return result;
}

LibraryPtr createProject(const fs::path& input, const fs::path& destination,
                         const ImportOptions& options, std::stop_token stop) {
    checkStop(stop);
    validateOptions(options.textureSize,options.chartDensity);
    const auto path = fs::absolute(input);
    const auto output = fs::absolute(destination);
    require(!output.filename().empty() && !fs::exists(output) && fs::is_directory(output.parent_path()),
            "Choose a new project directory inside an existing folder");
    const auto name = "Source/"+pathToUtf8(path.filename());
    Loader loader(options.workers);
    Builder builder(stop,loader);
    builder.sources.emplace_back(); // Game.library.json
    auto staging = output;
    staging += ".importing-"+std::to_string(std::random_device{}());
    if (!fs::create_directory(staging)) throw std::runtime_error("Cannot stage import");
    StagingFolder cleanup{staging};
    Files files(builder,path.parent_path(),staging);
    scene::Document scene;
    std::string encoded;
    auto catalog = [&] {
        // Use the same parse and bytes for selection, provenance and
        // conversion. Drop the source buffers before baking the charts.
        Gltf gltf(files,name);
        const auto active = sceneNodes(gltf,options.selection);
        Recipe recipe{options.textureSize,options.chartDensity,options.approximate};
        recipe.sources.push_back(discover(gltf,options.selection,active));
        encoded = recipe.encode();
        builder.sources[0] = {"Game.library.json",encoded.size(),hash(bytes(encoded))};
        auto result = configure(builder,recipe);
        compile(builder,gltf,recipe.sources.front(),&scene,active);
        if (options.selection.meshes.empty()) importLighting(builder,gltf.data(),active,scene);
        return result;
    }();
    builder.stats.bytesRead = files.bytesRead();
    auto library = builder.finish(std::move(catalog));
    frameScene(scene,library->meshes());
    scene.saveNew(staging/"Game.scene.json");
    platform::writeNew(staging/"Game.library.json",encoded);
    files.verify(library->files());
    checkStop(stop);
    platform::publishNewDirectory(staging,output);
    cleanup.active = false;
    return library;
}

} // namespace cosmic::content
