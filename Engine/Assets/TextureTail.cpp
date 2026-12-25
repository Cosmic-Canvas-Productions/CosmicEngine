#include "TextureTail.hpp"

#include <algorithm>
#include <fstream>
#include <stdexcept>

namespace cosmic::cache {
namespace {
constexpr std::array<char,8> tailSignature{'C','T','A','I','L',2,0,0};
struct TailHeader {
    std::array<char,8> magic = tailSignature;
    uint32_t count{}, color = TextureTail::baseSide, maps = TextureTail::mapSide, reserved{};
    uint64_t sourceBytes{}, recordHash{}, paintHash{}, mapHash{};
};
static_assert(sizeof(TailHeader) == 56 && sizeof(TextureTail::Record) == 24);
constexpr size_t baseBytes = size_t(TextureTail::baseSide)*TextureTail::baseSide*4;
constexpr size_t mapBytes = size_t(TextureTail::mapSide)*TextureTail::mapSide*4;

uint64_t recordHash(const std::vector<TextureTail::Record>& entries) {
    return mips::fingerprint({reinterpret_cast<const uint8_t*>(entries.data()),entries.size()*sizeof(entries[0])});
}

void checkScene(const Header& h, const std::filesystem::path& path) {
    // Keep the resident mip allocation bounded for the same 8 GiB
    // cache input accepted by the converter, including 64-bit offsets.
    if (h.magic != signature || !h.materials || h.materials > maxMaterialSources ||
        fileSize(h) > (8ull<<30) || fileSize(h) != std::filesystem::file_size(path))
        throw std::invalid_argument("Invalid scene for material streaming");
}

void readLayer(std::ifstream& file, const Header& h, uint32_t layer,
               std::span<uint8_t> color, std::span<uint8_t> surface) {
    if (layer >= h.materials || color.size() != colorBytes || surface.size() != surfaceBytes)
        throw std::invalid_argument("Invalid material streaming request");
    const auto maps = fileSize(h) - h.materials*surfaceBytes;
    const auto paint = maps - h.materials*colorBytes;
    file.seekg(std::streamoff(paint + layer*colorBytes));
    file.read(reinterpret_cast<char*>(color.data()),colorBytes);
    file.seekg(std::streamoff(maps + layer*surfaceBytes));
    file.read(reinterpret_cast<char*>(surface.data()),surfaceBytes);
}
}

void TextureTail::bake(const std::filesystem::path& scene, const std::filesystem::path& output) {
    std::ifstream input(scene,std::ios::binary);
    input.exceptions(std::ios::badbit | std::ios::failbit);
    Header h{};
    input.read(reinterpret_cast<char*>(&h),sizeof(h));
    checkScene(h,scene);
    TextureTail tail;
    tail.paint.resize(baseBytes*h.materials);
    tail.maps.resize(mapBytes*h.materials);
    std::vector<uint8_t> color(colorBytes), surface(surfaceBytes);
    for (uint32_t i = 0; i < h.materials; ++i) {
        readLayer(input,h,i,color,surface);
        mips::reduce(color,colorSize,std::span(tail.paint).subspan(i*baseBytes,baseBytes),baseSide,true);
        mips::reduce(surface,surfaceSize,std::span(tail.maps).subspan(i*mapBytes,mapBytes),mapSide,false);
        // Keep the decorative metal selection independent of residency.
        uint64_t weight = 0;
        for (size_t j = 3; j < surfaceBytes; j += 4*23) weight += surface[j];
        tail.records.push_back({mips::fingerprint(color),mips::fingerprint(surface),weight});
    }
    TailHeader header;
    header.count = h.materials;
    header.sourceBytes = fileSize(h);
    header.recordHash = recordHash(tail.records);
    header.paintHash = mips::fingerprint(tail.paint);
    header.mapHash = mips::fingerprint(tail.maps);
    std::ofstream out(output,std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.write(reinterpret_cast<const char*>(&header),sizeof(header));
    out.write(reinterpret_cast<const char*>(tail.records.data()),h.materials*sizeof(Record));
    out.write(reinterpret_cast<const char*>(tail.paint.data()),tail.paint.size());
    out.write(reinterpret_cast<const char*>(tail.maps.data()),tail.maps.size());
    out.close();
}

TextureTail TextureTail::load(const std::filesystem::path& scene, const Header& h) {
    checkScene(h,scene);
    auto path = scene;
    path.replace_extension(".ctail");
    std::ifstream file(path,std::ios::binary);
    TailHeader header{};
    if (!file.read(reinterpret_cast<char*>(&header),sizeof(header)) || header.magic != tailSignature ||
        header.color != baseSide || header.maps != mapSide || header.count != h.materials ||
        header.sourceBytes != fileSize(h) ||
        std::filesystem::file_size(path) != sizeof(header)+h.materials*(baseBytes+mapBytes+sizeof(Record)))
        throw std::invalid_argument("Missing or stale texture tail. Rebuild the scene archive and its .ctail file.");
    file.exceptions(std::ios::badbit | std::ios::failbit);
    TextureTail data;
    data.records.resize(h.materials);
    data.paint.resize(h.materials*baseBytes);
    data.maps.resize(h.materials*mapBytes);
    file.read(reinterpret_cast<char*>(data.records.data()),h.materials*sizeof(Record));
    file.read(reinterpret_cast<char*>(data.paint.data()),data.paint.size());
    file.read(reinterpret_cast<char*>(data.maps.data()),data.maps.size());
    if (recordHash(data.records) != header.recordHash || mips::fingerprint(data.paint) != header.paintHash ||
        mips::fingerprint(data.maps) != header.mapHash)
        throw std::invalid_argument("Damaged texture tail. Rebuild the scene archive and its .ctail file.");
    return data;
}

void TextureTail::read(const std::filesystem::path& scene, const Header& header, uint32_t layer, Record expected,
                       std::span<uint8_t> color, std::span<uint8_t> surface) {
    std::ifstream file(scene,std::ios::binary);
    file.exceptions(std::ios::badbit | std::ios::failbit);
    readLayer(file,header,layer,color,surface);
    if (mips::fingerprint(color) != expected.baseHash || mips::fingerprint(surface) != expected.mapHash)
        throw std::invalid_argument("Streamed layer does not match the resident texture tail");
}

} // namespace cosmic::cache
