#include "Materials.hpp"
#include "GeometryUpload.hpp"
#include "NativeTextures.hpp"
#include "TextureCopyPlan.hpp"
#include "PipelineBatch.hpp"
#include "VoxelLighting.hpp"
#include <Assets/TextureMips.hpp>
#include <Assets/BlockLayout.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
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
    // A speculative upload may be the first write to this image. Give
    // every mip its initial layout before the final batch blits the chain.
    VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,(initialize || finish) ? levels : 1,layer,1};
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

// Both prefetch and live edits can start and end inside an atlas row.
// At most three regions cover a partial row, complete rows and a tail.
void copyNativeCells(VkCommandBuffer cmd,VkBuffer staging,VkImage image,VkDeviceSize from,
                     uint32_t page,uint32_t start,uint32_t count) {
    constexpr auto side=NativeTexturePlan::side;
    VkBufferImageCopy regions[3]{};
    uint32_t n=0;
    while (count) {
        const auto x=start%side;
        const auto width=std::min(count,side-x);
        const auto height=width==side ? count/side : 1u;
        auto& copy=regions[n++];
        copy.bufferOffset=from;
        copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,page,1};
        copy.imageOffset={int32_t(x),int32_t(start/side),0};
        copy.imageExtent={width,height,1};
        count-=width*height;
        start+=width*height;
        from+=4ull*width*height;
    }
    vkCmdCopyBufferToImage(cmd,staging,image,copyDest,n,regions);
}

// Native mip levels live in a linear sequence of RGBA8 cells. A chain
// may share the first and last row with unrelated images, including a
// second chain patched in the same submission. Copy only its own cells.
void uploadNativeRange(const Device& device,VkCommandBuffer cmd,VkBuffer staging,VkImage image,
                       VkDeviceSize from,uint64_t first,size_t bytes) {
    constexpr auto cells=NativeTexturePlan::pageTexels;
    constexpr auto read=VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    uint64_t remaining=bytes/4;
    while (remaining) {
        const auto page=uint32_t(first/cells);
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,1,page,1};
        barrier(cmd,image,range,sampled,readers(device)|transferStage,read|copyWrite,
                copyDest,transferStage,copyWrite);
        const auto count=uint32_t(std::min(remaining,cells-first%cells));
        copyNativeCells(cmd,staging,image,from,page,uint32_t(first%cells),count);
        remaining-=count;
        first+=count;
        from+=4ull*count;
        barrier(cmd,image,range,copyDest,transferStage,copyWrite,sampled,readers(device),read);
    }
}

void updateNativeDirectory(VkCommandBuffer cmd,VkBuffer table,
                           std::span<const glm::uvec4> prior,std::span<const glm::uvec4> rows,uint32_t layers) {
    constexpr auto count=NativeTexturePlan::layerRows;
    constexpr VkDeviceSize bytes=count*sizeof(glm::uvec4);
    // Every affected layer fits in a single vkCmdUpdateBuffer. It
    // captures the small factor table with the command buffer itself.
    const auto sync=[&](bool before) {
        VkBufferMemoryBarrier2 b{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
        b.buffer=table;
        b.size=VK_WHOLE_SIZE;
        b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        b.srcStageMask=VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        b.srcAccessMask=VK_ACCESS_2_SHADER_STORAGE_READ_BIT|copyWrite;
        b.dstStageMask=transferStage;
        b.dstAccessMask=copyWrite;
        if (!before) {
            std::swap(b.srcStageMask,b.dstStageMask);
            std::swap(b.srcAccessMask,b.dstAccessMask);
        }
        VkDependencyInfo info{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        info.bufferMemoryBarrierCount=1;
        info.pBufferMemoryBarriers=&b;
        vkCmdPipelineBarrier2(cmd,&info);
    };
    bool active=false;
    for (uint32_t i=0;i<layers;++i) {
        const auto start=size_t(i)*count;
        if (std::memcmp(prior.data()+start,rows.data()+start,bytes)==0) continue;
        if (!active) sync(true);
        active=true;
        vkCmdUpdateBuffer(cmd,table,i*bytes,bytes,rows.data()+start);
    }
    if (active) sync(false);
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

// A plain image subresource is not sampled until publication. Its first
// and last ranges perform the only layout transitions, even across frames.
void queueImage(GeometryUpload& batch,Device& device,VkImage image,uint32_t level,uint32_t layer,
                uint32_t width,uint32_t height,uint32_t texel,GeometryUpload::Source source) {
    const auto stride=width*texel;
    const auto bytes=uint64_t(stride)*height;
    batch.copy(bytes,std::max(4u,texel),stride,std::move(source),
               [=,&device](VkCommandBuffer cmd,VkBuffer staging,uint64_t offset,uint64_t first,uint64_t size) {
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,level,1,layer,1};
        if (!first) barrier(cmd,image,range,VK_IMAGE_LAYOUT_UNDEFINED,0,0,copyDest,transferStage,copyWrite);
        VkBufferImageCopy copy{};
        copy.bufferOffset=offset;
        copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,level,layer,1};
        copy.imageOffset.y=int32_t(first/stride);
        copy.imageExtent={width,uint32_t(size/stride),1};
        vkCmdCopyBufferToImage(cmd,staging,image,copyDest,1,&copy);
        if (first+size==bytes)
            barrier(cmd,image,range,copyDest,transferStage,copyWrite,sampled,readers(device),
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    });
}

// Read a pinned pair only when its first row enters the transfer queue.
// The last slice releases the pair before the following slot is loaded.
void queuePinned(GeometryUpload& batch,Device& device,const streaming::TextureQueue& stream,
                 uint32_t slot,VkImage paint,VkImage maps,VkImage opacity) {
    struct Pair { std::vector<uint8_t> color,surface; };
    const auto pair=std::make_shared<Pair>();
    const auto& desc=stream.source();
    const auto add=[&](VkImage image,uint32_t side,bool color) {
        auto source=[pair,&stream,slot,color](const Geometry&) -> GeometryUpload::Bytes {
            if (pair->color.empty()) {
                pair->color.resize(size_t(stream.imageBytes(stream.source().colorSide)));
                pair->surface.resize(size_t(stream.imageBytes(stream.source().surfaceSide)));
                stream.readPinned(slot,pair->color,pair->surface);
            }
            return std::as_bytes(std::span(color ? pair->color : pair->surface));
        };
        if (stream.compressed()) {
            batch.copy(stream.imageBytes(side),16,16,std::move(source),
                [&device,image,side,slot](VkCommandBuffer cmd,VkBuffer staging,uint64_t offset,uint64_t first,uint64_t bytes) {
                    uploadBlocks(device,cmd,staging,image,slot,side,first,bytes,false,offset);
                },
                [side](uint64_t cursor,uint64_t budget) -> uint64_t {
                    auto width=side;
                    for (auto offset=cursor;width && offset>=bc7::levelBytes(width);width>>=1)
                        offset-=bc7::levelBytes(width);
                    if (!width || budget<bc7::blocks(width)*16) return 0;
                    return bc7::plan(side,cursor,budget).bytes;
                });
        } else {
            const auto stride=side*4;
            batch.copy(stream.imageBytes(side),4,stride,std::move(source),
                [&device,image,slot,side,stride](VkCommandBuffer cmd,VkBuffer staging,uint64_t offset,uint64_t first,uint64_t bytes) {
                    uploadRows(device,cmd,staging,image,slot,side,uint32_t(first/stride),uint32_t(bytes/stride),!first,offset);
                });
        }
    };
    add(paint,desc.colorSide,true);
    add(maps,desc.surfaceSide,false);
    if (opacity) {
        queueImage(batch,device,opacity,0,slot,desc.colorSide,desc.colorSide,1,
            [&stream,slot,alpha=std::vector<uint8_t>()](const Geometry&) mutable -> GeometryUpload::Bytes {
                if (alpha.empty()) {
                    const auto width=stream.source().colorSide;
                    alpha.resize(size_t(width)*width);
                    stream.readCoverage(slot,alpha);
                }
                return std::as_bytes(std::span(alpha));
            });
    }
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

    // The transfer window is independent of the source resolution.
    static constexpr size_t skyWindow=16u<<20;
    static size_t skyBytes(const Environment& source) {
        return std::max(source.brdf.size()*4,std::min(skyWindow,source.radiance.size()*4));
    }

    void uploadEnvironment(Image& out,std::span<const uint32_t> words,const Environment::Header* cube,
                           GeometryUpload* queued=nullptr) {
        const auto side = cube ? cube->faceSize : Environment::brdfSide;
        const auto layers = cube ? 6u : 1u;
        const auto levels = cube ? cube->mipCount : 1u;
        const uint32_t texel = cube ? 4u*cube->wordsPerPixel() : 8u;
        const auto format = texel==16 ? VK_FORMAT_R32G32B32A32_SFLOAT : VK_FORMAT_R16G16B16A16_SFLOAT;
        if (cube && (words.size()!=cube->radianceWords() || side>device.limits.maxImageDimensionCube))
            throw std::invalid_argument("Invalid or oversized lighting cube");

        VkFormatProperties features{};
        vkGetPhysicalDeviceFormatProperties(device.gpu, format, &features);
        if (!(features.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT))
            throw std::runtime_error("Need linear texture filtering for HDR lighting");
        create(out, side, cube ? side : Environment::brdfHeight, levels, layers, format, cube ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D);
        std::array<VkBufferImageCopy, Environment::maxLevels> copies{};
        VkDeviceSize offset = 0;
        for (uint32_t mip = 0; mip < levels; ++mip) {
            const uint32_t width = side >> mip;
            copies[mip].bufferOffset = offset;
            copies[mip].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, layers};
            const uint32_t height = cube ? width : Environment::brdfHeight;
            copies[mip].imageExtent = {width,height,1};
            offset += VkDeviceSize(width) * height * layers * texel;
        }
        if (offset != words.size_bytes()) throw std::invalid_argument("Invalid lighting image size");
        if (queued || offset>skyWindow) {
            for (uint32_t mip=0;mip<levels;++mip) {
                const auto shape=copies[mip].imageExtent;
                const uint32_t stride=shape.width*texel;
                const size_t size=size_t(stride)*shape.height;
                for (uint32_t layer=0;layer<layers;++layer) {
                    const auto first=copies[mip].bufferOffset+layer*size;
                    const auto data=std::as_bytes(words).subspan(size_t(first),size);
                    if (queued) {
                        queueImage(*queued,device,out.handle,mip,layer,shape.width,shape.height,texel,GeometryUpload::keep(data));
                        continue;
                    }
                    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,mip,1,layer,1};
                    for (uint32_t row=0;row<shape.height;) {
                        const auto rows=std::min(uint32_t(skyWindow/stride),shape.height-row);
                        check(vmaCopyMemoryToAllocation(device.allocator,data.data()+size_t(row)*stride,staging.allocation,
                                                        0,VkDeviceSize(rows)*stride),"Stage sky rows");
                        beginUpload();
                        if (!row) barrier(cmd,out.handle,range,VK_IMAGE_LAYOUT_UNDEFINED,0,0,copyDest,transferStage,copyWrite);
                        VkBufferImageCopy copy{};
                        copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,mip,layer,1};
                        copy.imageOffset.y=int32_t(row);
                        copy.imageExtent={shape.width,rows,1};
                        vkCmdCopyBufferToImage(cmd,staging.handle,out.handle,copyDest,1,&copy);
                        row+=rows;
                        if (row==shape.height)
                            barrier(cmd,out.handle,range,copyDest,transferStage,copyWrite,sampled,readers(device),
                                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
                        submitUpload();
                    }
                }

            }
            return;
        }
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

    void initializeUnused(Image& out,uint32_t side,const WorkingLayers& layout) {
        if (layout.capacity()==layout.uploadCount()) return;
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,uint32_t(std::bit_width(side)),
                                            layout.uploadCount(),layout.capacity()-layout.uploadCount()};
        barrier(cmd,out.handle,range,VK_IMAGE_LAYOUT_UNDEFINED,0,0,sampled,readers(device),
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }

    void upload(Image& out, TextureArray input, uint32_t layers, VkFormat format,
                const WorkingLayers* layout=nullptr) {
        const auto side=input.size;
        createArray(out,side,layout ? layout->capacity() : layers,format);
        if (layout && layout->capacity()!=layers) {
            beginUpload();
            initializeUnused(out,side,*layout);
            submitUpload();
        }
        const size_t bytes = size_t(side)*side*4;
        for (uint32_t layer = 0; layer < layers; ++layer) {
            const auto source=layout ? layout->owner(layer) : layer;
            uploadLayer(out,layer,side,input.rgba.subspan(bytes*source,bytes));
        }
    }

    void uploadLayer(Image& out, uint32_t slot, uint32_t side, std::span<const uint8_t> pixels,
                     bool compressed = false, uint32_t row=0) {
        check(vmaCopyMemoryToAllocation(device.allocator,pixels.data(),staging.allocation,0,pixels.size()),
              "Stage material pixels");
        beginUpload();
        if (compressed) uploadBlocks(device,cmd,staging.handle,out.handle,slot,side,0,pixels.size(),true);
        else uploadRows(device,cmd,staging.handle,out.handle,slot,side,row,side-row,row==0);
        submitUpload();
    }

    void createPool(Image& out, uint32_t side, VkFormat format, uint32_t slots, uint32_t pinned, bool moves,GeometryUpload* queued) {
        const auto levels = uint32_t(std::bit_width(side));
        create(out,side,side,levels,slots,format,VK_IMAGE_VIEW_TYPE_2D_ARRAY,moves);
        if (pinned == slots) return;
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,levels,pinned,slots-pinned};
        auto initialize=[image=out.handle,range,stages=readers(device)](VkCommandBuffer commands) {
            barrier(commands,image,range,VK_IMAGE_LAYOUT_UNDEFINED,0,0,sampled,stages,
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        };
        if (queued) queued->setup(initialize);
        else {
            beginUpload();
            initialize(cmd);
            submitUpload();
        }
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
                        const streaming::TextureQueue& stream,GeometryUpload* queued) {
        const auto& desc = stream.source();
        const auto& stats = stream.stats();
        const bool bc = stream.compressed();
        const auto colorFormat = bc ? VK_FORMAT_BC7_SRGB_BLOCK : VK_FORMAT_R8G8B8A8_SRGB;
        const auto mapFormat = bc ? VK_FORMAT_BC7_UNORM_BLOCK : VK_FORMAT_R8G8B8A8_UNORM;
        const auto firstFree=queued && bc ? 0u : stats.pinned;
        createPool(paint,desc.colorSide,colorFormat,stats.slots,firstFree,stats.halfSlots!=0,queued);
        createPool(maps,desc.surfaceSide,mapFormat,stats.slots,firstFree,stats.halfSlots!=0,queued);
        if (stats.halfSlots) {
            createPool(halfPaint,desc.colorSide/2,colorFormat,stats.halfSlots,0,true,queued);
            createPool(halfMaps,desc.surfaceSide/2,mapFormat,stats.halfSlots,0,true,queued);
        }
        if (!stats.pinned) return;
        if (bc) create(opacity,desc.colorSide,desc.colorSide,1,stats.pinned,VK_FORMAT_R8_UNORM,VK_IMAGE_VIEW_TYPE_2D_ARRAY);
        if (queued) {
            for (unsigned slot=0;slot<stats.pinned;++slot)
                queuePinned(*queued,device,stream,slot,paint.handle,maps.handle,opacity.handle);
            return;
        }
        std::vector<uint8_t> color(size_t(stream.imageBytes(desc.colorSide)));
        std::vector<uint8_t> surface(size_t(stream.imageBytes(desc.surfaceSide)));
        std::vector<uint8_t> alpha;
        if (bc) alpha.resize(size_t(desc.colorSide)*desc.colorSide);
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

const Buffer* Materials::pendingPatch() const noexcept {
    return pending ? &pending->transfer.staging : nullptr;
}

void Materials::retirePatch(bool wait) {
    const auto result = wait ? vkWaitForFences(device.handle,1,&pending->done,VK_TRUE,UINT64_MAX)
                             : vkGetFenceStatus(device.handle,pending->done);
    if (!wait && result == VK_NOT_READY) return;
    device.faults.check(result,"Retire texture change");
    pending.reset();
}

bool Materials::combineTransmission(uint32_t layer,bool dualSource) const noexcept {
    return NativeTexturePlan::combineTransmission(nativeRows,layer,dualSource);
}

void Materials::replace(std::span<const TexturePatch> patches) {
    if (patches.empty() || stream || !layerCount)
        throw std::invalid_argument("Texture replacement requires nonempty resident layers");
    size_t bytes = 0;
    const auto& edit=patches.front().native;
    auto nextLayout=working;
    std::optional<NativeTexturePlan> plan;
    std::unique_ptr<Materials> replacement;
    std::vector<glm::uvec4> rows;
    constexpr auto rowCount=NativeTexturePlan::layerRows;
    if (edit) {
        if (nativeRows.empty() || !edit->source || (edit->rebuild && !edit->images.empty()))
            throw std::invalid_argument("Invalid native texture change");
        const auto& source=*edit->source;
        // A compound map stores a program address in the socket. Check all
        // images (including extra operands) against the compiled shader.
        // A fresh directory can switch either way if both reads exist.
        if (!(device.attributeFlags&(1u<<22)) &&
            std::ranges::any_of(source.images,&NativeTextures::Image::wide))
            throw std::invalid_argument("Native patch requires a wide image shader");
        if (floatTextureFeatures(source)&~device.additionalMaterialFeatures)
            throw std::invalid_argument("Native patch requires a floating texture shader");
        std::vector<uint8_t> referenced(source.images.size());
        plan.emplace(source,layerCount,device.limits.maxImageArrayLayers,device.maxStorageRange);
        if (plan->poseTransforms!=poseTransforms)
            throw std::invalid_argument("Native patch changes the controller UV layout");
        rows=std::move(plan->directory);
        if (!edit->rebuild && (rows.size()!=nativeRows.size() ||
            !std::equal(rows.begin()+rowCount*layerCount,rows.end(),nativeRows.begin()+rowCount*layerCount)))
            throw std::invalid_argument("New image dimensions require new native texture pages");
        for (size_t i=0;i<layerCount;++i) {
            const auto* a=nativeRows.data()+i*rowCount;
            const auto* b=rows.data()+i*rowCount;
            const auto& layer=source.layers[i];
            // Raw streams beyond UV0/1 use the triangle indices supplied
            // by the pulling vertex shader, even on a short UV palette.
            if (!device.pullRasterUVs && (device.attributeFlags&32u) &&
                std::ranges::any_of(layer.expressions.steps,[](const TextureStep& step) {
                    return step.direct() && step.vertexStream()>=2;
                }))
                throw std::invalid_argument("Native patch requires raw vertex stream access");
            if ((layer.active && ((layer.factors.physical.shaderLayers(layer.motion.active)<<15)&~device.nativeMaps)) ||
                (programFeatures(layer.expressions)&~device.additionalMaterialFeatures)!=0 ||
                (a[3].z&~24u)!=b[3].z || a[6].z!=b[6].z || a[7]!=b[7] ||
                a[NativeTexturePlan::mediumRow].z!=b[NativeTexturePlan::mediumRow].z)
                throw std::invalid_argument("Native patch changes the selected material pipeline");
            // A simultaneous update to a different layer must not clear
            // an explicit resident color or surface override on this one.
            rows[i*rowCount+3].z|=a[3].z&24u;
            for (size_t k=0;k<materialMapCount;++k) {
                const auto lane=NativeTexturePlan::mapLane(k);
                const auto oldId=a[lane/4][int(lane%4)],newId=b[lane/4][int(lane%4)];
                if (bool(oldId)!=bool(newId) || (oldId>>31)!=(newId>>31) || (!edit->rebuild && oldId!=newId))
                    throw std::invalid_argument("Native image bindings changed during texture update");
                if (!newId) continue;
                // Two images may have identical mip addresses in separate
                // sRGB and linear arrays. A channel selector can change
                // which of those arrays the shader will sample.
                if (!edit->rebuild && k>=baseMapCount) {
                    const auto channel=k-baseMapCount;
                    TextureSampler prior;
                    prior.bits=a[NativeTexturePlan::opticalBase+3+channel/4][int(channel%4)];
                    const auto current=layer.factors.physical.samplers[channel];
                    if (colorMap(MaterialMap(k),layer.specular,prior.channel())!=
                        colorMap(MaterialMap(k),layer.specular,current.channel()))
                        throw std::invalid_argument("New image color space requires new native texture pages");
                }
                referenced[layer.images[k]-1]=1;
            }

            // The low five bits hold scalar constants. Higher bits
            // reference the independent angle program if one is active.
            if (bool(a[3].w>>5)!=bool(b[3].w>>5) || (!edit->rebuild && (a[3].w>>5)!=(b[3].w>>5)))
                throw std::invalid_argument("Native angle binding changed during texture update");
            for (const auto id:source.layers[i].expressionImages) referenced[id-1]=1;
        }
        uint32_t first=0;
        for (const auto& map:edit->images) {
            if (map.index<first || map.index>=source.images.size() || !referenced[map.index] ||
                map.pixels.size()!=source.images[map.index].mipBytes() || map.pixels.size()>SIZE_MAX-bytes)
                throw std::invalid_argument("Invalid or duplicate native mip chain");
            first=map.index+1;
            if (nativeUsage==NativeUsage::DirectoryOnly) continue;
            const auto& input=source.images[map.index];
            const unsigned bank=input.srgb && !input.wide ? 1u : 0u;
            const auto cell=uint64_t(rows[plan->offsets[map.index+1]].z)*input.cells();
            const auto capacity=uint64_t(nativePages[bank])*NativeTexturePlan::pageTexels;
            if (cell>=capacity || map.pixels.size()/4>capacity-cell)
                throw std::invalid_argument("Native mip chain exceeds the destination image");
            bytes+=map.pixels.size();
        }
    } else rows=nativeRows;
    uint32_t next = 0;
    for (const auto& patch : patches) {
        if (patch.layer < next || patch.layer >= layerCount || patch.native!=edit ||
            (patch.color.empty() && patch.surface.empty() && !edit))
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
        if (!rows.empty()) {
            auto& flags=rows[patch.layer*rowCount+3].z;
            if (flags&1u) nextLayout.overridePixels(patch.layer,!edit);
            if (edit) flags&=~24u;
            else if (flags) flags|=(patch.color.empty() ? 0u : 8u)|(patch.surface.empty() ? 0u : 16u);
        }
    }

    // Finish validation and staging before the single submit. A failed
    // allocation, host copy or recording cannot expose a partial change.
    if (pending) retirePatch(true);
    if (edit && edit->rebuild) {
        // Charge allocations before touching a live pixel. Completion
        // fences on the graphics queue also retire old descriptor readers.
        replacement=std::make_unique<Materials>(device);
        replacement->layerCount=layerCount;
        replacement->nativeUsage=nativeUsage;
        Geometry incoming{};
        incoming.nativeTextures=edit->source;
        replacement->uploadNative(incoming,nullptr);
    }
    auto upload = std::make_unique<PatchUpload>(device);
    auto& transfer = upload->transfer;
    transfer.init(std::max<size_t>(4,bytes));
    transfer.beginUpload();
    size_t offset = 0;
    for (const auto& patch : patches) {
        const auto slot=nextLayout.slot(patch.layer);
        if (slot==WorkingLayers::absent) continue;
        const auto stage = [&](std::span<const uint8_t> pixels, Image& image, uint32_t side) {
            if (pixels.empty()) return;
            check(vmaCopyMemoryToAllocation(device.allocator,pixels.data(),transfer.staging.allocation,
                                             offset,pixels.size()),"Stage new material pixels");
            uploadRows(device,transfer.cmd,transfer.staging.handle,image.handle,slot,
                       side,0,side,false,offset);
            offset += pixels.size();
        };
        stage(patch.color,color,colorSide);
        stage(patch.surface,surface,surfaceSide);
    }
    if (edit && !replacement && nativeUsage==NativeUsage::Sampled) for (const auto& map:edit->images) {
        const auto& input=edit->source->images[map.index];
        const auto cell=uint64_t(rows[plan->offsets[map.index+1]].z)*input.cells();
        auto& target=nativeImages[input.srgb && !input.wide ? 1 : 0];
        check(vmaCopyMemoryToAllocation(device.allocator,map.pixels.data(),transfer.staging.allocation,
                                      offset,map.pixels.size()),"Stage new native texture");
        uploadNativeRange(device,transfer.cmd,transfer.staging.handle,target.handle,offset,cell,map.pixels.size());
        offset+=map.pixels.size();
    }
    if (!rows.empty()) {
        const auto& target=replacement ? *replacement : *this;
        updateNativeDirectory(transfer.cmd,target.nativeDirectory.handle,target.nativeRows,rows,layerCount);
    }
    // All reads and uploads use the same queue. The image barriers in
    // uploadRows order both the old readers and the next frame's readers.
    // The fence protects staging lifetime. Nothing can throw between a
    // successful submit and publication of this change.
    transfer.submitUpload(upload->done);
    pending = std::move(upload);
    working=std::move(nextLayout);
    nativeRows.swap(rows);
    if (replacement) {
        std::swap(nativeImages,replacement->nativeImages);
        std::swap(nativePages,replacement->nativePages);
        std::swap(nativeDirectory,replacement->nativeDirectory);
        bindNative();
    }
}

void Materials::describe(const Geometry& geometry) {
    const auto limit = device.limits.maxImageDimension2D;
    if (geometry.baseColor.size > limit || geometry.surface.size > limit || geometry.lighting.size > limit)
        throw std::invalid_argument("Material array exceeds device texture dimensions");
    const auto colorBytes = size_t(geometry.baseColor.size) * geometry.baseColor.size * 4;
    const auto surfaceBytes = size_t(geometry.surface.size) * geometry.surface.size * 4;
    if (!colorBytes || !surfaceBytes) throw std::invalid_argument("Missing texture array");
    const auto textures = geometry.baseColor.rgba.size() / colorBytes;
    if (textures > UINT32_MAX) throw std::invalid_argument("Material layer index overflow");
    const auto layers = uint32_t(textures);
    const auto extraSide=geometry.lighting.rgba.empty() ? 0u : geometry.lighting.size;
    const auto extraBytes=size_t(extraSide)*extraSide*4;
    const auto lightingLayers=extraBytes ? geometry.lighting.rgba.size()/extraBytes : 0;
    if (lightingLayers>2ull*layers || lightingLayers>device.limits.maxImageArrayLayers ||
        geometry.lighting.rgba.size()!=lightingLayers*extraBytes)
        throw std::invalid_argument("Invalid emission, occlusion or specular texture array");
    if (!layers || geometry.baseColor.rgba.size() != layers * colorBytes ||
        geometry.surface.rgba.size() != layers * surfaceBytes)
        throw std::invalid_argument("Material array size mismatch");

    if (layerCount && (layers!=layerCount || colorSide!=geometry.baseColor.size ||
                       surfaceSide!=geometry.surface.size || lightingCount!=lightingLayers ||
                       lightingSide!=extraSide || streamingTails!=bool(geometry.textures)))
        throw std::invalid_argument("Prepared texture layout changed");
    if (!layerCount) working=WorkingLayers(layers,device.limits.maxImageArrayLayers,
                                           geometry.nativeTextures.get(),bool(geometry.textures),
                                           geometry.textures && geometry.textures->compactNative);
    layerCount = layers;
    lightingCount=uint32_t(lightingLayers);
    lightingSide=extraSide;
    streamingTails=bool(geometry.textures);
    colorSide = geometry.baseColor.size;
    surfaceSide = geometry.surface.size;
}

namespace {
// Sparse pages keep colors and tangents independent. Additional UVs
// are interleaved by vertex, two coordinate sets per row. Their stride
// can differ between meshes and their directory is omitted when unused.
constexpr uint32_t colorPage=32;
struct AttributeLayout {
    uint64_t colors{},tangents{},uv{},wide{},firstData{1},rows{};

    explicit AttributeLayout(const Geometry& mesh) {
        const auto count=mesh.vertices.size();
        if (count>UINT32_MAX) throw std::invalid_argument("Excessive vertex count");
        const auto pages=[&](auto ranges, auto source) {
            if (source.empty() && ranges.empty()) return uint64_t(0);
            const auto directory=firstData;
            firstData+=(count+4*colorPage-1)/(4*colorPage);
            uint64_t nextPage{},used{},end{};
            for (const auto& range:ranges) {
                if (!range.count || range.firstVertex<end || uint64_t(range.firstVertex)+range.count>count)
                    throw std::invalid_argument("Invalid vertex attribute range");
                end=uint64_t(range.firstVertex)+range.count;
                const auto start=std::max<uint64_t>(nextPage,range.firstVertex/colorPage);
                nextPage=(end+colorPage-1)/colorPage;
                rows+=(nextPage-start)*colorPage;
                used+=range.count;
            }
            if (used!=source.size()) throw std::invalid_argument("Vertex attribute range and payload mismatch");
            return directory;
        };
        colors=pages(mesh.vertexColorRanges,mesh.vertexColors);
        tangents=pages(mesh.tangentRanges,mesh.vertexTangents);
        if (!mesh.uvRanges.empty() || !mesh.additionalUV.empty()) {
            uv=firstData;
            firstData+=(count+3)/4;
            wide=firstData;
            uint64_t end{},used{};
            for (const auto& range:mesh.uvRanges) {
                if (!range.count || range.firstVertex<end || uint64_t(range.firstVertex)+range.count>count ||
                    !range.stride || range.stride>maxVertexTextureCoordinates-2)
                    throw std::invalid_argument("Invalid extra UV range");
                end=uint64_t(range.firstVertex)+range.count;
                used+=uint64_t(range.count)*range.stride;
                const auto pairs=(range.stride+1)/2;
                rows+=uint64_t(range.count)*pairs;
                if (pairs>=15) ++firstData;
            }
            if (used!=mesh.additionalUV.size())
                throw std::invalid_argument("Extra UV range and payload mismatch");
        }
        if (rows) rows+=firstData;
    }
};
} // namespace

uint64_t Materials::vertexColorBytes(const Geometry& geometry) {
    return AttributeLayout(geometry).rows*sizeof(glm::uvec4);
}

void Materials::uploadVertexColors(const Geometry& geometry,GeometryUpload* staging) {
    static_assert(sizeof(glm::uvec4)==sizeof(glm::vec4));
    const AttributeLayout attributes(geometry);
    const auto size=attributes.rows*sizeof(glm::uvec4);
    const auto bytes=std::max<uint64_t>(size,sizeof(glm::uvec4));
    if (bytes>device.maxStorageRange || attributes.rows>UINT32_MAX/16)
        throw std::invalid_argument("Vertex attributes exceed device storage range");
    for (const auto& tint:geometry.vertexColors)
        for (int c=0;c<4;++c)
            if (!std::isfinite(tint[c]) || tint[c]<0 || tint[c]>1)
                throw std::invalid_argument("Invalid vertex color");
    for (const auto& tangent:geometry.vertexTangents)
        if (tangent!=glm::vec4(0) && (!std::isfinite(glm::dot(tangent,tangent)) || std::abs(tangent.w)!=1))
            throw std::invalid_argument("Invalid vertex tangent");
    for (const auto& uv:geometry.additionalUV)
        if (!std::isfinite(uv.x) || !std::isfinite(uv.y))
            throw std::invalid_argument("Invalid texture coordinates");

    std::vector<glm::uvec4> packed;
    if (staging && size) packed.resize(size_t(size/sizeof(glm::uvec4)));
    else device.buffer(vertexColors,bytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                       (geometry.deformation && size ? VK_BUFFER_USAGE_TRANSFER_DST_BIT : 0));
    auto* directory=packed.empty() ? static_cast<glm::uvec4*>(vertexColors.mapped) : packed.data();
    uint32_t cursor=uint32_t(attributes.firstData);
    std::fill_n(directory,cursor,glm::uvec4(0));
    const auto vertices=uint32_t(geometry.vertices.size());
    directory[0]={attributes.colors ? uint32_t((uint64_t(vertices)+127)/128) : 0u,
                  uint32_t(attributes.tangents),uint32_t(attributes.uv),vertices};
    const auto append=[&](uint64_t start,auto ranges,const glm::vec4* source,glm::uvec4 fallback) {
        for (auto range:ranges) {
            while (range.count) {
                const auto page=range.firstVertex/colorPage, offset=range.firstVertex%colorPage;
                const auto span=std::min(range.count,colorPage-offset);
                auto& base=directory[start+page/4][page%4];
                if (!base) {
                    base=cursor;
                    cursor+=colorPage;
                    if (span!=colorPage) std::fill_n(directory+base,colorPage,fallback);
                }
                std::memcpy(directory+base+offset,source,span*sizeof(*source));
                range.firstVertex+=span;
                range.count-=span;
                source+=span;
            }
        }
    };
    append(attributes.colors,geometry.vertexColorRanges,geometry.vertexColors.data(),
           glm::uvec4(std::bit_cast<uint32_t>(1.f)));
    append(attributes.tangents,geometry.tangentRanges,geometry.vertexTangents.data(),glm::uvec4(0));
    // Each sorted range occupies consecutive data rows, even when its
    // endpoints share a sparse page with another range. CPU deformations
    // use these same addresses while the shader reads the directory.
    const auto addresses=[&](uint64_t start,auto ranges,auto& output) {
        output.reserve(ranges.size());
        for (const auto& range:ranges) {
            const auto page=range.firstVertex/colorPage;
            const auto base=directory[start+page/4][page%4];
            output.push_back(base+range.firstVertex%colorPage);
        }
    };
    if (geometry.deformation) {
        addresses(attributes.tangents,geometry.tangentRanges,tangentStarts);
        addresses(attributes.colors,geometry.vertexColorRanges,colorStarts);
        uvStarts.reserve(geometry.uvRanges.size());
    }
    const auto* coordinates=geometry.additionalUV.data();
    auto wide=uint32_t(attributes.wide);
    for (const auto& range:geometry.uvRanges) {
        const auto rows=(range.stride+1)/2;
        // The low nibble previously stored up to eleven pairs. Fifteen
        // selects one shared descriptor for the whole range. The headers
        // live before the payload, so morphs crossing adjacent ranges
        // can still update all their vertex rows in one contiguous copy.
        uint32_t descriptor{};
        if (rows>=15) {
            descriptor=(wide<<4)|15u;
            directory[wide++]={cursor,range.firstVertex,rows,0u};
        }
        if (geometry.deformation) uvStarts.push_back(cursor);
        for (uint32_t i=range.firstVertex;i<range.firstVertex+range.count;++i) {
            directory[attributes.uv+i/4][i%4]=descriptor ? descriptor : (cursor<<4)|rows;
            if (range.stride&1) directory[cursor+rows-1]=glm::uvec4(0);
            std::memcpy(directory+cursor,coordinates,range.stride*sizeof(*coordinates));
            coordinates+=range.stride;
            cursor+=rows;
        }
    }
    if (uint64_t(cursor)*sizeof(glm::uvec4)!=bytes)
        throw std::logic_error("Vertex attribute directory size mismatch");
    if (!packed.empty()) {
        const Device::StaticUpload upload{vertexColors,std::as_bytes(std::span(packed)),0};
        staging->buffer(upload,[data=std::move(packed)](const Geometry&) {
            return std::as_bytes(std::span(data));
        });
    } else check(vmaFlushAllocation(device.allocator,vertexColors.allocation,0,bytes),"Flush vertex colors");
}

void Materials::bindNative() const noexcept {
    VkWriteDescriptorSet writes[3]{};
    const VkDescriptorImageInfo nativeViews[]={
        {VK_NULL_HANDLE,nativeImages[0].view ? nativeImages[0].view : surface.view,sampled},
        {VK_NULL_HANDLE,nativeImages[1].view ? nativeImages[1].view : color.view,sampled}
    };
    for (uint32_t i=0;i<2;++i)
        writes[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,16+i,0,1,
                                     VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,&nativeViews[i],nullptr,nullptr};
    const VkDescriptorBufferInfo directory{nativeDirectory.handle ? nativeDirectory.handle : vertexColors.handle,
                                            0,VK_WHOLE_SIZE};
    writes[2]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,18,0,1,
                              VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,nullptr,&directory,nullptr};
    vkUpdateDescriptorSets(device.handle,3,writes,0,nullptr);
}

void Materials::uploadNative(const Geometry& geometry,GeometryUpload* staging) {
    if (!geometry.nativeTextures) return;
    const auto& source=*geometry.nativeTextures;
    NativeTexturePlan plan(source,layerCount,device.limits.maxImageArrayLayers,device.maxStorageRange);
    poseTransforms=std::move(plan.poseTransforms);
    nativeRows=plan.directory;
    GeometryUpload immediate(device);
    auto& batch=staging ? *staging : immediate;
    const Device::StaticUpload table{nativeDirectory,std::as_bytes(std::span(plan.directory)),0};
    batch.buffer(table,[data=std::move(plan.directory)](const Geometry&) {
        return std::as_bytes(std::span(data));
    });

    Transfer transfer{device};
    constexpr auto side=NativeTexturePlan::side;
    if (nativeUsage==NativeUsage::Sampled) for (size_t plane=0;plane<plan.planes.size();++plane) {
        const auto& pages=plan.planes[plane];
        if (!pages->count()) continue;
        auto& image=nativeImages[plane];
        nativePages[plane]=pages->count();
        const auto format=plane ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
        transfer.create(image,side,side,1,pages->count(),format,VK_IMAGE_VIEW_TYPE_2D_ARRAY);
        for (uint32_t page=0;page<pages->count();++page) {
            // The page width is an implementation detail. A small texture
            // must not force a full 4 KiB row into a smaller frame budget.
            constexpr auto cells=NativeTexturePlan::pageTexels;
            const auto bytes=4*std::min<uint64_t>(cells,pages->texels-uint64_t(page)*cells);
            batch.copy(bytes,4,4,
                [pages,page,bytes,owner=geometry.nativeTextures](const Geometry& input) {
                    if (input.nativeTextures!=owner) throw std::invalid_argument("Native image changed during upload");
                    return pages->read(*owner,page).first(size_t(bytes));
                },
                [handle=image.handle,page,bytes,use=readers(device)](VkCommandBuffer cmd,VkBuffer staging,
                        uint64_t offset,uint64_t first,uint64_t size) {
                    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,1,page,1};
                    if (!first) {
                        barrier(cmd,handle,range,VK_IMAGE_LAYOUT_UNDEFINED,0,0,copyDest,transferStage,copyWrite);
                        // Preserve the zero-filled suffix without sending
                        // unused padding through the staging buffer.
                        if (bytes<4ull*NativeTexturePlan::pageTexels) {
                            constexpr VkClearColorValue zero{};
                            vkCmdClearColorImage(cmd,handle,copyDest,&zero,1,&range);
                            barrier(cmd,handle,range,copyDest,transferStage,copyWrite,copyDest,transferStage,copyWrite);
                        }
                    }
                    copyNativeCells(cmd,staging,handle,offset,page,uint32_t(first/4),uint32_t(size/4));
                    if (first+size==bytes)
                        barrier(cmd,handle,range,copyDest,transferStage,copyWrite,sampled,use,
                                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
                });
        }
    }
    if (!staging) immediate.complete(geometry);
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
    if (set) throw std::invalid_argument("Only unpublished arrays can be prepared");
    describe(geometry);
    collectLayers(false);
    if (uploaded==uploadCount() || (loading[0] && loading[1])) return 0;
    const TextureCopyPlan batch(working.uploadCount(),lightingCount,colorSide,surfaceSide,lightingSide,
                                uploaded,uploadedRows,byteLimit);
    if (!batch.bytes) throw std::length_error("A texture row exceeds the frame transfer budget");
    auto upload=std::make_unique<PatchUpload>(device);
    auto& transfer=upload->transfer;
    auto& paint=streamingTails ? lowColor : color;
    auto& maps=streamingTails ? lowSurface : surface;
    if (!uploaded && !uploadedRows) {
        transfer.createArray(paint,colorSide,working.capacity(),VK_FORMAT_R8G8B8A8_SRGB);
        transfer.createArray(maps,surfaceSide,working.capacity(),VK_FORMAT_R8G8B8A8_UNORM);
        if (lightingCount) transfer.createArray(surfaceLighting,lightingSide,lightingCount,VK_FORMAT_R8G8B8A8_SRGB);
    }
    transfer.init(size_t(batch.bytes));
    transfer.beginUpload();
    if (!uploaded && !uploadedRows) {
        transfer.initializeUnused(paint,colorSide,working);
        transfer.initializeUnused(maps,surfaceSide,working);
    }
    uint64_t offset{};
    for (const auto& part:std::span(batch.chunks).first(batch.count)) {
        const bool extra=part.target==TextureCopyPlan::Array::Lighting;
        const bool isColor=part.target==TextureCopyPlan::Array::Color;
        const auto input=extra ? geometry.lighting.rgba : isColor ? geometry.baseColor.rgba : geometry.surface.rgba;
        const auto output=extra ? surfaceLighting.handle : isColor ? paint.handle : maps.handle;
        const auto sourceLayer=extra ? part.layer : working.owner(part.layer);
        const auto sourceOffset=(size_t(sourceLayer)*part.side+part.row)*part.side*4;
        check(vmaCopyMemoryToAllocation(device.allocator,input.data()+sourceOffset,transfer.staging.allocation,
                                       offset,part.bytes()),"Stage level texture rows");
        uploadRows(device,transfer.cmd,transfer.staging.handle,output,part.layer,part.side,
                   part.row,part.rows,part.row==0,offset);
        offset+=part.bytes();
    }
    transfer.submitUpload(upload->done);
    loading[loading[0] ? 1 : 0]=std::move(upload);
    uploaded=batch.nextLayer;
    uploadedRows=batch.nextRow;
    return batch.bytes;
}

void Materials::init(PipelineBatch& batch, const Geometry& geometry, bool atmosphere, bool clouds, bool sunMap,
                     std::shared_ptr<LightingMaps> reuse, VoxelLighting* voxels, bool liveEffects,GeometryUpload* staging,
                     NativeUsage usage) {
    nativeUsage=usage;
    describe(geometry);
    collectLayers(true);
    uploadVertexColors(geometry,staging);
    uploadNative(geometry,staging);
    const auto limit=device.limits.maxImageDimension2D;
    const auto layers=working.uploadCount();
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
    auto bytes = std::max({colorBytes,surfaceBytes,size_t(lightingSide)*lightingSide*4});
    if (!reuse) bytes=std::max(bytes,panorama ? Transfer::skyBytes(*geometry.environment) : sizeof(uint32_t)*Environment::brdfWords);
    if (geometry.textures) {
        const auto& source = *geometry.textures;
        if (source.encoding == TextureEncoding::BC7 && !device.bcTextures)
            throw std::invalid_argument("BC7 materials require Vulkan textureCompressionBC");
        if (source.colorSide > limit || source.surfaceSide > limit)
            throw std::invalid_argument("Streaming detail exceeds device texture dimensions");
        stream = std::make_unique<streaming::TextureQueue>(source,layerCount,geometry.baseColor.size,geometry.surface.size,
                                                         working.mapping(),device.limits.maxImageArrayLayers);
        if (stream->stats().pinned)
            bytes = std::max({bytes,size_t(stream->imageBytes(source.colorSide)),size_t(stream->imageBytes(source.surfaceSide))});
    }
    if (!staging && (!reuse || stream || !layersReady())) transfer.init(bytes);
    if (!reuse) {
        lighting->header=geometry.environment->header;
        if (panorama) transfer.uploadEnvironment(sky, geometry.environment->radiance, &geometry.environment->header,staging);
        transfer.uploadEnvironment(brdf, geometry.environment->brdf, nullptr,staging);
    }
    environment=lighting->header;
    if (!uploaded && !uploadedRows) {
        transfer.upload(stream ? lowColor : color, geometry.baseColor, layers, VK_FORMAT_R8G8B8A8_SRGB,&working);
        transfer.upload(stream ? lowSurface : surface, geometry.surface, layers, VK_FORMAT_R8G8B8A8_UNORM,&working);
        if (lightingCount) transfer.upload(surfaceLighting,geometry.lighting,lightingCount,VK_FORMAT_R8G8B8A8_SRGB);
    } else {
        // A direct crossing can arrive before all speculative copies.
        // Resume at the first unpublished row after the older fences.
        auto& paint=stream ? lowColor : color;
        auto& maps=stream ? lowSurface : surface;
        for (auto index=uploaded;index<uploadCount();++index) {
            const bool extra=index>=2ull*layers;
            const auto layer=uint32_t(extra ? index-2ull*layers : index%layers);
            const auto row=index==uploaded ? uploadedRows : 0u;
            const auto side=extra ? lightingSide : index<layers ? colorSide : surfaceSide;
            const auto input=extra ? geometry.lighting.rgba : index<layers ? geometry.baseColor.rgba : geometry.surface.rgba;
            const auto offset=(size_t(extra ? layer : working.owner(layer))*side+row)*side*4;
            transfer.uploadLayer(extra ? surfaceLighting : index<layers ? paint : maps,layer,side,
                                 input.subspan(offset,size_t(side-row)*side*4),false,row);
        }
    }
    if (stream) transfer.initializePool(color,surface,opacity,halfColor,halfSurface,*stream,staging);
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
    VkDescriptorSetLayoutBinding bindings[total+5]{};
    for (uint32_t i = 0; i < count; ++i)
        bindings[i] = {i, type, 1, VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo desc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    bindings[count] = {count,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,
                       VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    for (uint32_t i = count+1; i < total; ++i)
        bindings[i] = {i,type,1,VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    static_assert(total == 14);
    // Keep the optional volume buffer at its published binding 13.
    bindings[total-1].binding=14;
    bindings[total] = {15,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,
                       VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    for (uint32_t i=0;i<2;++i)
        bindings[total+1+i]={16+i,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1,
                             VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    bindings[total+3]={18,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,
                       VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    bindings[total+4] = {13,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,
                       VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    desc.bindingCount = total+4+uint32_t(volume);
    desc.pBindings = bindings;
    check(vkCreateDescriptorSetLayout(device.handle, &desc, nullptr, &layout), "Create material layout");
    const VkDescriptorPoolSize sizes[] = {{type,Device::materialSamplers},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,3+uint32_t(volume)},{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,2}};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = uint32_t(std::size(sizes));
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
        halfSurface.view ? VkDescriptorImageInfo{sampler,halfSurface.view,sampled} : detail,
        surfaceLighting.view ? VkDescriptorImageInfo{sampler,surfaceLighting.view,sampled} : paint
    };
    constexpr uint32_t slots[]={0,1,2,4,8,9,10,11,12,14};
    static_assert(std::size(slots)==std::size(images));
    VkWriteDescriptorSet writes[std::size(slots)+2]{};
    for (uint32_t i=0;i<std::size(slots);++i)
        writes[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,slots[i],0,1,type,&images[i],nullptr,nullptr};
    const VkDescriptorBufferInfo colors{vertexColors.handle,0,VK_WHOLE_SIZE};
    writes[std::size(slots)]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,15,0,1,
                              VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,nullptr,&colors,nullptr};
    const VkDescriptorBufferInfo field{volume ? voxels->data() : VK_NULL_HANDLE,0,VK_WHOLE_SIZE};
    writes[std::size(slots)+1]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,13,0,1,
                              VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,nullptr,&field,nullptr};
    vkUpdateDescriptorSets(device.handle,uint32_t(std::size(slots))+1+uint32_t(volume),writes,0,nullptr);
    bindNative();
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

std::shared_ptr<LightingMaps> Materials::prepareLighting(const Environment& source) {
    auto next=std::make_shared<LightingMaps>(device);
    Transfer transfer{device};
    transfer.init(Transfer::skyBytes(source));
    next->header=source.header;
    transfer.uploadEnvironment(next->sky,source.radiance,&source.header);
    transfer.uploadEnvironment(next->brdf,source.brdf,nullptr);
    return next;
}

void Materials::installLighting(std::shared_ptr<LightingMaps> next) noexcept {
    lighting.swap(next);
    environment=lighting->header;
    const VkDescriptorImageInfo brdf{skySampler,lighting->brdf.view,sampled};
    constexpr auto type=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    const VkWriteDescriptorSet writes[]={
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,4,0,1,type,&brdf,nullptr,nullptr},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,2,0,1,type,&brdf,nullptr,nullptr}
    };
    // Binding 2 uses the BRDF image as a valid placeholder on traced views.
    vkUpdateDescriptorSets(device.handle,shadow.view ? 1u : 2u,writes,0,nullptr);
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
        if (masked && device.pullRasterUVs) vkCmdDraw(cmd,draw.mesh.indexCount,1,draw.mesh.firstIndex,draw.instanceSlot);
        else vkCmdDrawIndexed(cmd, draw.mesh.indexCount, 1, draw.mesh.firstIndex, 0, draw.instanceSlot);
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
    device.destroy(surfaceLighting);
    device.destroy(vertexColors);
    device.destroy(nativeDirectory);
    for (auto& plane:nativeImages) device.destroy(plane);
    device.destroy(lowColor);
    device.destroy(lowSurface);
    device.destroy(halfColor);
    device.destroy(halfSurface);
    device.destroy(opacity);
    device.destroy(shadow);
}
} // namespace cosmic::vk
