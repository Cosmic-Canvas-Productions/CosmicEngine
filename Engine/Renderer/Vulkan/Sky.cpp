#include "Sky.hpp"
#include "PipelineBatch.hpp"

#include "atmosphereTransmittanceCS.h"
#include "atmosphereMultipleCS.h"
#include "atmosphereDomeCS.h"
#include "atmosphereProjectCS.h"
#include "atmosphereCubeCS.h"
#include "cloudNoiseCS.h"
#include "cloudShadowCS.h"
#include "cloudDomeCS.h"
#include "cloudReprojectCS.h"
#include "cloudColumnCS.h"
#include "cloudAdvectCS.h"
#include "cloudRelightCS.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace cosmic::vk {
namespace {
constexpr VkFormat format = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr auto read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr auto write = VK_IMAGE_LAYOUT_GENERAL;
constexpr auto compute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
constexpr auto readers = compute | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
constexpr auto sample = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
constexpr auto store = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
constexpr auto usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
constexpr auto combined = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
constexpr auto buffer = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;

void transition(VkCommandBuffer cmd, VkImage image, bool writing, bool cube = false, bool preserve = false) {
    // A sparse in-place update must keep untouched columns. Full writes
    // still wait for fragment/compute readers in the preceding frame.
    VkImageMemoryBarrier2 edge{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    edge.srcStageMask = writing ? readers : compute;
    edge.dstStageMask = writing ? compute : readers;
    edge.srcAccessMask = writing ? sample | store : store;
    edge.dstAccessMask = writing ? store : sample;
    edge.oldLayout = writing ? (preserve ? read : VK_IMAGE_LAYOUT_UNDEFINED) : write;
    edge.newLayout = writing ? write : read;
    edge.srcQueueFamilyIndex = edge.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    edge.image = image;
    edge.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT,0,cube ? Environment::levels : 1,0,cube ? 6u : 1u};
    VkDependencyInfo sync{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    sync.imageMemoryBarrierCount = 1;
    sync.pImageMemoryBarriers = &edge;
    vkCmdPipelineBarrier2(cmd,&sync);
}

// Preserve the last submitted dome without changing descriptors used by
// in-flight frames. The sky and its history live on the same graphics queue.
void preserveClouds(VkCommandBuffer cmd, VkImage current, VkImage history) {
    constexpr auto src = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    constexpr auto dst = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    constexpr auto copy = VK_PIPELINE_STAGE_2_COPY_BIT;
    VkImageMemoryBarrier2 images[2]{};
    VkDependencyInfo sync{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    sync.imageMemoryBarrierCount = 2;
    sync.pImageMemoryBarriers = images;
    for (auto& edge : images) {
        edge.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        edge.srcStageMask = readers;
        edge.srcAccessMask = sample | store;
        edge.dstStageMask = copy;
        edge.srcQueueFamilyIndex = edge.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        edge.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    }
    images[0].image = current;
    images[0].oldLayout = read;
    images[0].newLayout = src;
    images[0].dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    images[1].image = history;
    images[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    images[1].newLayout = dst;
    images[1].dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier2(cmd,&sync);
    VkImageCopy region{};
    region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    region.extent = {2048,640,1};
    vkCmdCopyImage(cmd,current,src,history,dst,1,&region);
    for (auto& edge : images) {
        edge.srcStageMask = copy;
        edge.srcAccessMask = edge.dstAccessMask;
        edge.dstStageMask = compute;
        edge.oldLayout = edge.newLayout;
    }
    images[0].newLayout = write;
    images[0].dstAccessMask = store;
    images[1].newLayout = read;
    images[1].dstAccessMask = sample;
    vkCmdPipelineBarrier2(cmd,&sync);
}

void orderCloudWrites(VkCommandBuffer cmd) {
    VkMemoryBarrier2 edge{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    edge.srcStageMask = edge.dstStageMask = compute;
    edge.srcAccessMask = edge.dstAccessMask = store;
    VkDependencyInfo sync{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    sync.memoryBarrierCount = 1;
    sync.pMemoryBarriers = &edge;
    vkCmdPipelineBarrier2(cmd,&sync);
}
} // namespace

Sky::~Sky() {
    if (!device) return;
    auto gpu = device->handle;
    for (auto pipeline : passes) vkDestroyPipeline(gpu,pipeline,nullptr);
    vkDestroyPipelineLayout(gpu,layout,nullptr);
    vkDestroyDescriptorPool(gpu,pool,nullptr);
    vkDestroyDescriptorSetLayout(gpu,bindings,nullptr);
    for (auto target : targets) vkDestroyImageView(gpu,target,nullptr);
    for (auto& lut : lookup) device->destroy(lut);
    vkDestroySampler(gpu,noiseSampler,nullptr);
    vkDestroySampler(gpu,domeSampler,nullptr);
    device->destroy(noise);
    device->destroy(shadow);
    device->destroy(cloudy);
    device->destroy(cloudHistory);
    for (auto& f : fields) {
        device->destroy(f.orders);
        device->destroy(f.moments);
    }
    device->destroy(cube);
    device->destroy(coefficients);
}

void Sky::init(Device& owner, PipelineBatch& batch, VkSampler sampler, bool enabled, bool clouds) {
    device = &owner;
    constexpr uint32_t levels = Environment::levels;
    // Keep a valid descriptor on the imported panorama path. Its SH data
    // already resides in the CPU light grid and needs no GPU projection.
    owner.localBuffer(coefficients,11*sizeof(glm::vec4),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    if (!enabled) return;
    const auto gpu = owner.handle;
    VkFormatProperties props{};
    vkGetPhysicalDeviceFormatProperties(owner.gpu,format,&props);
    constexpr auto required = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    if (!owner.indirect.compute || (props.optimalTilingFeatures & required) != required ||
        owner.limits.maxComputeWorkGroupInvocations < 128 || owner.limits.maxComputeWorkGroupSize[0] < 128 ||
        owner.limits.maxPerStageDescriptorStorageImages < 4)
        throw std::runtime_error("Atmospheric sky requires RGBA16F storage, filtering and 128-thread compute groups");
    owner.image(lookup[0],{320,96},format,usage,VK_SAMPLE_COUNT_1_BIT);
    owner.image(lookup[1],{64,48},format,usage,VK_SAMPLE_COUNT_1_BIT);
    owner.image(lookup[2],{256,192},format,usage,VK_SAMPLE_COUNT_1_BIT);
    if (clouds) {
        if (owner.limits.maxComputeWorkGroupInvocations < 256 || owner.limits.maxImageDimension3D < 128)
            throw std::runtime_error("Clouds require 256-thread compute groups and a 128 cubed noise volume");
        owner.image(noise,{128,128},format,usage,VK_SAMPLE_COUNT_1_BIT,1,128);
        owner.image(shadow,{256,256},format,usage,VK_SAMPLE_COUNT_1_BIT);
        owner.image(cloudy,{2048,640},format,usage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,VK_SAMPLE_COUNT_1_BIT);
        owner.image(cloudHistory,{2048,640},format,VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                    VK_SAMPLE_COUNT_1_BIT);
        VkSamplerCreateInfo filtering{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        filtering.minFilter = filtering.magFilter = VK_FILTER_LINEAR;
        filtering.addressModeU = filtering.addressModeV = filtering.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        check(vkCreateSampler(gpu,&filtering,nullptr,&noiseSampler),"Create cloud noise sampler");
        filtering.addressModeV = filtering.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        check(vkCreateSampler(gpu,&filtering,nullptr,&domeSampler),"Create cloud dome sampler");
    }
    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    image.imageType = VK_IMAGE_TYPE_2D;
    image.extent = {Environment::side,Environment::side,1};
    image.mipLevels = levels;
    image.arrayLayers = 6;
    image.format = format;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.usage = usage;
    VmaAllocationCreateInfo memory{};
    memory.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    owner.checkAllocation(image,"Allocate sky cubemap");
    check(vmaCreateImage(owner.allocator,&image,&memory,&cube.handle,&cube.allocation,nullptr),"Create sky cubemap");
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = cube.handle;
    view.viewType = VK_IMAGE_VIEW_TYPE_CUBE;
    view.format = format;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT,0,levels,0,6};
    check(vkCreateImageView(gpu,&view,nullptr,&cube.view),"Create sky cubemap view");
    view.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    view.subresourceRange.levelCount = 1;
    for (uint32_t mip = 0; mip < levels; ++mip) {
        view.subresourceRange.baseMipLevel = mip;
        check(vkCreateImageView(gpu,&view,nullptr,&targets[mip]),"Create sky reflection roughness level");
    }

    constexpr uint32_t count = 11;
    VkDescriptorSetLayoutBinding entries[count]{};
    for (uint32_t i = 0; i < count; ++i)
        entries[i] = {i,i < 3 || i >= 8 ? combined : i == 6 ? buffer : storage,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    VkDescriptorSetLayoutCreateInfo description{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    description.bindingCount = count;
    description.pBindings = entries;
    check(vkCreateDescriptorSetLayout(gpu,&description,nullptr,&bindings),"Create sky bindings");
    const auto setCount = clouds ? levels+3 : levels;
    const VkDescriptorPoolSize sizes[] = {{combined,6*setCount},{storage,4*setCount},{buffer,setCount}};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = setCount;
    poolInfo.poolSizeCount = uint32_t(std::size(sizes));
    poolInfo.pPoolSizes = sizes;
    check(vkCreateDescriptorPool(gpu,&poolInfo,nullptr,&pool),"Create sky descriptor pool");
    std::array<VkDescriptorSetLayout,levels+3> layouts;
    layouts.fill(bindings);
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = pool;
    alloc.descriptorSetCount = setCount;
    alloc.pSetLayouts = layouts.data();
    check(vkAllocateDescriptorSets(gpu,&alloc,sets.data()),"Allocate sky descriptors");
    VkDescriptorImageInfo images[count]{};
    for (uint32_t i = 0; i < 3; ++i) {
        images[i] = {sampler,lookup[i].view,read};
        images[3+i] = {VK_NULL_HANDLE,lookup[i].view,write};
    }
    images[8] = {clouds ? domeSampler : sampler,clouds ? cloudy.view : lookup[2].view,read};
    // Keep an ordinary valid binding for unused weather descriptors.
    images[9] = {clouds ? noiseSampler : sampler,clouds ? noise.view : lookup[2].view,read};
    images[10] = {sampler,clouds ? shadow.view : lookup[2].view,read};
    const VkDescriptorBufferInfo sh{coefficients.handle,0,VK_WHOLE_SIZE};
    for (uint32_t mip = 0; mip < setCount; ++mip) {
        // The extra set lets the cloud kernels reuse the three storage
        // image slots without increasing the per-stage storage limit.
        if (mip == levels) {
            images[3].imageView = noise.view;
            images[4].imageView = shadow.view;
            images[5].imageView = cloudy.view;
            images[8].imageView = cloudHistory.view;
        }
        images[7] = {VK_NULL_HANDLE,targets[std::min(mip,levels-1)],write};
        VkWriteDescriptorSet writes[count]{};
        for (uint32_t i = 0; i < count; ++i) {
            auto& dst = writes[i];
            dst.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            dst.dstSet = sets[mip];
            dst.dstBinding = i;
            dst.descriptorCount = 1;
            dst.descriptorType = entries[i].descriptorType;
            if (i == 6) dst.pBufferInfo = &sh;
            else dst.pImageInfo = &images[i];
        }
        vkUpdateDescriptorSets(gpu,count,writes,0,nullptr);
    }
    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(Parameters)};
    VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    info.pushConstantRangeCount = 1;
    info.pPushConstantRanges = &range;
    info.setLayoutCount = 1;
    info.pSetLayouts = &bindings;
    check(vkCreatePipelineLayout(gpu,&info,nullptr,&layout),"Create sky pipeline layout");
    batch.compute(passes[Transmittance],layout,atmosphereTransmittanceCS,"atmosphereTransmittance");
    batch.compute(passes[MultipleScatter],layout,atmosphereMultipleCS,"atmosphereMultiple");
    batch.compute(passes[ClearDome],layout,atmosphereDomeCS,"atmosphereDome");
    batch.compute(passes[Project],layout,atmosphereProjectCS,"atmosphereProject");
    batch.compute(passes[FilterCube],layout,atmosphereCubeCS,"atmosphereCube");
    if (clouds) {
        batch.compute(passes[CloudNoise],layout,cloudNoiseCS,"cloudNoise");
        batch.compute(passes[CloudShadow],layout,cloudShadowCS,"cloudShadow");
        batch.compute(passes[CloudDome],layout,cloudDomeCS,"cloudDome");
        batch.compute(passes[AdvectDome],layout,cloudReprojectCS,"cloudReproject");
        batch.compute(passes[IntegrateColumns],layout,cloudColumnCS,"cloudColumn");
        batch.compute(passes[AdvectColumns],layout,cloudAdvectCS,"cloudAdvect");
        batch.compute(passes[Relight],layout,cloudRelightCS,"cloudRelight");
    }
}

// Reserve the extra descriptor sets at creation, then allocate the
// 40 MiB of column storage only on the first animated solar sky.
// Each set writes its own slot and reads the opposite one.
void Sky::prepareColumns() {
    if (fields[1].moments.handle) return;
    for (auto& f : fields) {
        device->image(f.orders,{2048,640},format,usage,VK_SAMPLE_COUNT_1_BIT);
        device->image(f.moments,{2048,640},format,usage,VK_SAMPLE_COUNT_1_BIT);
    }
    for (uint32_t slot = 0; slot < fields.size(); ++slot) {
        const auto& dst = fields[slot];
        const auto& src = fields[slot^1u];
        VkDescriptorImageInfo images[] = {
            {VK_NULL_HANDLE,dst.orders.view,write}, {VK_NULL_HANDLE,dst.moments.view,write},
            {domeSampler,src.orders.view,read}, {domeSampler,src.moments.view,read}
        };
        constexpr uint32_t indices[]{4,7,8,10};
        VkWriteDescriptorSet writes[std::size(indices)]{};
        for (uint32_t i = 0; i < std::size(indices); ++i) {
            auto& w = writes[i];
            w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.dstSet = sets[Environment::levels + 1 + slot];
            w.dstBinding = indices[i];
            w.descriptorCount = 1;
            w.descriptorType = i < 2 ? storage : combined;
            w.pImageInfo = &images[i];
        }
        vkUpdateDescriptorSets(device->handle,uint32_t(std::size(writes)),writes,0,nullptr);
    }
}

void Sky::record(VkCommandBuffer cmd, const Daylight& sun, bool reference, bool reset,glm::vec4 focus) {
    const auto& air = sun.atmosphere;
    air.validate();
    const auto axis = glm::normalize(sun.direction);
    const float mu = std::clamp(axis.y,-1.f,1.f);
    const glm::vec2 along(axis.x,axis.z);
    const auto rotation = air.clouds.coverage > 0 && glm::dot(along,along)>1e-12f ?
                          glm::normalize(along) : glm::vec2(1.f,0.f);
    const auto& layer = air.clouds;
    const auto color = air.sourceTint/glm::dot(air.sourceTint,glm::vec3(0.2126f,0.7152f,0.0722f));
    Parameters state{
        {rayleighPerKm,planetRadiusKm},
        {ozonePerKm*(air.ozone/300.f),miePerKm*air.aerosol},
        {air.ground,atmosphereHeightKm},
        {color,mu},
        {air.altitude*0.001f,air.anisotropy,sun.angularRadius,float(air.multiple)},
        {sun.skyTint,float(air.overrideSky)},
        {layer.coverage,layer.base*0.001f,layer.depth*0.001f,layer.extinction*1000.f},
        {layer.offset*0.001f,rotation}
    };
    pending = state;
    pendingFocus=focus;
    uint32_t descriptor=0;
    auto dispatch=[&](Pass pass,uint32_t x,uint32_t y,uint32_t z=1) {
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,passes[pass]);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,layout,0,1,&sets[descriptor],0,nullptr);
        vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(state),&state);
        vkCmdDispatch(cmd,x,y,z);
    };
    const auto project=[&] {
        // The beam integral does not grade color. Supply its solar-space
        // origin and full extent in km in that pass's push-constant slot.
        const auto origin=glm::vec3(focus)*.001f;
        state.grade={origin.x*rotation.x+origin.z*rotation.y,origin.y,
                     origin.z*rotation.x-origin.x*rotation.y,focus.w*.002f};
        transition(cmd,shadow.handle,true);
        dispatch(CloudShadow,32,32);
        transition(cmd,shadow.handle,false);
        state.grade=pending->grade;
    };
    const bool temporal = !reference && layer.temporal && layer.coverage > 0;
    pendingMoving = temporal && layer.moving;
    pendingPhase = phase;
    pendingApproximate = approximate;
    pendingOrbit.reset();
    if (temporal && sun.moving) pendingOrbit = Orbit{rotation,axis,0};
    // An explicit lighting restart at a paused tick must not retain
    // advected clouds. The phase wraps even while the sky is approximate.
    if (previous == state && moving == pendingMoving && bool(orbit) == bool(pendingOrbit) &&
        !(reset && approximate)) {
        pendingOrbit = orbit;
        if (shadow.handle && focus!=cloudFocus) {
            descriptor=Environment::levels;
            project();
        }
        return;
    }
    auto stationary = state;
    if (previous) {
        stationary.weather.x = previous->weather.x;
        stationary.weather.y = previous->weather.y;
    }
    const auto delta = glm::vec2(state.weather-stationary.weather);
    const bool windOnly = previous == stationary;
    const bool continuousWind = !reset && moving && pendingMoving &&
                                glm::length(delta) <= 0.001f*CloudLayer::stepLimit;
    bool continuousSun = false;
    unsigned refresh = 1;
    if (!reset && orbit && pendingOrbit && previous && (delta == glm::vec2(0) || continuousWind)) {
        // Only solar direction, orbital radius and continuous advection can
        // change without invalidating the cached optical field.
        auto aligned = stationary;
        aligned.weather = previous->weather;
        aligned.source.w = previous->source.w;
        aligned.observer.z = previous->observer.z;
        const float arc = glm::length(axis - orbit->sun);
        continuousSun = aligned == *previous && arc <= glm::radians(0.25f) &&
                        std::abs(state.observer.z-previous->observer.z) <= 0.001f*previous->observer.z;
        if (continuousSun) {
            // Low light travels much farther through cloud. Bound the
            // angular distance between evaluations more tightly there.
            const float step = std::max(0.00045f,0.0065f*std::abs(mu));
            const float wind = glm::length(delta) / state.layer.y;
            const float rate = std::max(arc/step,wind/0.0025f);
            refresh = rate > 5 ? 8u : rate > 2 ? 4u : rate > 1 ? 2u : 1u;
            pendingOrbit->anchor = orbit->anchor;
            pendingOrbit->slot = orbit->slot ^ uint32_t(delta != glm::vec2(0));
        }
    }
    const bool reuse = !orbit && !pendingOrbit && windOnly && continuousWind;
    pendingApproximate = reuse || continuousSun;
    pendingPhase = pendingApproximate ? (phase+refresh)%16 : 0;
    // The azimuth is a rotation at sample time. Only elevation, observer
    // height, weather, the solar profile or a grade can affect this bake.
    const bool extinction = !previous || state.absorption != previous->absorption;
    const bool transfer = extinction || state.ground != previous->ground ||
                          state.observer.z != previous->observer.z;
    auto generate = [&](Pass image, uint32_t x, uint32_t y) {
        transition(cmd,lookup[image].handle,true);
        dispatch(image,x,y);
        transition(cmd,lookup[image].handle,false);
    };
    if (extinction) generate(Transmittance,40,12);
    if (transfer) generate(MultipleScatter,64,48);
    if (!windOnly) generate(ClearDome,32,24);
    if (shadow.handle) {
        descriptor = Environment::levels;
        if (!previous) {
            transition(cmd,noise.handle,true);
            dispatch(CloudNoise,16,16,32);
            transition(cmd,noise.handle,false);
        }
        project();
        constexpr unsigned phases[] = {0,10,2,8,5,15,7,13,1,11,3,9,4,14,6,12};
        if (pendingOrbit) {
            prepareColumns();
            transition(cmd,cloudy.handle,true);
            const auto& anchor = pendingOrbit->anchor;
            const auto slot = pendingOrbit->slot;
            const auto& dest = fields[slot];
            const bool advect = continuousSun && slot != orbit->slot;
            const bool preserve = continuousSun && !advect;
            transition(cmd,dest.orders.handle,true,false,preserve);
            transition(cmd,dest.moments.handle,true,false,preserve);
            descriptor = Environment::levels+1+slot;
            // Shift in kilometers, then solar azimuth in turns, all relative
            // to the last complete integration. The grade is restored below.
            const float twist = std::atan2(anchor.x*rotation.y-anchor.y*rotation.x,glm::dot(anchor,rotation));
            state.grade = {glm::dot(delta,anchor),anchor.x*delta.y-anchor.y*delta.x,
                           twist*0.15915494309f,0.f};
            if (advect) {
                dispatch(AdvectColumns,256,80);
                orderCloudWrites(cmd);
            }
            if (continuousSun) {
                // Approximate self-shadowing at the middle of the reuse
                // interval. The phase function and atmospheric terms still
                // use the actual sun of this frame during relighting.
                const float advance = 0.5f*(16.f/refresh-1.f);
                const auto probe = glm::normalize(axis+(axis-orbit->sun)*advance);
                state.grade.x = probe.y;
                state.grade.y = std::atan2(rotation.x*probe.z-rotation.y*probe.x,
                                           rotation.x*probe.x+rotation.y*probe.z);
                for (unsigned i = 0; i < refresh; ++i) {
                    if (i) orderCloudWrites(cmd);
                    state.grade.w = float(2+phases[(phase+i)%16]);
                    dispatch(IntegrateColumns,64,20);
                }
            } else {
                dispatch(IntegrateColumns,256,80);
            }
            transition(cmd,dest.orders.handle,false);
            transition(cmd,dest.moments.handle,false);
            if (continuousSun) {
                orderCloudWrites(cmd);
                descriptor = Environment::levels+1+(slot^1u);
                dispatch(Relight,256,80);
            }
            state.grade = pending->grade;
        } else if (reuse) {
            preserveClouds(cmd,cloudy.handle,cloudHistory.handle);
            state.weather.x = delta.x;
            state.weather.y = delta.y;
            dispatch(AdvectDome,256,80);
            orderCloudWrites(cmd);
            // Refresh a distributed sixteenth with full ray integration.
            state.weather = pending->weather;
            state.grade.w = float(2+phases[phase]);
            dispatch(CloudDome,64,20);
            state.grade.w = pending->grade.w;
        } else {
            transition(cmd,cloudy.handle,true);
            dispatch(CloudDome,256,80);
        }
        transition(cmd,cloudy.handle,false);
        descriptor = 0;
    }
    dispatch(Project,10,1);
    VkMemoryBarrier2 edge{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    edge.srcStageMask = edge.dstStageMask = compute;
    edge.srcAccessMask = store;
    edge.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
    VkDependencyInfo sync{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    sync.memoryBarrierCount = 1;
    sync.pMemoryBarriers = &edge;
    vkCmdPipelineBarrier2(cmd,&sync);
    transition(cmd,cube.handle,true,true);
    for (descriptor = 0; descriptor < Environment::levels; ++descriptor) {
        const auto count = ((Environment::side >> descriptor)+7)/8;
        dispatch(FilterCube,count,count,6);
    }
    transition(cmd,cube.handle,false,true);
}

void Sky::submitted() {
    if (pending) {
        previous = pending;
        cloudFocus=pendingFocus;
        orbit = pendingOrbit;
        moving = pendingMoving;
        approximate = pendingApproximate;
        phase = pendingPhase;
    }
}
} // namespace cosmic::vk
