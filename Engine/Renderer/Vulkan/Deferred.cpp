#include "Deferred.hpp"

#include <algorithm>
#include <bit>
#include <stdexcept>

namespace cosmic::vk {
namespace {
constexpr auto fragment = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
constexpr auto both = fragment | VK_SHADER_STAGE_VERTEX_BIT;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto sampled = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;

struct Camera {
    glm::mat4 inverse, previous;
    glm::vec2 texel;
    uint32_t history, debug;
    uint32_t ambient, iteration, points, phase;
    glm::vec4 gainEye;
    glm::uvec4 sampling, pose;
};
static_assert(sizeof(Camera) == 208 && offsetof(Camera, pose) == 192 && offsetof(Camera, texel) == 128 && offsetof(Camera, ambient) == 144);
static_assert(sizeof(Vertex) == 40 && offsetof(Vertex, position) == 0 &&
              offsetof(Vertex, normal) == 12 && offsetof(Vertex, uv) == 24);
static_assert(sizeof(glm::uvec4) == 16);

void bindBuffer(Device& device, VkDescriptorSet set, uint32_t binding, VkBuffer buffer) {
    VkDescriptorBufferInfo info{buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set;
    write.dstBinding = binding;
    write.descriptorCount = 1;
    write.descriptorType = binding == 3 ? uniform : storage;
    write.pBufferInfo = &info;
    vkUpdateDescriptorSets(device.handle, 1, &write, 0, nullptr);
}

bool supports(VkPhysicalDevice gpu, VkFormat format, VkImageUsageFlags attachment = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) {
    VkImageFormatProperties props{};
    return vkGetPhysicalDeviceImageFormatProperties(gpu, format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
        attachment | VK_IMAGE_USAGE_SAMPLED_BIT, 0, &props) == VK_SUCCESS && (props.sampleCounts & VK_SAMPLE_COUNT_1_BIT);
}
} // namespace

RenderPath choosePath(const Device& device, Geometry geometry, ShaderPair shaders, RendererOptions options) {
    const auto& d = shaders.deferred;
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(device.gpu, &props);
    const auto& limits = props.limits;
    const bool ao = options.ambient == AmbientMode::Off ||
                    (supports(device.gpu, pyramidFormat) && supports(device.gpu, ambientFormat));
    // Material arrays, lighting lookups and coverage. Deferred shading
    // uses ten additional sampled inputs, plus one for visibility IDs.
    constexpr auto materials = Device::materialSamplers;
    const auto images = std::min(limits.maxPerStageDescriptorSampledImages,limits.maxDescriptorSetSampledImages);
    const auto buffers = std::min(limits.maxPerStageDescriptorStorageBuffers,limits.maxDescriptorSetStorageBuffers);
    if (!shaders.shadowVertex.empty() && (images < materials || buffers < 5 ||
        limits.maxPerStageDescriptorSamplers < materials || limits.maxDescriptorSetSamplers < materials))
        throw std::runtime_error("Textured scenes require twelve combined samplers and five storage buffers per stage");
    const bool deferred = images >= materials+10 && ao && !shaders.shadowVertex.empty() && !d.lighting.empty() &&
        device.depthFormat == VK_FORMAT_D32_SFLOAT &&
        supports(device.gpu, device.depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) &&
        std::ranges::all_of(gbufferFormats, [&](auto format) { return supports(device.gpu, format); });
    const auto vertexBytes = geometry.vertices.size_bytes() + (geometry.deformation ? geometry.deformation->rest().size_bytes()*2 : 0);
    const bool streams =
        images >= materials+11 && buffers >= 8 &&
        vertexBytes <= device.maxStorageRange && geometry.indices.size_bytes() <= device.maxStorageRange;
    const bool ids = deferred && !d.resolve.empty() && device.primitiveId && streams && supports(device.gpu, visibilityFormat);
    const bool direct = deferred && (streams || !geometry.deformation) && !d.gbufferVertex.empty() && !d.gbufferFragment.empty();
    auto path = options.path;
    if (path == RenderPath::Automatic)
        path = ids ? RenderPath::Visibility : direct ? RenderPath::GBuffer : RenderPath::Forward;
    if (path == RenderPath::Visibility && !ids)
        throw std::runtime_error("Visibility requires resolve shaders, fragment primitive IDs, sampled targets and addressable mesh buffers");
    if (path == RenderPath::GBuffer && !direct)
        throw std::runtime_error("G-buffer rendering requires deferred shaders and sampled color and D32 attachments");
    if (options.debug == DebugView::TriangleIds && path != RenderPath::Visibility)
        throw std::invalid_argument("Triangle IDs require the visibility path");
    if (options.debug == DebugView::Wireframe && path != RenderPath::Visibility)
        throw std::invalid_argument("Wireframe inspection requires the visibility path");
    if (path == RenderPath::Forward && options.debug != DebugView::Lit)
        throw std::invalid_argument("G-buffer inspection requires a deferred path");
    return path;
}

VkDescriptorSetLayout createDeferredLayout(Device& device, bool visibility) {
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    if (visibility) {
        bindings.push_back({0, storage, 1, both, nullptr}); // source draw packets
        bindings.push_back({1, storage, 1, both, nullptr}); // packed vertices
        bindings.push_back({2, storage, 1, fragment, nullptr}); // triangle indices
        bindings.push_back({4, sampled, 1, fragment, nullptr}); // visibility IDs
    }
    bindings.push_back({3, uniform, 1, both, nullptr});
    for (uint32_t i = 5; i < 15; ++i)
        bindings.push_back({i, sampled, 1, fragment, nullptr});
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = uint32_t(bindings.size());
    info.pBindings = bindings.data();
    VkDescriptorSetLayout result{};
    check(vkCreateDescriptorSetLayout(device.handle, &info, nullptr, &result), "Create deferred layout");
    return result;
}

void DeferredFrame::init(Device& device, VkDescriptorPool pool, VkDescriptorSetLayout layout,
                         VkBuffer vertices, VkBuffer indices, bool visibility) {
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &layout;
    check(vkAllocateDescriptorSets(device.handle, &alloc, &set), "Allocate deferred descriptor");
    device.buffer(camera, sizeof(Camera), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    bindBuffer(device, set, 3, camera.handle);
    if (visibility) {
        bindBuffer(device, set, 1, vertices);
        bindBuffer(device, set, 2, indices);
    }
}

void DeferredFrame::bindTargets(Device& device, const Targets& targets, const Image& previous) {
    auto bind = [&](uint32_t binding, VkImageView view) {
        VkDescriptorImageInfo info{VK_NULL_HANDLE, view, binding == 5 ? readOnlyDepth : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set;
        write.dstBinding = binding;
        write.descriptorCount = 1;
        write.descriptorType = sampled;
        write.pImageInfo = &info;
        vkUpdateDescriptorSets(device.handle, 1, &write, 0, nullptr);
    };
    if (targets.ids.view) bind(4, targets.ids.view);
    bind(5, targets.depth.view);
    for (uint32_t i = 0; i < targets.gbuffer.size(); ++i)
        bind(6 + i, targets.gbuffer[i].view);
    const auto& ao = targets.ao;
    ambient = ao.spatial.view != VK_NULL_HANDLE;
    // The disabled lighting variant still declares binding 10. The uniform
    // disables its load and this placeholder is already sampled by lighting.
    bind(10, ao.history.view ? ao.history.view : ambient ? ao.spatial.view : targets.gbuffer[0].view);
    if (ambient) {
        bind(11, ao.pyramid.view);
        bind(12, ao.raw.view);
        bind(13, ao.spatial.view);
        if (previous.view) bind(14, previous.view);
    }
}

void DeferredFrame::update(Device& device, const RenderScene& scene, std::span<const Draw> draws,
                           bool visibility, const DeferredView& view) {
    // Match DeferredCamera.flags in Deferred.slang.
    const uint32_t travel = uint32_t(std::min(view.solarTravel,1.f)*65535.f + 0.5f);
    const uint32_t flags = (view.temporal ? 1u : 0u) | (view.adaptiveSampling ? 2u : 0u) |
                           (view.stationary ? 4u : 0u) | (view.moving ? 8u : 0u) |
                           (view.textureAges ? 16u : 0u) | (view.adaptiveCuts ? 32u : 0u) |
                           (view.cameraMoved ? 64u : 0u) | (travel << 16);
    const Camera data{glm::inverse(view.current), view.previous, {1.f / view.extent.width, 1.f / view.extent.height},
                      uint32_t(view.history), uint32_t(view.debug), uint32_t(ambient), view.iteration, view.points, view.phase,
                      {view.gain, view.previousEye.x, view.previousEye.y, view.previousEye.z},
                      {uint32_t(view.quality), flags, std::bit_cast<uint32_t>(view.shutter), std::bit_cast<uint32_t>(view.renderScale)},
                      view.pose};
    check(vmaCopyMemoryToAllocation(device.allocator, &data, camera.allocation, 0, sizeof(data)), "Upload deferred view");
    if (!visibility || (sceneId == scene.id() && revision == scene.topologyRevision())) return;
    const auto needed = std::max<size_t>(1, draws.size());
    if (needed > capacity) {
        const auto limit = device.maxStorageRange / sizeof(glm::uvec4);
        if (needed > limit) throw std::length_error("Visibility packet table exceeds storage buffer range");
        const auto next = std::min(limit, std::bit_ceil(needed));
        Buffer replacement;
        device.buffer(replacement, next * sizeof(glm::uvec4), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        bindBuffer(device, set, 0, replacement.handle);
        device.destroy(packets);
        packets = replacement;
        capacity = next;
    }
    sceneId = 0;
    auto* out = static_cast<glm::uvec4*>(packets.mapped);
    for (const auto& draw : draws)
        *out++ = {draw.mesh.firstIndex, draw.instanceSlot, draw.materialIndex, draw.mesh.indexCount};
    check(vmaFlushAllocation(device.allocator, packets.allocation, 0, VK_WHOLE_SIZE), "Flush visibility packet table");
    sceneId = scene.id();
    revision = scene.topologyRevision();
}

void DeferredFrame::releasePackets(Device& device) {
    device.destroy(packets);
    capacity = sceneId = revision = 0;
}

void DeferredFrame::destroy(Device& device) {
    releasePackets(device);
    device.destroy(camera);
}

} // namespace cosmic::vk
