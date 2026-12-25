#include "SoftwareWorld.hpp"
#include "GeometryUpload.hpp"
#include "RayScene.hpp"

#include <glm/gtc/matrix_inverse.hpp>
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace cosmic::vk {
namespace {
uint64_t key(MeshRange range) {
    return (uint64_t(range.firstIndex) << 32) | range.indexCount;
}

// Byte-addressed GPU data used by SoftwareTrace.slang.
struct Transform {
    glm::vec4 rows[3];
    glm::uvec4 indices; // original draw packet, mesh root, mask, first index
};
static_assert(sizeof(Transform) == 64 && offsetof(Transform, indices) == 48);

Bounds transformed(Bounds box, glm::mat4 world) {
    const auto center = 0.5f * (box.lower + box.upper);
    const auto half = 0.5f * (box.upper - box.lower);
    const auto c = glm::vec3(world * glm::vec4(center,1.f));
    const auto linear = glm::mat3(world);
    const auto r = glm::abs(linear[0])*half.x + glm::abs(linear[1])*half.y + glm::abs(linear[2])*half.z;
    // Account for different rounding in the forward and inverse transforms.
    const auto guard = 2e-6f * (glm::vec3(1.f) + glm::abs(c) + r);
    return {c-r-guard, c+r+guard};
}

void writeStorage(Device& device, VkDescriptorSet set, uint32_t binding, VkBuffer buffer) {
    const VkDescriptorBufferInfo info{buffer,0,VK_WHOLE_SIZE};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set;
    write.dstBinding = binding;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write.pBufferInfo = &info;
    vkUpdateDescriptorSets(device.handle,1,&write,0,nullptr);
}
} // namespace

void SoftwareWorld::init(Device& device, const Geometry& source,GeometryUpload* pending) {
    const auto start = std::chrono::steady_clock::now();
    if (!source.softwareGeometry) throw std::invalid_argument("No software triangle hierarchy supplied");
    const auto data = source.softwareGeometry();
    data.validate(source.vertices,source.indices);
    if (source.deformation) refit.build(*source.deformation,data);
    const auto nodes = std::as_bytes(std::span(data.nodes));
    const auto triangles = std::as_bytes(std::span(data.triangles));
    const size_t total = nodes.size() + triangles.size();
    if (total > device.maxStorageRange || total > UINT32_MAX)
        throw std::length_error("Software geometry exceeds device storage buffer range");
    triangleOffset = uint32_t(nodes.size());
    // A point or line scene still binds the shader storage descriptor,
    // with an empty instance tree and no accessible triangle records.
    std::vector<std::byte> bytes(std::max(total,sizeof(glm::uvec4)));
    if (!nodes.empty()) std::memcpy(bytes.data(),nodes.data(),nodes.size());
    if (!triangles.empty()) std::memcpy(bytes.data()+nodes.size(),triangles.data(),triangles.size());
    const Device::StaticUpload upload[] = {{geometry,bytes,0}};
    if (pending)
        pending->buffer(upload[0],[payload=std::move(bytes)](const Geometry&) -> GeometryUpload::Bytes { return payload; });
    else device.uploadStatic(upload);
    for (const auto& range : data.roots)
        primitives.emplace(key(range.mesh), Primitive{range.node,data.nodes.at(range.node).box()});
    const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now()-start);
    std::cout << "Software geometry: " << primitives.size() << " BLAS, " << data.nodes.size()
              << " nodes, depth " << data.depth << ", " << (double(total)/1048576.0)
              << " MiB, load and upload " << elapsed.count()*1000 << " ms\n";
}

void SoftwareWorld::bind(Device& device, VkDescriptorSet set) const {
    writeStorage(device,set,23,geometry.handle);
}

void SoftwareWorld::prepare(Device& device, RayFrame& frame, const RenderScene& scene,
                            std::span<const Draw> draws) const {
    const auto start = std::chrono::steady_clock::now();
    auto& snapshot = *frame.snapshot;
    if (draws.size() > UINT32_MAX) throw std::length_error("Too many software ray packets");
    std::vector<Transform> records;
    std::vector<Bounds> boxes;
    records.reserve(draws.size());
    boxes.reserve(draws.size());
    for (uint32_t i = 0; i < draws.size(); ++i) {
        const auto& draw = draws[i];
        if (!draw.rayMask()) continue;
        const auto it = primitives.find(key(draw.mesh));
        if (it == primitives.end()) throw std::invalid_argument("Draw missing a software triangle tree");
        const auto& primitive = it->second;
        const auto& instance = scene.records()[draw.instanceSlot];
        if (!instance.hasArea()) continue;
        const auto& world = instance.world;
        // Projected instances leave the ray in world space. Traversal
        // transforms the local tree bounds and triangles instead.
        const auto rows = glm::transpose(instance.projected() ? world : glm::affineInverse(world));
        const auto projected = instance.projected() ? 0x80000000u : 0u;
        records.push_back({{rows[0],rows[1],rows[2]},
                           {i,primitive.root,draw.rayMask() | (draw.masked ? 4u : 0u) | projected,
                            draw.mesh.firstIndex}});
        const bool deformed = scene.deformation() && scene.deformation()->section(draw.primitiveIndex);
        boxes.push_back(transformed(deformed ? scene.primitive(draw.primitiveIndex).bounds : primitive.box,world));
    }
    const auto hierarchy = InstanceHierarchy::build(boxes);
    const auto nodes = std::as_bytes(std::span(hierarchy.nodes));
    const auto instances = std::as_bytes(std::span(records));
    const size_t offset = sizeof(glm::uvec4) + nodes.size();
    const auto total = offset + instances.size();
    if (total > device.maxStorageRange || total > UINT32_MAX)
        throw std::length_error("Software instance tree exceeds device storage buffer range");
    const bool first = !snapshot.capacity;
    if (snapshot.capacity < total) {
        const auto capacity = uint32_t(std::min<size_t>(device.maxStorageRange,std::bit_ceil(total)));
        Buffer replacement;
        device.buffer(replacement,capacity,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        device.destroy(snapshot.instances);
        snapshot.instances = replacement;
        snapshot.capacity = capacity;
    }
    frame.count = uint32_t(records.size());
    const glm::uvec4 header(frame.count,uint32_t(offset),triangleOffset,hierarchy.depth);
    auto* out = static_cast<std::byte*>(snapshot.instances.mapped);
    std::memcpy(out,&header,sizeof(header));
    if (frame.count) {
        std::memcpy(out+sizeof(header),nodes.data(),nodes.size());
        std::memcpy(out+offset,instances.data(),instances.size());
    }
    check(vmaFlushAllocation(device.allocator,snapshot.instances.allocation,0,total),"Flush software TLAS");
    if (first) {
        const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now()-start);
        std::cout << "Software TLAS: " << frame.count << " instances, depth " << hierarchy.depth
                  << ", " << total << " bytes, rebuild " << elapsed.count()*1000 << " ms\n";
    }
}
} // namespace cosmic::vk
