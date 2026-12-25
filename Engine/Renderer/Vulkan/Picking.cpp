#include "Picking.hpp"
#include "pickVS.h"
#include "pulledPickVS.h"
#include "pickPS.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <stdexcept>

namespace cosmic::vk {
namespace {
constexpr VkFormat idFormat = VK_FORMAT_R32G32B32A32_UINT;
constexpr VkExtent2D onePixel{1,1};
constexpr auto stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

// Instance bounds already include deformation. A single-pixel frustum
// rejects unrelated draws before sending anything to the GPU.
bool intersects(const visibility::Frustum& planes, const InstanceData& instance) {
    for (const auto& p : planes) {
        const auto corner = glm::mix(glm::vec3(instance.lower),glm::vec3(instance.upper),
                                     glm::greaterThan(glm::vec3(p),glm::vec3(0)));
        if (glm::dot(glm::vec3(p),corner)+p.w < 0) return false;
    }
    return true;
}
} // namespace

void PickStream::validatePosition(const PickRequest& request) {
    auto u = request.uv;
    if (!(u.x >= 0 && u.y >= 0 && u.x < 1 && u.y < 1))
        throw std::invalid_argument("Invalid picking coordinate");
}

void PickStream::validate(const PickRequest& request, size_t earlier) const {
    validatePosition(request);
    if (earlier >= entries.size()-count) throw std::length_error("Pick queue full, drain results using pollPick()");
}

PickStream::Entry* PickStream::submit(PickResult result) {
    auto& entry = entries[(head+count)%entries.size()];
    ++count;
    entry = {result,false};
    return &entry;
}

std::optional<PickResult> PickStream::poll() {
    if (!count || !entries[head].ready) return {};
    auto result = entries[head].result;
    --count;
    head = (head+1)%entries.size();
    return result;
}

bool Picking::supported(VkPhysicalDevice gpu) {
    VkFormatProperties props{};
    vkGetPhysicalDeviceFormatProperties(gpu,idFormat,&props);
    constexpr VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
    return (props.optimalTilingFeatures & needed) == needed;
}

void Picking::init(Device& device, VkPipelineLayout layout,std::span<const Draw> draws) {
    using Shader=std::span<const uint32_t>;
    pull=device.pullRasterUVs;
    const auto vertex=pull ? Shader(pulledPickVS) : Shader(pickVS);
    for (const auto& draw:draws) {
        const auto width=elementWidth(draw.topology);
        auto& pipeline=pipelines.at(width-1);
        if (!pipeline)
            pipeline=device.pipeline(layout,idFormat,{vertex,pickPS},Raster::Pick,{},listTopology(width));
    }
}

void Picking::destroy(Device& device) {
    for (auto handle:pipelines) vkDestroyPipeline(device.handle,handle,nullptr);
    pipelines = {};
}

void Picking::Frame::prepare(Device& device, VkExtent2D extent, const View& view, const RenderScene& world,
                             std::span<const Draw> draws, uint64_t geometryRevision, SceneStats& stats) {
    const auto& request = *view.pick;
    const auto output = glm::vec2(float(extent.width),float(extent.height));
    const auto origin = glm::vec2(view.viewport);
    const auto size = glm::round((origin+glm::vec2(view.viewport.z,view.viewport.w))*output) - glm::round(origin*output);
    const auto center = glm::floor(request.uv*size)+.5f;
    camera.emplace(view.camera(),view.cameraAspect(output.x/output.y));
    // Recenter the projection on this output pixel. The viewport and its
    // attachments are 1x1 even at high DPI. This projection has neither
    // temporal jitter nor a stochastic lens or shutter displacement.
    glm::mat4 crop(1);
    crop[0][0] = size.x;
    crop[1][1] = size.y;
    crop[3][0] = size.x-2.f*center.x;
    crop[3][1] = size.y-2.f*center.y;
    projection = crop*camera->viewProjection(true);
    const auto planes = visibility::extract(projection);
    metadata = {request.id,stats.submissionId,geometryRevision,world.id(),world.worldRevision(),center/size};
    visible.clear();
    for (size_t i = 0; i < draws.size(); ++i) {
        const auto& draw = draws[i];
        if (draw.hidden || (draw.alphaBlend && !(request.includePanes && (draw.pane || draw.transmission)))) continue;
        if (intersects(planes,world.records()[draw.instanceSlot])) visible.push_back(uint32_t(i));
    }
    stats.pickDraws = uint32_t(visible.size());
    if (readback.handle) return;
    try {
        device.image(ids,onePixel,idFormat,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                     VK_SAMPLE_COUNT_1_BIT);
        device.image(depth,onePixel,device.depthFormat,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,VK_SAMPLE_COUNT_1_BIT);
        device.buffer(readback,sizeof(glm::uvec4),VK_BUFFER_USAGE_TRANSFER_DST_BIT,true);
    } catch (...) {
        destroy(device);
        throw;
    }
}

void Picking::record(VkCommandBuffer cmd, const Frame& frame, VkPipelineLayout layout,
                     VkDescriptorSet textures, VkDescriptorSet scene, VkBuffer vertices, VkBuffer indices,
                     std::span<const Draw> draws) const {
    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    color.imageView = frame.ids.view;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.clearValue.color.uint32[0] = UINT32_MAX;
    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageView = frame.depth.view;
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth.clearValue.depthStencil.depth = 0;
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.layerCount = rendering.colorAttachmentCount = 1;
    rendering.renderArea.extent = onePixel;
    rendering.pColorAttachments = &color;
    rendering.pDepthAttachment = &depth;
    vkCmdBeginRendering(cmd,&rendering);
    const VkViewport viewport{0,0,1,1,0,1};
    vkCmdSetViewport(cmd,0,1,&viewport);
    vkCmdSetScissor(cmd,0,1,&rendering.renderArea);
    VkPipeline current{};
    const VkDescriptorSet sets[]{textures,scene};
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,2,sets,0,nullptr);
    constexpr VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd,0,1,&vertices,&offset);
    vkCmdBindIndexBuffer(cmd,indices,0,VK_INDEX_TYPE_UINT32);
    vkCmdPushConstants(cmd,layout,stages,0,sizeof(frame.projection),&frame.projection);
    for (auto i : frame.visible) {
        const auto& draw = draws[i];
        const auto pipeline=pipelines.at(elementWidth(draw.topology)-1);
        if (pipeline!=current) {
            vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);
            current=pipeline;
        }
        const uint32_t flags = (draw.surface()?0u:4u) | (draw.masked ? 1u : 0u) | (frame.camera->orthographic() ? 2u : 0u);
        const uint32_t packet[]{draw.primitiveIndex,draw.materialIndex,flags};
        vkCmdPushConstants(cmd,layout,stages,sizeof(frame.projection),sizeof(packet),packet);
        if (pull) vkCmdDraw(cmd,draw.mesh.indexCount,1,draw.mesh.firstIndex,draw.instanceSlot);
        else vkCmdDrawIndexed(cmd,draw.mesh.indexCount,1,draw.mesh.firstIndex,0,draw.instanceSlot);
    }
    vkCmdEndRendering(cmd);
}

void Picking::Frame::copy(VkCommandBuffer cmd) const {
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    copy.imageExtent = {1,1,1};
    vkCmdCopyImageToBuffer(cmd,ids.handle,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,readback.handle,1,&copy);
}

void Picking::Frame::resolve(Device& device) {
    if (!pending) return;
    read(device,pending->result);
    pending->ready = true;
    pending = nullptr;
}

void Picking::Frame::read(Device& device, PickResult& result) const {
    check(vmaInvalidateAllocation(device.allocator,readback.allocation,0,VK_WHOLE_SIZE),"Read selection result");
    glm::uvec4 pixel{};
    std::memcpy(&pixel,readback.mapped,sizeof(pixel));
    if (pixel.x != UINT32_MAX) {
        const auto sample = std::bit_cast<float>(pixel.w);
        const auto z = camera->orthographic() ?
            glm::mix(camera->farClip(),camera->nearClip(),glm::clamp(sample,0.f,1.f)) : sample;
        result.hit = PickHit{{result.scene,pixel.x,pixel.y},pixel.z,camera->unproject({result.uv,z}),z};
    }
}

void Picking::Frame::destroy(Device& device) {
    device.destroy(ids);
    device.destroy(depth);
    device.destroy(readback);
}

} // namespace cosmic::vk
