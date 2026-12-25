#include "TextureFeedback.hpp"
#include "PipelineBatch.hpp"
#include "textureFeedbackCS.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace cosmic::vk {
namespace {
struct Push {
    glm::mat4 projection;
    VkExtent2D size, tiles;
    uint32_t width;
    float tailSide, anisotropy;
};
static_assert(sizeof(Push) == 92 && offsetof(Push, width) == 80);
constexpr auto stride = sizeof(glm::uvec2);
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
uint32_t divUp(uint32_t size, uint32_t width) { return 1u+(size-1u)/width; }
}

bool TextureFeedback::supported(const Device& device) {
    // Four scene buffers, three geometry streams and one result.
    return device.indirect.compute && device.limits.maxPerStageDescriptorStorageBuffers >= 8 &&
           device.limits.maxDescriptorSetStorageBuffers >= 8 && device.maxStorageRange >= stride;
}

void TextureFeedback::init(Device& device, PipelineBatch& batch, VkDescriptorSetLayout scene,
                           VkDescriptorSetLayout deferred, const Geometry& geometry) {
    const auto& source = *geometry.textures;
    const auto color = source.colorSide > geometry.baseColor.size ? geometry.baseColor.size : UINT32_MAX;
    const auto maps = source.surfaceSide > geometry.surface.size ? geometry.surface.size : UINT32_MAX;
    tailSide = float(std::min(color,maps));
    if (source.halfBudgetBytes)
        mipGap = std::log2(float(std::min(source.colorSide,source.surfaceSide))/tailSide);
    anisotropy = device.anisotropy ? std::min(device.limits.maxSamplerAnisotropy,8.f) : 1.f;
    VkDescriptorSetLayoutBinding binding{0,storage,1,compute,nullptr};
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = 1;
    info.pBindings = &binding;
    check(vkCreateDescriptorSetLayout(device.handle,&info,nullptr,&output),"Create texture feedback layout");
    VkDescriptorSetLayout sets[]{output,scene,deferred};
    VkPushConstantRange range{compute,0,sizeof(Push)};
    VkPipelineLayoutCreateInfo create{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    create.pSetLayouts = sets;
    create.setLayoutCount = 3;
    create.pushConstantRangeCount = 1;
    create.pPushConstantRanges = &range;
    check(vkCreatePipelineLayout(device.handle,&create,nullptr,&layout),"Create texture feedback pipeline layout");
    batch.compute(pipeline,layout,textureFeedbackCS,"textureFeedback");
}

void TextureFeedback::allocate(Device& device, VkDescriptorPool pool, Frame& frame) {
    frame.mipGap = mipGap;
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &output;
    check(vkAllocateDescriptorSets(device.handle,&alloc,&frame.set),"Allocate texture feedback set");
}

void TextureFeedback::Frame::prepare(Device& device, VkExtent2D extent) {
    // Increase the sampling stride on very large outputs. At most two
    // MiB of mapped result storage per camera per frame in flight.
    const auto limit = std::min<size_t>(device.maxStorageRange/stride,262144);
    raster = extent;
    width = 8;
    for (;;) {
        tiles = {divUp(raster.width,width),divUp(raster.height,width)};
        if (uint64_t(tiles.width)*tiles.height <= limit) break;
        width *= 2;
    }
    const auto count = size_t(tiles.width)*tiles.height;
    if (count <= capacity) return;
    const size_t size = std::min(limit,std::bit_ceil(count));
    Buffer candidate;
    device.buffer(candidate,size*stride,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,true);
    VkDescriptorBufferInfo info{candidate.handle,0,size*stride};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set;
    write.descriptorCount = 1;
    write.descriptorType = storage;
    write.pBufferInfo = &info;
    vkUpdateDescriptorSets(device.handle,1,&write,0,nullptr);
    device.destroy(readback);
    readback = candidate;
    capacity = size;
}

void TextureFeedback::record(VkCommandBuffer cmd, const Frame& frame, VkDescriptorSet scene, VkDescriptorSet deferred,
                             const glm::mat4& projection) const {
    const Push push{projection,frame.raster,frame.tiles,frame.width,tailSide,anisotropy};
    const VkDescriptorSet sets[]{frame.set,scene,deferred};
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline);
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,layout,0,3,sets,0,nullptr);
    vkCmdPushConstants(cmd,layout,compute,0,sizeof(push),&push);
    vkCmdDispatch(cmd,divUp(frame.tiles.width,8),divUp(frame.tiles.height,8),1);
}

void TextureFeedback::Frame::submitted(const RenderScene& world, const View& view) {
    pose = view.camera();
    viewport = view.viewport;
    cut = view.cut;
    scene = world.id();
    topology = world.topologyRevision();
    visibility = world.visibilityRevision();
}

void TextureFeedback::Frame::resolve(Device& device, streaming::Feedback& result, const RenderScene& world,
                                    std::span<const Draw> draws, uint32_t layers) {
    if (!scene) return;
    // The visibility buffer indexes the old draw array. A changed
    // topology can reuse the same packet number for a different object.
    // A visibility toggle keeps the index but may uncover another layer.
    if (scene == world.id() && topology == world.topologyRevision() && visibility == world.visibilityRevision()) {
        const auto count = size_t(tiles.width)*tiles.height;
        check(vmaInvalidateAllocation(device.allocator,readback.allocation,0,count*stride),"Read texture demand");
        result.weights.assign(layers,0.f);
        if (mipGap > 0) result.finest.assign(layers,0.f);
        const auto* hits = static_cast<const glm::uvec2*>(readback.mapped);
        for (unsigned y = 0; y < tiles.height; ++y) {
            const auto h = std::min(width,raster.height-y*width);
            for (unsigned x = 0; x < tiles.width; ++x) {
                const auto hit = hits[size_t(y)*tiles.width+x];
                if (hit.x >= draws.size() || draws[hit.x].hidden) continue;
                const auto weight = std::bit_cast<float>(hit.y);
                if (!(std::isfinite(weight) && weight > 0)) continue;
                const auto layer = uint32_t(world.materials()[draws[hit.x].materialIndex].parameters.x);
                const auto area = float(h)*std::min(width,raster.width-x*width);
                result.weights[layer] += std::min(weight,4.f*area);
                // Trilinear sampling uses mip zero with weight
                // saturate(1 - log2(footprint in full-size texels)).
                if (mipGap > 0) result.finest[layer] += std::clamp(weight-mipGap*area,0.f,area);
            }
        }
        if (mipGap > 0) result.integrate(pose,cut || result.scene != scene || result.topology != topology ||
                                        result.visibility != visibility || result.viewport != viewport ||
                                        result.samples != count || result.pixels != float(raster.width)*raster.height);
        result.camera = pose;
        result.viewport = viewport;
        result.scene = scene;
        result.topology = topology;
        result.visibility = visibility;
        result.samples = uint32_t(count);
        result.pixels = float(raster.width)*raster.height;
    }
    scene = 0;
}

void TextureFeedback::destroy(Device& device) {
    vkDestroyPipeline(device.handle,pipeline,nullptr);
    vkDestroyPipelineLayout(device.handle,layout,nullptr);
    vkDestroyDescriptorSetLayout(device.handle,output,nullptr);
}
} // namespace cosmic::vk
