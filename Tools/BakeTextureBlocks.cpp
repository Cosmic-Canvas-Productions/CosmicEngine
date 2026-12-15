#include "BlockEncoder.hpp"
#include <Assets/TextureBlocks.hpp>
#include <Assets/TextureTail.hpp>
#include <DecorationMaps.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <thread>

int main(int argc, char** argv) {
    using namespace cosmic;
    using namespace cosmic::cache;
    try {
        if (argc != 3) throw std::invalid_argument("Expected the scene and BC7 archive paths");
        const auto start = std::chrono::steady_clock::now();
        const std::filesystem::path scene(argv[1]);
        std::ifstream input(scene,std::ios::binary);
        input.exceptions(std::ios::badbit | std::ios::failbit);
        Header header{};
        input.read(reinterpret_cast<char*>(&header),sizeof(header));
        const auto tail = TextureTail::load(scene,header);
        const auto count = header.materials+4;
        bake::BlockEncoder encoder(std::clamp(std::thread::hardware_concurrency(),1u,16u));
        TextureBlocks::bake(argv[2],colorSize,surfaceSize,count,[&](uint32_t layer) {
            std::vector<uint8_t> color, surface;
            if (layer < header.materials) {
                color.resize(colorBytes);
                surface.resize(surfaceBytes);
                TextureTail::read(scene,header,layer,tail.records.at(layer),color,surface);
            } else if (layer < header.materials+2) {
                sponza::appendTextileMaps(color,surface,layer == header.materials+1);
            } else {
                sponza::garden::appendPlantMaps(color,surface,layer == header.materials+3,1.f);
            }
            TextureBlocks::Pair pair;
            pair.source = {mips::fingerprint(color),mips::fingerprint(surface)};
            pair.color = encoder.encode(color,colorSize,true);
            pair.surface = encoder.encode(surface,surfaceSize,false);
            std::cout << "BC7 pair " << layer+1 << " of " << count << std::endl;
            return pair;
        });
        const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
        std::cout << "Wrote " << std::filesystem::file_size(argv[2])/1048576.0 << " MiB of BC7 chains in "
                  << elapsed << " seconds\n";
    } catch (const std::exception& e) {
        std::cerr << "BC7 bake failed: " << e.what() << '\n';
        return 1;
    }
}
