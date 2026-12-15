#pragma once

#include "Transport.hpp"

#include <string>

namespace cosmic::audio {

// Optional device adapter. The portable mixer, file decoder and transport
// can all run without SDL. This adapter uses the default playback device.
struct DeviceInfo {
    std::string driver;
    uint32_t rate{},channels{},frames{};
};

struct DeviceStatus {
    Delivery transport;
    uint64_t callbacks{},failures{};
};

class Output final {
public:
    // Open paused. Construct and destroy on the application thread while
    // platform services are alive. Unavailable audio throws at open.
    explicit Output(TransportLimits limits={});
    ~Output();
    Output(const Output&)=delete;
    Output& operator=(const Output&)=delete;

    // Owner-thread lifecycle operations. Pause retains pending PCM.
    // Reset pauses and clears both the queue and stream conversion state.
    void resume();
    void pause();
    void reset();
    bool paused() const noexcept;

    // Single producer. Never waits for a device. All callbacks consume
    // native stereo frames, with no reference to world or script objects.
    [[nodiscard]] bool submit(std::span<const Stereo>) noexcept;
    uint32_t writable() const noexcept;
    DeviceStatus status() const noexcept;
    const DeviceInfo& opened() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> owner;
};

} // namespace cosmic::audio
