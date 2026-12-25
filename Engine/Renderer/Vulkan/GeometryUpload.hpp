#pragma once

#include "Device.hpp"

#include <array>
#include <deque>
#include <functional>
#include <memory>

namespace cosmic::vk {

// Uploads belong to an unpublished geometry binding. The renderer borrows
// the incoming geometry only during step() or complete(). Never retain its
// vertex/index spans. Derived data and command targets are binding-owned.
class GeometryUpload {
public:
    using Bytes = std::span<const std::byte>;
    using Source = std::function<Bytes(const Geometry&)>;
    using Record = std::function<void(VkCommandBuffer,VkBuffer,uint64_t,uint64_t,uint64_t)>;
    using Limit = std::function<uint64_t(uint64_t,uint64_t)>;
    explicit GeometryUpload(Device& owner) : device(owner) {}
    GeometryUpload(const GeometryUpload&) = delete;
    GeometryUpload& operator=(const GeometryUpload&) = delete;

    // The setup commands precede all writes. They are used for empty
    // detail slots and partially initialized texture subresources.
    void setup(std::function<void(VkCommandBuffer)> command);
    void copy(uint64_t size,uint32_t alignment,uint32_t row,Source source,Record record,Limit select={});
    void buffer(const Device::StaticUpload& stream,Source source={});
    static Source keep(Bytes bytes);

    bool empty() const noexcept { return copies.empty() && initial.empty(); }
    GeometryProgress step(const Geometry& geometry,uint64_t budget,bool wait=false);
    // Finish unsent ranges when the user requests activation mid-upload.
    void complete(const Geometry& geometry);
    // Wait only on this candidate's fences. Cancellation leaves unsent
    // ranges untouched and never reads the incoming CPU library.
    void drain();

private:
    struct Copy {
        uint64_t size{};
        uint32_t alignment{},row{};
        Source source;
        Record record;
        Limit select;
    };
    void collect(bool wait);
    Device& device;
    std::vector<std::function<void(VkCommandBuffer)>> initial;
    std::deque<Copy> copies;
    uint64_t sent{};
    std::array<std::unique_ptr<Device::StaticTransfer>,2> active;
};

void publishStatic(const Device& device,VkCommandBuffer cmd);

} // namespace cosmic::vk
