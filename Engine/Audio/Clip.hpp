#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <stop_token>
#include <vector>

namespace cosmic::audio {

// Mixer time is always measured in complete frames, independent of the
// number of channels or the format negotiated with a playback device.
inline constexpr uint32_t rate=48'000;

struct ClipLimits {
    uint64_t sourceBytes=256ull<<20;
    uint64_t decodedBytes=256ull<<20;
};

struct WaveInfo {
    uint32_t channels{}, sourceRate{}, sourceFrames{}, bits{}, frames{};
    bool floating{};
    uint64_t bytes() const noexcept { return uint64_t(frames)*channels*sizeof(float); }
};

// Immutable, interleaved mono or stereo at the mix rate. Decoding and
// resampling belong on the loading side of the simulation boundary.
class Clip final {
public:
    // Read the container and predict final storage without decoding samples.
    static WaveInfo inspect(std::span<const std::byte>,ClipLimits limits={});
    static Clip wave(std::span<const std::byte>,ClipLimits limits={},std::stop_token cancel={});
    static Clip samples(uint32_t channels,std::vector<float> data);

    Clip(const Clip&)=delete;
    Clip& operator=(const Clip&)=delete;
    Clip(Clip&&) noexcept=default;
    Clip& operator=(Clip&&) noexcept=default;
    uint32_t channels() const noexcept { return width; }
    uint32_t frames() const noexcept { return uint32_t(data.size()/width); }
    uint64_t bytes() const noexcept { return data.size()*sizeof(float); }
    std::span<const float> samples() const noexcept { return data; }

private:
    Clip(uint32_t channels,std::vector<float>&& pcm);
    uint32_t width;
    std::vector<float> data;
};

} // namespace cosmic::audio
