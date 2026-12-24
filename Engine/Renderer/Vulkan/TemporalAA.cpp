#include "TemporalAA.hpp"
#include "FrameGraph.hpp"
#include "Fullscreen.hpp"
#include "fullscreenVS.h"
#include "temporalAAPS.h"
#include "temporalScalePS.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace cosmic::vk {
namespace {
struct Push {
    glm::mat4 previousFromCurrent;
    glm::vec2 texel;
    glm::vec2 jitter, priorJitter;
    float gain;
    uint32_t phase;
    glm::vec2 sourceSize;
    uint32_t stationary, sceneMotion;
    float shadowResponse;
    float textureResponse;
    uint32_t decals, overlayRegion;
};
static_assert(sizeof(Push) == 128 && offsetof(Push, phase) == 92 && offsetof(Push, stationary) == 104 &&
              offsetof(Push, shadowResponse) == 112 && offsetof(Push, decals) == 120 && offsetof(Push, overlayRegion) == 124);

float radicalInverse(uint32_t n, uint32_t base) {
    float x = 0, scale = 1.f;
    while (n) {
        scale /= float(base);
        x += scale * float(n % base);
        n /= base;
    }
    return x;
}
} // namespace

VkExtent2D TemporalAA::rasterSize(VkExtent2D output, float scale) {
    if (!(scale >= 0.5f && scale <= 1.f))
        throw std::invalid_argument("Render scale must be in [0.5,1]");
    auto scaledSize = [scale](uint32_t x) {
        return std::max(1u,uint32_t(std::round(double(x)*scale)));
    };
    return {scaledSize(output.width),scaledSize(output.height)};
}

glm::vec2 TemporalAA::sample(uint32_t phase, bool scaled) {
    // A cut starts on a pixel center. The repeating Halton cycle is centered
    // exactly, eliminating a small constant offset from the projected image.
    if (!phase) return {};
    if (scaled) {
        // The first four samples visit separate quadrants. Every subsequent
        // power-of-two block refines the 2D Sobol pattern. Center each
        // stratum over the complete 32-frame period, even at half scale.
        uint32_t i = (phase-1) % 32;
        uint32_t j = i;
        j ^= (j & 0xaaaau) >> 1;
        j ^= (j & 0xccccu) >> 2;
        j ^= (j & 0xf0f0u) >> 4;
        const glm::vec2 s{radicalInverse(i,2),radicalInverse(j,2)};
        return s-(0.5f-1.f/64);
    }
    static const auto sequence = [] {
        std::array<glm::vec2, 16> points{};
        glm::vec2 total(0);
        for (uint32_t i = 0; i < points.size(); ++i) {
            points[i] = {radicalInverse(i + 1, 2), radicalInverse(i + 1, 3)};
            total += points[i];
        }
        for (auto& point : points) point -= total / float(points.size());
        return points;
    }();
    return sequence[(phase-1) % sequence.size()];
}

glm::mat4 TemporalAA::jitter(const glm::mat4& camera, glm::vec2 offset, VkExtent2D extent) {
    glm::mat4 transform(1);
    transform[3][0] = 2 * offset.x / float(extent.width);
    transform[3][1] = 2 * offset.y / float(extent.height);
    return transform * camera;
}

void TemporalAA::init(Device& device, uint32_t frames) {
    constexpr auto fragment = VK_SHADER_STAGE_FRAGMENT_BIT;
    constexpr auto image = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    constexpr auto sampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    VkDescriptorSetLayoutBinding inputs[] = {
        {0, image, 1, fragment, nullptr}, {1, sampled, 1, fragment, nullptr},
        {2, image, 1, fragment, nullptr}, {3, image, 1, fragment, nullptr},
        {4, image, 1, fragment, nullptr}, {5, image, 1, fragment, nullptr},
        {6, image, 1, fragment, nullptr}, {7, image, 1, fragment, nullptr}
    };
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = uint32_t(std::size(inputs));
    info.pBindings = inputs;
    check(vkCreateDescriptorSetLayout(device.handle, &info, nullptr, &bindings), "Create temporal AA bindings");
    const VkDescriptorPoolSize sizes[] = {{image, 7u*frames}, {sampled, frames}};
    VkDescriptorPoolCreateInfo create{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    create.poolSizeCount = uint32_t(std::size(sizes));
    create.pPoolSizes = sizes;
    create.maxSets = frames;
    check(vkCreateDescriptorPool(device.handle, &create, nullptr, &pool), "Create temporal AA pool");
    VkPushConstantRange range{fragment, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo pipe{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipe.setLayoutCount = 1;
    pipe.pSetLayouts = &bindings;
    pipe.pushConstantRangeCount = 1;
    pipe.pPushConstantRanges = &range;
    check(vkCreatePipelineLayout(device.handle, &pipe, nullptr, &layout), "Create temporal AA layout");
    // Both programs use one descriptor layout. Switching an individual
    // camera never requires pipeline creation or another descriptor pool.
    native = device.pipeline(layout, device.cameraFormat, {fullscreenVS,temporalAAPS}, Raster::Display);
    const VkFormat formats[] = {device.cameraFormat,hdrFormat};
    upscale = device.pipeline(layout, device.cameraFormat, {fullscreenVS,temporalScalePS}, Raster::Display, formats);
}

VkDescriptorSet TemporalAA::allocate(Device& device) {
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &bindings;
    VkDescriptorSet set{};
    check(vkAllocateDescriptorSets(device.handle, &alloc, &set), "Allocate temporal AA set");
    return set;
}

void TemporalAA::bind(Device& device, VkDescriptorSet set, VkSampler sampler, const Targets& targets,
                      const Targets& previous) const {
    constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    // The fallback path has no light history. Keep sampled bindings valid
    // using the active velocity attachment and set the push weight to zero.
    const auto sun = [&](const Targets& frame) {
        const auto visibility = frame.light.history[2].view;
        return visibility ? visibility : targets.gbuffer[3].view;
    };
    VkDescriptorImageInfo images[] = {
        {VK_NULL_HANDLE, targets.sceneSource().view, sampled}, {sampler, previous.resolved.view, sampled},
        {VK_NULL_HANDLE, targets.gbuffer[3].view, sampled}, {VK_NULL_HANDLE, targets.depth.view, readOnlyDepth},
        {VK_NULL_HANDLE, sun(targets), sampled}, {VK_NULL_HANDLE, sun(previous), sampled},
        {VK_NULL_HANDLE, previous.scaleState.view ? previous.scaleState.view : targets.gbuffer[3].view, sampled},
        {VK_NULL_HANDLE, targets.decalAge.view ? targets.decalAge.view : targets.gbuffer[3].view, sampled}
    };
    VkWriteDescriptorSet writes[std::size(images)]{};
    const uint32_t count = uint32_t(std::size(images));
    for (uint32_t i = 0; i < count; ++i) {
        auto& w = writes[i];
        w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = set;
        w.dstBinding = i;
        w.descriptorCount = 1;
        w.descriptorType = i == 1 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        w.pImageInfo = &images[i];
    }
    vkUpdateDescriptorSets(device.handle, count, writes, 0, nullptr);
}

void TemporalAA::record(VkCommandBuffer cmd, VkDescriptorSet set, const Targets& targets, VkExtent2D extent,
                        VkExtent2D raster,
                        const glm::mat4& current, const glm::mat4& previous, uint32_t phase, float gain, uint32_t stationary,
                        bool motion, float solarTravel, uint32_t overlayRegion, bool decals, float textureResponse) const {
    const float response = targets.light.history[2].view ?
        std::max(motion ? 0.85f : 0.f,std::clamp(solarTravel*12.f,0.f,1.f)) : 0.f;
    const bool scaled = targets.scaleState.view != VK_NULL_HANDLE;
    const Push push{previous * glm::inverse(current), {1.f/extent.width, 1.f/extent.height},
                    sample(phase,scaled), sample(phase ? phase-1 : 0,scaled), gain, phase,
                    {float(raster.width),float(raster.height)},stationary,uint32_t(motion),response,textureResponse,
                    uint32_t(decals),overlayRegion};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
    VkImageView views[] = {targets.resolved.view,targets.scaleState.view};
    fullscreen(cmd,extent,{views,scaled ? 2u : 1u},scaled ? upscale : native);
}

void TemporalAA::destroy(Device& device) {
    vkDestroyPipeline(device.handle, native, nullptr);
    vkDestroyPipeline(device.handle, upscale, nullptr);
    vkDestroyPipelineLayout(device.handle, layout, nullptr);
    vkDestroyDescriptorPool(device.handle, pool, nullptr);
    vkDestroyDescriptorSetLayout(device.handle, bindings, nullptr);
}
} // namespace cosmic::vk
