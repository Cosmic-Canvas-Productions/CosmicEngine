#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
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

// The immutable input must outlive the reader. Blocks are addressed in
// output frames and share one resampler. Decoding a range is independent
// of the chosen block size, including at a loop seam.
class WaveDecoder final {
public:
    explicit WaveDecoder(std::span<const std::byte>,ClipLimits limits={});
    ~WaveDecoder();
    WaveInfo info() const noexcept;
    void read(uint32_t first,std::span<float> output,std::stop_token cancel={}) const;

private:
    struct State;
    std::unique_ptr<State> state;
};

// Read-only backing shared by every clip using the same cooked file.
// The address and contents must remain stable after publishing the bank.
class SampleStorage {
public:
    virtual ~SampleStorage()=default;
    virtual std::span<const float> view() const noexcept=0;
};

// Immutable, interleaved mono or stereo at the mix rate. Decoding and
// resampling belong on the loading side of the simulation boundary.
class Clip final {
public:
    // Read the container and predict final storage without decoding samples.
    static WaveInfo inspect(std::span<const std::byte>,ClipLimits limits={});
    static Clip wave(std::span<const std::byte>,ClipLimits limits={},std::stop_token cancel={});
    static Clip samples(uint32_t channels,std::vector<float> data);
    static Clip mapped(uint32_t channels,std::shared_ptr<const SampleStorage> storage,
                       size_t firstSample,size_t sampleCount);

    Clip(const Clip&)=delete;
    Clip& operator=(const Clip&)=delete;
    Clip(Clip&&) noexcept=default;
    Clip& operator=(Clip&&) noexcept=default;
    uint32_t channels() const noexcept { return width; }
    uint32_t frames() const noexcept { return uint32_t(count/width); }
    uint64_t bytes() const noexcept { return count*sizeof(float); }
    bool mapped() const noexcept { return bool(storage); }
    std::span<const float> samples() const noexcept {
        if (storage) return storage->view().subspan(start,count);
        return data;
    }

private:
    Clip(uint32_t channels,std::vector<float>&& pcm);
    uint32_t width;
    std::vector<float> data;
    std::shared_ptr<const SampleStorage> storage;
    size_t start{},count{};
};

} // namespace cosmic::audio
