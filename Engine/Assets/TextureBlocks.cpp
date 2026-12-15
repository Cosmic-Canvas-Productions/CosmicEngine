#include "TextureBlocks.hpp"
#include "BlockLayout.hpp"
#include "TextureMips.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <stdexcept>

namespace cosmic::cache {
namespace {
constexpr std::array<char,8> legacy{'C','B','C','7',1,0,0,0};
constexpr std::array<char,8> signature{'C','B','C','7',2,0,0,0};
struct Header {
    std::array<char,8> magic = signature;
    uint32_t color{}, surface{}, count{}, reserved{};
    uint64_t hash{};
};
static_assert(sizeof(Header) == 32);

constexpr uint32_t maxLayers = 65536;
template<typename T> uint64_t checksum(const std::vector<T>& records) {
    return mips::fingerprint({reinterpret_cast<const uint8_t*>(records.data()),records.size()*sizeof(T)});
}
uint64_t segmentHash(std::span<const uint8_t> color, std::span<const uint8_t> surface) {
    const std::array<uint64_t,2> parts{mips::fingerprint(color),mips::fingerprint(surface)};
    return mips::fingerprint({reinterpret_cast<const uint8_t*>(parts.data()),sizeof(parts)});
}
} // namespace

void TextureBlocks::bake(const std::filesystem::path& path, uint32_t colorSide, uint32_t surfaceSide,
                         uint32_t layers, const std::function<Pair(uint32_t)>& encode) {
    static_assert(sizeof(Record) == 32);
    if (!layers || layers > maxLayers || !encode) throw std::invalid_argument("Invalid BC7 layer request");
    const auto baseSize = bc7::chainBytes(colorSide), mapsSize = bc7::chainBytes(surfaceSide);
    const auto paint = size_t(bc7::levelBytes(colorSide)), maps = size_t(bc7::levelBytes(surfaceSide));
    std::vector<Record> entries(layers);
    Header header{signature,colorSide,surfaceSide,layers};
    std::ofstream out(path,std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.seekp(std::streamoff(sizeof(Header)+layers*sizeof(Record)));
    for (uint32_t i = 0; i < layers; ++i) {
        const auto data = encode(i);
        if (data.color.size() != baseSize || data.surface.size() != mapsSize)
            throw std::invalid_argument("Incomplete BC7 pair from encoder");
        const auto color = std::span(data.color), surface = std::span(data.surface);
        entries[i] = {data.source,segmentHash(color.first(paint),surface.first(maps)),
                                  segmentHash(color.subspan(paint),surface.subspan(maps))};
        out.write(reinterpret_cast<const char*>(data.color.data()),std::streamsize(baseSize));
        out.write(reinterpret_cast<const char*>(data.surface.data()),std::streamsize(mapsSize));
    }
    header.hash = checksum(entries);
    out.seekp(0);
    out.write(reinterpret_cast<const char*>(&header),sizeof(header));
    out.write(reinterpret_cast<const char*>(entries.data()),std::streamsize(layers*sizeof(Record)));
    out.close();
}

TextureBlocks TextureBlocks::load(const std::filesystem::path& path, uint32_t colorSide, uint32_t surfaceSide) {
    TextureBlocks result;
    result.path = std::filesystem::absolute(path);
    result.colorBytes = bc7::chainBytes(colorSide);
    result.surfaceBytes = bc7::chainBytes(surfaceSide);
    result.colorBase = bc7::levelBytes(colorSide);
    result.surfaceBase = bc7::levelBytes(surfaceSide);
    std::ifstream in(result.path,std::ios::binary);
    if (!in) throw std::runtime_error("Missing BC7 texture archive. Build the cooked texture target.");
    in.exceptions(std::ios::badbit | std::ios::failbit);
    Header h{};
    in.read(reinterpret_cast<char*>(&h),sizeof(h));
    result.split = h.magic == signature;
    if ((!result.split && h.magic != legacy) || h.reserved || h.color != colorSide || h.surface != surfaceSide ||
        !h.count || h.count > maxLayers ||
        std::filesystem::file_size(result.path) != sizeof(h)+h.count*(sizeof(Record)+result.colorBytes+result.surfaceBytes))
        throw std::runtime_error("Incorrect BC7 texture archive version, dimensions or length");
    result.records.resize(h.count);
    in.read(reinterpret_cast<char*>(result.records.data()),std::streamsize(h.count*sizeof(Record)));
    if (h.hash != checksum(result.records)) throw std::runtime_error("Corrupt BC7 texture index");
    return result;
}

std::optional<uint32_t> TextureBlocks::find(Key key) const {
    const auto it = std::ranges::find(records,key,&Record::source);
    if (it == records.end()) return std::nullopt;
    return uint32_t(it-records.begin());
}

void TextureBlocks::read(uint32_t index, std::span<uint8_t> color, std::span<uint8_t> surface,
                         Range range) const {
    if (index >= records.size() || (range != Range::All &&
        (!split || (range != Range::Base && range != Range::Mips))))
        throw std::invalid_argument("Invalid BC7 texture read or unavailable mip range");
    const auto skipColor = range == Range::Mips ? colorBase : 0;
    const auto skipSurface = range == Range::Mips ? surfaceBase : 0;
    if (color.size() != (range == Range::Base ? colorBase : colorBytes-skipColor) ||
        surface.size() != (range == Range::Base ? surfaceBase : surfaceBytes-skipSurface))
        throw std::invalid_argument("Invalid BC7 destination extent");
    const auto offset = sizeof(Header)+sizeof(Record)*records.size()+index*(colorBytes+surfaceBytes);
    std::ifstream in(path,std::ios::binary);
    in.exceptions(std::ios::badbit | std::ios::failbit);
    auto fetch = [&](uint64_t start, std::span<uint8_t> bytes) {
        if (bytes.empty()) return;
        in.seekg(std::streamoff(start));
        in.read(reinterpret_cast<char*>(bytes.data()),std::streamsize(bytes.size()));
    };
    fetch(offset+skipColor,color);
    fetch(offset+colorBytes+skipSurface,surface);
    const auto& record = records[index];
    if (!split) {
        if (mips::fingerprint(color) != record.base || mips::fingerprint(surface) != record.mips)
            throw std::runtime_error("Corrupt BC7 material pair");
        return;
    }
    const size_t paint = size_t(colorBase-skipColor), maps = size_t(surfaceBase-skipSurface);
    if (range != Range::Mips && segmentHash(color.first(paint),surface.first(maps)) != record.base)
        throw std::runtime_error("Corrupt BC7 base level");
    if (range != Range::Base && segmentHash(color.subspan(paint),surface.subspan(maps)) != record.mips)
        throw std::runtime_error("Corrupt BC7 mip chain");
}
} // namespace cosmic::cache
