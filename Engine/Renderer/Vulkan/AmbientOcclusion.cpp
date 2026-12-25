#include "AmbientOcclusion.hpp"
#include "TargetBatch.hpp"
#include "FrameGraph.hpp"
#include "Fullscreen.hpp"
#include "fullscreenVS.h"
#include "depthPyramidPS.h"
#include "gtaoPS.h"
#include "gtaoSpatialPS.h"
#include "gtaoTemporalPS.h"
#include <glm/gtc/matrix_transform.hpp>

namespace cosmic::vk {
namespace {
constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

struct Reduction {
    glm::vec2 inverseDepth;
    float radius;
    uint32_t first;
    VkExtent2D sourceSize, destSize;
};
static_assert(sizeof(Reduction) == 32 && offsetof(Reduction, sourceSize) == 16);
struct Parameters {
    glm::mat4 worldToView;
    glm::vec2 tanHalfFov;
    float radius;
    uint32_t phase;
    VkExtent2D extent;
    uint32_t maxLevel, orthographic;
    glm::vec2 clip;
};
static_assert(sizeof(Parameters) == 104 && offsetof(Parameters, extent) == 80);

} // namespace

void AmbientTargets::allocatePyramid(TargetBatch& device, VkExtent2D extent) {
    const auto count = levelCount(extent);
    device.image(pyramid, extent, pyramidFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                 VK_SAMPLE_COUNT_1_BIT, count);
    levels.resize(count);
}

void AmbientTargets::bindPyramid(Device& device, VkDescriptorSetLayout layout, VkImageView depth) {
    const auto count = uint32_t(levels.size());
    for (uint32_t i = 0; i < count; ++i)
        levels[i] = device.imageView(pyramid.handle, pyramidFormat, VK_IMAGE_ASPECT_COLOR_BIT, i);
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, count};
    VkDescriptorPoolCreateInfo create{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    create.maxSets = count;
    create.poolSizeCount = 1;
    create.pPoolSizes = &size;
    check(vkCreateDescriptorPool(device.handle, &create, nullptr, &pool), "Create depth mip pool");
    std::vector<VkDescriptorSetLayout> layouts(count, layout);
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = pool;
    alloc.descriptorSetCount = count;
    alloc.pSetLayouts = layouts.data();
    inputs.resize(count);
    check(vkAllocateDescriptorSets(device.handle, &alloc, inputs.data()), "Allocate depth mip bindings");
    for (uint32_t i = 0; i < count; ++i) {
        VkDescriptorImageInfo info{VK_NULL_HANDLE, i ? levels[i - 1] : depth, i ? sampled : readOnlyDepth};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = inputs[i];
        write.descriptorCount = 1;
        write.descriptorType = size.type;
        write.pImageInfo = &info;
        vkUpdateDescriptorSets(device.handle, 1, &write, 0, nullptr);
    }
}

void AmbientTargets::destroy(Device& device) {
    vkDestroyDescriptorPool(device.handle, pool, nullptr);
    pool = {};
    inputs.clear();
    for (auto view : levels) vkDestroyImageView(device.handle, view, nullptr);
    levels.clear();
    device.destroy(pyramid);
    device.destroy(raw);
    device.destroy(spatial);
    device.destroy(history);
}

void AmbientOcclusion::init(Device& device, VkPipelineLayout scene, AmbientMode requested, float meters) {
    mode = requested;
    radius = meters;
    if (mode == AmbientMode::Off) return;
    VkDescriptorSetLayoutBinding input{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo bindings{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    bindings.bindingCount = 1;
    bindings.pBindings = &input;
    check(vkCreateDescriptorSetLayout(device.handle, &bindings, nullptr, &inputLayout), "Create depth mip input layout");
    VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Reduction)};
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.setLayoutCount = 1;
    layout.pSetLayouts = &inputLayout;
    layout.pushConstantRangeCount = 1;
    layout.pPushConstantRanges = &range;
    check(vkCreatePipelineLayout(device.handle, &layout, nullptr, &pyramidLayout), "Create depth reduction layout");
    reduce = device.pipeline(pyramidLayout, pyramidFormat, {fullscreenVS, depthPyramidPS}, Raster::Display);
    horizons = device.pipeline(scene, ambientFormat, {fullscreenVS, gtaoPS}, Raster::Display);
    filter = device.pipeline(scene, ambientFormat, {fullscreenVS, gtaoSpatialPS}, Raster::Display);
    if (mode == AmbientMode::Temporal)
        temporal = device.pipeline(scene, hdrFormat, {fullscreenVS, gtaoTemporalPS}, Raster::Display);
}

void AmbientOcclusion::destroy(Device& device) {
    for (auto pipeline : {reduce, horizons, filter, temporal})
        vkDestroyPipeline(device.handle, pipeline, nullptr);
    vkDestroyPipelineLayout(device.handle, pyramidLayout, nullptr);
    vkDestroyDescriptorSetLayout(device.handle, inputLayout, nullptr);
}

void AmbientOcclusion::initializeHistory(VkCommandBuffer cmd, const Image& current, const Image& previous) const {
    // The first frame won't sample history, but both descriptors must already
    // have valid layouts. Subsequent reads and overwrites are graph ordered.
    prepareSample(cmd, current.handle, 0, rg::Access::Undefined);
    prepareSample(cmd, previous.handle, 0, rg::Access::Undefined);
}

void AmbientOcclusion::build(VkCommandBuffer cmd, VkExtent2D extent, const AmbientTargets& targets,
                             const glm::mat4& camera, CameraProjection projection) const {
    const auto inverse = glm::inverse(camera);
    VkExtent2D source = extent;
    for (uint32_t i = 0; i < targets.levels.size(); ++i) {
        const VkExtent2D dest{std::max(1u, extent.width >> i), std::max(1u, extent.height >> i)};
        const auto parallel=projection.orthographicHeight>0;
        const auto depth=parallel ? glm::vec2(projection.nearClip,projection.farClip) :
                                    glm::vec2(inverse[2][3],inverse[3][3]);
        const Reduction constants{depth, radius, i ? 0u : (parallel ? 2u : 1u), source, dest};
        if (i) prepareSample(cmd, targets.pyramid.handle, i - 1, rg::Access::ColorWrite);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pyramidLayout, 0, 1, &targets.inputs[i], 0, nullptr);
        vkCmdPushConstants(cmd, pyramidLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(constants), &constants);
        fullscreen(cmd, dest, targets.levels[i], reduce);
        source = dest;
    }
}

void AmbientOcclusion::draw(VkCommandBuffer cmd, VkExtent2D extent, VkPipelineLayout scene, VkDescriptorSet set,
                            const View& view, uint32_t phase, VkPipeline pipeline, VkImageView output) const {
    const auto aspect = float(extent.width)/extent.height;
    const auto span = view.imageHalfHeight(aspect);
    const Parameters parameters{glm::lookAt(view.eye, view.target, view.up),
        {span * view.cameraAspect(aspect),-span}, radius, phase, extent, levelCount(extent)-1,
        uint32_t(view.orthographicHeight>0),{view.nearClip,view.farClip}};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, scene, 2, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd, scene, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                       0, sizeof(parameters), &parameters);
    fullscreen(cmd, extent, output, pipeline);
}
} // namespace cosmic::vk
