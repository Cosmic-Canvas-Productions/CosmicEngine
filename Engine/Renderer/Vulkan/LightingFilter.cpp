#include "LightingFilter.hpp"
#include "PipelineBatch.hpp"
#include "TargetBatch.hpp"
#include "Fullscreen.hpp"
#include "fullscreenVS.h"
#include "reprojectLightPS.h"
#include "wavelet1PS.h"
#include "wavelet2PS.h"
#include "wavelet4PS.h"
#include "wavelet8PS.h"

namespace cosmic::vk {
void LightTargets::allocate(TargetBatch& device, VkExtent2D extent, bool grouped) {
    constexpr auto raster = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    auto add = [&](Image& img, VkImageUsageFlags extra = 0) {
        device.image(img,extent,hdrFormat,raster | extra,VK_SAMPLE_COUNT_1_BIT);
    };
    for (size_t i = 0; i < raw.size(); ++i)
        add(raw[i],grouped && i < 2 ? VK_IMAGE_USAGE_STORAGE_BIT : 0);
    for (auto& img : history) add(img);
    for (auto& img : filtered) add(img);
    if (grouped)
        device.gpu.localBuffer(work,RayQueue::bytes(extent),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                          VK_BUFFER_USAGE_TRANSFER_DST_BIT);
}

void LightTargets::bind(Device& device, VkDescriptorSet set, const LightTargets& prior) const {
    // Keep in sync with LightTargets.slang. Each shader statically uses
    // only its input attachments, never the active render targets.
    std::array<VkDescriptorImageInfo, LightingFilter::bindingCount+2> info{};
    std::array<VkWriteDescriptorSet, LightingFilter::bindingCount+3> writes{};
    uint32_t i = 0;
    auto add = [&](const auto& images) {
        for (const auto& img : images) {
            info[i] = {VK_NULL_HANDLE, img.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            auto& w = writes[i];
            w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = set;
            w.dstBinding = 8 + i;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            w.pImageInfo = &info[i++];
        }
    };
    add(raw);
    add(prior.history);
    add(history);
    add(filtered);
    VkDescriptorBufferInfo list{work.handle,0,VK_WHOLE_SIZE};
    if (work.handle) {
        // The raw pair becomes sampled only after the graph transitions
        // the compute outputs to their temporal reconstruction layouts.
        for (uint32_t j = 0; j < 2; ++j) {
            info[i] = {VK_NULL_HANDLE,raw[j].view,VK_IMAGE_LAYOUT_GENERAL};
            auto& w = writes[i];
            w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = set;
            w.dstBinding = 25+j;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            w.pImageInfo = &info[i++];
        }
        auto& w = writes[i++];
        w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = set;
        w.dstBinding = 27;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w.pBufferInfo = &list;
    }
    vkUpdateDescriptorSets(device.handle, i, writes.data(), 0, nullptr);
}

void LightTargets::destroy(Device& device) {
    device.destroy(work);
    for (auto& img : raw) device.destroy(img);
    for (auto& img : filtered) device.destroy(img);
    for (auto& img : history) device.destroy(img);
}

void LightingFilter::init(Device& device, PipelineBatch& batch, VkPipelineLayout layout, const RayShaders& shaders) {
    const std::span<const uint32_t> code[] = {shaders.gather, shaders.gatherDirect, reprojectLightPS, wavelet1PS, wavelet2PS, wavelet4PS, wavelet8PS};
    const uint32_t count[] = {shaders.gatherDirect.empty() ? 3u : 2u,1,4,3,2,2,2};
    const VkFormat formats[] = {hdrFormat, hdrFormat, hdrFormat, hdrFormat};
    static constexpr std::array names{"gather","directLight","reprojectLight","wavelet1","wavelet2","wavelet4","wavelet8"};
    static_assert(names.size()==std::size(code));
    for (size_t i = queue ? 1u : 0u; i < pipelines.size(); ++i)
        if (!code[i].empty()) batch.graphics(pipelines[i], layout, hdrFormat, {fullscreenVS, code[i]},
                                             Raster::Display, {formats, count[i]}, names[i]);
    thinSheets = device.thinSheets;
    if (!queue && !shaders.gatherFilm.empty())
        batch.graphics(gatherFilm, layout, hdrFormat, {fullscreenVS, shaders.gatherFilm},
                       Raster::Display, {formats, count[0]}, "gatherFilm");
    if (!shaders.gatherDirect.empty() && !shaders.gatherDirectFilm.empty())
        batch.graphics(gatherDirectFilm, layout, hdrFormat, {fullscreenVS, shaders.gatherDirectFilm},
                       Raster::Display, {}, "directLightFilm");
}

void LightingFilter::record(VkCommandBuffer cmd, FilterStep step, VkPipelineLayout layout, VkExtent2D extent,
                            const LightTargets& targets, const glm::mat4& camera, const View& view,
                            std::span<const VkDescriptorSet> sets, uint32_t sunCells) const {
    const bool layers = thinSheets || view.lighting.film.coverage > 0;
    if (queue && step == FilterStep::Gather) {
        queue.record(cmd,extent,targets.work.handle,camera,view,sets,layers);
        return;
    }
    // The full-screen direct shader uses the draw's material word for
    // an optional shadow footprint. Other passes use only the view.
    struct Push { glm::mat4 camera; glm::vec4 eye; uint32_t sunCells; };
    static_assert(offsetof(Push,sunCells) == 80);
    const Push push{camera, {view.eye, view.time}, step == FilterStep::Direct ? sunCells : 0u};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, uint32_t(sets.size()), sets.data(), 0, nullptr);
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
    std::span<const Image> images;
    switch (step) {
    case FilterStep::Gather:    images = {targets.raw.data(),split() ? 2u : 3u}; break;
    case FilterStep::Direct:    images = {targets.raw.data()+2,1}; break;
    case FilterStep::Reproject: images = targets.history; break;
    case FilterStep::Blur1:     images = targets.filtered; break;
    case FilterStep::Blur2:
    case FilterStep::Blur8:     images = {targets.raw.data(), 2}; break;
    case FilterStep::Blur4:     images = {targets.filtered.data(), 2}; break;
    }
    VkImageView views[4]{};
    for (size_t i = 0; i < images.size(); ++i) views[i] = images[i].view;
    VkPipeline layered = VK_NULL_HANDLE;
    if (layers) {
        if (step == FilterStep::Gather) layered = gatherFilm;
        if (step == FilterStep::Direct) layered = gatherDirectFilm;
    }
    fullscreen(cmd, extent, {views,images.size()}, pipelines[size_t(step)], layered);
}

void LightingFilter::destroy(Device& device) {
    queue.destroy(device);
    for (auto pipe : pipelines) vkDestroyPipeline(device.handle, pipe, nullptr);
    vkDestroyPipeline(device.handle, gatherFilm, nullptr);
    vkDestroyPipeline(device.handle, gatherDirectFilm, nullptr);
}
} // namespace cosmic::vk
