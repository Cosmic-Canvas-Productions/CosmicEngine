#pragma once
#include "Images.h"

#include <memory>

namespace cosmic::content::detail {
const float* halfLevels() noexcept;
// Compressed payloads remain immutable. A decoder owns at most one
// transcoding state, shared across every authored level of one image.
class CompressedImage {
    struct State;
    std::unique_ptr<State> state;
public:
    explicit CompressedImage(std::span<const uint8_t> bytes,std::pmr::memory_resource& scratch,
                             bool normal=false,bool native=false);
    ~CompressedImage();
    CompressedImage(const CompressedImage&)=delete;
    explicit operator bool() const noexcept { return bool(state); }
    uint32_t width() const noexcept;
    uint32_t height() const noexcept;
    int channels() const noexcept;
    ImageLayout layout() const noexcept;
    size_t nextBytes() const noexcept;
    void read(std::span<uint8_t> output,std::stop_token stop);
};
} // namespace cosmic::content::detail
