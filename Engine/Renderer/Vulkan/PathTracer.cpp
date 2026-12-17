#include "PathTracer.hpp"
#include "PipelineBatch.hpp"
#include "Fullscreen.hpp"
#include "FrameGraph.hpp"
#include "fullscreenVS.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace cosmic::vk {
namespace {
struct ReferencePush {
    glm::mat4 viewProjection;
    glm::vec4 eyeTime;
    uint32_t materialIndex, sampleBase, sampleCount, bounces;
    uint32_t firstSample, seed;
    float apertureRadius, focusDistance, historyScale;
    Iris iris;
};
static_assert(sizeof(ReferencePush) == 128 && offsetof(ReferencePush, iris) == 116 && offsetof(ReferencePush, sampleBase) == 84);
} // namespace

void PathTracer::init(Device& device, PipelineBatch& batch, VkPipelineLayout layout, std::span<const uint32_t> shader, PathSettings options,
                      std::span<const VkDescriptorSetLayout> computeSets) {
    if (options.samplesPerFrame < 1 || options.samplesPerFrame > 8 || options.bounces > 16)
        throw std::invalid_argument("Path tracing supports 1 to 8 samples per frame and 0 to 16 indirect bounces");
    settings = options;
    if (computeSets.empty()) {
        batch.graphics(pipeline, layout, referenceFormat, {fullscreenVS, shader}, Raster::Display, {}, "pathTrace");
    } else {
        const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(ReferencePush)};
        VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        info.setLayoutCount = uint32_t(computeSets.size());
        info.pSetLayouts = computeSets.data();
        info.pushConstantRangeCount = 1;
        info.pPushConstantRanges = &range;
        check(vkCreatePipelineLayout(device.handle,&info,nullptr,&computeLayout),"Create software reference layout");
        batch.compute(pipeline, computeLayout,shader,"pathTrace");
    }
}

void PathHistory::validateExposure(const PathSettings& settings, const ExposureSlice& slice, bool history) const {
    // One explicit exposure follows a changing world, lens and camera.
    // Never mix discontinuous submissions or two output images.
    slice.validate();
    if (slice.index && (!history || !lastSlice || !slice.follows(*lastSlice) ||
                        samples != uint64_t(slice.index)*settings.samplesPerFrame))
        throw std::invalid_argument("Interrupted path exposure, restart this image at slice zero");
}

void PathHistory::prepare(const PathSettings& settings, const RenderScene& world, const View& view, const glm::mat4& current, bool history,
                         const glm::mat4& prior, float shutter) {
    photography::validate(view.apertureRadius,view.focusDistance,view.iris);
    const auto& light = view.lighting;
    const auto lens = glm::vec2(view.apertureRadius, view.focusDistance);
    if (view.exposure) {
        const auto& slice = *view.exposure;
        validateExposure(settings,slice,history);
        if (!slice.index) samples = 0;
    } else if (lastSlice || !history || current != previous || world.worldRevision() != revision ||
               previousDuration != shutter || (shutter > 0 && prior != previousShutter) ||
               lens != optics || view.iris != iris || !illumination.matches(light) || fog != view.fog)
        samples = 0;
    if (uint64_t(settings.firstSample)+samples+settings.samplesPerFrame > (1ull<<32) ||
        samples > UINT32_MAX-settings.samplesPerFrame)
        throw std::overflow_error("Reference sequence exhausted");
    previous = current;
    previousDuration = shutter;
    previousShutter = prior;
    optics = lens;
    iris = view.iris;
    fog = view.fog;
    illumination.assign(light);
    // Changing camera gain or display view preserves all incident samples.
    const auto exposure = light.compensation - light.ev100;
    ratio = samples ? std::exp2(exposure - stops) : 1.f;
    stops = exposure;
}

void PathTracer::record(VkCommandBuffer cmd, VkPipelineLayout layout, VkExtent2D extent, VkImageView output,
                        const glm::mat4& camera, const View& view, std::span<const VkDescriptorSet> sets,
                        const PathHistory& history) const {
    const ReferencePush constants{camera, {view.eye, view.time}, 0, history.samples, settings.samplesPerFrame, settings.bounces,
                                 settings.firstSample, settings.seed, history.optics.x, history.optics.y, history.ratio, history.iris};
    if (computeLayout) {
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,computeLayout,0,uint32_t(sets.size()),sets.data(),0,nullptr);
        vkCmdPushConstants(cmd,computeLayout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(constants),&constants);
        vkCmdDispatch(cmd,(extent.width+7)/8,(extent.height+7)/8,1);
        return;
    }
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, uint32_t(sets.size()), sets.data(), 0, nullptr);
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(constants), &constants);
    fullscreen(cmd, extent, output, pipeline);
}

void PathHistory::submitted(const PathSettings& settings, const RenderScene& world, const View& view) {
    lastSlice = view.exposure;
    revision = world.worldRevision();
    samples += settings.samplesPerFrame;
}

void PathTracer::destroy(Device& device) {
    vkDestroyPipeline(device.handle, pipeline, nullptr);
    vkDestroyPipelineLayout(device.handle, computeLayout, nullptr);
}
} // namespace cosmic::vk
