#include "Deferred.hpp"
#include "CameraPrimitives.hpp"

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
    glm::uvec4 sampling, pose, cameraPrimitives;
};
static_assert(sizeof(Camera) == 224 && offsetof(Camera, pose) == 192 && offsetof(Camera, texel) == 128 && offsetof(Camera, ambient) == 144);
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

RenderPath choosePath(VkPhysicalDevice gpu, VkFormat depthFormat, bool primitiveId, const Geometry& geometry,
                      const ShaderPair& shaders, const RendererOptions& options) {
    const auto& d = shaders.deferred;
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(gpu, &props);
    const auto& limits = props.limits;
    const bool ao = options.ambient == AmbientMode::Off ||
                    (supports(gpu, pyramidFormat) && supports(gpu, ambientFormat));
    // Material arrays, lighting lookups and coverage. Deferred shading
    // uses additional sampled inputs, plus one for visibility IDs.
    constexpr auto materials = Device::materialImages;
    const auto images = std::min(limits.maxPerStageDescriptorSampledImages,limits.maxDescriptorSetSampledImages);
    const auto buffers = std::min(limits.maxPerStageDescriptorStorageBuffers,limits.maxDescriptorSetStorageBuffers);
    if (!shaders.shadowVertex.empty() && (images < materials || buffers < 7 ||
        limits.maxPerStageDescriptorSamplers < Device::materialSamplers || limits.maxDescriptorSetSamplers < Device::materialSamplers))
        throw std::runtime_error("Textured scenes require thirteen samplers, sixteen sampled images and seven storage buffers per stage");
    const auto formats=materialFormats(geometry.usesClearcoat(),geometry.usesOpticalLayers());
    const bool deferred = images >= materials+Device::deferredImages && ao && !shaders.shadowVertex.empty() && !d.lighting.empty() &&
        limits.maxColorAttachments >= formats.size() &&
        limits.maxFragmentOutputAttachments >= formats.size() &&
        depthFormat == VK_FORMAT_D32_SFLOAT &&
        supports(gpu, depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) &&
        std::ranges::all_of(formats, [&](auto format) { return supports(gpu, format); });
    const auto vertexBytes = geometry.vertices.size_bytes() + (geometry.deformation ? geometry.deformation->rest().size_bytes()*2 : 0);
    const bool streams =
        images >= materials+Device::visibilityImages && buffers >= 10 &&
        vertexBytes <= limits.maxStorageBufferRange && geometry.indices.size_bytes() <= limits.maxStorageBufferRange;
    const bool ids = deferred && !d.resolve.empty() && primitiveId && streams && supports(gpu, visibilityFormat);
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
    for (uint32_t i = 5; i < 5+Device::deferredImages; ++i)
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
    constexpr uint32_t slots[]{6, 7, 8, 9, 15, 16, 17, 18};
    static_assert(std::size(slots) == gbufferFormats.size());
    // Optional optical inputs need an integer placeholder when this
    // geometry does not write the corresponding attachments.
    for (uint32_t i=0;i<targets.gbuffer.size();++i)
        bind(slots[i],targets.gbuffer[i].view ? targets.gbuffer[i].view : targets.gbuffer[5].view);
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
    const bool includePrimary=visibility && view.cameraPrimitives;
    const auto key=includePrimary ? scene.revision() : scene.topologyRevision();
    const bool changed=visibility && (sceneId!=scene.id() || revision!=key || primary!=includePrimary);
    const auto limit=device.maxStorageRange/sizeof(glm::uvec4);
    if (visibility && draws.size()>limit) throw std::length_error("Visibility packet table exceeds storage buffer range");
    std::vector<glm::uvec4> extra;
    if (changed && includePrimary)
        extra=view.cameraPrimitives->build(scene,draws,limit-draws.size());
    const uint32_t rows=changed ? uint32_t(extra.size()) : cameraRows;
    const Camera data{glm::inverse(view.current), view.previous, {1.f / view.extent.width, 1.f / view.extent.height},
                      uint32_t(view.history), uint32_t(view.debug), uint32_t(ambient), view.iteration, view.points, view.phase,
                      {view.gain, view.previousEye.x, view.previousEye.y, view.previousEye.z},
                      {uint32_t(view.quality), flags, std::bit_cast<uint32_t>(view.shutter), std::bit_cast<uint32_t>(view.renderScale)},
                      view.pose, {uint32_t(draws.size()),rows,0,0}};
    check(vmaCopyMemoryToAllocation(device.allocator, &data, camera.allocation, 0, sizeof(data)), "Upload deferred view");
    if (!changed) return;
    const auto needed = std::max<size_t>(1,draws.size()+extra.size());
    if (needed > capacity) {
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
    for (const auto& draw : draws) {
        const auto width=elementWidth(draw.topology);
        if (!width || draw.mesh.indexCount/width>0x1fffffffu)
            throw std::length_error("Primitive count exceeds visibility addressing");
        const auto typeAndCount=draw.mesh.indexCount/width | (uint32_t(draw.topology)<<29);
        *out++ = {draw.mesh.firstIndex, draw.instanceSlot, draw.materialIndex, typeAndCount};
    }
    std::ranges::copy(extra,out);
    check(vmaFlushAllocation(device.allocator, packets.allocation, 0, VK_WHOLE_SIZE), "Flush visibility packet table");
    sceneId = scene.id();
    revision = key;
    primary=includePrimary;
    cameraRows=rows;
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
