#pragma once

#include <Renderer/RenderGraph.hpp>
#include <Renderer/Renderer.hpp>
#include "Device.hpp"

namespace cosmic::vk {

// One pool per frame slot. Resolve only after the slot's fence signals.
class PassProfiler {
public:
    PassProfiler() = default;
    PassProfiler(const PassProfiler&) = delete;
    ~PassProfiler();

    void prepare(Device& device, const rg::Plan& plan);
    void begin(VkCommandBuffer cmd, const rg::Plan& plan);
    void submitted(const rg::Plan& plan) { if (pool) pending = &plan; }
    void mark(VkCommandBuffer cmd, size_t index);
    void resolve(Device& device, bool print, const TimingCallback& onTimings);
private:
    VkDevice gpu{};
    VkQueryPool pool{};
    std::vector<uint64_t> ticks;
    std::vector<PassTiming> intervals;
    const rg::Plan* pending{};
    double milliseconds{};
    uint64_t mask{};
};

} // namespace cosmic::vk
