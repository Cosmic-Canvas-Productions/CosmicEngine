#pragma once
#include <cstdint>
#include <memory>
#include <span>

namespace cosmic::player {

// Private ABI. The folder is a fresh staging directory owned by the player.
// The owner supplies a separate limit for compressed data and raw pixel slots.
struct FilmSettings {
    const char* folder;
    uint32_t step, workers;
    uint64_t imageLimit, pixelLimit;
    void validate(uint32_t width,uint32_t height,uint32_t frames) const;
};
static_assert(sizeof(FilmSettings)==32);

struct FilmResult {
    uint64_t bytes{}, pixelBytes{}, waitNs{};
    uint32_t frames{};
};

// Single producer. Each encoder owns one slot, plus one slot for readback.
// pixels() is invalidated by submit(). The producer waits for space instead
// of dropping images. finish() joins every worker and propagates errors.
class FilmWriter final {
public:
    FilmWriter(const FilmSettings& settings,uint32_t width,uint32_t height,uint32_t frames);
    ~FilmWriter();
    FilmWriter(const FilmWriter&)=delete;
    FilmWriter& operator=(const FilmWriter&)=delete;
    std::span<uint32_t> pixels();
    void submit(uint64_t ordinal); // One based, strictly consecutive
    FilmResult finish();
private:
    struct State;
    std::unique_ptr<State> state;
};

} // namespace cosmic::player
