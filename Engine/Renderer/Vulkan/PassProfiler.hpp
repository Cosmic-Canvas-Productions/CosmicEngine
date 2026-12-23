#pragma once

#include <Renderer/RenderGraph.hpp>
#include <Renderer/Renderer.hpp>
#include <Core/Telemetry.hpp>
#include "Device.hpp"

namespace cosmic::vk {

// Count only progress along the GPU timeline. A marker from overlapping
// work can arrive behind the preceding boundary. Charging its unsigned
// difference as a wrap adds a full counter period to the frame. Keep the
// last completed boundary until time advances again. Successive markers
// must be less than half the hardware timestamp range apart.
struct PassClock {
    uint64_t latest, mask;

    constexpr uint64_t advance(uint64_t timestamp) noexcept {
        const uint64_t ticks = (timestamp - latest) & mask;
        if (ticks > mask/2) return 0;
        latest = timestamp;
        return ticks;
    }
};

// One pool per frame slot. Resolve only after the slot's fence signals.
class PassProfiler {
public:
    PassProfiler() = default;
    PassProfiler(const PassProfiler&) = delete;
    ~PassProfiler();

    void prepare(Device& device, const rg::Plan& plan);
    void begin(VkCommandBuffer cmd, const rg::Plan& plan);
    void submitted(const rg::Plan& plan, trace::Ticket key) {
        if (pool) { pending = &plan; origin = key; }
    }
    static void sampleMemory(const Device& device, trace::Ticket key, uint64_t frameLeases);
    void mark(VkCommandBuffer cmd, size_t index);
    // Two optional timestamps inside Display. They never enter the frame
    // graph's interval sum, which already includes this work.
    void canvasStart(VkCommandBuffer cmd);
    void canvasEnd(VkCommandBuffer cmd);
    double previousCanvasMs() const noexcept { return canvasMs; }
    void resolve(Device& device, bool print, const TimingCallback& onTimings);
private:
    trace::Ticket origin{};
    VkDevice gpu{};
    VkQueryPool pool{};
    std::vector<uint64_t> ticks;
    std::vector<PassTiming> intervals;
    const rg::Plan* pending{};
    double milliseconds{};
    double canvasMs{-1.0};
    uint32_t canvasBase{};
    bool canvasMeasured{};
    uint64_t mask{};
};

} // namespace cosmic::vk
