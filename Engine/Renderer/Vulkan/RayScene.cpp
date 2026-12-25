#include "RayScene.hpp"
#include "GeometryUpload.hpp"
#include <Renderer/Lighting.hpp>
#include "projectRayCS.h"

#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace cosmic::vk {
namespace {
constexpr auto bottom = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
constexpr auto top = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
constexpr auto addressable = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
constexpr auto instanceData = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | addressable;
constexpr auto pass = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;

// The ray-query device already enables buffer device addresses. Read the
// current vertex stream (including this frame's skins and morphs) directly.
struct ProjectionInput {
    glm::vec4 x,y,z;
    VkDeviceAddress vertices,indices,positions;
    uint32_t count,stride;
};
static_assert(sizeof(ProjectionInput)==80 && offsetof(ProjectionInput,vertices)==48 &&
              offsetof(ProjectionInput,count)==72);

void projectionBarrier(VkCommandBuffer cmd,bool before) {
    // Before projecting, make posed vertices visible and finish any AS
    // reads of a recycled interval. Afterwards the BLAS reads the output.
    constexpr auto compute=VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    VkMemoryBarrier2 memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    memory.srcStageMask=before ? VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT : compute;
    memory.srcAccessMask=before ? VK_ACCESS_2_MEMORY_WRITE_BIT : VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    memory.dstStageMask=before ? compute : pass;
    memory.dstAccessMask=before ? VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT
                                : VK_ACCESS_2_SHADER_READ_BIT;
    VkDependencyInfo info{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    info.memoryBarrierCount=1;
    info.pMemoryBarriers=&memory;
    vkCmdPipelineBarrier2(cmd,&info);
}

VkDeviceSize alignUp(VkDeviceSize n, VkDeviceSize alignment) {
    return (n + alignment - 1) & ~(alignment - 1);
}

VkAccelerationStructureBuildGeometryInfoKHR description(VkAccelerationStructureTypeKHR type,
                                                         const VkAccelerationStructureGeometryKHR& geometry, bool dynamic = false) {
    VkAccelerationStructureBuildGeometryInfoKHR build{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    build.type = type;
    build.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    if (dynamic) build.flags |= VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
    build.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    build.geometryCount = 1;
    build.pGeometries = &geometry;
    return build;
}

void allocate(Device& device, Acceleration& out, VkAccelerationStructureTypeKHR type,
              const VkAccelerationStructureGeometryKHR& geometry, uint32_t count, bool dynamic = false) {
    const auto build = description(type, geometry, dynamic);
    VkAccelerationStructureBuildSizesInfoKHR size{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    device.rays.sizes(device.handle, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build, &count, &size);
    Acceleration next{};
    next.bytes = size.accelerationStructureSize;
    const auto alignment = device.rays.limits.minAccelerationStructureScratchOffsetAlignment;
    next.scratchSize = alignUp(size.buildScratchSize,alignment);
    if (dynamic) next.updateScratch = alignUp(size.updateScratchSize,alignment);
    device.localBuffer(next.storage, next.bytes, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | addressable);
    try {
        VkAccelerationStructureCreateInfoKHR create{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
        create.buffer = next.storage.handle;
        create.size = next.bytes;
        create.type = type;
        VkAccelerationStructureKHR handle{};
        check(device.rays.create(device.handle, &create, nullptr, &handle), "Create acceleration structure");
        next.handle = handle;
        VkAccelerationStructureDeviceAddressInfoKHR query{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
        query.accelerationStructure = handle;
        next.address = device.rays.address(device.handle, &query);
        if (!next.address) throw std::runtime_error("Missing acceleration structure address");
    } catch (...) {
        next.destroy(device);
        throw;
    }
    out = next;
}

VkAccelerationStructureGeometryKHR instanceGeometry(VkDeviceAddress address) {
    VkAccelerationStructureGeometryKHR geometry{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geometry.geometry.instances = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR};
    geometry.geometry.instances.data.deviceAddress = address;
    return geometry;
}

// Dependencies within the build pass. The graph supplies the subsequent
// build-to-query transition. Scratch memory can be recycled between batches.
void buildBarrier(VkCommandBuffer cmd, bool previousQueries = false) {
    VkMemoryBarrier2 memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    memory.srcStageMask = previousQueries ? VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT : pass;
    memory.dstStageMask = pass;
    memory.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    if (previousQueries) memory.srcAccessMask |= VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    memory.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                           VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    VkDependencyInfo info{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    info.memoryBarrierCount = 1;
    info.pMemoryBarriers = &memory;
    vkCmdPipelineBarrier2(cmd, &info);
}
} // namespace

void Acceleration::destroy(Device& device) {
    if (handle) device.rays.destroy(device.handle, handle, nullptr);
    device.destroy(storage);
    *this = {};
}

RaySnapshot::~RaySnapshot() {
    top.destroy(owner);
    for (auto& item:projected) item.mesh.bottom.destroy(owner);
    owner.destroy(instances);
}

void RayFrame::destroy(Device& device) {
    snapshot.reset();
    device.destroy(scratch);
}

void RayScene::uploadSky(Device& device,const Environment& source,Buffer& destination,GeometryUpload* pending) {
    const SkyDistribution distribution(source);
    const auto bytes=std::as_bytes(std::span(distribution.entries));
    const Device::StaticUpload streams[]={{destination,bytes,0}};
    if (pending) pending->buffer(streams[0]);
    else device.uploadStatic(streams);
}

void RayScene::init(Device& device, VkBuffer vertexBuffer, VkBuffer indexBuffer, const Geometry& source,
                    uint32_t frames, bool cache, uint32_t filterImages, bool software, bool grouped,
                    Buffer& sky, bool partitionedTriangles,GeometryUpload* pending) {
    if (!sky.handle) {
        if (!source.environment) throw std::invalid_argument("Missing sky distribution source");
        uploadSky(device,*source.environment,sky,pending);
    }
    skyDistribution=sky.handle;
    if (software) cpu.init(device, source,pending);
    else {
        vertices = device.address(vertexBuffer);
        indices = device.address(indexBuffer);
        maxVertex = uint32_t(source.vertices.size()) - 1;
        if (partitionedTriangles && !device.allocationLimit) partition = RayPartitions::plan(source);
    }
    const auto type = software ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    constexpr auto both = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
    std::vector<VkDescriptorSetLayoutBinding> bindings{
        {0, type, 1, both, nullptr},
        {1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, both, nullptr},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, both, nullptr}
    };
    if (software) {
        bindings.push_back({23, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, both, nullptr});
        bindings.push_back({24, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
    }
    if (cache) {
        bindings.push_back({22, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                            VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
        for (uint32_t i = 3; i <= 7; ++i)
            bindings.push_back({i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                                VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
    }
    for (uint32_t i = 0; i < filterImages; ++i) {
        const auto stages = grouped && (i == 3 || i == 6) ? both : VK_SHADER_STAGE_FRAGMENT_BIT;
        bindings.push_back({8 + i, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VkShaderStageFlags(stages), nullptr});
    }
    if (grouped) {
        constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
        bindings.push_back({25,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,compute,nullptr});
        bindings.push_back({26,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,compute,nullptr});
        bindings.push_back({27,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,compute,nullptr});
    }
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = uint32_t(std::size(bindings));
    info.pBindings = bindings.data();
    check(vkCreateDescriptorSetLayout(device.handle, &info, nullptr, &layout), "Create ray layout");
    const VkDescriptorPoolSize sizes[] = {
        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, frames * (1 + filterImages)},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, frames * ((cache ? 7u : 1u) + (software ? 2u : 0u) + uint32_t(grouped))},
        {software ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, frames},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2u*frames}
    };
    VkDescriptorPoolCreateInfo create{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    create.poolSizeCount = uint32_t(std::size(sizes)) - uint32_t(!grouped);
    create.pPoolSizes = sizes;
    create.maxSets = frames;
    check(vkCreateDescriptorPool(device.handle, &create, nullptr, &pool), "Create ray descriptor pool");
}

void RayScene::initFrame(Device& device, RayFrame& frame) {
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &layout;
    check(vkAllocateDescriptorSets(device.handle, &alloc, &frame.set), "Allocate ray descriptor");
    if (cpu) cpu.bind(device, frame.set);
    bindSky(device,frame,skyDistribution);
}

void RayScene::bindSky(Device& device,RayFrame& frame,VkBuffer distribution) noexcept {
    skyDistribution=distribution;
    const VkDescriptorBufferInfo buffer{skyDistribution, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = frame.set;
    write.dstBinding = 2;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write.pBufferInfo = &buffer;
    vkUpdateDescriptorSets(device.handle, 1, &write, 0, nullptr);
}

void RayScene::bindPrevious(Device& device, RayFrame& frame, VkImageView previous, VkImageView current) {
    const VkDescriptorImageInfo image{VK_NULL_HANDLE, previous, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = frame.set;
    write.dstBinding = 1;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    write.pImageInfo = &image;
    vkUpdateDescriptorSets(device.handle, 1, &write, 0, nullptr);
    if (cpu) {
        const VkDescriptorImageInfo target{VK_NULL_HANDLE,current,VK_IMAGE_LAYOUT_GENERAL};
        write.dstBinding = 24;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        write.pImageInfo = &target;
        vkUpdateDescriptorSets(device.handle, 1, &write, 0, nullptr);
    }
}

void RayScene::prepareProjection(Device& device) {
    if (projectionPipeline) return;
    if (!projectionLayout) {
        const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(ProjectionInput)};
        VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        info.pushConstantRangeCount=1;
        info.pPushConstantRanges=&range;
        check(vkCreatePipelineLayout(device.handle,&info,nullptr,&projectionLayout),"Create ray projection layout");
    }
    projectionPipeline=device.computePipeline(projectionLayout,projectRayCS);
}

void RayScene::project(Device& device,VkCommandBuffer cmd,const RaySnapshot::Projection& item,
                       VkDeviceAddress positions) const {
    const auto rows=glm::transpose(item.world);
    const auto range=item.mesh.range;
    const auto limit=uint32_t(std::min<uint64_t>(UINT32_MAX/3,64ull*device.limits.maxComputeWorkGroupCount[0]));
    for (uint32_t first=0;first<range.indexCount;) {
        const auto count=std::min(range.indexCount-first,limit);
        const ProjectionInput input{
            rows[0],rows[1],rows[2],vertices+offsetof(Vertex,position),
            indices+(VkDeviceSize(range.firstIndex)+first)*sizeof(uint32_t),
            positions+VkDeviceSize(first)*3*sizeof(float),count,sizeof(Vertex)/sizeof(float)};
        vkCmdPushConstants(cmd,projectionLayout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(input),&input);
        vkCmdDispatch(cmd,(count+63)/64,1,1);
        first+=count;
    }
}

VkAccelerationStructureGeometryKHR RayScene::triangles(MeshRange range,bool projected,VkDeviceAddress positions) const {
    VkAccelerationStructureGeometryKHR geometry{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    geometry.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    auto& data = geometry.geometry.triangles;
    data = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR};
    data.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    if (projected) {
        data.vertexData.deviceAddress=positions;
        data.vertexStride=3*sizeof(float);
        data.maxVertex=range.indexCount-1;
        data.indexType=VK_INDEX_TYPE_NONE_KHR;
        return geometry;
    }
    data.vertexData.deviceAddress = vertices + offsetof(Vertex, position);
    data.vertexStride = sizeof(Vertex);
    data.maxVertex = maxVertex;
    data.indexType = VK_INDEX_TYPE_UINT32;
    data.indexData.deviceAddress = indices + sizeof(uint32_t) * range.firstIndex;
    return geometry;
}

// Only binding zero belongs to the snapshot. Camera images, queues,
// cache history and all other descriptors remain private to the slot.
void RayScene::bindWorld(Device& device, RayFrame& frame) {
    auto& snapshot = *frame.snapshot;
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    VkWriteDescriptorSetAccelerationStructureKHR link{
        VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
    const VkDescriptorBufferInfo storage{snapshot.instances.handle,0,VK_WHOLE_SIZE};
    write.dstSet = frame.set;
    write.descriptorCount = 1;
    if (cpu) {
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.pBufferInfo = &storage;
    } else {
        link.accelerationStructureCount = 1;
        link.pAccelerationStructures = &snapshot.top.handle;
        write.pNext = &link;
        write.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    }
    vkUpdateDescriptorSets(device.handle,1,&write,0,nullptr);
}

bool RayScene::useSubmitted(Device& device, RayFrame& frame, const RenderScene& scene) {
    // Deformation changes shared BLAS in place. A matching TLAS from
    // this scene may reference an intervening scene's pose.
    if (scene.deformation() && activeScene != scene.id()) return false;
    const auto matches = [&](const std::shared_ptr<RaySnapshot>& entry) {
        return entry && entry->sceneId == scene.id() && entry->revision == scene.worldRevision();
    };
    if (matches(frame.snapshot)) return true;
    auto latest = submittedWorld.lock();
    if (!matches(latest)) return false;
    // The last camera to release the previous version can pass its
    // storage to the next builder. Retain at most one such spare.
    if (frame.snapshot.use_count() == 1 && (!spare || spare->capacity < frame.snapshot->capacity))
        spare = std::move(frame.snapshot);
    frame.snapshot = std::move(latest);
    bindWorld(device,frame);
    return true;
}

RayScene::MeshReservation::~MeshReservation() {
    if (frame.newMeshes.empty()) return;
    // writeInstances owns this fenced snapshot exclusively. Invalidate
    // its instance addresses and both pointer lists before erasing keys.
    auto& snapshot = *frame.snapshot;
    snapshot.sceneId = 0;
    snapshot.deforming.clear();
    frame.pending.clear();
    for (auto key : frame.newMeshes) {
        const auto it = owner.meshes.find(key);
        if (it == owner.meshes.end()) continue;
        auto& mesh = it->second;
        owner.totalBytes -= mesh.bottom.bytes;
        mesh.bottom.destroy(snapshot.owner);
        owner.meshes.erase(it);
    }
    frame.newMeshes.clear();
}

void RayScene::writeInstances(Device& device, RayFrame& frame, const RenderScene& scene, std::span<const Draw> draws,
                              RayScratch& work) {
    auto& snapshot = *frame.snapshot;
    if (draws.size() > 0x1000000u || draws.size() > device.rays.limits.maxInstanceCount)
        throw std::length_error("Too many ray scene instances");

    // The planner counts hidden instances too. Animation, transforms
    // and visibility cannot change the layout of a rigid primitive.
    if (selectionScene != scene.id() || selectionTopology != scene.topologyRevision()) {
        selection = partition.select(draws,device.rays.limits.maxInstanceCount);
        selectionScene = scene.id();
        selectionTopology = scene.topologyRevision();
    }
    const auto required = uint32_t(draws.size())+selection.extra;
    if (!snapshot.capacity || snapshot.capacity < required) {
        const auto capacity = selection.capacity(uint32_t(draws.size()),device.rays.limits.maxInstanceCount);
        Buffer instances;
        Acceleration replacement{};
        device.buffer(instances, capacity * sizeof(VkAccelerationStructureInstanceKHR), instanceData);
        try {
            allocate(device, replacement, top, instanceGeometry(device.address(instances.handle)), capacity);
        } catch (...) {
            device.destroy(instances);
            throw;
        }
        snapshot.top.destroy(device);
        device.destroy(snapshot.instances);
        snapshot.capacity = capacity;
        snapshot.instances = instances;
        snapshot.top = replacement;
    }
    frame.count = 0;
    snapshot.deforming.clear();
    uint32_t projectedCount=0;
    auto* out = static_cast<VkAccelerationStructureInstanceKHR*>(snapshot.instances.mapped);
    for (uint32_t i = 0; i < draws.size(); ++i) {
        const auto& d = draws[i];
        if (!d.rayMask()) continue;
        const auto& instance=scene.records()[d.instanceSlot];
        if (!instance.hasArea()) continue;
        VkAccelerationStructureInstanceKHR record{};
        // VkTransformMatrixKHR requires an invertible linear part. A
        // flattened mesh uses its own world-space BLAS and identity here.
        const auto world=instance.projected() ? glm::mat4(1) : instance.world;
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 4; ++c)
                record.transform.matrix[r][c] = world[c][r];
        record.instanceCustomIndex = i & 0x00ffffffu;
        record.mask = d.rayMask();
        record.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        if (d.masked) record.flags |= VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR;

        for (const auto& part : partition.parts(d,selection)) {
            RayMesh* source;
            if (instance.projected()) {
                if (part.indexCount / 3 > device.rays.limits.maxPrimitiveCount)
                    throw std::length_error("Projected mesh exceeds acceleration structure primitive count");
                if (projectedCount==snapshot.projected.size()) snapshot.projected.emplace_back();
                auto& item=snapshot.projected[projectedCount];
                auto& mesh=item.mesh;
                if (!mesh.bottom.handle || mesh.range.indexCount!=part.indexCount) {
                    Acceleration next{};
                    allocate(device,next,bottom,triangles(part,true),part.indexCount/3,true);
                    mesh.bottom.destroy(device);
                    mesh={};
                    mesh.bottom=next;
                }
                // A refit keeps the non-indexed topology. Even a change
                // of source range moves only the projected corner values.
                if (item.world!=instance.world || mesh.range.firstIndex!=part.firstIndex ||
                    mesh.primitive!=d.primitiveIndex) mesh.sceneId=0;
                item.world=instance.world;
                mesh.projection=projectedCount++;
                mesh.range=part;
                mesh.primitive=d.primitiveIndex;
                mesh.dynamic=scene.deformation() && scene.deformation()->section(d.primitiveIndex);
                source=&mesh;
            } else {
                const uint64_t key = (uint64_t(part.firstIndex) << 32) | part.indexCount;
                auto it = meshes.find(key);
                if (it == meshes.end()) {
                    if (part.indexCount / 3 > device.rays.limits.maxPrimitiveCount)
                        throw std::length_error("Mesh exceeds acceleration structure primitive count");
                    frame.newMeshes.push_back(key);
                    it = meshes.try_emplace(key).first;
                    auto& mesh = it->second;
                    mesh.range = part;
                    mesh.primitive = d.primitiveIndex;
                    mesh.dynamic = scene.deformation() && scene.deformation()->section(d.primitiveIndex);
                    allocate(device, mesh.bottom, bottom, triangles(part), part.indexCount / 3, mesh.dynamic);
                    totalBytes += mesh.bottom.bytes;
                }
                source=&it->second;
            }
            auto& mesh=*source;
            if (mesh.dynamic || mesh.projected()) mesh.enqueue(snapshot.deforming);
            else if (!mesh.submitted && mesh.enqueue(frame.pending)) work.add(mesh.scratch());

            // Bit 5 selects deformable transport blockers alone.
            if (mesh.dynamic && (record.mask & (1u | 8u))) record.mask |= 32u;
            // Keep the draw ID and pane bit. Trace.slang also needs the
            // triangle base for both coverage tests and committed hits.
            const uint32_t base = (part.firstIndex-d.mesh.firstIndex)/3;
            record.instanceShaderBindingTableRecordOffset = ((base<<1u) | uint32_t(d.pane)) & 0x00ffffffu;
            record.accelerationStructureReference = mesh.bottom.address;
            out[frame.count++] = record;
        }
    }
    while (snapshot.projected.size()>projectedCount) {
        snapshot.projected.back().mesh.bottom.destroy(device);
        snapshot.projected.pop_back();
    }
    check(vmaFlushAllocation(device.allocator, snapshot.instances.allocation, 0, VK_WHOLE_SIZE), "Flush ray instances");
    snapshot.instanceCount = frame.count;
}

void RayScene::prepare(Device& device, RayFrame& frame, const RenderScene& scene, std::span<const Draw> draws) {
    // Drop a large first-use scratch arena once this slot's fence is signaled.
    if (frame.scratchBytes > std::max<VkDeviceSize>(frame.reusableBytes * 2, 1ull << 20)) {
        device.destroy(frame.scratch);
        frame.scratchBytes = 0;
    }
    frame.pending.clear();
    frame.dirty = !useSubmitted(device,frame,scene);
    if (!frame.dirty) return;
    if (frame.snapshot.use_count() != 1) {
        if (spare) frame.snapshot = std::move(spare);
        else frame.snapshot = std::make_shared<RaySnapshot>(device);
    }
    auto& snapshot = *frame.snapshot;
    // CPU writes invalidate any prior snapshot, even if allocation or
    // submission fails later. Only submitted() publishes a new key.
    frame.wroteInstances = !cpu && (snapshot.sceneId != scene.id() ||
                                      snapshot.instanceRevision != scene.instanceRevision());
    snapshot.sceneId = 0;
    if (cpu) {
        cpu.prepare(device,frame,scene,draws);
        bindWorld(device,frame);
        return;
    }

    // Poses change BLAS bounds but leave their addresses, instance
    // masks, transforms and packet indices intact. Rebuild the TLAS
    // from this fenced snapshot without walking every static draw.
    RayScratch work{};
    if (frame.wroteInstances) writeInstances(device,frame,scene,draws,work);
    else frame.count = snapshot.instanceCount;
    bindWorld(device,frame);
    work.largest = std::max(work.largest,snapshot.top.scratchSize);
    RayScratch reuse{snapshot.top.scratchSize}, projections{};
    for (auto* mesh : snapshot.deforming) {
        if (mesh->submitted && mesh->sceneId == scene.id() &&
            (!mesh->dynamic || mesh->revision == scene.poseRevision(mesh->primitive))) continue;
        projections.add(mesh->projectedBytes());
        frame.pending.push_back(mesh);
        work.add(mesh->scratch());
        reuse.add(mesh->bottom.updateScratch);
    }
    const auto alignment = device.rays.limits.minAccelerationStructureScratchOffsetAlignment;
    // Reserve a disjoint interval after acceleration build scratch.
    // Both arenas can be reused after a batch, independent of scene size.
    frame.projectionBytes=projections.capacity(0);
    if (frame.projectionBytes) prepareProjection(device);
    const auto bytes = work.capacity(alignment)+frame.projectionBytes;
    // Different animation ticks can touch different rigs. Keep the
    // largest refit batch for this topology, excluding first-use builds.
    if (frame.scratchScene != scene.id() || frame.scratchTopology != scene.topologyRevision())
        frame.reusableBytes = reuse.capacity(alignment)+frame.projectionBytes;
    else frame.reusableBytes = std::max(frame.reusableBytes,reuse.capacity(alignment)+frame.projectionBytes);
    frame.scratchScene = scene.id();
    frame.scratchTopology = scene.topologyRevision();
    if (frame.scratchBytes < bytes) {
        Buffer scratch;
        device.localBuffer(scratch, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | instanceData);
        device.destroy(frame.scratch);
        frame.scratch = scratch;
        frame.scratchBytes = bytes;
    }
}

void RayScene::record(Device& device, VkCommandBuffer cmd, const RayFrame& frame) const {
    if (!frame.dirty) return;
    const auto& snapshot = *frame.snapshot;
    const auto base = device.address(frame.scratch.handle);
    const auto start = alignUp(base, device.rays.limits.minAccelerationStructureScratchOffsetAlignment);
    if (!frame.pending.empty()) {
        if (device.faults.checkpoints()) device.faults.mark(cmd,"cosmic.rayScene.bottom");
        // A shared bottom level can still be in use by the other slot.
        if (std::ranges::any_of(frame.pending,&RayMesh::submitted)) buildBarrier(cmd,true);
        // vkCmdBuildAccelerationStructuresKHR does not order builds in the
        // same call. Give each BLAS its own aligned interval in this batch.
        const auto count = frame.pending.size();
        std::vector<VkAccelerationStructureGeometryKHR> inputs(count);
        std::vector<VkAccelerationStructureBuildGeometryInfoKHR> builds(count);
        std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges(count);
        std::vector<const VkAccelerationStructureBuildRangeInfoKHR*> pointers(count);
        uint32_t first = 0;
        auto cursor = start;
        const auto limit=base+frame.scratchBytes;
        const auto split=limit-frame.projectionBytes;
        auto projected=split;
        if (frame.projectionBytes)
            vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,projectionPipeline);
        auto submit = [&](uint32_t end) {
            if (projected!=split) projectionBarrier(cmd,false);
            device.rays.build(cmd, end - first, builds.data() + first, pointers.data() + first);
            buildBarrier(cmd);
            first = end;
            cursor = start;
            projected=split;
        };
        for (uint32_t i = 0; i < count; ++i) {
            const auto& mesh = *frame.pending[i];
            if (cursor+mesh.scratch()>split || projected+mesh.projectedBytes()>limit) submit(i);
            if (mesh.projected()) {
                if (projected==split) projectionBarrier(cmd,true);
                project(device,cmd,snapshot.projected[mesh.projection],projected);
            }
            inputs[i] = triangles(mesh.range,mesh.projected(),projected);
            projected+=mesh.projectedBytes();
            builds[i] = description(bottom, inputs[i], mesh.dynamic || mesh.projected());
            if (mesh.submitted) {
                // Topology, index values, geometry flags and counts are fixed.
                builds[i].mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR;
                builds[i].srcAccelerationStructure = mesh.bottom.handle;
            }
            builds[i].dstAccelerationStructure = mesh.bottom.handle;
            builds[i].scratchData.deviceAddress = cursor;
            cursor += mesh.scratch();
            ranges[i].primitiveCount = mesh.range.indexCount / 3;
            pointers[i] = &ranges[i];
        }
        submit(uint32_t(count));
    }
    if (device.faults.checkpoints()) device.faults.mark(cmd,"cosmic.rayScene.top");
    const auto input = instanceGeometry(device.address(snapshot.instances.handle));
    auto build = description(top, input);
    build.dstAccelerationStructure = snapshot.top.handle;
    build.scratchData.deviceAddress = start;
    const VkAccelerationStructureBuildRangeInfoKHR range{frame.count, 0, 0, 0};
    const auto* ranges = &range;
    device.rays.build(cmd, 1, &build, &ranges);
}

void RayScene::submitted(RayFrame& frame, const RenderScene& scene, SceneStats& stats) {
    submittedWorld = frame.snapshot;
    if (!frame.dirty) return;
    frame.snapshot->sceneId = scene.id();
    frame.snapshot->revision = scene.worldRevision();
    frame.snapshot->instanceRevision = scene.instanceRevision();
    if (frame.wroteInstances) stats.rayInstanceUploads = frame.count;
    stats.raySceneBuilt = true;
    activeScene = scene.id();
    for (auto* mesh : frame.pending) {
        if (mesh->submitted) ++stats.geometryRefits;
        else ++stats.geometryBuilds;
        mesh->submitted = true;
        if (mesh->dynamic || mesh->projected()) {
            mesh->sceneId = scene.id();
            mesh->revision = mesh->dynamic ? scene.poseRevision(mesh->primitive) : 0;
        }
    }
    if (stats.geometryBuilds)
        std::cout << "Ray scene: " << meshes.size() << " BLAS (" << double(totalBytes) / 1048576.0
                  << " MiB), " << frame.count << " instances\n";
}

void RayScene::destroy(Device& device) {
    submittedWorld.reset();
    spare.reset();
    for (auto& entry : meshes) entry.second.bottom.destroy(device);
    skyDistribution=VK_NULL_HANDLE;
    device.destroy(cpu.geometry);
    vkDestroyPipeline(device.handle,projectionPipeline,nullptr);
    vkDestroyPipelineLayout(device.handle,projectionLayout,nullptr);
    vkDestroyDescriptorPool(device.handle, pool, nullptr);
    vkDestroyDescriptorSetLayout(device.handle, layout, nullptr);
}
} // namespace cosmic::vk
