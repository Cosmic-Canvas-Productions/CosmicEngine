#pragma once

#include <Renderer/RenderGraph.hpp>
#include <Renderer/Renderer.hpp>
#include <Core/Telemetry.hpp>
#include "Device.hpp"
#include "LightingMarkers.hpp"
#include <array>
#include <memory>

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

// One optional region per submission. Classification plus broad, sheet,
// sharp sheet, coat, sharp, base and film each close one interval. Keep
// the markers dense when a scene does not run every stage.
struct GatherMarkers {
    static constexpr uint32_t capacity=1+8;
    using Counters=std::array<uint32_t,6>;
    std::array<std::string_view,capacity-1> names{};
    VkExtent2D raster{}, region{};
    uint32_t count{}, flags{}, words{};
    void reset() { count=flags=words=0; }
    bool start(VkExtent2D full, VkExtent2D tile) {
        if (count) return false;
        raster=full;
        region=tile;
        count=1;
        return true;
    }
    bool append(std::string_view label) {
        if (!count || count>=capacity || words) return false;
        names[count-1]=label;
        ++count;
        return true;
    }
    bool finish(uint32_t specialized) {
        if (count<3 || words) return false; // Start, classification, at least one gather.
        // Without the sharp program the first token occupies word five.
        flags=specialized;
        words=(specialized&8u) ? 6u : 5u;
        return true;
    }
};

// One pool per frame slot. Resolve only after the slot's fence signals.
class PassProfiler {
public:
    PassProfiler() = default;
    PassProfiler(const PassProfiler&) = delete;
    ~PassProfiler();

    void prepare(Device& device, const rg::Plan& plan, bool detail, bool groupedGather);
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
    PassProfiler* startLighting(size_t step);
    void lightingPart(VkCommandBuffer cmd, LightingMarkers::Part part);
    bool startGather(VkCommandBuffer cmd, VkExtent2D raster, VkExtent2D region);
    void finishGatherStage(VkCommandBuffer cmd, std::string_view label);
    void copyGatherCounters(VkCommandBuffer cmd, VkBuffer work, uint32_t flags);
    const Buffer* gatherReadback() const { return gather ? &gather->readback : nullptr; }
    void releaseGather() { gather.reset(); }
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
    std::unique_ptr<LightingMarkers> lighting;
    uint32_t lightingBase{};
    struct GatherDetail : GatherMarkers {
        Device& owner;
        Buffer readback;
        explicit GatherDetail(Device& device) : owner(device) {
            owner.buffer(readback,sizeof(Counters),VK_BUFFER_USAGE_TRANSFER_DST_BIT,true);
        }
        ~GatherDetail() { owner.destroy(readback); }
        GatherDetail(const GatherDetail&)=delete;
    };
    std::unique_ptr<GatherDetail> gather;
    uint64_t mask{};
};

} // namespace cosmic::vk
