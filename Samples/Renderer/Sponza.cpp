#include "Sponza.hpp"
#include <Core/Paths.hpp>
#include <Renderer/Standard.hpp>
#include <Assets/SceneCache.hpp>
#include <Assets/TextureTail.hpp>
#include <Assets/TextureBlocks.hpp>
#include <Assets/BlockLayout.hpp>
#ifdef COSMIC_COOK_BC7
#include <BlockEncoder.hpp>
#endif
#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace cosmic::cache;

namespace {
fs::path findCache() {
    const char* base = SDL_GetBasePath();
    if (!base) throw std::runtime_error(SDL_GetError());
    const auto folder = cosmic::pathFromUtf8(base);
    for (const auto& dir : {folder, folder / ".."}) {
        const auto candidate = dir / "Assets" / "Sponza.cscene";
        if (fs::is_regular_file(candidate)) return fs::canonical(candidate);
    }
    throw std::runtime_error("Missing Assets/Sponza.cscene. Build SponzaAssets or pass --orrery.");
}

template<class T> void read(std::ifstream& file, std::vector<T>& dst, size_t count) {
    dst.resize(count);
    file.read(reinterpret_cast<char*>(dst.data()), count * sizeof(T));
}

// Assemble additional air-spaced sheets from the original FBX panes.
// One source primitive can cover multiple windows and several orientations.
// Split at plane changes so each copy moves along its own world normal.
void glazing(std::span<const cosmic::Vertex> vertices, std::vector<uint32_t>& indices,
             std::vector<cosmic::MeshAsset>& meshes, std::vector<cosmic::MeshPrimitive>& primitives,
             const std::vector<cosmic::SceneMaterial>& materials, std::vector<Instance>& nodes,
             std::vector<uint32_t>& bindings, unsigned layers, float spacing) {
    if (layers < 1 || layers > 3) throw std::invalid_argument("Window glazing requires one to three layers");
    if (layers == 1) return;
    struct Plane {
        glm::vec3 normal;
        float offset;
        std::vector<uint32_t> corners;
    };
    const size_t count = nodes.size();
    for (size_t i = 0; i < count; ++i) {
        const auto node = nodes[i];
        const auto mesh = meshes.at(node.mesh);
        for (uint32_t j = 0; j < mesh.primitiveCount; ++j) {
            uint32_t material = bindings.at(size_t(node.firstBinding)+j);
            if (!materials.at(material).pane) continue;
            const auto part = primitives.at(size_t(mesh.firstPrimitive)+j);
            const auto range = part.range;
            std::vector<Plane> planes;
            auto point = [&](uint32_t v) {
                if (v >= vertices.size()) throw std::runtime_error("Invalid window vertex");
                return glm::vec3(node.world*glm::vec4(vertices[v].position,1));
            };
            for (uint32_t k = 0; k < range.indexCount; k += 3) {
                const auto t = size_t(range.firstIndex)+k;
                uint32_t v[]{indices.at(t),indices.at(t+1),indices.at(t+2)};
                auto a = point(v[0]), b = point(v[1]), c = point(v[2]);
                auto n = glm::cross(b-a,c-a);
                if (glm::dot(n,n) < 1e-18f) continue;
                n = glm::normalize(n);
                auto plane = std::ranges::find_if(planes,[&](const Plane& item) {
                    return glm::dot(item.normal,n) > 0.99999f &&
                           std::abs(glm::dot(item.normal,a)-item.offset) < 0.0002f;
                });
                if (plane == planes.end()) {
                    planes.push_back({n,glm::dot(n,a),{}});
                    plane = std::prev(planes.end());
                }
                plane->corners.insert(plane->corners.end(),std::begin(v),std::end(v));
            }
            for (const auto& plane : planes) {
                cosmic::Bounds bounds{glm::vec3(1e30f),glm::vec3(-1e30f)};
                for (uint32_t vertex : plane.corners) {
                    bounds.lower = glm::min(bounds.lower,vertices[vertex].position);
                    bounds.upper = glm::max(bounds.upper,vertices[vertex].position);
                }
                uint32_t shape = uint32_t(meshes.size());
                meshes.push_back({bounds,shape,uint32_t(primitives.size()),1,mesh.uvChannels});
                primitives.push_back({{uint32_t(indices.size()),uint32_t(plane.corners.size())},bounds,0});
                indices.insert(indices.end(),plane.corners.begin(),plane.corners.end());
                for (unsigned layer = 1; layer < layers; ++layer) {
                    Instance copy{};
                    copy.world = node.world;
                    copy.world[3] -= glm::vec4(plane.normal*(spacing*float(layer)),0);
                    copy.mesh = shape;
                    copy.firstBinding = uint32_t(bindings.size());
                    copy.sourceId = uint32_t(nodes.size());
                    const auto name = std::string("Glazing_")+std::to_string(copy.sourceId);
                    std::copy(name.begin(),name.end(),copy.name.begin());
                    bindings.push_back(material);
                    nodes.push_back(copy);
                }
            }
        }
    }
}
struct ExtraMaps {
    std::vector<uint8_t> paint, surface;
};

// Match by content, not by layer index. A single archive serves all
// combinations of banners, canopy, ivy and citrus in the sample.
struct EncodedMaps {
    struct Layer {
        std::optional<uint32_t> disk;
        std::vector<uint8_t> paint, surface, opacity;
    };
    TextureBlocks archive;
    std::vector<Layer> layers;
};

void bindBlocks(cosmic::TextureSource& source, const fs::path& path, const TextureTail& tail,
                const ExtraMaps& extra) {
    auto data = std::make_shared<EncodedMaps>();
    data->archive = TextureBlocks::load(path.parent_path() / "Sponza.cbc7",colorSize,surfaceSize);
    const auto count = tail.records.size()+extra.paint.size()/colorBytes;
    data->layers.resize(count);
    for (size_t i = 0; i < count; ++i) {
        auto& layer = data->layers[i];
        if (i < tail.records.size()) {
            const auto& r = tail.records[i];
            layer.disk = data->archive.find({r.baseHash,r.mapHash});
            if (!layer.disk) throw std::runtime_error("Stale BC7 archive. Rebuild SponzaBlocks.");
            continue;
        }
        const auto j = i-tail.records.size();
        const auto color = std::span(extra.paint).subspan(j*colorBytes,colorBytes);
        const auto maps = std::span(extra.surface).subspan(j*surfaceBytes,surfaceBytes);
        layer.disk = data->archive.find({cosmic::mips::fingerprint(color),cosmic::mips::fingerprint(maps)});
        if (!layer.disk) {
#ifdef COSMIC_COOK_BC7
            // A non-default optical thickness changes a procedural leaf map.
            // Cook it once during loading, outside the frame loop.
            cosmic::bake::BlockEncoder encoder(8);
            layer.paint = encoder.encode(color,colorSize,true);
            layer.surface = encoder.encode(maps,surfaceSize,false);
            std::cout << "BC7 custom procedural layer " << i << '\n';
#else
            throw std::runtime_error("Unbaked procedural BC7 layer. Build with COSMIC_COOK_BC7=ON or use RGBA8.");
#endif
        }
    }
    for (const auto i : source.pinned) {
        auto& alpha = data->layers.at(i).opacity;
        std::vector<uint8_t> raw(colorBytes), maps(surfaceBytes);
        source.read(i,raw,maps);
        alpha.resize(colorBytes/4);
        for (size_t j = 0; j < alpha.size(); ++j) alpha[j] = raw[4*j+3];
    }
    source.encoding = cosmic::TextureEncoding::BC7;
    auto reader = [data](TextureBlocks::Range part) {
        return [data,part](uint32_t i, std::span<uint8_t> color, std::span<uint8_t> maps) {
            const auto& layer = data->layers.at(i);
            if (layer.disk) {
                data->archive.read(*layer.disk,color,maps,part);
                return;
            }
            auto extract = [part](std::span<const uint8_t> chain, std::span<uint8_t> out, uint32_t side) {
                const auto base = size_t(cosmic::bc7::levelBytes(side));
                if (part == TextureBlocks::Range::Base) chain = chain.first(base);
                if (part == TextureBlocks::Range::Mips) chain = chain.subspan(base);
                if (chain.size() != out.size()) throw std::invalid_argument("Invalid procedural BC7 transfer");
                std::ranges::copy(chain,out.begin());
            };
            extract(layer.paint,color,colorSize);
            extract(layer.surface,maps,surfaceSize);
        };
    };
    source.read = reader(TextureBlocks::Range::All);
    if (data->archive.splitReads()) {
        source.readHalf = reader(TextureBlocks::Range::Mips);
        source.readBase = reader(TextureBlocks::Range::Base);
    }
    source.readCoverage = [data](uint32_t i, std::span<uint8_t> alpha) {
        const auto& opacity = data->layers.at(i).opacity;
        if (opacity.size() != alpha.size()) throw std::invalid_argument("Invalid cutout coverage extent");
        std::ranges::copy(opacity,alpha.begin());
    };
}

std::shared_ptr<const cosmic::TextureSource> textureSource(
    const fs::path& path, const Header& header, TextureTail tail, std::span<const cosmic::SceneMaterial> materials,
    uint32_t budgetMiB, uint32_t uploadKiB, bool bc7, uint32_t halfMiB,
    std::vector<uint8_t>& paint, std::vector<uint8_t>& surface) {
    auto extra = std::make_shared<ExtraMaps>();
    extra->paint = std::move(paint);
    extra->surface = std::move(surface);
    paint = std::move(tail.paint);
    surface = std::move(tail.maps);
    const auto count = extra->paint.size()/colorBytes;
    auto append = [count](auto& dst, const auto& src, unsigned side, unsigned low, bool srgb) {
        const auto first = dst.size();
        const auto stride = size_t(cosmic::mips::rgbaBytes(side));
        const auto step = size_t(cosmic::mips::rgbaBytes(low));
        if (src.size() != count*stride) throw std::invalid_argument("Incomplete procedural material array");
        dst.resize(first+count*step);
        for (size_t i = 0; i < count; ++i)
            cosmic::mips::reduce(std::span(src).subspan(i*stride,stride),side,
                                 std::span(dst).subspan(first+i*step,step),low,srgb);
    };
    append(paint,extra->paint,colorSize,TextureTail::baseSide,true);
    append(surface,extra->surface,surfaceSize,TextureTail::mapSide,false);
    auto source = std::make_shared<cosmic::TextureSource>();
    source->colorSide = colorSize;
    source->surfaceSide = surfaceSize;
    source->budgetBytes = uint64_t(budgetMiB)<<20;
    source->halfBudgetBytes = uint64_t(halfMiB)<<20;
    source->bytesPerFrame = uploadKiB<<10;
    for (const auto& m : materials) {
        if (m.alphaCutoff <= 0) continue;
        const auto layer = uint32_t(m.parameters.x);
        if (!std::ranges::contains(source->pinned,layer)) source->pinned.push_back(layer);
    }
    source->read = [path,header,extra,records=tail.records]
        (uint32_t layer, std::span<uint8_t> base, std::span<uint8_t> maps) {
        if (layer < header.materials) {
            TextureTail::read(path,header,layer,records.at(layer),base,maps);
            return;
        }
        const auto i = size_t(layer-header.materials);
        if (i >= extra->paint.size()/colorBytes || base.size() != colorBytes || maps.size() != surfaceBytes)
            throw std::invalid_argument("Invalid procedural texture stream");
        std::copy_n(extra->paint.data()+i*colorBytes,colorBytes,base.data());
        std::copy_n(extra->surface.data()+i*surfaceBytes,surfaceBytes,maps.data());
    };
    if (bc7) bindBlocks(*source,path,tail,*extra);
    return source;
}
} // namespace

Sponza::Sponza(sponza::Fabric fabric, float transmission, bool meshLamps, cosmic::ThinPane pane,
               uint32_t layers, float decalOpacity, sponza::GardenOptions garden, bool wind,
               uint32_t budgetMiB, uint32_t uploadKiB, bool bc7, uint32_t halfMiB) {
    if (halfMiB && halfMiB >= budgetMiB) throw std::invalid_argument("Invalid mip-1 texture budget");
    if (bc7 && !budgetMiB) throw std::invalid_argument("BC7 needs a texture budget");
    if (!(decalOpacity >= 0 && decalOpacity <= 1)) throw std::invalid_argument("Invalid decal opacity");
    const auto path = findCache();
    const auto skyPath = path.parent_path() / "Kloppenheim.cibl";
    sky = cosmic::Environment::load(skyPath);

    std::ifstream file(path, std::ios::binary);
    file.exceptions(std::ios::failbit | std::ios::badbit);
    Header header;
    file.read(reinterpret_cast<char*>(&header), sizeof(header));
    if (header.magic != signature || !header.materials || header.materials > 256 ||
        !header.meshes || !header.instances || !header.vertices || !header.indices ||
        fileSize(header) != fs::file_size(path))
        throw std::runtime_error("Stale or corrupt Sponza cache. Rebuild SponzaAssets.");

    std::vector<Surface> surfaces;
    std::vector<cosmic::MeshAsset> meshes;
    std::vector<Instance> nodes;
    std::vector<uint32_t> bindings;
    read(file, surfaces, header.materials);
    read(file, meshes, header.meshes);
    read(file, primitives, header.primitives);
    read(file, nodes, header.instances);
    read(file, bindings, header.bindings);
    for (const auto& p : primitives) {
        if (p.range.firstIndex > header.indices || p.range.indexCount > header.indices - p.range.firstIndex)
            throw std::runtime_error("Invalid primitive range in Sponza cache");
    }
    atlas = cosmic::SurfaceAtlas::load(path.parent_path() / "Sponza.ccards", primitives);
    std::vector<cosmic::SceneMaterial> table;
    for (size_t i = 0; i < surfaces.size(); ++i) {
        const auto kind = surfaces[i];
        if (kind > Surface::decal) throw std::runtime_error("Invalid Sponza surface type");
        const auto layer = uint32_t(i);
        if (kind == Surface::glass) table.push_back(cosmic::standard::glass(layer,pane));
        else if (kind == Surface::decal) table.push_back(cosmic::standard::decal(layer,decalOpacity));
        else if (kind == Surface::opaque) table.push_back(cosmic::standard::opaque(layer));
        else if (meshLamps) table.push_back(cosmic::standard::meshEmitter(layer));
        // Legacy baked glass used a separate spherical light. Keep the
        // original visible bulb color and luminance in the sample.
        else table.push_back(cosmic::standard::unlit(layer,13000.f*glm::vec3(1.63f,.88f,.32f)));
    }
    read(file, vertices, header.vertices);
    read(file, indices, header.indices);
    const bool textiles = fabric != sponza::Fabric::Off;
    const bool plants = garden.selection != sponza::Garden::Off;
    const size_t extraLayers = (plants ? 2 : 0) + (fabric == sponza::Fabric::Both ? 2 : int(textiles));
    TextureTail tail;
    std::vector<uint64_t> metal;
    if (budgetMiB) {
        tail = TextureTail::load(path,header);
        for (const auto& record : tail.records) metal.push_back(record.metal);
        color.reserve(extraLayers*colorBytes);
        surface.reserve(extraLayers*surfaceBytes);
    } else {
        color.reserve((header.materials+extraLayers)*colorBytes);
        surface.reserve((header.materials+extraLayers)*surfaceBytes);
        read(file,color,header.materials*colorBytes);
        read(file,surface,header.materials*surfaceBytes);
    }
    baseVertices = vertices.size();
    baseIndices = indices.size();
    basePrimitives = primitives.size();
    sponza::PlantBindings animation;
    if (textiles || plants) {
        sponza::DecorationScene decoration{vertices,indices,color,surface,meshes,primitives,table,nodes,bindings,
                                            budgetMiB ? header.materials : 0u,metal};
        sponza::addTextiles(decoration,fabric,transmission,wind ? &panels : nullptr);
        sponza::plantGarden(decoration,garden,wind ? &animation : nullptr);
        std::vector<cosmic::SurfaceAtlas::Request> charts;
        for (const auto& primitive : std::span(primitives).subspan(basePrimitives))
            charts.push_back({primitive.range,32.f});
        atlas.append(vertices,indices,charts);
    }
    // Glass sheets belong to ray traversal and sorted raster overlays.
    // They never allocate diffuse atlas pages.
    glazing(vertices,indices,meshes,primitives,table,nodes,bindings,layers,pane.thickness+0.012f);
    // Validate node spans before transferring ownership of mesh metadata.
    std::vector<uint32_t> counts;
    for (const auto& mesh : meshes) counts.push_back(mesh.primitiveCount);
    for (const auto& node : nodes) {
        if (node.mesh >= counts.size() || node.firstBinding > bindings.size() ||
            counts[node.mesh] > bindings.size() - node.firstBinding || node.name.back() != 0)
            throw std::runtime_error("Invalid instance in Sponza cache");
        // Use the source node's bindings, independent of material table order.
        // Paving on the galleries shares the same stone. The surface shader
        // restricts water to upward-facing polygons with this material.
        if (std::string_view(node.name.data()) == "floor_1stfloor_01") {
            for (auto index : std::span(bindings).subspan(node.firstBinding, counts[node.mesh])) {
                if (index >= surfaces.size()) throw std::runtime_error("Invalid Sponza floor binding");
                if (surfaces[index] == Surface::opaque)
                    table[index] = cosmic::standard::opaque(index,{.wettable = 1});
            }
        }
    }
    const auto meshCount = meshes.size();
    if (!panels.empty() || !animation.rigs.empty()) {
        std::vector<uint32_t> parts;
        for (const auto& panel : panels) parts.push_back(panel.primitive);
        std::vector<cosmic::SkinBinding> skins;
        animation.append(parts,skins);
        deformation = std::make_shared<cosmic::DeformationLayout>(vertices,indices,primitives,parts,skins);
        plantRigs = std::move(animation.rigs);
    }
    if (budgetMiB)
        textures = textureSource(path,header,std::move(tail),table,budgetMiB,uploadKiB,bc7,halfMiB,color,surface);
    scene = std::make_unique<cosmic::RenderScene>(std::move(meshes),primitives,std::move(table),deformation);
    for (const auto& node : nodes) {
        const auto slots = std::span(bindings).subspan(node.firstBinding, counts[node.mesh]);
        const auto handle = scene->add(node.mesh, node.world, slots);
        if (!instances.emplace(node.name.data(), handle).second)
            throw std::runtime_error("Duplicate Sponza node name");
    }

    // The light sampler combines all emitting sections on an instance.
    std::vector<uint64_t> lightTriangles(scene->records().size());
    uint64_t triangles = 0;
    for (const auto& draw : scene->draws()) {
        triangles += draw.mesh.indexCount / 3;
        if (draw.emissive) {
            emitters.add(draw.primitiveIndex,draw.mesh,vertices,indices);
            lightTriangles[draw.instanceSlot] += draw.mesh.indexCount / 3;
        }
    }
    angularEmitters = std::ranges::any_of(lightTriangles,[](uint64_t count) {
        return count && count <= cosmic::Geometry::angularTriangleLimit;
    });
    std::cout << "Sponza: " << std::quoted(cosmic::pathToUtf8(path)) << " | " << triangles << " triangles | "
              << meshCount << " meshes | " << nodes.size() << " instances | "
              << scene->draws().size() << " draws | " << scene->materials().size() << " materials\n";
}

cosmic::Geometry Sponza::geometry(const cosmic::RenderScene& world) const {
    cosmic::Geometry result{vertices, indices, {textures ? TextureTail::baseSide : colorSize, color},
            {textures ? TextureTail::mapSide : surfaceSize, surface}, &sky, &atlas, [this] {
        auto tree = cosmic::TriangleHierarchy::load(findCache().parent_path() / "Sponza.cbvh",
            std::span(vertices).first(baseVertices),std::span(indices).first(baseIndices));
        const auto additions = std::span(primitives).subspan(basePrimitives);
        if (!additions.empty()) tree.append(vertices,indices,additions);
        return tree;
    }};
    result.deformation=deformation;
    result.textures=textures;
    result.configureMaterials(world.materials());
    result.angularEmitters = angularEmitters;
    result.rayPrimitives = primitives;
    return result;
}

std::vector<cosmic::PointLight> Sponza::lamps(cosmic::RenderScene& world) {
    // The bulb and its glass share a node. Use the center of their union.
    std::vector<cosmic::Bounds> bounds(world.records().size(), {glm::vec3(1e30f), glm::vec3(-1e30f)});
    for (const auto& draw : world.draws()) {
        if (world.materials()[draw.materialIndex].parameters.y != float(Surface::unlit)) continue;
        auto& dst = bounds[draw.instanceSlot];
        const auto& box = world.primitive(draw.primitiveIndex).bounds;
        dst.lower = glm::min(dst.lower, box.lower);
        dst.upper = glm::max(dst.upper, box.upper);
    }
    std::vector<cosmic::PointLight> result;
    for (size_t i = 0; i < bounds.size(); ++i) {
        const auto& box = bounds[i];
        if (box.lower.x > box.upper.x) continue;
        const auto center = world.records()[i].world * glm::vec4((box.lower + box.upper) * 0.5f, 1);
        // Smoothly truncate only after the light has traveled across the courtyard.
        result.push_back({glm::vec3(center), 18.0f, glm::vec3(1.63f, 0.88f, 0.32f) * 450.f, 0.09f});
    }
    return result;
}

FlyCamera FlyCamera::preset(int number) {
    switch (number) {
    case 1: return {};
    case 2: return {{-5.8f, 6.85f, 2.45f}, -2.76f, -0.29f};
    case 3: return {{4.9f, 1.65f, -4.7f}, 0.34f, 0.10f};
    default: throw std::invalid_argument("Sponza view must be 1, 2 or 3");
    }
}

glm::vec3 FlyCamera::direction() const {
    return {-std::cos(yaw) * std::cos(pitch), std::sin(pitch), std::sin(yaw) * std::cos(pitch)};
}

cosmic::View FlyCamera::view(float time) const {
    return {eye, eye + direction(), glm::radians(fov), time};
}

void FlyCamera::move(float dt, glm::vec3 local, bool sprint) {
    const auto forward = direction();
    const glm::vec3 up{0, 1, 0};
    const auto right = glm::normalize(glm::cross(forward, up));
    const auto motion = forward * local.z + right * local.x + up * local.y;
    if (glm::dot(motion, motion) > 0.0001f)
        eye += glm::normalize(motion) * speed * (sprint ? 3.f : 1.f) * dt;
}
