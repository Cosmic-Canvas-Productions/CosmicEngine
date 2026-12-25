#include <Assets/SceneCache.hpp>
#include <SDL3/SDL.h>
#include <ufbx.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <memory>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;
using namespace cosmic;
using namespace cosmic::cache;

namespace {
using Bytes = std::vector<uint8_t>;
struct Material {
    fs::path color, normal, roughness, metallic, mask;
    Surface type{};
};

std::runtime_error importError(const ufbx_error& error) {
    char message[2048]{};
    ufbx_format_error(message, sizeof(message), &error);
    return std::runtime_error(message);
}

Material readMaterial(const ufbx_material& src, const fs::path& textures) {
    Material mat;
    const std::string_view name = src.name.data;
    if (name == "glass") mat.type = Surface::glass;
    if (name == "lamp_glass_01" || name == "light_bulb") mat.type = Surface::unlit;
    if (name == "dirt_decal") mat.type = Surface::decal;
    for (const auto& map : src.textures) {
        const std::string_view property = map.material_prop.data;
        std::string relative = map.texture->relative_filename.data;
        std::replace(relative.begin(), relative.end(), '\\', '/');
        const auto file = textures / fs::path(relative).filename();
        if (property.ends_with("|base_color_map")) mat.color = file;
        if (property.ends_with("|normalCamera")) mat.normal = file;
        if (property.ends_with("|roughness_map")) mat.roughness = file;
        if (property.ends_with("|metalness_map")) mat.metallic = file;
        if (property.ends_with("|cutout_map")) mat.mask = file;
    }
    if (mat.type == Surface::opaque && (mat.color.empty() || mat.normal.empty() ||
        mat.roughness.empty() || mat.metallic.empty()))
        throw std::runtime_error("Incomplete Sponza material " + std::string(name));
    return mat;
}

glm::vec3 toFloat(ufbx_vec3 v) {
    return {float(v.x), float(v.y), float(v.z)};
}

Bounds emptyBounds() {
    constexpr float max = std::numeric_limits<float>::max();
    return {glm::vec3(max), glm::vec3(-max)};
}

void includePoint(Bounds& bounds, glm::vec3 point) {
    bounds.lower = glm::min(bounds.lower, point);
    bounds.upper = glm::max(bounds.upper, point);
}

uint32_t checkedCount(size_t count) {
    if (count > UINT32_MAX) throw std::runtime_error("Scene exceeds 32-bit cache limits");
    return static_cast<uint32_t>(count);
}

struct GeometryCache {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<MeshAsset> meshes;
    std::vector<MeshPrimitive> primitives;
    std::vector<Instance> instances;
    std::vector<uint32_t> bindings;

    uint32_t appendMesh(const ufbx_mesh& mesh) {
        if (!mesh.vertex_uv.exists || !mesh.vertex_normal.exists || mesh.uv_sets.count > 2)
            throw std::runtime_error("Expected normals and one or two UV sets on Sponza geometry");
        const auto uv = [](const ufbx_vertex_vec2& channel, size_t i) {
            const auto v = ufbx_get_vertex_vec2(&channel, i);
            return glm::vec2{float(v.x), 1.f - float(v.y)};
        };

        // Deduplicate complete local-space corners so seams in either UV set survive.
        std::vector<Vertex> corners(mesh.num_indices);
        for (size_t i = 0; i < mesh.num_indices; ++i) {
            corners[i] = {toFloat(ufbx_get_vertex_vec3(&mesh.vertex_position, i)),
                          toFloat(ufbx_get_vertex_vec3(&mesh.vertex_normal, i)),
                          uv(mesh.vertex_uv, i),
                          mesh.uv_sets.count > 1 ? uv(mesh.uv_sets[1].vertex_uv, i) : glm::vec2(0)};
        }
        std::vector<uint32_t> remap(corners.size());
        const ufbx_vertex_stream stream{corners.data(), corners.size(), sizeof(Vertex)};
        ufbx_error error{};
        const auto unique = ufbx_generate_indices(&stream, 1, remap.data(), remap.size(), nullptr, &error);
        if (!unique) throw importError(error);
        const auto first = checkedCount(vertices.size());
        checkedCount(vertices.size() + unique);
        vertices.insert(vertices.end(), corners.begin(), corners.begin() + unique);

        MeshAsset asset{emptyBounds(), mesh.typed_id, checkedCount(primitives.size()), 0,
                        checkedCount(mesh.uv_sets.count)};
        std::vector<uint32_t> triangles(mesh.max_face_triangles * 3);
        for (const auto& part : mesh.material_parts) {
            if (!part.num_triangles) continue;
            const auto start = checkedCount(indices.size());
            auto bounds = emptyBounds();
            for (auto face : part.face_indices) {
                const auto count = ufbx_triangulate_face(triangles.data(), triangles.size(), &mesh, mesh.faces[face]);
                for (size_t i = 0; i < size_t(count) * 3; ++i) {
                    const auto vertex = first + remap[triangles[i]];
                    indices.push_back(vertex);
                    includePoint(bounds, vertices[vertex].position);
                }
            }
            const auto count = checkedCount(indices.size()) - start;
            if (count != part.num_triangles * 3) throw std::runtime_error("Incomplete primitive");
            primitives.push_back({{start, count}, bounds, part.index});
            includePoint(asset.bounds, bounds.lower);
            includePoint(asset.bounds, bounds.upper);
            ++asset.primitiveCount;
        }
        if (!asset.primitiveCount) throw std::runtime_error("Empty FBX mesh");
        meshes.push_back(asset);
        return checkedCount(meshes.size() - 1);
    }

    void appendNode(const ufbx_node& node, uint32_t meshIndex) {
        Instance instance;
        instance.sourceId = node.typed_id;
        instance.mesh = meshIndex;
        instance.firstBinding = checkedCount(bindings.size());
        if (node.name.length >= instance.name.size()) throw std::runtime_error("FBX node name too long");
        std::copy_n(node.name.data, node.name.length, instance.name.begin());
        for (int i = 0; i < 4; ++i)
            instance.world[i] = glm::vec4(toFloat(node.geometry_to_world.cols[i]), i == 3 ? 1.f : 0.f);
        const auto& mesh = meshes[meshIndex];
        for (uint32_t i = 0; i < mesh.primitiveCount; ++i) {
            const auto slot = primitives[mesh.firstPrimitive + i].materialSlot;
            if (slot >= node.materials.count || !node.materials[slot])
                throw std::runtime_error("Missing FBX material");
            bindings.push_back(node.materials[slot]->typed_id);
        }
        instances.push_back(instance);
    }
};

Bytes readMap(const fs::path& file, int size) {
    using Image = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>;
    Image src(SDL_LoadPNG(file.string().c_str()), SDL_DestroySurface);
    if (!src) throw std::runtime_error(file.string() + " " + SDL_GetError());
    // Successive 2:1 reductions average the complete 4x4 footprint of a 1K map.
    while (src->w > size * 2 && src->h > size * 2) {
        src.reset(SDL_ScaleSurface(src.get(), src->w / 2, src->h / 2, SDL_SCALEMODE_LINEAR));
        if (!src) throw std::runtime_error(SDL_GetError());
    }
    Image scaled(SDL_ScaleSurface(src.get(), size, size, SDL_SCALEMODE_LINEAR), SDL_DestroySurface);
    if (!scaled) throw std::runtime_error(SDL_GetError());
    Image rgba(SDL_ConvertSurface(scaled.get(), SDL_PIXELFORMAT_RGBA32), SDL_DestroySurface);
    if (!rgba || rgba->pitch != size * 4) throw std::runtime_error("Failed RGBA conversion for " + file.string());
    const auto* p = static_cast<const uint8_t*>(rgba->pixels);
    return {p, p + size * size * 4};
}

struct Maps { Bytes color, surface; };
Maps pack(const Material& mat) {
    Maps maps;
    maps.color = mat.color.empty() ? Bytes(colorBytes, 255) : readMap(mat.color, colorSize);
    if (!mat.mask.empty()) {
        auto alpha = readMap(mat.mask, colorSize);
        for (size_t i = 0; i < colorBytes; i += 4) maps.color[i+3] = alpha[i];
    }
    if (mat.normal.empty()) {
        maps.surface.resize(surfaceBytes);
        for (size_t i = 0; i < surfaceBytes; i += 4) {
            maps.surface[i] = maps.surface[i+1] = 128;
            maps.surface[i+2] = 192;
        }
    } else {
        maps.surface = readMap(mat.normal, surfaceSize);
        auto rough = readMap(mat.roughness, surfaceSize);
        auto metal = readMap(mat.metallic, surfaceSize);
        for (size_t i = 0; i < surfaceBytes; i += 4) {
            // The 23 normal maps bound by this FBX encode green as
            // increasing image V. Standard materials use decreasing V.
            maps.surface[i+1] = uint8_t(255-maps.surface[i+1]);
            maps.surface[i+2] = rough[i];
            maps.surface[i+3] = metal[i];
        }
    }
    return maps;
}

template<class T> void write(std::ofstream& file, const std::vector<T>& data) {
    file.write(reinterpret_cast<const char*>(data.data()), data.size() * sizeof(T));
}

void convert(const fs::path& source, const fs::path& output) {
    ufbx_load_opts opts{};
    opts.target_axes = ufbx_axes_right_handed_y_up;
    opts.target_unit_meters = 1;
    opts.ignore_animation = true;
    opts.ignore_embedded = true;
    opts.generate_missing_normals = true;
    ufbx_error error{};
    std::unique_ptr<ufbx_scene, decltype(&ufbx_free_scene)> scene(
        ufbx_load_file(source.string().c_str(), &opts, &error), ufbx_free_scene);
    if (!scene) throw importError(error);

    GeometryCache geometry;
    std::vector<Material> materials;
    std::vector<Surface> surfacesByMaterial;
    for (auto* mat : scene->materials) {
        materials.push_back(readMaterial(*mat, source.parent_path() / "textures"));
        surfacesByMaterial.push_back(materials.back().type);
    }
    std::vector<uint32_t> meshLookup(scene->meshes.count, UINT32_MAX);
    uint64_t triangles = 0;
    for (auto* node : scene->nodes) {
        if (!node->mesh || !node->visible || std::string_view(node->name.data) == "master_material")
            continue; // Exclude the material swatches outside the palace.
        auto& mesh = meshLookup.at(node->mesh->typed_id);
        if (mesh == UINT32_MAX) mesh = geometry.appendMesh(*node->mesh);
        geometry.appendNode(*node, mesh);
        triangles += node->mesh->num_triangles;
    }
    scene.reset();

    Header header;
    header.vertices = checkedCount(geometry.vertices.size());
    header.indices = checkedCount(geometry.indices.size());
    header.materials = checkedCount(materials.size());
    header.meshes = checkedCount(geometry.meshes.size());
    header.primitives = checkedCount(geometry.primitives.size());
    header.instances = checkedCount(geometry.instances.size());
    header.bindings = checkedCount(geometry.bindings.size());
    if (!header.vertices || !header.indices) throw std::runtime_error("Empty FBX scene");
    std::cout << source.filename() << " -> " << header.vertices << " vertices, "
              << triangles << " triangles, " << header.materials << " materials, "
              << header.meshes << " meshes, " << header.primitives << " primitives, "
              << header.instances << " instances" << std::endl;
    const fs::path tmp = output.string() + ".tmp";
    std::ofstream file(tmp, std::ios::binary);
    file.exceptions(std::ios::failbit | std::ios::badbit);
    file.write(reinterpret_cast<const char*>(&header), sizeof(header));
    write(file, surfacesByMaterial);
    write(file, geometry.meshes);
    write(file, geometry.primitives);
    write(file, geometry.instances);
    write(file, geometry.bindings);
    write(file, geometry.vertices);
    write(file, geometry.indices);

    const std::streamoff pixels = file.tellp();
    const auto surfaces = pixels + header.materials * colorBytes;
    // Keep decode parallelism bounded even on high-core-count machines.
    for (size_t start = 0; start < materials.size(); start += 4) {
        std::vector<std::future<Maps>> tasks;
        for (size_t i = start; i < std::min(start + 4, materials.size()); ++i)
            tasks.push_back(std::async(std::launch::async, pack, std::cref(materials[i])));
        for (size_t j = 0; j < tasks.size(); ++j) {
            auto maps = tasks[j].get();
            file.seekp(pixels + (start + j) * colorBytes);
            write(file, maps.color);
            file.seekp(surfaces + (start + j) * surfaceBytes);
            write(file, maps.surface);
        }
        std::cout << "Packed " << start + tasks.size() << "/" << materials.size() << " materials" << std::endl;
    }
    file.close();
    if (fs::file_size(tmp) != fileSize(header)) throw std::runtime_error("Incomplete Sponza cache");
    fs::rename(tmp, output);
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 3) throw std::runtime_error("Usage: ImportSponza source.fbx output.cscene");
        convert(argv[1], argv[2]);
    } catch (const std::exception& e) {
        std::cerr << "Sponza import failed: " << e.what() << '\n';
        return 1;
    }
}
