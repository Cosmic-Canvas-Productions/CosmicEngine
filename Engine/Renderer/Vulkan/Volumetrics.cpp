#include "Volumetrics.hpp"
#include "PipelineBatch.hpp"
#include "TargetBatch.hpp"
#include "Deferred.hpp"
#include "FrameGraph.hpp"
#include "Fullscreen.hpp"
#include "fullscreenVS.h"
#include "fogBoundsCS.h"
#include "injectCS.h"
#include "voxelInjectCS.h"
#include "rayInjectCS.h"
#include "cacheInjectCS.h"
#include "swcacheInjectCS.h"
#include "swrayInjectCS.h"
#include "integrateCS.h"
#include "fogPS.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace cosmic::vk {
namespace {
constexpr auto imageUsage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
constexpr auto stages = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto sampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
constexpr auto writable = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
struct FogPush {
    glm::vec4 eye;
    glm::uvec4 dimensions;
};
static_assert(sizeof(FogPush) == 32);
}

bool Volumetrics::supported(const Device& device) {
    if (!device.indirect.compute || device.limits.maxPerStageDescriptorStorageImages < 2 ||
        device.limits.maxDescriptorSetStorageImages < 2) return false;
    VkFormatProperties format{};
    vkGetPhysicalDeviceFormatProperties(device.gpu, hdrFormat, &format);
    if (!(format.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)) return false;
    VkImageFormatProperties image{};
    return vkGetPhysicalDeviceImageFormatProperties(device.gpu, hdrFormat, VK_IMAGE_TYPE_3D,
        VK_IMAGE_TILING_OPTIMAL, imageUsage, 0, &image) == VK_SUCCESS && image.maxExtent.depth >= 97;
}

void Volumetrics::validate(const Fog& fog) {
    if (!(fog.extinction >= 0 && fog.extinction <= 10 && std::abs(fog.baseHeight) <= 1e4f &&
          fog.falloff >= 0 && fog.falloff <= 10 && fog.radius >= 0.1f && fog.radius <= 150.f &&
          glm::all(glm::lessThanEqual(glm::abs(fog.center), glm::vec3(1e5f))) &&
          std::abs(fog.anisotropy) <= 0.95f && glm::all(glm::greaterThanEqual(fog.albedo, glm::vec3(0))) &&
          glm::all(glm::lessThanEqual(fog.albedo, glm::vec3(1)))))
        throw std::invalid_argument("Invalid fog extinction, height, volume bounds, albedo or phase");
}

void VolumeTargets::allocate(TargetBatch& device, VkExtent2D extent, uint32_t tile) {
    const uint32_t slices = tile <= 8 ? 96 : tile <= 12 ? 64 : 48;
    const auto limit = device.limits.maxImageDimension3D;
    size = {std::min(limit, (extent.width + tile-1)/tile), std::min(limit, (extent.height + tile-1)/tile), slices};
    const VkExtent2D plane{size.width, size.height};
    device.image(scattering, plane, hdrFormat, imageUsage, VK_SAMPLE_COUNT_1_BIT, 1, slices);
    device.image(integrated, plane, hdrFormat, imageUsage, VK_SAMPLE_COUNT_1_BIT, 1, slices + 1);
    device.image(composite, extent, device.cameraFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                 VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_SAMPLE_COUNT_1_BIT);
}

void VolumeTargets::destroy(Device& device) {
    device.destroy(scattering);
    device.destroy(integrated);
    device.destroy(composite);
    size = {};
}

void Volumetrics::init(Device& device, PipelineBatch& batch, std::span<const VkDescriptorSetLayout> layouts,
                       bool cache, RayQuality quality, uint32_t frameCount, bool software, bool voxelLighting) {
    tile = quality == RayQuality::Balanced ? 16 : quality == RayQuality::High ? 12 : 8;
    traced = layouts.size() == 4;
    const auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
    std::vector<VkDescriptorSetLayoutBinding> inputs{
        {3, uniform, 1, stages, nullptr},
        {16, sampled, 1, compute, nullptr}, {17, writable, 1, compute, nullptr},
        {18, sampled, 1, compute, nullptr}, {19, writable, 1, compute, nullptr},
        {20, sampled, 1, stages, nullptr}, {21, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, stages, nullptr}
    };
    // Even hardware shadow rays may visit an alpha-tested candidate.
    if (traced) {
        inputs.push_back({0, storage, 1, compute, nullptr});
        inputs.push_back({1, storage, 1, compute, nullptr});
        inputs.push_back({2, storage, 1, compute, nullptr});
    }
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = uint32_t(inputs.size());
    info.pBindings = inputs.data();
    check(vkCreateDescriptorSetLayout(device.handle, &info, nullptr, &bindings), "Create volumetric bindings");
    const VkDescriptorPoolSize sizes[] = {{uniform, frameCount}, {sampled, 3*frameCount},
        {writable, 2*frameCount}, {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, frameCount}, {storage, (traced ? 3u : 1u) * frameCount}};
    VkDescriptorPoolCreateInfo create{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    create.poolSizeCount = uint32_t(std::size(sizes));
    create.pPoolSizes = sizes;
    create.maxSets = frameCount;
    check(vkCreateDescriptorPool(device.handle, &create, nullptr, &pool), "Create volume descriptor pool");

    std::vector<VkDescriptorSetLayout> sets(layouts.begin(), layouts.end());
    sets[2] = bindings;
    VkPushConstantRange range{stages, 0, sizeof(FogPush)};
    VkPipelineLayoutCreateInfo pipeline{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipeline.setLayoutCount = uint32_t(sets.size());
    pipeline.pSetLayouts = sets.data();
    pipeline.pushConstantRangeCount = 1;
    pipeline.pPushConstantRanges = &range;
    check(vkCreatePipelineLayout(device.handle, &pipeline, nullptr, &layout), "Create volumetric pipeline layout");
    batch.compute(bounds, layout, fogBoundsCS, "fogBounds");
    if (software && cache) batch.compute(inject, layout, swcacheInjectCS, "fogInject");
    else if (software) batch.compute(inject, layout, swrayInjectCS, "fogInject");
    else if (cache) batch.compute(inject, layout, cacheInjectCS, "fogInject");
    else if (sets.size() == 4) batch.compute(inject, layout, rayInjectCS, "fogInject");
    else if (voxelLighting) batch.compute(inject, layout, voxelInjectCS, "fogInject");
    else batch.compute(inject, layout, injectCS, "fogInject");
    batch.compute(integrate, layout, integrateCS, "fogIntegrate");
    batch.graphics(resolve, layout, device.cameraFormat, {fullscreenVS, fogPS}, Raster::Display, {}, "fogResolve");
}

VkDescriptorSet Volumetrics::allocate(Device& device) const {
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &bindings;
    VkDescriptorSet result{};
    check(vkAllocateDescriptorSets(device.handle, &alloc, &result), "Allocate volume descriptor set");
    return result;
}

void Volumetrics::bind(Device& device, VkDescriptorSet set, VkSampler sampler, const Targets& targets,
                       const VolumeTargets& previous, const DeferredFrame& deferred,
                       VkBuffer vertices, VkBuffer indices) const {
    const auto& volume = targets.volume;
    constexpr auto read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkDescriptorImageInfo images[] = {
        {sampler, previous.scattering.view, read}, {VK_NULL_HANDLE, volume.scattering.view, VK_IMAGE_LAYOUT_GENERAL},
        {sampler, volume.scattering.view, read}, {VK_NULL_HANDLE, volume.integrated.view, VK_IMAGE_LAYOUT_GENERAL},
        {sampler, volume.integrated.view, read}, {VK_NULL_HANDLE, targets.hdr.view, read}
    };
    VkDescriptorBufferInfo buffers[] = {{deferred.camera.handle, 0, VK_WHOLE_SIZE},
                                        {deferred.packets.handle, 0, VK_WHOLE_SIZE},
                                        {vertices, 0, VK_WHOLE_SIZE}, {indices, 0, VK_WHOLE_SIZE}};
    VkWriteDescriptorSet writes[10]{};
    for (uint32_t i = 0; i < std::size(images); ++i) {
        auto& w = writes[i];
        w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = set;
        w.dstBinding = i + 16;
        w.descriptorType = i == 5 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : (i & 1u) ? writable : sampled;
        w.descriptorCount = 1;
        w.pImageInfo = &images[i];
    }
    const uint32_t count = traced ? 4 : 1;
    for (uint32_t i = 0; i < count; ++i) {
        auto& w = writes[i + 6];
        w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = set;
        w.dstBinding = i == 0 ? 3 : i-1;
        w.descriptorType = i == 0 ? uniform : storage;
        w.descriptorCount = 1;
        w.pBufferInfo = &buffers[i];
    }
    vkUpdateDescriptorSets(device.handle, count + 6, writes, 0, nullptr);
}

void Volumetrics::record(VkCommandBuffer cmd, uint32_t step, std::span<const VkDescriptorSet> sets,
                         VkExtent2D extent, const VolumeTargets& targets, const View& view, DebugView debug) const {
    const auto [width, height, depth] = targets.size;
    const FogPush push{{view.eye, 1}, {width, height, depth, uint32_t(debug)}};
    vkCmdPushConstants(cmd, layout, stages, 0, sizeof(push), &push);
    vkCmdBindDescriptorSets(cmd, step == 3 ? VK_PIPELINE_BIND_POINT_GRAPHICS : VK_PIPELINE_BIND_POINT_COMPUTE,
                            layout, 0, uint32_t(sets.size()), sets.data(), 0, nullptr);
    if (step == 3) {
        fullscreen(cmd, extent, targets.composite.view, resolve);
    } else {
        const VkPipeline stagesCS[] = {bounds, inject, integrate};
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, stagesCS[step]);
        if (step == 0) vkCmdDispatch(cmd, width, height, 1);
        else if (step == 1) vkCmdDispatch(cmd, (width + 3)/4, (height + 3)/4, (depth + 3)/4);
        else vkCmdDispatch(cmd, (width + 7)/8, (height + 7)/8, 1);
    }
}

void Volumetrics::destroy(Device& device) {
    vkDestroyPipeline(device.handle, bounds, nullptr);
    vkDestroyPipeline(device.handle, inject, nullptr);
    vkDestroyPipeline(device.handle, integrate, nullptr);
    vkDestroyPipeline(device.handle, resolve, nullptr);
    vkDestroyPipelineLayout(device.handle, layout, nullptr);
    vkDestroyDescriptorPool(device.handle, pool, nullptr);
    vkDestroyDescriptorSetLayout(device.handle, bindings, nullptr);
}
} // namespace cosmic::vk
