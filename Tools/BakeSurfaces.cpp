#include <Assets/SceneCache.hpp>
#include <Assets/SurfaceAtlas.hpp>
#include <Assets/TriangleHierarchy.hpp>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>

using namespace cosmic;
namespace fs = std::filesystem;
namespace {
template<class T> std::vector<T> load(std::ifstream& file, size_t count) {
    std::vector<T> data(count);
    file.read(reinterpret_cast<char*>(data.data()), count * sizeof(T));
    return data;
}

void bake(const fs::path& input, const fs::path& output, const fs::path& hierarchy) {
    const auto start = std::chrono::steady_clock::now();
    std::ifstream file(input, std::ios::binary);
    file.exceptions(std::ios::badbit | std::ios::failbit);
    cache::Header header{};
    file.read(reinterpret_cast<char*>(&header), sizeof(header));
    if (header.magic != cache::signature || cache::fileSize(header) != fs::file_size(input))
        throw std::invalid_argument("Invalid scene cache");
    file.seekg(header.materials * sizeof(cache::Surface), std::ios::cur);
    const auto meshes = load<MeshAsset>(file, header.meshes);
    const auto primitives = load<MeshPrimitive>(file, header.primitives);
    const auto nodes = load<cache::Instance>(file, header.instances);
    file.seekg(header.bindings * sizeof(uint32_t), std::ios::cur);
    const auto vertices = load<Vertex>(file, header.vertices);
    const auto indices = load<uint32_t>(file, header.indices);

    // Reuse a single mesh-local parameterization across all instances.
    // Allocate for the largest axis of the largest instance at import.
    std::vector<SurfaceAtlas::Request> requests(primitives.size());
    constexpr float texelsPerMeter = 12.f;
    for (const auto& node : nodes) {
        const auto& mesh = meshes.at(node.mesh);
        float scale = 0;
        for (int i = 0; i < 3; ++i) scale = std::max(scale, glm::length(glm::vec3(node.world[i])));
        for (uint32_t slot = 0; slot < mesh.primitiveCount; ++slot) {
            const auto index = mesh.firstPrimitive + slot;
            auto& target = requests.at(index);
            target.mesh = primitives.at(index).range;
            target.density = std::max(target.density, scale * texelsPerMeter);
        }
    }
    const auto cards = SurfaceAtlas::bake(vertices, indices, requests);
    cards.save(output);
    const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start);
    std::cout << "Surface atlas: " << cards.pages << " deep pages, " << cards.texels << " samples, "
              << (cards.words.size()*4.0/1048576) << " MiB at " << texelsPerMeter << " texels/m in "
              << elapsed.count() << " seconds\n";
    if (!hierarchy.empty()) {
        const auto begin = std::chrono::steady_clock::now();
        const auto bvh = TriangleHierarchy::build(vertices,indices,primitives);
        const auto duration = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin);
        bvh.validate(vertices,indices);
        bvh.save(hierarchy);
        std::cout << "Triangle hierarchy: " << bvh.roots.size() << " roots, " << bvh.nodes.size()
                  << " nodes, " << bvh.triangles.size() << " triangles, depth " << bvh.depth
                  << ", " << (double(fs::file_size(hierarchy)) / 1048576.0) << " MiB in "
                  << duration.count() << " seconds\n";
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 3 && argc != 4) throw std::invalid_argument("Usage: BakeSurfaces scene.cscene atlas.ccards [mesh.cbvh]");
        bake(argv[1], argv[2], argc == 4 ? fs::path(argv[3]) : fs::path{});
    } catch (const std::exception& e) {
        std::cerr << "Surface capture failed: " << e.what() << '\n';
        return 1;
    }
}
