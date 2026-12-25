#pragma once

#include "Binary.hpp"

#include <array>
#include <compare>
#include <optional>
#include <ranges>

namespace cosmic::storage {

// Game IDs use the 16 bytes of a UUID in network order. The engine
// treats these bytes as opaque. An all-zero ID is reserved.
using GameId = std::array<std::byte,16>;
using Digest = std::array<std::byte,32>;
struct SaveInfo {
    GameId game{};
    uint64_t serial{}; // Starts at 1 for a new save slot.
    uint64_t tick{};
    uint32_t slot{};
    bool operator==(const SaveInfo&) const = default;
};

struct SaveKey {
    uint64_t type{};  // A persistent component or domain ID. Must be nonzero.
    uint64_t owner{}; // Persistent object or actor ID. Zero for global state.
    auto operator<=>(const SaveKey&) const = default;
};

// Interoperability with Cosmic.GameSaveKeys. SaveWriter and SaveView also
// serve unrelated native schemas and do not impose these domain rules.
struct GameSaveKeys {
    static constexpr SaveKey level{1,0}, sound{2ull+UINT32_MAX,0}, levelMemory{3ull+UINT32_MAX,0};
    static constexpr uint32_t levelVersion=1, levelMagic=0x314c564c, levelBytes=20;
    static constexpr uint32_t soundVersion=1, levelMemoryVersion=2, absentLevel=UINT32_MAX;
    static constexpr std::optional<SaveKey> value(uint32_t id) noexcept {
        if (id==0) return std::nullopt;
        return SaveKey{uint64_t{id}+1,0};
    }
    static constexpr bool isValue(SaveKey key) noexcept {
        return key.owner==0 && key.type>level.type && key.type<sound.type;
    }
    static constexpr bool isComponent(SaveKey key) noexcept { return key.owner!=0 && key.type!=0; }
};

struct SaveRecord {
    SaveKey key;
    uint32_t version{}; // Chosen by the owner of the record schema.
    Bytes payload;
};

struct SaveLimits {
    static constexpr uint32_t maxRecords=1u<<20;
    static constexpr size_t maxBytes=256u<<20;
    uint32_t records=maxRecords;
    size_t bytes=maxBytes;
};

// Size includes metadata and checksum. The caller can impose lower
// limits before allocating a buffer or reading a file.
size_t saveBytes(uint32_t records,size_t payloadBytes,SaveLimits limits={});

// Write directly into one caller-owned buffer of exactly saveBytes(...).
// Records must arrive in increasing (type,owner) order. A failed callback
// does not advance the writer. Publish the buffer only after finish().
class SaveWriter final {
public:
    SaveWriter(Buffer output,SaveInfo info,uint32_t records,SaveLimits limits={});
    SaveWriter(const SaveWriter&) = delete;
    SaveWriter& operator=(const SaveWriter&) = delete;

    template<class Write>
    void record(SaveKey key,uint32_t version,size_t size,Write&& write) {
        BinaryOutput body(begin(key,version,size));
        try {
            write(body);
            body.requireEnd();
        } catch (...) {
            filling=false;
            throw;
        }
        commit(key,version,size);
    }
    void append(SaveRecord row) {
        record(row.key,row.version,row.payload.size(),[&](BinaryOutput& body){body.write(row.payload);});
    }
    Digest finish();

private:
    Buffer data;
    size_t cursor{};
    SaveKey previous{};
    uint32_t count{},written{};
    bool filling{},sealed{};
    Buffer begin(SaveKey key,uint32_t version,size_t size);
    void commit(SaveKey key,uint32_t version,size_t size) noexcept;
};

// A checked, non-owning view. Keep the complete byte buffer alive and
// immutable until the last view and record have gone out of use. Check
// game identity and each domain's schema before publishing restored state.
class SaveView final {
public:
    explicit SaveView(Bytes file,SaveLimits limits={});
    template<std::ranges::contiguous_range Range>
        requires (!std::ranges::borrowed_range<Range>)
    SaveView(Range&&,SaveLimits={}) = delete;

    SaveInfo info() const noexcept { return metadata; }
    Digest digest() const noexcept { return sum; }
    uint32_t size() const noexcept { return count; }
    SaveRecord at(uint32_t index) const;
    std::optional<SaveRecord> find(SaveKey key) const noexcept;
private:
    Bytes data;
    SaveInfo metadata{};
    Digest sum{};
    uint32_t count{};
    SaveRecord record(uint32_t index) const noexcept;
};

} // namespace cosmic::storage
