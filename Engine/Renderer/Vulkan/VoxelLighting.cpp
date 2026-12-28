#include "VoxelLighting.hpp"
#include "PipelineBatch.hpp"
#include "WorkingLayers.hpp"

#include <Core/LightBudget.hpp>
#include <algorithm>
#include <bit>
#include <cmath>

namespace cosmic::vk {
namespace {
constexpr uint32_t side = 128, probeSide = side/4;
constexpr uint32_t cells = side*side*side;
constexpr uint32_t firstBounce = 12*probeSide*probeSide*probeSide;
constexpr uint32_t staticOffset = cells+3*firstBounce+2*probeSide*probeSide*probeSide;
constexpr size_t bytes = sizeof(uint32_t)*(8+staticOffset);
constexpr size_t posedBytes = bytes+sizeof(uint32_t)*cells;
struct Target { uint32_t offset, restore; };
struct Packet {
    uint32_t instance, material, firstIndex, triangleCount;
    float layer, mip;
};
static_assert(sizeof(VoxelLighting::Region) == 32 && sizeof(Target) == 8 && sizeof(Packet) == 24);
void publish(VkCommandBuffer cmd, VkBuffer field) {
    VkBufferMemoryBarrier2 edge{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
    edge.srcStageMask = edge.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    edge.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    edge.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    edge.srcQueueFamilyIndex = edge.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    edge.buffer = field;
    edge.size = VK_WHOLE_SIZE;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.bufferMemoryBarrierCount = 1;
    dependency.pBufferMemoryBarriers = &edge;
    vkCmdPipelineBarrier2(cmd,&dependency);
}
} // namespace

VoxelLighting::Plan VoxelLighting::prepare(RenderScene& scene, bool reset, bool continuous,glm::vec4 focus) {
    Plan plan;
    plan.scene = scene.id();
    plan.focus = focus;
    plan.pose = scene.visibleDeformationRevision();
    // Visible poses increment both revisions. The difference advances
    // only on other transport edits, including opaque material rebinds.
    plan.placement = scene.worldRevision()-plan.pose;
    const bool stationary = !reset && previous.scene == plan.scene && previous.placement == plan.placement &&
                            previous.focus==focus;
    if (stationary && previous.pose == plan.pose) {
        plan.region = previous.region;
        plan.unchanged = true;
        return plan;
    }
    glm::vec3 lo(1e30f), hi(-1e30f);
    if (focus.w>0) {
        lo=glm::vec3(focus)-focus.w;
        hi=glm::vec3(focus)+focus.w;
    } else for (const auto& draw : scene.draws()) {
        if (draw.hidden || !draw.castShadow) continue;
        const auto& instance = scene.records()[draw.instanceSlot];
        lo = glm::min(lo,glm::vec3(instance.lower));
        hi = glm::max(hi,glm::vec3(instance.upper));
    }
    if (lo.x > hi.x) lo = hi = glm::vec3(0);
    // Pad by four cells and limit anisotropy for long, thin meshes.
    const auto extent = focus.w>0 ? glm::vec3(2*focus.w) : hi-lo;
    const float longest = std::max({extent.x,extent.y,extent.z,0.01f});
    const auto size = glm::max(extent,glm::vec3(longest*0.25f))/float(side-8);
    plan.region = {glm::vec4(0.5f*(hi+lo)-size*float(side/2),0),glm::vec4(1.f/size,0)};
    plan.region.scale.w=shapes ? float(cells) : 0.f;
    plan.restore = shapes && stationary && previous.region == plan.region;
    // Keep higher bounces in fixed world space during pose-only motion.
    const auto changes = scene.meshChanges();
    if (shapes) {
        nextTravel.resize(changes.size());
        for (size_t i = 0; i < changes.size(); ++i) nextTravel[i] = changes[i].travel;
    }
    plan.propagate = plan.restore && continuous && changes.size() == lastTravel.size();
    if (plan.propagate) {
        // Sum all edits since the previous successful submission. Each row
        // norm bounds the displacement on the corresponding grid axis,
        // including nonuniform scales and shear. Reset beyond one probe.
        for (const auto& instance : scene.records()) {
            if (!instance.visible()) continue;
            const auto mesh = instance.identity.z;
            const double travel = nextTravel[mesh] - lastTravel[mesh];
            if (travel == 0) continue;
            for (int i = 0; i < 3; ++i) {
                const auto& w = instance.world;
                const auto row = glm::vec3(w[0][i],w[1][i],w[2][i]);
                if (travel*glm::length(row)*plan.region.scale[i] > side/probeSide) {
                    plan.propagate = false;
                    break;
                }
            }
            if (!plan.propagate) break;
        }
    }
    if (plan.propagate) {
        plan.destination = firstBounce - previous.destination;
        plan.phase = 1u + previous.phase%4u;
    }
    return plan;
}

bool VoxelLighting::lampsChanged(const Lighting& lighting) const {
    return !std::ranges::equal(lighting.points,lamps);
}

void VoxelLighting::submitted(const Plan& plan, const Lighting& lighting) {
    previous = plan;
    if (!plan.unchanged) lastTravel.swap(nextTravel);
    lamps.assign(lighting.points.begin(),lighting.points.end());
}

bool VoxelLighting::reserveLights(size_t count,bool shadows,VkDescriptorSet material) {
    // Allocate before submission so recording the accepted illumination
    // can't fail after queuing work. The probe masks use two words per
    // site and page. Extra pages follow the optional static pose copy.
    const size_t pages=shadows ? LightBudget::pages(count) : 1;
    const auto fixed=shapes ? posedBytes : bytes;
    constexpr size_t stride=2*sizeof(uint32_t)*probeSide*probeSide*probeSide;
    const size_t limit=lightLimit(shadows)/LightBudget::perPage;
    if (pages>limit) throw std::length_error("Lamp visibility exceeds the device storage buffer range");
    lamps.reserve(count);
    if (pages<=visibilityPages) return false;
    const auto next=std::min(limit,std::bit_ceil(pages));
    // Both fenced frame slots and all cameras share this descriptor.
    // Wait only on growth and keep the previous binding on failure.
    device.faults.check(vkDeviceWaitIdle(device.handle),"Grow the shared voxel visibility field");
    Buffer expanded{};
    device.localBuffer(expanded,fixed+(next-1)*stride,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    const VkDescriptorBufferInfo info{expanded.handle,0,VK_WHOLE_SIZE};
    const VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,material,13,0,1,
                                     VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,nullptr,&info,nullptr};
    vkUpdateDescriptorSets(device.handle,1,&write,0,nullptr);
    device.destroy(field);
    field=expanded;
    visibilityPages=next;
    previous={};
    return true;
}

size_t VoxelLighting::lightLimit(bool shadows) const {
    if (!field.handle || !shadows) return LightBudget::capacity;
    const auto fixed=shapes ? posedBytes : bytes;
    constexpr size_t stride=2*sizeof(uint32_t)*probeSide*probeSide*probeSide;
    return LightBudget::perPage*(1+(device.maxStorageRange-fixed)/stride);
}

bool VoxelLighting::supported(const Device& d, const Geometry& g, const VoxelShaders& shaders) {
    const auto& l = d.limits;
    return d.indirect.compute && l.maxComputeWorkGroupInvocations >= 128 && l.maxComputeWorkGroupSize[0] >= 128 &&
           l.maxComputeWorkGroupCount[0] >= cells/128 && l.maxPerStageDescriptorStorageBuffers >= 9 &&
           l.maxDescriptorSetStorageBuffers >= 9 && d.maxStorageRange >= bytes &&
           g.vertices.size_bytes() <= d.maxStorageRange && g.indices.size_bytes() <= d.maxStorageRange &&
           !shaders.clear.empty() && !shaders.voxelize.empty() && !shaders.integrate.empty() &&
           !shaders.forward.empty() && !shaders.lighting.empty();
}

void VoxelLighting::allocate(const Geometry& geometry) {
    if (geometry.deformation && device.maxStorageRange >= posedBytes) {
        try {
            device.localBuffer(field,posedBytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            shapes = geometry.deformation;
            return;
        } catch (const AllocationLimitExceeded&) {
            device.destroy(field);
        }
    }
    try {
        device.localBuffer(field,bytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    } catch (const AllocationLimitExceeded&) {
        // A constrained application can still use the environment shaders.
        device.destroy(field);
    }
}

void VoxelLighting::init(PipelineBatch& batch, const VoxelShaders& shaders, VkDescriptorSetLayout materialLayout,
                         VkDescriptorSetLayout sceneLayout, const Geometry& geometry, VkBuffer vertices, VkBuffer indices) {
    mip = std::max(0.f,std::log2(float(geometry.baseColor.size)/64));
    constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
    const VkDescriptorSetLayoutBinding bindings[] = {{1,storage,1,compute,nullptr},{2,storage,1,compute,nullptr}};
    VkDescriptorSetLayoutCreateInfo desc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    desc.bindingCount = 2;
    desc.pBindings = bindings;
    check(vkCreateDescriptorSetLayout(device.handle,&desc,nullptr,&streams),"Create voxel geometry layout");
    const VkDescriptorPoolSize size{storage,2};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &size;
    check(vkCreateDescriptorPool(device.handle,&poolInfo,nullptr,&pool),"Create voxel geometry pool");
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &streams;
    check(vkAllocateDescriptorSets(device.handle,&alloc,&buffers),"Allocate voxel geometry descriptors");
    const VkDescriptorBufferInfo vertex{vertices,0,geometry.vertices.size_bytes()};
    const VkDescriptorBufferInfo index{indices,0,geometry.indices.size_bytes()};
    const VkWriteDescriptorSet writes[] = {
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,buffers,1,0,1,storage,nullptr,&vertex},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,buffers,2,0,1,storage,nullptr,&index}};
    vkUpdateDescriptorSets(device.handle,2,writes,0,nullptr);
    const VkDescriptorSetLayout sets[]{materialLayout,sceneLayout,streams};
    const VkPushConstantRange range{compute,0,sizeof(Region)+sizeof(Target)+sizeof(Packet)};
    VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    info.setLayoutCount = 3;
    info.pSetLayouts = sets;
    info.pushConstantRangeCount = 1;
    info.pPushConstantRanges = &range;
    check(vkCreatePipelineLayout(device.handle,&info,nullptr,&layout),"Create voxel lighting layout");
    batch.compute(clear,layout,shaders.clear,"Clear voxel geometry");
    batch.compute(voxelize,layout,shaders.voxelize,"Rasterize voxel geometry");
    batch.compute(integrate,layout,shaders.integrate,"Integrate voxel irradiance");
}

void VoxelLighting::capture(VkCommandBuffer cmd, VkDescriptorSet material, VkDescriptorSet scene, const Plan& plan,
                            std::span<const Draw> draws, const WorkingLayers& working) const {
    if (plan.unchanged) return;
    constexpr auto bind = VK_PIPELINE_BIND_POINT_COMPUTE;
    const VkDescriptorSet sets[]{material,scene,buffers};
    vkCmdBindDescriptorSets(cmd,bind,layout,0,3,sets,0,nullptr);
    vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(Region),&plan.region);
    const auto limit = std::min(device.limits.maxComputeWorkGroupCount[0],65535u)*64;
    auto place = [&](bool fixed) {
        const Target target{fixed ? staticOffset : 0u,uint32_t(!fixed && shapes)};
        vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,sizeof(Region),sizeof(target),&target);
        vkCmdBindPipeline(cmd,bind,clear);
        vkCmdDispatch(cmd,cells/128,1,1);
        publish(cmd,field.handle);
        vkCmdBindPipeline(cmd,bind,voxelize);
        for (const auto& draw : draws) {
            if (draw.hidden || !draw.castShadow) continue;
            if (shapes && bool(shapes->section(draw.primitiveIndex)) == fixed) continue;
            const uint32_t triangles = draw.mesh.indexCount/3;
            const auto layer=working.shaderLayer(draw.material.x);
            for (uint32_t i = 0; i < triangles; i += limit) {
                const Packet packet{draw.instanceSlot,draw.materialIndex,draw.mesh.firstIndex+3*i,
                                    std::min(triangles-i,limit),layer,mip};
                vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,sizeof(Region)+sizeof(Target),sizeof(packet),&packet);
                vkCmdDispatch(cmd,(packet.triangleCount+63)/64,1,1);
            }
        }
    };
    if (shapes && !plan.restore) {
        place(true);
        publish(cmd,field.handle);
    }
    place(false);
}

void VoxelLighting::illuminate(VkCommandBuffer cmd, VkDescriptorSet material, VkDescriptorSet scene,
                               const Plan& plan, bool localShadows) const {
    constexpr auto bind = VK_PIPELINE_BIND_POINT_COMPUTE;
    const VkDescriptorSet sets[]{material,scene};
    vkCmdBindDescriptorSets(cmd,bind,layout,0,2,sets,0,nullptr);
    vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(Region),&plan.region);
    vkCmdBindPipeline(cmd,bind,integrate);
    auto step = [&](uint32_t slot, bool gather, bool masks = false) {
        const Target target{slot,uint32_t(gather) | (plan.phase<<1) | (masks ? 16u : 0u)};
        vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,sizeof(Region),sizeof(target),&target);
        vkCmdDispatch(cmd,probeSide,probeSide,probeSide);
    };
    if (!plan.propagate) {
        // A stationary scene has no later update to supply indirect light.
        step(0,false);
        publish(cmd,field.handle);
        step(firstBounce,true);
        publish(cmd,field.handle);
    }
    step(plan.destination,true,localShadows);
}

VoxelLighting::~VoxelLighting() {
    if (!device.handle) return;
    vkDestroyPipeline(device.handle,integrate,nullptr);
    vkDestroyPipeline(device.handle,voxelize,nullptr);
    vkDestroyPipeline(device.handle,clear,nullptr);
    vkDestroyPipelineLayout(device.handle,layout,nullptr);
    vkDestroyDescriptorPool(device.handle,pool,nullptr);
    vkDestroyDescriptorSetLayout(device.handle,streams,nullptr);
    device.destroy(field);
}
} // namespace cosmic::vk
