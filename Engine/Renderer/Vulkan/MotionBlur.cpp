#include "MotionBlur.hpp"
#include "PipelineBatch.hpp"
#include "TargetBatch.hpp"
#include "Fullscreen.hpp"
#include "TemporalAA.hpp"
#include "motionBoundsPS.h"
#include "motionDilatePS.h"
#include "motionResolvePS.h"
#include "fullscreenVS.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace cosmic::vk {
namespace {
constexpr auto fragment = VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr auto image = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
constexpr auto sampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
struct Push {
    glm::mat4 previousFromRay;
    glm::uvec2 size;
    glm::vec2 jitter;
    float halfTime, limit;
    uint32_t useVelocity, pairs;
    glm::uvec2 sourceSize;
    glm::vec2 sampleOffset;
    float farClip;
    uint32_t orthographic;
};
static_assert(sizeof(Push) == 120 && offsetof(Push,halfTime) == 80);
} // namespace

void ExposureMotion::validate(const Shutter& shutter) {
    if (!(shutter.fraction >= 0 && shutter.fraction <= 1))
        throw std::invalid_argument("Shutter fraction must be in [0,1]");
    if (shutter.fraction && shutter.previous && !shutter.previous->valid())
        throw std::invalid_argument("Invalid previous camera pose for shutter");
}

ExposureMotion ExposureMotion::prepare(const View& view, VkExtent2D extent, bool deferred, bool temporal,
                                       const glm::mat4& previous, glm::vec3 oldEye, uint32_t phase,
                                       VkExtent2D raster, bool scaled) {
    const auto& shutter = view.shutter;
    validate(shutter);
    ExposureMotion result{previous,oldEye};
    if (!raster.width || !raster.height) raster = extent;
    result.raster = {raster.width,raster.height};
    if (!shutter.fraction) return result;
    result.fraction = shutter.fraction;
    if (shutter.previous) {
        const auto& p = *shutter.previous;
        if ((p.projection.orthographicHeight>0)!=(view.orthographicHeight>0))
            throw std::invalid_argument("Cannot interpolate between parallel and perspective shutter samples");
        result.previous = CameraFrame(p,view.cameraAspect(float(extent.width)/extent.height)).viewProjection(deferred);
        result.eye = p.eye;
        return result;
    }
    if (!phase || view.cut) {
        result.fraction = 0;
        return result;
    }
    result.fromGeometry = deferred;
    if (temporal) {
        const auto prior = TemporalAA::sample(phase-1,scaled);
        result.previous = TemporalAA::jitter(previous,-prior,raster);
        const auto current = TemporalAA::sample(phase,scaled);
        result.jitterDelta = (current-prior)*glm::vec2(extent.width,extent.height)/glm::vec2(result.raster);
        if (scaled) result.sampleOffset = current;
    }
    return result;
}

// Map (u_ndc, v_ndc, 1, 1/z) directly to the prior clip frame.
// Infinite directions use 1/z = 0, removing camera translation.
glm::mat4 ExposureMotion::reproject(const View& view, VkExtent2D extent, const glm::mat4& previous) {
    const auto axis = glm::normalize(view.target-view.eye);
    const auto right = glm::normalize(glm::cross(axis,view.up));
    const auto aspect = float(extent.width)/extent.height;
    const float h = view.imageHalfHeight(aspect);
    const float w = h*view.cameraAspect(aspect);
    const glm::mat4 world{glm::vec4(right*w,0),glm::vec4(glm::cross(axis,right)*h,0),
                          glm::vec4(axis,0),glm::vec4(view.eye,1)};
    return previous*world;
}

void MotionTargets::allocate(TargetBatch& device, VkExtent2D size) {
    grid = {(size.width+15)/16,(size.height+15)/16};
    constexpr auto flags = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    device.image(tiles,grid,hdrFormat,flags,VK_SAMPLE_COUNT_1_BIT);
    device.image(neighborhood,grid,hdrFormat,flags,VK_SAMPLE_COUNT_1_BIT);
    device.image(result,size,device.cameraFormat,flags | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,VK_SAMPLE_COUNT_1_BIT);
}

void MotionTargets::destroy(Device& device) {
    device.destroy(tiles);
    device.destroy(neighborhood);
    device.destroy(result);
}

void MotionBlur::init(Device& device, PipelineBatch& batch, uint32_t frames, RayQuality quality) {
    samples = quality == RayQuality::Balanced ? 8u : quality == RayQuality::High ? 16u : 32u;
    VkDescriptorSetLayoutBinding entries[] = {
        {0,image,1,fragment,nullptr},{1,image,1,fragment,nullptr},
        {2,image,1,fragment,nullptr},{3,image,1,fragment,nullptr},{4,sampled,1,fragment,nullptr}
    };
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = uint32_t(std::size(entries));
    info.pBindings = entries;
    check(vkCreateDescriptorSetLayout(device.handle,&info,nullptr,&bindings),"Create motion blur bindings");
    const VkDescriptorPoolSize sizes[] = {{image,4*frames},{sampled,frames}};
    VkDescriptorPoolCreateInfo create{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    create.poolSizeCount = uint32_t(std::size(sizes));
    create.pPoolSizes = sizes;
    create.maxSets = frames;
    check(vkCreateDescriptorPool(device.handle,&create,nullptr,&pool),"Create motion blur pool");
    VkPushConstantRange range{fragment,0,sizeof(Push)};
    VkPipelineLayoutCreateInfo pipe{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipe.setLayoutCount = 1;
    pipe.pSetLayouts = &bindings;
    pipe.pushConstantRangeCount = 1;
    pipe.pPushConstantRanges = &range;
    check(vkCreatePipelineLayout(device.handle,&pipe,nullptr,&layout),"Create motion blur layout");
    batch.graphics(reduce,layout,hdrFormat,{fullscreenVS,motionBoundsPS},Raster::Display,{},"motionBounds");
    batch.graphics(dilate,layout,hdrFormat,{fullscreenVS,motionDilatePS},Raster::Display,{},"motionDilate");
    batch.graphics(resolve,layout,device.cameraFormat,{fullscreenVS,motionResolvePS},Raster::Display,{},"motionResolve");
}

VkDescriptorSet MotionBlur::allocate(Device& device) const {
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &bindings;
    VkDescriptorSet result{};
    check(vkAllocateDescriptorSets(device.handle,&alloc,&result),"Allocate motion blur set");
    return result;
}

void MotionBlur::bind(Device& device, VkDescriptorSet set, VkSampler sampler,
                      const MotionTargets& targets, const Image& scene, const Image& velocity) const {
    constexpr auto read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkDescriptorImageInfo images[] = {
        {VK_NULL_HANDLE,scene.view,read},{VK_NULL_HANDLE,velocity.view ? velocity.view : scene.view,read},
        {VK_NULL_HANDLE,targets.tiles.view,read},{VK_NULL_HANDLE,targets.neighborhood.view,read},
        {sampler,scene.view,read}
    };
    VkWriteDescriptorSet writes[std::size(images)]{};
    for (uint32_t i = 0; i < std::size(images); ++i) {
        auto& w = writes[i];
        w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = set;
        w.dstBinding = i;
        w.descriptorCount = 1;
        w.descriptorType = i == 4 ? sampled : image;
        w.pImageInfo = &images[i];
    }
    vkUpdateDescriptorSets(device.handle,uint32_t(std::size(writes)),writes,0,nullptr);
}

void MotionBlur::record(VkCommandBuffer cmd, VkDescriptorSet set, uint32_t operation,
                        VkExtent2D size, const MotionTargets& targets, const View& view,
                        const ExposureMotion& motion) const {
    float limit = samples == 8 ? 16.f : samples == 16 ? 32.f : 48.f;
    const Push push{ExposureMotion::reproject(view,size,motion.previous),{size.width,size.height},
                    motion.jitterDelta,0.5f*motion.fraction,limit,uint32_t(motion.fromGeometry),samples,
                    motion.raster,motion.sampleOffset,view.farClip,uint32_t(view.orthographicHeight>0)};
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,1,&set,0,nullptr);
    vkCmdPushConstants(cmd,layout,fragment,0,sizeof(push),&push);
    if (operation == 0) fullscreen(cmd,targets.grid,targets.tiles.view,reduce);
    else if (operation == 1) fullscreen(cmd,targets.grid,targets.neighborhood.view,dilate);
    else fullscreen(cmd,size,targets.result.view,resolve);
}

void MotionBlur::destroy(Device& device) {
    vkDestroyPipeline(device.handle,reduce,nullptr);
    vkDestroyPipeline(device.handle,dilate,nullptr);
    vkDestroyPipeline(device.handle,resolve,nullptr);
    vkDestroyPipelineLayout(device.handle,layout,nullptr);
    vkDestroyDescriptorPool(device.handle,pool,nullptr);
    vkDestroyDescriptorSetLayout(device.handle,bindings,nullptr);
}
} // namespace cosmic::vk
