#pragma once

#include "Device.hpp"
#include <Renderer/RenderScene.hpp>
#include <unordered_map>

namespace cosmic::vk {
struct RayFrame;

// No acceleration-structure extensions or device addresses. A single
// mesh stream with optional refitted subtrees is shared by the small per-frame instance trees.
struct SoftwareWorld {
    struct Primitive {
        uint32_t root;
        Bounds box;
    };
    Buffer geometry;
    DeformationRefit refit;
    std::unordered_map<uint64_t,Primitive> primitives;
    uint32_t triangleOffset{};

    explicit operator bool() const { return geometry.handle != VK_NULL_HANDLE; }
    void init(Device& device, const Geometry& source,GeometryUpload* pending=nullptr);
    void bind(Device& device, VkDescriptorSet set) const;
    void prepare(Device& device, RayFrame& frame, const RenderScene& scene, std::span<const Draw> draws) const;
};
} // namespace cosmic::vk
