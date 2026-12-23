#include "Materials.hpp"
#include "PipelineBatch.hpp"
#include "VoxelLighting.hpp"
#include <Assets/TextureMips.hpp>
#include <Assets/BlockLayout.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <stdexcept>

namespace cosmic::vk {
namespace {
constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

void barrier(VkCommandBuffer cmd, VkImage image, VkImageSubresourceRange range,
             VkImageLayout oldLayout, VkPipelineStageFlags2 src, VkAccessFlags2 srcAccess,
             VkImageLayout newLayout, VkPipelineStageFlags2 dst, VkAccessFlags2 dstAccess) {
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.image = image;
    b.subresourceRange = range;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.oldLayout = oldLayout;
    b.srcStageMask = src;
    b.srcAccessMask = srcAccess;
    b.newLayout = newLayout;
    b.dstStageMask = dst;
    b.dstAccessMask = dstAccess;
    VkDependencyInfo info{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    info.imageMemoryBarrierCount = 1;
    info.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &info);
}

constexpr auto copyWrite = VK_ACCESS_2_TRANSFER_WRITE_BIT;
constexpr auto copyRead = VK_ACCESS_2_TRANSFER_READ_BIT;
constexpr auto copyDest = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
constexpr auto copySource = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
constexpr auto transferStage = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;

VkPipelineStageFlags2 readers(const Device& device) {
    return VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
           (device.indirect.compute ? VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT : 0);
}

// A chunk contains complete rows. Keep every subresource in sampled layout
// between commands, even while the destination layer is still unpublished.
// The last row of each image also builds that layer's full mip chain.
void uploadRows(const Device& device, VkCommandBuffer cmd, VkBuffer staging, VkImage image,
                uint32_t layer, uint32_t side, uint32_t row, uint32_t rows, bool initialize,
                VkDeviceSize stagingOffset = 0) {
    const auto levels = uint32_t(std::bit_width(side));
    const bool finish = row+rows == side;
    const auto sampledRead = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,finish ? levels : 1,layer,1};
    if (initialize) barrier(cmd,image,range,VK_IMAGE_LAYOUT_UNDEFINED,0,0,copyDest,transferStage,copyWrite);
    else barrier(cmd,image,range,sampled,readers(device) | transferStage,sampledRead | copyWrite | copyRead,
                 copyDest,transferStage,copyWrite);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,0,layer,1};
    copy.bufferOffset = stagingOffset;
    copy.imageOffset.y = int32_t(row);
    copy.imageExtent = {side,rows,1};
    vkCmdCopyBufferToImage(cmd,staging,image,copyDest,1,&copy);
    if (!finish) {
        barrier(cmd,image,range,copyDest,transferStage,copyWrite,sampled,readers(device),sampledRead);
        return;
    }
    range.levelCount = 1;
    for (uint32_t level = 0; level < levels; ++level) {
        range.baseMipLevel = level;
        const bool last = level+1 == levels;
        if (!last) {
            barrier(cmd,image,range,copyDest,transferStage,copyWrite,copySource,transferStage,copyRead);
            const int dim = int(side>>level);
            VkImageBlit blit{};
            blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,level,layer,1};
            blit.srcOffsets[1] = {dim,dim,1};
            blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,level+1,layer,1};
            blit.dstOffsets[1] = {dim/2,dim/2,1};
            vkCmdBlitImage(cmd,image,copySource,image,copyDest,1,&blit,VK_FILTER_LINEAR);
        }
        barrier(cmd,image,range,last ? copyDest : copySource,transferStage,last ? copyWrite : copyRead,
                sampled,readers(device),sampledRead);
    }
}

// Precomputed chains use transfers only. Each region is a full set of
// block rows plus a possibly shorter last row at an image edge.
void uploadBlocks(const Device& device, VkCommandBuffer cmd, VkBuffer staging, VkImage image,
                  uint32_t layer, uint32_t side, uint64_t offset, uint64_t size, bool initialize,
                  VkDeviceSize stagingOffset = 0) {
    const auto plan = bc7::plan(side,offset,size);
    if (plan.bytes != size) throw std::logic_error("BC7 copy spans a partial block row");
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,plan.regions[0].level,plan.count,layer,1};
    const auto read = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    if (initialize) barrier(cmd,image,range,VK_IMAGE_LAYOUT_UNDEFINED,0,0,copyDest,transferStage,copyWrite);
    else barrier(cmd,image,range,sampled,readers(device) | transferStage,read | copyWrite,
                 copyDest,transferStage,copyWrite);
    std::array<VkBufferImageCopy,17> copies{};
    for (uint32_t i = 0; i < plan.count; ++i) {
        const auto& region = plan.regions[i];
        auto& copy = copies[i];
        copy.bufferOffset = stagingOffset+region.offset;
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,region.level,layer,1};
        copy.imageOffset.y = int32_t(region.y);
        copy.imageExtent = {region.width,region.height,1};
    }
    vkCmdCopyBufferToImage(cmd,staging,image,copyDest,plan.count,copies.data());
    barrier(cmd,image,range,copyDest,transferStage,copyWrite,sampled,readers(device),read);
}

// The two pool images have the same format. Mip 1 of the full array
// has precisely the extent of mip 0 of the smaller array, including the
// sub-block tail of a BC7 chain. No resampling or host readback.
void copyMips(const Device& device, VkCommandBuffer cmd, VkImage src, VkImage dst,
              uint32_t from, uint32_t to, uint32_t halfSide, bool upgrade) {
    const auto levels = uint32_t(std::bit_width(halfSide));
    const VkImageSubresourceRange source{VK_IMAGE_ASPECT_COLOR_BIT,unsigned(!upgrade),levels,from,1};
    const VkImageSubresourceRange target{VK_IMAGE_ASPECT_COLOR_BIT,unsigned(upgrade),levels,to,1};
    const auto read = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    const auto use = readers(device);
    barrier(cmd,src,source,sampled,use | transferStage,read | copyRead | copyWrite,copySource,transferStage,copyRead);
    barrier(cmd,dst,target,sampled,use | transferStage,read | copyRead | copyWrite,copyDest,transferStage,copyWrite);
    std::array<VkImageCopy,16> regions{};
    for (uint32_t mip = 0; mip < levels; ++mip) {
        auto& copy = regions[mip];
        copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,source.baseMipLevel+mip,from,1};
        copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,target.baseMipLevel+mip,to,1};
        copy.extent = {halfSide>>mip,halfSide>>mip,1};
    }
    vkCmdCopyImage(cmd,src,copySource,dst,copyDest,levels,regions.data());
    barrier(cmd,src,source,copySource,transferStage,copyRead,sampled,use,read);
    barrier(cmd,dst,target,copyDest,transferStage,copyWrite,sampled,use,read);
}

// Reuse a small transfer buffer across layers, keeping peak mapped memory bounded.
struct Transfer {
    Device& device;
    VkCommandPool pool{};
    VkCommandBuffer cmd{};
    Buffer staging;

    ~Transfer() {
        device.destroy(staging);
        vkDestroyCommandPool(device.handle, pool, nullptr);
    }

    void init(size_t bytes) {
        VkCommandPoolCreateInfo create{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        create.queueFamilyIndex = device.family;
        create.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        check(vkCreateCommandPool(device.handle, &create, nullptr, &pool), "Create upload pool");
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        alloc.commandPool = pool;
        alloc.commandBufferCount = 1;
        check(vkAllocateCommandBuffers(device.handle, &alloc, &cmd), "Allocate upload command buffer");
        device.buffer(staging, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    }

    void create(Image& out, uint32_t width, uint32_t height, uint32_t levels, uint32_t layers,
                VkFormat format, VkImageViewType type, bool transferSource = false) {
        VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        if (type == VK_IMAGE_VIEW_TYPE_CUBE) image.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
        image.imageType = VK_IMAGE_TYPE_2D;
        image.extent = {width, height, 1};
        image.mipLevels = levels;
        image.arrayLayers = layers;
        image.format = format;
        image.samples = VK_SAMPLE_COUNT_1_BIT;
        image.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        if (transferSource || (type == VK_IMAGE_VIEW_TYPE_2D_ARRAY &&
            (format == VK_FORMAT_R8G8B8A8_UNORM || format == VK_FORMAT_R8G8B8A8_SRGB)))
            image.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        VmaAllocationCreateInfo memory{};
        memory.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        device.checkAllocation(image,"Allocate texture array");
        check(vmaCreateImage(device.allocator, &image, &memory, &out.handle, &out.allocation, nullptr), "Create texture array");
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = out.handle;
        view.viewType = type;
        view.format = format;
        if (format == VK_FORMAT_R8_UNORM) view.components.a = VK_COMPONENT_SWIZZLE_R;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, layers};
        check(vkCreateImageView(device.handle, &view, nullptr, &out.view), "Create array view");
    }

    void beginUpload() {
        check(vkResetCommandPool(device.handle, pool, 0), "Reset upload pool");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(cmd, &begin), "Begin texture upload");
    }

    void submitUpload(VkFence completion = VK_NULL_HANDLE) {
        check(vkEndCommandBuffer(cmd), "End texture upload");
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        device.faults.check(vkQueueSubmit(device.queue, 1, &submit, completion), "Submit texture");
        if (!completion) device.faults.check(vkQueueWaitIdle(device.queue), "Wait for texture upload");
    }

    void uploadEnvironment(Image& out, std::span<const uint32_t> words, bool cube) {
        const auto side = cube ? Environment::side : Environment::brdfSide;
        const auto layers = cube ? 6u : 1u;
        const auto levels = cube ? Environment::levels : 1u;
        constexpr auto format = VK_FORMAT_R16G16B16A16_SFLOAT;
        VkFormatProperties features{};
        vkGetPhysicalDeviceFormatProperties(device.gpu, format, &features);
        if (!(features.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT))
            throw std::runtime_error("Need linear texture filtering for HDR lighting");
        create(out, side, cube ? side : Environment::brdfHeight, levels, layers, format, cube ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D);
        std::array<VkBufferImageCopy, Environment::levels> copies{};
        VkDeviceSize offset = 0;
        for (uint32_t mip = 0; mip < levels; ++mip) {
            const uint32_t width = side >> mip;
            copies[mip].bufferOffset = offset;
            copies[mip].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, layers};
            const uint32_t height = cube ? width : Environment::brdfHeight;
            copies[mip].imageExtent = {width,height,1};
            offset += width * height * layers * 8;
        }
        if (offset != words.size_bytes()) throw std::invalid_argument("Invalid lighting image size");
        check(vmaCopyMemoryToAllocation(device.allocator, words.data(), staging.allocation, 0, offset), "Stage lighting");
        beginUpload();
        constexpr auto dest = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        constexpr auto transfer = VK_PIPELINE_STAGE_2_COPY_BIT;
        constexpr auto write = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, layers};
        barrier(cmd, out.handle, range, VK_IMAGE_LAYOUT_UNDEFINED, 0, 0, dest, transfer, write);
        vkCmdCopyBufferToImage(cmd, staging.handle, out.handle, dest, levels, copies.data());
        barrier(cmd, out.handle, range, dest, transfer, write, sampled,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | (device.indirect.compute ? VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT : 0), VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        submitUpload();
    }

    void createArray(Image& out, uint32_t side, uint32_t layers, VkFormat format) {
        const auto levels = uint32_t(std::bit_width(side));
        VkFormatProperties features{};
        vkGetPhysicalDeviceFormatProperties(device.gpu, format, &features);
        constexpr auto required = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
                                  VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        if ((features.optimalTilingFeatures & required) != required)
            throw std::runtime_error("Need linear blit support for RGBA8 textures");
        create(out, side, side, levels, layers, format, VK_IMAGE_VIEW_TYPE_2D_ARRAY);
    }

    void upload(Image& out, TextureArray input, uint32_t layers, VkFormat format) {
        const auto side=input.size;
        createArray(out,side,layers,format);
        const size_t bytes = size_t(side)*side*4;
        for (uint32_t layer = 0; layer < layers; ++layer)
            uploadLayer(out,layer,side,input.rgba.subspan(bytes*layer,bytes));
    }

    void uploadLayer(Image& out, uint32_t slot, uint32_t side, std::span<const uint8_t> pixels,
                     bool compressed = false) {
        check(vmaCopyMemoryToAllocation(device.allocator,pixels.data(),staging.allocation,0,pixels.size()),
              "Stage material pixels");
        beginUpload();
        if (compressed) uploadBlocks(device,cmd,staging.handle,out.handle,slot,side,0,pixels.size(),true);
        else uploadRows(device,cmd,staging.handle,out.handle,slot,side,0,side,true);
        submitUpload();
    }

    void createPool(Image& out, uint32_t side, VkFormat format, uint32_t slots, uint32_t pinned, bool moves) {
        const auto levels = uint32_t(std::bit_width(side));
        create(out,side,side,levels,slots,format,VK_IMAGE_VIEW_TYPE_2D_ARRAY,moves);
        if (pinned == slots) return;
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,levels,pinned,slots-pinned};
        beginUpload();
        barrier(cmd,out.handle,range,VK_IMAGE_LAYOUT_UNDEFINED,0,0,sampled,readers(device),
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        submitUpload();
    }

    void uploadOpacity(Image& out, uint32_t layer, uint32_t side, std::span<const uint8_t> alpha) {
        check(vmaCopyMemoryToAllocation(device.allocator,alpha.data(),staging.allocation,0,alpha.size()),
              "Stage opacity map");
        beginUpload();
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,1,layer,1};
        barrier(cmd,out.handle,range,VK_IMAGE_LAYOUT_UNDEFINED,0,0,copyDest,transferStage,copyWrite);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,0,layer,1};
        copy.imageExtent = {side,side,1};
        vkCmdCopyBufferToImage(cmd,staging.handle,out.handle,copyDest,1,&copy);
        barrier(cmd,out.handle,range,copyDest,transferStage,copyWrite,sampled,readers(device),
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        submitUpload();
    }

    void initializePool(Image& paint, Image& maps, Image& opacity, Image& halfPaint, Image& halfMaps,
                        const streaming::TextureQueue& stream) {
        const auto& desc = stream.source();
        const auto& stats = stream.stats();
        const bool bc = stream.compressed();
        const auto colorFormat = bc ? VK_FORMAT_BC7_SRGB_BLOCK : VK_FORMAT_R8G8B8A8_SRGB;
        const auto mapFormat = bc ? VK_FORMAT_BC7_UNORM_BLOCK : VK_FORMAT_R8G8B8A8_UNORM;
        createPool(paint,desc.colorSide,colorFormat,stats.slots,stats.pinned,stats.halfSlots != 0);
        createPool(maps,desc.surfaceSide,mapFormat,stats.slots,stats.pinned,stats.halfSlots != 0);
        if (stats.halfSlots) {
            createPool(halfPaint,desc.colorSide/2,colorFormat,stats.halfSlots,0,true);
            createPool(halfMaps,desc.surfaceSide/2,mapFormat,stats.halfSlots,0,true);
        }
        if (!stats.pinned) return;
        std::vector<uint8_t> color(size_t(stream.imageBytes(desc.colorSide)));
        std::vector<uint8_t> surface(size_t(stream.imageBytes(desc.surfaceSide)));
        std::vector<uint8_t> alpha;
        if (bc) {
            create(opacity,desc.colorSide,desc.colorSide,1,stats.pinned,VK_FORMAT_R8_UNORM,VK_IMAGE_VIEW_TYPE_2D_ARRAY);
            alpha.resize(size_t(desc.colorSide)*desc.colorSide);
        }
        for (unsigned slot = 0; slot < stats.pinned; ++slot) {
            stream.readPinned(slot,color,surface);
            uploadLayer(paint,slot,desc.colorSide,color,bc);
            uploadLayer(maps,slot,desc.surfaceSide,surface,bc);
            if (bc) {
                stream.readCoverage(slot,alpha);
                uploadOpacity(opacity,slot,desc.colorSide,alpha);
            }
        }
    }
};
} // namespace

struct Materials::PatchUpload {
    Transfer transfer;
    VkFence done{};

    explicit PatchUpload(Device& owner) : transfer{owner} {
        VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        owner.faults.check(vkCreateFence(owner.handle,&info,nullptr,&done),"Create texture upload fence");
    }
    ~PatchUpload() { vkDestroyFence(transfer.device.handle,done,nullptr); }
};

Materials::Materials(Device& owner) : device(owner) {}

void Materials::retirePatch(bool wait) {
    const auto result = wait ? vkWaitForFences(device.handle,1,&pending->done,VK_TRUE,UINT64_MAX)
                             : vkGetFenceStatus(device.handle,pending->done);
    if (!wait && result == VK_NOT_READY) return;
    device.faults.check(result,"Retire texture change");
    pending.reset();
}

void Materials::replace(std::span<const TexturePatch> patches) {
    if (patches.empty() || stream || !layerCount)
        throw std::invalid_argument("Texture replacement requires nonempty resident layers");
    size_t bytes = 0;
    uint32_t next = 0;
    for (const auto& patch : patches) {
        if (patch.layer < next || patch.layer >= layerCount || (patch.color.empty() && patch.surface.empty()))
            throw std::invalid_argument("Invalid, empty or unordered texture layer");
        next = patch.layer+1;
        const auto count = [&](std::span<const uint8_t> pixels, uint32_t side) {
            if (pixels.empty()) return;
            if (pixels.size() != size_t(side)*side*4 || pixels.size() > SIZE_MAX-bytes)
                throw std::invalid_argument("Texture replacement size mismatch");
            bytes += pixels.size();
        };
        count(patch.color,colorSide);
        count(patch.surface,surfaceSide);
    }

    // Finish validation and staging before the single submit. A failed
    // allocation, host copy or recording cannot expose a partial change.
    if (pending) retirePatch(true);
    auto upload = std::make_unique<PatchUpload>(device);
    auto& transfer = upload->transfer;
    transfer.init(bytes);
    transfer.beginUpload();
    size_t offset = 0;
    for (const auto& patch : patches) {
        const auto stage = [&](std::span<const uint8_t> pixels, Image& image, uint32_t side) {
            if (pixels.empty()) return;
            check(vmaCopyMemoryToAllocation(device.allocator,pixels.data(),transfer.staging.allocation,
                                             offset,pixels.size()),"Stage new material pixels");
            uploadRows(device,transfer.cmd,transfer.staging.handle,image.handle,patch.layer,
                       side,0,side,false,offset);
            offset += pixels.size();
        };
        stage(patch.color,color,colorSide);
        stage(patch.surface,surface,surfaceSide);
    }
    // All reads and uploads use the same queue. The image barriers in
    // uploadRows order both the old readers and the next frame's readers.
    // The fence protects staging lifetime. Nothing can throw between a
    // successful submit and publication of this change.
    transfer.submitUpload(upload->done);
    pending = std::move(upload);
}

void Materials::describe(const Geometry& geometry) {
    const auto limit = device.limits.maxImageDimension2D;
    if (geometry.baseColor.size > limit || geometry.surface.size > limit)
        throw std::invalid_argument("Material array exceeds device texture dimensions");
    const auto colorBytes = size_t(geometry.baseColor.size) * geometry.baseColor.size * 4;
    const auto surfaceBytes = size_t(geometry.surface.size) * geometry.surface.size * 4;
    if (!colorBytes || !surfaceBytes) throw std::invalid_argument("Missing texture array");
    const auto textures = geometry.baseColor.rgba.size() / colorBytes;
    if (textures > device.limits.maxImageArrayLayers)
        throw std::invalid_argument("Material layer count exceeds the device limit");
    const auto layers = uint32_t(textures);
    if (!layers || geometry.baseColor.rgba.size() != layers * colorBytes ||
        geometry.surface.rgba.size() != layers * surfaceBytes)
        throw std::invalid_argument("Material array size mismatch");

    if (layerCount && (layers!=layerCount || colorSide!=geometry.baseColor.size ||
                       surfaceSide!=geometry.surface.size || geometry.textures))
        throw std::invalid_argument("Prepared texture layout changed");
    layerCount = layers;
    colorSide = geometry.baseColor.size;
    surfaceSide = geometry.surface.size;
}

void Materials::collectLayers(bool wait) {
    for (auto& copy : loading) if (copy) {
        const auto status=wait ? vkWaitForFences(device.handle,1,&copy->done,VK_TRUE,UINT64_MAX)
                               : vkGetFenceStatus(device.handle,copy->done);
        if (!wait && status==VK_NOT_READY) continue;
        device.faults.check(status,"Finish speculative texture copy");
        copy.reset();
    }
}

uint64_t Materials::prepareLayers(const Geometry& geometry, uint64_t byteLimit) {
    if (geometry.textures || geometry.surface.size!=geometry.baseColor.size || set)
        throw std::invalid_argument("Only unpublished resident arrays can be prepared");
    describe(geometry);
    const uint64_t stride=uint64_t(colorSide)*colorSide*4;
    if (byteLimit<stride) throw std::length_error("Layer exceeds the frame transfer budget");
    collectLayers(false);
    if (uploaded==2ull*layerCount || (loading[0] && loading[1])) return 0;
    // Limit both submitted bytes and blit commands even for tiny layers.
    const uint64_t count=std::min<uint64_t>({byteLimit/stride,2ull*layerCount-uploaded,32});
    const auto bytes=count*stride;
    auto upload=std::make_unique<PatchUpload>(device);
    auto& transfer=upload->transfer;
    if (!uploaded) {
        transfer.createArray(color,colorSide,layerCount,VK_FORMAT_R8G8B8A8_SRGB);
        transfer.createArray(surface,surfaceSide,layerCount,VK_FORMAT_R8G8B8A8_UNORM);
    }
    transfer.init(size_t(bytes));
    transfer.beginUpload();
    for (uint64_t i=0;i<count;++i) {
        const auto index=uploaded+i;
        const auto layer=uint32_t(index%layerCount);
        const bool paint=index<layerCount;
        const auto input=paint ? geometry.baseColor.rgba : geometry.surface.rgba;
        const auto output=paint ? color.handle : surface.handle;
        const auto offset=i*stride;
        check(vmaCopyMemoryToAllocation(device.allocator,input.data()+layer*stride,transfer.staging.allocation,
                                       offset,stride),"Stage level texture batch");
        uploadRows(device,transfer.cmd,transfer.staging.handle,output,layer,colorSide,0,colorSide,true,offset);
    }
    transfer.submitUpload(upload->done);
    loading[loading[0] ? 1 : 0]=std::move(upload);
    uploaded+=count;
    return bytes;
}

void Materials::init(PipelineBatch& batch, const Geometry& geometry, bool atmosphere, bool clouds, bool sunMap,
                     std::shared_ptr<LightingMaps> reuse, VoxelLighting* voxels, bool liveEffects) {
    describe(geometry);
    collectLayers(true);
    const auto limit=device.limits.maxImageDimension2D;
    const auto layers=layerCount;
    const size_t colorBytes=size_t(colorSide)*colorSide*4;
    const size_t surfaceBytes=size_t(surfaceSide)*surfaceSide*4;
    Transfer transfer{device};
    if (!reuse && !geometry.environment) throw std::invalid_argument("Textured scenes require environment lighting");
    const bool panorama=!atmosphere || liveEffects;
    if (reuse && (&reuse->device!=&device || !reuse->brdf.view || (panorama && !reuse->sky.view)))
        throw std::invalid_argument("Incompatible environment maps");
    lighting=reuse ? reuse : std::make_shared<LightingMaps>(device);
    auto& sky=lighting->sky;
    auto& brdf=lighting->brdf;
    auto bytes = std::max(colorBytes,surfaceBytes);
    if (!reuse) bytes=std::max(bytes,sizeof(uint32_t)*(panorama ? Environment::cubeWords : Environment::brdfWords));
    if (geometry.textures) {
        const auto& source = *geometry.textures;
        if (source.encoding == TextureEncoding::BC7 && !device.bcTextures)
            throw std::invalid_argument("BC7 materials require Vulkan textureCompressionBC");
        if (source.colorSide > limit || source.surfaceSide > limit)
            throw std::invalid_argument("Streaming detail exceeds device texture dimensions");
        stream = std::make_unique<streaming::TextureQueue>(source,layers,geometry.baseColor.size,geometry.surface.size);
        if (stream->stats().pinned)
            bytes = std::max({bytes,size_t(stream->imageBytes(source.colorSide)),size_t(stream->imageBytes(source.surfaceSide))});
    }
    if (!reuse || !layersReady()) transfer.init(bytes);
    if (!reuse) {
        lighting->header=geometry.environment->header;
        if (panorama) transfer.uploadEnvironment(sky, geometry.environment->radiance, true);
        transfer.uploadEnvironment(brdf, geometry.environment->brdf, false);
    }
    environment=lighting->header;
    if (!uploaded) {
        transfer.upload(stream ? lowColor : color, geometry.baseColor, layers, VK_FORMAT_R8G8B8A8_SRGB);
        transfer.upload(stream ? lowSurface : surface, geometry.surface, layers, VK_FORMAT_R8G8B8A8_UNORM);
    } else {
        // A direct crossing can arrive before all speculative copies.
        // Only finish the missing layers. The prior fence has completed.
        for (auto index=uploaded;index<2ull*layers;++index) {
            const auto layer=uint32_t(index%layers);
            const bool paint=index<layers;
            const auto input=paint ? geometry.baseColor.rgba : geometry.surface.rgba;
            transfer.uploadLayer(paint ? color : surface,layer,colorSide,input.subspan(layer*colorBytes,colorBytes));
        }
    }
    if (stream) transfer.initializePool(color,surface,opacity,halfColor,halfSurface,*stream);
    // A traced camera without charts only needs the depth image for the
    // optional volume integration. Keep the pair or release both.
    if (sunMap || voxels) {
        // A 128-cell field needs far less detail than a camera shadow.
        // Keep the 4096-wide kernel for the raster visibility shaders.
        shadowSide = sunMap ? 4096u : 1024u;
        try {
            device.image(shadow, {shadowSide, shadowSide}, device.depthFormat,
                         VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_SAMPLE_COUNT_1_BIT);
        } catch (const AllocationLimitExceeded&) {
            if (sunMap) throw;
            voxels = nullptr;
        }
    }
    if (voxels) voxels->allocate(geometry);
    const bool volume = voxels && *voxels;
    if (!sunMap && !volume && shadow.handle) device.destroy(shadow);
    sunMap = sunMap || volume;

    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (sunMap) check(vkCreateSampler(device.handle, &info, nullptr, &depthSampler), "Create shadow sampler");
    info.minFilter = info.magFilter = VK_FILTER_LINEAR;
    info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    info.maxLod = VK_LOD_CLAMP_NONE;
    check(vkCreateSampler(device.handle, &info, nullptr, &skySampler), "Create environment sampler");
    info.addressModeU = info.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    info.anisotropyEnable = device.anisotropy;
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(device.gpu, &props);
    info.maxAnisotropy = std::min(8.f, props.limits.maxSamplerAnisotropy);
    check(vkCreateSampler(device.handle, &info, nullptr, &sampler), "Create material sampler");

    constexpr auto type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    physical->init(device,batch,skySampler,atmosphere,clouds);
    constexpr uint32_t count = 5;
    constexpr uint32_t total = Device::materialSamplers+1; // One SH storage buffer at binding 5.
    VkDescriptorSetLayoutBinding bindings[total+1]{};
    for (uint32_t i = 0; i < count; ++i)
        bindings[i] = {i, type, 1, VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo desc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    bindings[count] = {count,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,
                       VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    for (uint32_t i = count+1; i < total; ++i)
        bindings[i] = {i,type,1,VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    static_assert(total == 13);
    bindings[total] = {total,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,
                       VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    desc.bindingCount = total+uint32_t(volume);
    desc.pBindings = bindings;
    check(vkCreateDescriptorSetLayout(device.handle, &desc, nullptr, &layout), "Create material layout");
    const VkDescriptorPoolSize sizes[] = {{type,Device::materialSamplers},{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1+uint32_t(volume)}};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = 2;
    poolInfo.pPoolSizes = sizes;
    check(vkCreateDescriptorPool(device.handle, &poolInfo, nullptr, &pool), "Create material pool");
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &layout;
    check(vkAllocateDescriptorSets(device.handle, &alloc, &set), "Allocate material set");
    // Keep a valid descriptor in the unused binding. A traced view
    // has no depth map to transition, rasterize or preserve on resize.
    const VkDescriptorImageInfo depth{sunMap ? depthSampler : skySampler, sunMap ? shadow.view : brdf.view, sampled};
    const VkDescriptorImageInfo paint{sampler,color.view,sampled}, detail{sampler,surface.view,sampled};
    const VkDescriptorImageInfo images[] = {
        paint,detail,depth,{skySampler,brdf.view,sampled},
        stream ? VkDescriptorImageInfo{sampler,lowColor.view,sampled} : paint,
        stream ? VkDescriptorImageInfo{sampler,lowSurface.view,sampled} : detail,
        opacity.view ? VkDescriptorImageInfo{sampler,opacity.view,sampled} : paint,
        halfColor.view ? VkDescriptorImageInfo{sampler,halfColor.view,sampled} : paint,
        halfSurface.view ? VkDescriptorImageInfo{sampler,halfSurface.view,sampled} : detail
    };
    constexpr uint32_t slots[]={0,1,2,4,8,9,10,11,12};
    static_assert(std::size(slots)==std::size(images));
    VkWriteDescriptorSet writes[std::size(slots)+1]{};
    for (uint32_t i=0;i<std::size(slots);++i)
        writes[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,slots[i],0,1,type,&images[i],nullptr,nullptr};
    const VkDescriptorBufferInfo field{volume ? voxels->data() : VK_NULL_HANDLE,0,VK_WHOLE_SIZE};
    writes[std::size(slots)]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,total,0,1,
                              VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,nullptr,&field,nullptr};
    vkUpdateDescriptorSets(device.handle,uint32_t(std::size(slots))+uint32_t(volume),writes,0,nullptr);
    bindSky();
}

std::unique_ptr<Sky> Materials::prepareSky(PipelineBatch& batch, bool atmosphere, bool clouds) const {
    if (!atmosphere && (clouds || !lighting->sky.view))
        throw std::invalid_argument("Need an available panorama and no cloud layer");
    auto next=std::make_unique<Sky>();
    next->init(device,batch,skySampler,atmosphere,clouds);
    return next;
}

void Materials::installSky(std::unique_ptr<Sky> next) noexcept {
    physical.swap(next);
    bindSky();
}

void Materials::bindSky() const noexcept {
    constexpr auto type=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    const bool clouds=physical->shadow.view!=VK_NULL_HANDLE;
    const VkDescriptorImageInfo cube{skySampler,*physical ? physical->cube.view : lighting->sky.view,sampled};
    const VkDescriptorBufferInfo sh{physical->coefficients.handle,0,VK_WHOLE_SIZE};
    const VkDescriptorImageInfo fallback{skySampler,lighting->brdf.view,sampled};
    const VkDescriptorImageInfo cloud=clouds ? VkDescriptorImageInfo{skySampler,physical->shadow.view,sampled} : fallback;
    const auto dome=clouds ? physical->cloudView() : fallback;
    const VkWriteDescriptorSet writes[]={
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,3,0,1,type,&cube,nullptr,nullptr},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,5,0,1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,nullptr,&sh,nullptr},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,6,0,1,type,&cloud,nullptr,nullptr},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,7,0,1,type,&dome,nullptr,nullptr}
    };
    vkUpdateDescriptorSets(device.handle,uint32_t(std::size(writes)),writes,0,nullptr);
}

VkDeviceSize Materials::stagingBytes() const {
    const auto& input = stream->source();
    const auto paint = stream->imageBytes(input.colorSide), maps = stream->imageBytes(input.surfaceSide);
    return std::min<VkDeviceSize>(input.bytesPerFrame,stream->stats().halfSlots ? paint+maps : std::max(paint,maps));
}

void Materials::preload() {
    Transfer transfer{device};
    while (stream->stats().loading) {
        stream->waitForRead();
        if (stream->stats().failed) break;
        // A cancelled read can be followed by another background job.
        auto part = stream->stage();
        if (!part) continue;
        if (!transfer.pool) transfer.init(stagingBytes());
        do {
            check(vmaCopyMemoryToAllocation(device.allocator,part.bytes.data(),transfer.staging.allocation,
                                            0,part.bytes.size()),"Stage preloaded texture");
            transfer.beginUpload();
            upload(transfer.cmd,transfer.staging.handle,part);
            transfer.submitUpload();
            stream->submitted(part);
            part = stream->stage();
        } while (part);
        stream->select();
    }
    if (stream->stats().failed) throw std::runtime_error("Cannot preload texture. "+stream->stats().lastError);
}

void Materials::upload(VkCommandBuffer cmd, VkBuffer staging, const streaming::TextureQueue::Chunk& chunk) const {
    const auto& source = stream->source();
    const auto image = chunk.half ? (chunk.color ? halfColor.handle : halfSurface.handle)
                                  : (chunk.color ? color.handle : surface.handle);
    const auto side = (chunk.color ? source.colorSide : source.surfaceSide) >> unsigned(chunk.half);
    const auto first = chunk.bytes.size()-chunk.mapBytes;
    if (stream->compressed())
        uploadBlocks(device,cmd,staging,image,chunk.slot,side,chunk.offset,first,false);
    else uploadRows(device,cmd,staging,image,chunk.slot,side,chunk.row,chunk.rows,false);
    if (chunk.mapBytes) {
        const auto maps = chunk.half ? halfSurface.handle : surface.handle;
        const auto width = source.surfaceSide >> unsigned(chunk.half);
        if (stream->compressed())
            uploadBlocks(device,cmd,staging,maps,chunk.slot,width,0,chunk.mapBytes,false,first);
        else uploadRows(device,cmd,staging,maps,chunk.slot,width,0,uint32_t(chunk.mapBytes/(4*width)),false,first);
    }
    const auto& moves = chunk.moves;
    if (moves.restoreFrom != UINT32_MAX) {
        copyMips(device,cmd,halfColor.handle,color.handle,moves.restoreFrom,chunk.slot,source.colorSide/2,true);
        copyMips(device,cmd,halfSurface.handle,surface.handle,moves.restoreFrom,chunk.slot,source.surfaceSide/2,true);
    }
    if (moves.saveTo != UINT32_MAX) {
        copyMips(device,cmd,color.handle,halfColor.handle,moves.saveFrom,moves.saveTo,source.colorSide/2,false);
        copyMips(device,cmd,surface.handle,halfSurface.handle,moves.saveFrom,moves.saveTo,source.surfaceSide/2,false);
    }
}

void Materials::recordShadow(VkCommandBuffer cmd, VkBuffer vertices, VkBuffer indices,
                             std::span<const Draw> draws, VkPipelineLayout sceneLayout, VkDescriptorSet sceneData) {
    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageView = shadow.view;
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    depth.clearValue.depthStencil.depth = 1;
    VkRenderingInfo render{VK_STRUCTURE_TYPE_RENDERING_INFO};
    render.renderArea.extent = {shadowSide, shadowSide};
    render.layerCount = 1;
    render.pDepthAttachment = &depth;
    vkCmdBeginRendering(cmd, &render);
    VkViewport viewport{0, 0, float(shadowSide), float(shadowSide), 0, 1};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &render.renderArea);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shadowPipeline);
    const VkDescriptorSet sets[] = {set,sceneData};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sceneLayout, 0, 2, sets, 0, nullptr);
    constexpr VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &vertices, &offset);
    vkCmdBindIndexBuffer(cmd, indices, 0, VK_INDEX_TYPE_UINT32);
    bool masked = false;
    for (const auto& draw : draws) {
        if (draw.hidden || !draw.castShadow) continue;
        if (masked != draw.masked) {
            masked = draw.masked;
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, masked ? cutoutShadow : shadowPipeline);
        }
        if (masked) {
            // Same material word as the forward and G-buffer pipelines.
            constexpr auto stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
            vkCmdPushConstants(cmd,sceneLayout,stages,sizeof(glm::mat4)+sizeof(glm::vec4),
                               sizeof(draw.materialIndex),&draw.materialIndex);
        }
        vkCmdDrawIndexed(cmd, draw.mesh.indexCount, 1, draw.mesh.firstIndex, 0, draw.instanceSlot);
    }
    vkCmdEndRendering(cmd);
}

Materials::~Materials() {
    if (!device.handle) return;
    vkDestroyPipeline(device.handle, shadowPipeline, nullptr);
    vkDestroyPipeline(device.handle, cutoutShadow, nullptr);
    vkDestroyDescriptorPool(device.handle, pool, nullptr);
    vkDestroyDescriptorSetLayout(device.handle, layout, nullptr);
    vkDestroySampler(device.handle, sampler, nullptr);
    vkDestroySampler(device.handle, depthSampler, nullptr);
    vkDestroySampler(device.handle, skySampler, nullptr);
    device.destroy(color);
    device.destroy(surface);
    device.destroy(lowColor);
    device.destroy(lowSurface);
    device.destroy(halfColor);
    device.destroy(halfSurface);
    device.destroy(opacity);
    device.destroy(shadow);
}
} // namespace cosmic::vk
