#pragma once

#include "SaveArchive.hpp"

#include <filesystem>
#include <memory>
#include <stdexcept>
#include <stop_token>

namespace cosmic::storage {

// 'latest' includes any newer file that failed its checksum. Reuse the
// complete revision returned by read() or commit() for the next save.
struct SlotRevision {
    uint64_t latest{};
    uint64_t selected{};
    Digest digest{};
    bool recovered() const noexcept { return selected!=latest; }
    uint64_t next() const;
    bool operator==(const SlotRevision&) const = default;
};

enum class SlotFailure {
    busy, stale, corrupt, incompatible, layout, limit, cancelled
};

class SlotError final : public std::runtime_error {
public:
    SlotError(SlotFailure kind,const char* description) : std::runtime_error(description),code(kind) {}
    SlotFailure reason() const noexcept { return code; }
private:
    SlotFailure code;
};

struct SlotCommit {
    SlotRevision revision;
    // The generation is visible. Never retry this revision on a warning.
    bool syncPending{};
    bool cleanupPending{};
};

class SlotImage final {
public:
    SlotRevision revision() const noexcept { return stamp; }
    Bytes bytes() const & noexcept { return {buffer.get(),buffer ? count : size_t{}}; }
    Bytes bytes() const && = delete;
    const SaveView& view() const & {
        if (!buffer) throw std::logic_error("No save image");
        return *verified;
    }
    const SaveView& view() const && = delete;
    explicit operator bool() const noexcept { return bool(buffer); }

private:
    friend class SaveSlot;
    SlotRevision stamp{};
    std::optional<SaveView> verified;
    std::unique_ptr<std::byte[]> buffer;
    size_t count{};
};

// The application supplies a trusted local directory. Cosmic owns a
// separate child directory per game and slot. The operations are blocking
// and intended for a worker, never the simulation loop. Other users of
// the same slot must follow the lock and generation protocol.
class SaveSlot final {
public:
    SaveSlot(const std::filesystem::path& root,GameId game,uint32_t slot,SaveLimits limits={});
    const std::filesystem::path& directory() const noexcept { return folder; }

    // Empty only when no generation exists. Corruption of the latest
    // generation can fall back to a checked older copy. I/O failures,
    // foreign data and unsupported versions always fail closed.
    [[nodiscard]] SlotImage read(std::stop_token stop={}) const;

    // First save uses an empty expected revision. Pass immutable bytes
    // with serial expected.next(). The last known-good file is retained.
    [[nodiscard]] SlotCommit commit(SlotRevision expected,Bytes bytes,std::stop_token stop={}) const;

private:
    std::filesystem::path folder;
    GameId game;
    uint32_t slot;
    SaveLimits limits;
};

} // namespace cosmic::storage
