#include "OpenEXR.hpp"
#include <array>
#include <bit>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace cosmic {
namespace {
// Single-part, uncompressed scanline layout. All multibyte fields are little
// endian. Keep the original component bits, including HDR values above 1.
static_assert(std::endian::native == std::endian::little && sizeof(float) == 4);

class Writer {
public:
    explicit Writer(const char* path) {
        stream.exceptions(std::ios::failbit | std::ios::badbit);
        std::u8string utf8(std::strlen(path), u8'\0');
        std::memcpy(utf8.data(), path, utf8.size());
        stream.open(std::filesystem::path(utf8), std::ios::binary);
    }

    template<class T> void put(const T& value) {
        static_assert(std::is_trivially_copyable_v<T>);
        stream.write(reinterpret_cast<const char*>(&value), sizeof(T));
    }

    template<class T> void attribute(const char* key, const char* type, const T& value) {
        stream.write(key, std::strlen(key) + 1);
        stream.write(type, std::strlen(type) + 1);
        put(uint32_t(sizeof(T)));
        put(value);
    }

    std::ofstream stream;
};

struct Channel {
    char name[2];
    std::array<std::byte, 16> desc;
};
static_assert(sizeof(Channel) == 18);
} // namespace

void saveLinearEXR(const char* path, uint32_t width, uint32_t height, bool fullPrecision,
                   std::span<const std::byte> rgba, float cameraGain, PathCapture paths) {
    const uint32_t size = fullPrecision ? 4u : 2u;
    if (!width || !height || width > 65536 || height > 65536 || rgba.size() != uint64_t(width) * height * 4 * size)
        throw std::invalid_argument("Invalid linear color capture");
    Writer file(path);
    file.put(20000630u);
    file.put(2u);
    std::array<std::byte, 3 * sizeof(Channel) + 1> list{};
    for (unsigned i = 0; i < 3; ++i) {
        // Channel names sort lexically. Sampling is 1x1 on each channel.
        Channel channel{{"BGR"[i], 0}, {}};
        channel.desc[0] = fullPrecision ? std::byte{2} : std::byte{1};
        channel.desc[8] = channel.desc[12] = std::byte{1};
        std::memcpy(list.data() + i * sizeof(Channel), &channel, sizeof(channel));
    }
    file.attribute("channels", "chlist", list);
    file.attribute("compression", "compression", uint8_t(0));
    const std::array bounds{0u, 0u, width-1, height-1};
    file.attribute("dataWindow", "box2i", bounds);
    file.attribute("displayWindow", "box2i", bounds);
    file.attribute("lineOrder", "lineOrder", uint8_t(0));
    file.attribute("pixelAspectRatio", "float", 1.f);
    file.attribute("screenWindowCenter", "v2f", std::array{0.f, 0.f});
    file.attribute("screenWindowWidth", "float", 1.f);
    file.attribute("chromaticities", "chromaticities", std::array{0.64f,0.33f, 0.30f,0.60f, 0.15f,0.06f, 0.3127f,0.3290f});
    file.attribute("cosmicCameraGain", "float", cameraGain);
    file.attribute("cosmicPathSamples", "int", paths.samples);
    if (paths.samples) {
        // EXR's int attribute is signed. Both sequence values can use
        // all 32 bits and are exactly representable as doubles.
        file.attribute("cosmicPathSeed", "double", double(paths.seed));
        file.attribute("cosmicFirstSample", "double", double(paths.firstSample));
        file.attribute("cosmicSubframes", "int", paths.subframes);
    }
    file.put(uint8_t(0));

    const auto rowBytes = width * 3 * size;
    const auto offset = uint64_t(file.stream.tellp()) + uint64_t(height) * 8;
    for (uint32_t y = 0; y < height; ++y) file.put(offset + uint64_t(y) * (8 + rowBytes));
    std::vector<char> row(rowBytes);
    for (uint32_t y = 0; y < height; ++y) {
        const auto* source = rgba.data() + uint64_t(y) * width * 4 * size;
        for (unsigned c = 0; c < 3; ++c)
            for (unsigned x = 0; x < width; ++x)
                std::memcpy(row.data() + (c * width + x) * size, source + (4 * x + 2 - c) * size, size);
        file.put(y);
        file.put(rowBytes);
        file.stream.write(row.data(), rowBytes);
    }
    file.stream.close();
}
} // namespace cosmic
