#include "SceneBuffers.hpp"
#include <Renderer/TextureQueue.hpp>
#include <Renderer/Emitters.hpp>

#include <algorithm>
#include <bit>
#include <stdexcept>

namespace cosmic::vk {
namespace {
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;

// Called after this slot's fence. Other slots never reference these buffers.
bool reserve(Device& device, VkDescriptorSet set, uint32_t binding, Buffer& buffer,
             size_t& capacity, size_t count, size_t stride) {
    const auto needed = std::max<size_t>(1, count);
    if (capacity >= needed) return false;
    const auto limit = device.maxStorageRange / stride;
    if (needed > limit) throw std::length_error("Scene exceeds the device storage buffer range");
    const auto next = std::min(limit, std::bit_ceil(needed));
    Buffer candidate;
    device.buffer(candidate, next * stride, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    VkDescriptorBufferInfo info{candidate.handle, 0, next * stride};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set;
    write.dstBinding = binding;
    write.descriptorCount = 1;
    write.descriptorType = storage;
    write.pBufferInfo = &info;
    vkUpdateDescriptorSets(device.handle, 1, &write, 0, nullptr);
    device.destroy(buffer);
    buffer = candidate;
    capacity = next;
    return true;
}
} // namespace

VkDescriptorSetLayout SceneBuffers::createLayout(Device& device) {
    VkDescriptorSetLayoutBinding bindings[] = {
        {0, storage, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {1, storage, 1, VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {2, storage, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {3, storage, 1, VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr}
    };
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = uint32_t(std::size(bindings));
    info.pBindings = bindings;
    VkDescriptorSetLayout layout{};
    check(vkCreateDescriptorSetLayout(device.handle, &info, nullptr, &layout), "Create GPU scene layout");
    return layout;
}

void SceneBuffers::update(Device& device, const RenderScene& scene, SceneStats& stats,
                          const streaming::TextureQueue* textures, std::span<const uint8_t> ages) {
    const auto records = scene.records();
    const auto table = scene.materials();
    if (reserve(device, set, 0, instances, instanceCapacity, records.size(), sizeof(InstanceData)))
        revision = 0;
    // Reserve the tail up front. Four ages fit in one float4 and are
    // addressed from the end of the descriptor, including its padding.
    const size_t ageRecords = textures ? (table.size()+3)/4 : 0;
    if (reserve(device, set, 1, materials, materialCapacity, table.size()+ageRecords, sizeof(glm::vec4)))
        sceneId = 0;
    const auto version = textures ? textures->stats().revision : 0;
    if (sceneId != scene.id() || textureRevision != version) {
        if (sceneId != scene.id()) revision = 0;
        sceneId = 0;
        auto* dst = static_cast<glm::vec4*>(materials.mapped);
        for (size_t i = 0; i < table.size(); ++i) {
            dst[i] = table[i].parameters;
            if (textures) dst[i].x = textures->mapping()[uint32_t(dst[i].x)];
        }
        check(vmaFlushAllocation(device.allocator, materials.allocation, 0, table.size() * sizeof(glm::vec4)),
              "Flush scene material table");
        stats.materialUploads = static_cast<uint32_t>(table.size());
        textureRevision = version;
        sceneId = scene.id();
    }
    if (!ages.empty() && ageRecords) {
        auto* dst = static_cast<glm::vec4*>(materials.mapped);
        for (size_t i = 0; i < table.size(); ++i)
            dst[materialCapacity-1-i/4][int(i%4)] = float(ages[uint32_t(table[i].parameters.x)]);
        check(vmaFlushAllocation(device.allocator,materials.allocation,(materialCapacity-ageRecords)*sizeof(glm::vec4),
                                 ageRecords*sizeof(glm::vec4)),"Flush texture age table");
    }
    if (revision == scene.revision()) return;

    // Coalesce consecutive changes. Each frame slot can have missed a different
    // set of edits, including a deletion and reuse of the very same index.
    for (size_t i = 0; i < records.size();) {
        if (scene.recordRevision(i) <= revision) {
            ++i;
            continue;
        }
        const auto first = i++;
        while (i < records.size() && scene.recordRevision(i) > revision) ++i;
        const auto range = records.subspan(first, i - first);
        check(vmaCopyMemoryToAllocation(device.allocator, range.data(), instances.allocation,
                                      first * sizeof(InstanceData), range.size_bytes()), "Update scene instances");
        stats.instanceUploads += static_cast<uint32_t>(range.size());
    }
    revision = scene.revision();
}

void SceneBuffers::updateLighting(Device& device, const Lighting& lighting, const glm::mat4& camera,
                                  const Environment::Header& sky, const glm::mat4& shadow, const Fog& fog,
                                  bool projectLights, const LightState& previous, uint64_t moved) {
    LightGrid grid{};
    grid.build(lighting, camera, sky, &filmCache);
    if (moved) grid.movement(previous,moved);
    grid.shadow = shadow;
    grid.fog = fog;
    const auto& triangles = lighting.triangles;
    if (triangles.size() > device.maxStorageRange/sizeof(LightTriangle))
        throw std::length_error("Emissive triangles exceed the device storage buffer range");
    // Validate public triangle data before growing any GPU buffer. Keep
    // the per-slot result across intensity, range and camera changes.
    const bool upload = !std::ranges::equal(uploaded,triangles);
    const auto points = lighting.points;
    bool refresh = upload || projected.size() != points.size();
    for (size_t i = 0; !refresh && i < points.size(); ++i) {
        const auto& light = points[i];
        if (!light.mesh.count) continue;
        const auto& cache = projected[i];
        refresh = cache.mesh != light.mesh || cache.center != light.position ||
                  cache.radius != light.sourceRadius || (projectLights && !cache.fitted);
    }
    std::vector<CachedProjection> next;
    std::vector<EmitterNode> nodes;
    if (refresh) {
        next.resize(points.size());
        for (size_t i = 0; i < points.size(); ++i) {
            const auto& light = points[i];
            if (!light.mesh.count) continue;
            validateEmitter(light,triangles);
            auto& cache = next[i];
            cache = {light.mesh,light.position,light.sourceRadius};
            if (projectLights) {
                cache.projection = EmitterProjection::fit(light,triangles);
                cache.fitted = true;
                // Two independently powered sources can share one range.
                // Its bounds and traversal order are geometric properties.
                size_t j = 0;
                while (j < i && (next[j].mesh.first != light.mesh.first ||
                                 next[j].mesh.count != light.mesh.count)) ++j;
                if (j == i) cache.projection.accelerate(light.mesh,triangles,nodes);
                else {
                    cache.projection.firstNode = next[j].projection.firstNode;
                    cache.projection.endNode = next[j].projection.endNode;
                }
            }
        }
    }
    if (upload) uploaded.reserve(triangles.size());
    const bool replaced = reserve(device, set, 3, emitters, emitterCapacity,
                                  triangles.size()+nodes.size(),sizeof(LightTriangle));
    if (upload || replaced || !nodes.empty()) {
        // A failed copy leaves no CPU stamp claiming the old contents.
        // Growing the node tail can also replace a previously valid prefix.
        uploaded.clear();
        projected.clear();
        if ((upload || replaced) && !triangles.empty())
            check(vmaCopyMemoryToAllocation(device.allocator,triangles.data(),emitters.allocation,0,triangles.size_bytes()),
                  "Upload emissive triangles");
        if (!nodes.empty())
            check(vmaCopyMemoryToAllocation(device.allocator,nodes.data(),emitters.allocation,triangles.size_bytes(),
                                             nodes.size()*sizeof(EmitterNode)), "Upload emissive hierarchy");
        uploaded.assign(triangles.begin(),triangles.end());
    }
    if (refresh) projected.swap(next);
    if (projectLights)
        for (size_t i = 0; i < projected.size(); ++i)
            if (points[i].mesh.count) grid.projections[i] = projected[i].projection;
    reserve(device, set, 2, lights, lightingCapacity, 1, sizeof(grid));
    const auto bytes = projectLights ? sizeof(grid) : offsetof(LightGrid,projections);
    check(vmaCopyMemoryToAllocation(device.allocator, &grid, lights.allocation, 0, bytes), "Update light grid");
}

void SceneBuffers::destroy(Device& device) {
    device.destroy(lights);
    device.destroy(emitters);
    device.destroy(instances);
    device.destroy(materials);
}

} // namespace cosmic::vk
