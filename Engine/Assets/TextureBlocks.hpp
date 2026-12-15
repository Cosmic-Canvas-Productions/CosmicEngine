#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace cosmic::cache {

// Tightly packed, complete BC7 chains, addressed by the pair of source
// fingerprints. Coarse arrays and authored coverage stay independent.
class TextureBlocks {
public:
    struct Key {
        uint64_t color{}, surface{};
        bool operator==(const Key&) const = default;
    };
    struct Pair {
        Key source;
        std::vector<uint8_t> color, surface;
    };
    static void bake(const std::filesystem::path& path, uint32_t colorSide, uint32_t surfaceSide,
                     uint32_t layers, const std::function<Pair(uint32_t)>& encode);
    static TextureBlocks load(const std::filesystem::path& path, uint32_t colorSide, uint32_t surfaceSide);
    std::optional<uint32_t> find(Key key) const;
    // Each portion has its own checksum in the current format. Version 1
    // remains readable as complete pairs. Only request a range when
    // splitReads() is true.
    enum class Range { All, Base, Mips };
    bool splitReads() const { return split; }
    void read(uint32_t index, std::span<uint8_t> color, std::span<uint8_t> surface,
              Range range = Range::All) const;

private:
    struct Record {
        Key source;
        uint64_t base{}, mips{}; // Version 1 stores color and surface hashes instead.
    };
    std::filesystem::path path;
    uint64_t colorBytes{}, surfaceBytes{}, colorBase{}, surfaceBase{};
    bool split{};
    std::vector<Record> records;
};

} // namespace cosmic::cache
