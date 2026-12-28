#include "RayQueue.hpp"
#include "PipelineBatch.hpp"
#include "PassProfiler.hpp"

namespace cosmic::vk {
namespace {
struct Push {
    glm::mat4 camera;
    glm::vec4 eye;
    uint32_t material, x, y, pixels;
};
static_assert(sizeof(Push) == 96 && offsetof(Push,x) == 84);

constexpr auto compute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
constexpr auto read = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
constexpr auto write = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;

void sync(VkCommandBuffer cmd, VkPipelineStageFlags2 from, VkAccessFlags2 source,
          VkPipelineStageFlags2 to, VkAccessFlags2 destination) {
    VkMemoryBarrier2 memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    memory.srcStageMask = from;
    memory.dstStageMask = to;
    memory.srcAccessMask = source;
    memory.dstAccessMask = destination;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &memory;
    vkCmdPipelineBarrier2(cmd,&dependency);
}
} // namespace

bool RayQueue::supported(const Device& device, const RayShaders& shaders, uint32_t sceneBuffers) {
    const auto& limits = device.limits;
    if (!device.indirect.compute || shaders.classify.empty() || shaders.grouped.empty() || shaders.groupedFilm.empty() ||
        shaders.gatherDirect.empty() || limits.maxComputeWorkGroupInvocations < 256 ||
        limits.maxComputeWorkGroupSize[0] < 64 || limits.maxComputeWorkGroupSize[1] < 16 ||
        limits.maxDescriptorSetStorageImages < 2 || limits.maxPerStageDescriptorStorageImages < 2 ||
        limits.maxPerStageDescriptorStorageBuffers <= sceneBuffers || limits.maxDescriptorSetStorageBuffers <= sceneBuffers ||
        device.maxStorageRange < bytes({2*width,2*height})) return false;
    VkImageFormatProperties support{};
    const auto usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    return vkGetPhysicalDeviceImageFormatProperties(device.gpu,hdrFormat,VK_IMAGE_TYPE_2D,VK_IMAGE_TILING_OPTIMAL,
                                                    usage,0,&support) == VK_SUCCESS &&
           (support.sampleCounts & VK_SAMPLE_COUNT_1_BIT) != 0 &&
           support.maxExtent.width >= limits.maxImageDimension2D && support.maxExtent.height >= limits.maxImageDimension2D;
}

void RayQueue::init(Device& device, PipelineBatch& batch, std::span<const VkDescriptorSetLayout> sets,
                    const RayShaders& shaders, std::optional<RenderProfile> profile) {
    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(Push)};
    VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    info.pushConstantRangeCount = 1;
    info.pPushConstantRanges = &range;
    info.setLayoutCount = uint32_t(sets.size());
    info.pSetLayouts = sets.data();
    check(vkCreatePipelineLayout(device.handle,&info,nullptr,&layout),"Create ray queue layout");
    checkpoints = device.faults.checkpoints() ? &device.faults : nullptr;
    batch.compute(classify,layout,shaders.classify,"classify");
    const auto gather=[&](GatherProgram& program,std::span<const uint32_t> code,std::string_view label) {
        batch.compute(program.initial(code,profile.has_value()),layout,code,label,
                      VK_PIPELINE_CREATE_DISPATCH_BASE_BIT,profile);
    };
    if (!shaders.groupedBroad.empty())
        gather(broad,shaders.groupedBroad,"groupedGatherBroad");
    gather(base,shaders.grouped,"groupedGather");
    if (device.thinSheets && !shaders.groupedSheet.empty())
        gather(sheet,shaders.groupedSheet,"groupedGatherSheet");
    if (device.thinSheets) gather(film,shaders.groupedFilm,"groupedGatherFilm");
    else film.defer(shaders.groupedFilm,profile.has_value());
    if (!shaders.groupedBroad.empty() && !shaders.groupedSharp.empty())
        gather(sharp,shaders.groupedSharp,"groupedGatherSharp");
    // PipelineBatch fills the destination handles after setup.
    const bool splitSheets = device.thinSheets && !shaders.groupedSheet.empty() && !shaders.groupedSharpSheet.empty();
    pairedSheets = splitSheets && shaders.pairedSheetGather;
    if (splitSheets)
        gather(sharpSheet,shaders.groupedSharpSheet,"groupedGatherSharpSheet");
    if ((!device.thinSheets || splitSheets) && !shaders.groupedCoat.empty())
        coat.defer(shaders.groupedCoat,profile.has_value());
}

void RayQueue::prepare(PipelineBatch& batch, std::optional<RenderProfile> profile, bool full, bool layered, bool wet) {
    const auto gather=[&](GatherProgram& program,std::string_view label) {
        program.prepare(full,[&](VkPipeline& target,auto code) {
            batch.compute(target,layout,code,label,VK_PIPELINE_CREATE_DISPATCH_BASE_BIT,profile);
        });
    };
    if (full) {
        gather(broad,"groupedGatherBroad");
        gather(base,"groupedGather");
        gather(sheet,"groupedGatherSheet");
        gather(sharp,"groupedGatherSharp");
        gather(sharpSheet,"groupedGatherSharpSheet");
    }
    if (layered) gather(film,"groupedGatherFilm");
    if (wet) gather(coat,"groupedGatherCoat");
}

void RayQueue::compiled() {
    for (auto program:{&broad,&base,&sheet,&film,&sharp,&sharpSheet,&coat}) program->compiled();
}

void RayQueue::record(VkCommandBuffer cmd, VkExtent2D extent, VkBuffer work, const glm::mat4& camera,
                      const View& view, std::span<const VkDescriptorSet> sets, bool layered, bool fullMaterials,
                      PassProfiler* detail) const {
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,layout,0,uint32_t(sets.size()),sets.data(),0,nullptr);
    // Bit 4 splits the same input list between dry sheets and water.
    // Bit 5 lets the sheet programs share the output at the barrier.
    // Old packs use the original sheet pass and its ordinary retries.
    const bool wet = coat && view.lighting.film.coverage > 0;
    // With no sheets, the coat pass owns every layered token. Still
    // classify them at the back and send retries to the front.
    const bool narrow = sharpSheet || wet;
    const uint32_t specialized = uint32_t(bool(broad)) | (uint32_t(sheet || wet) << 1) |
                                 (uint32_t(narrow) << 2) | (uint32_t(bool(sharp)) << 3) |
                                 (uint32_t(wet) << 4) | (uint32_t(pairedSheets) << 5);
    const auto tile = region(extent);
    for (uint32_t y = 0; y < extent.height; y += tile.height) {
        for (uint32_t x = 0; x < extent.width; x += tile.width) {
            const auto w = std::min(extent.width-x,tile.width), h = std::min(extent.height-y,tile.height);
            // Report the first region only. Each interval includes the
            // preceding barrier and classification includes counter setup.
            const bool measure=detail && !x && !y && detail->startGather(cmd,extent,{w,h});
            const Push push{camera,{view.eye,view.time},specialized,x,y,w*h};
            vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(push),&push);
            // The previous reader can be in another submission on this
            // queue. Protect both the counter clear and list overwrite,
            // including the first region of each frame.
            sync(cmd,compute,read | write,compute | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                 write | VK_ACCESS_2_TRANSFER_WRITE_BIT);
            vkCmdFillBuffer(cmd,work,0,headerBytes,0);
            sync(cmd,VK_PIPELINE_STAGE_2_TRANSFER_BIT,VK_ACCESS_2_TRANSFER_WRITE_BIT,compute,read | write);
            if (checkpoints) checkpoints->mark(cmd,"cosmic.gather.classify");
            vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,classify);
            vkCmdDispatch(cmd,(w+15)/16,(h+15)/16,1);
            if (measure) detail->finishGatherStage(cmd,"cosmic.gather.classify");

            // Dispatch the worst-case number of groups without a CPU
            // readback. Slices read disjoint tokens. A retry reserves its
            // own output atomically, consumed only after the stage barrier.
            auto gather = [&](const GatherProgram& pipeline, std::string_view name) {
                if (checkpoints) checkpoints->mark(cmd,name);
                vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline.select(fullMaterials));
                gatherDispatches(push.pixels,[cmd](uint32_t y,uint32_t columns,uint32_t rows) {
                    vkCmdDispatchBase(cmd,0,y,0,columns,rows,1);
                });
                if (measure) detail->finishGatherStage(cmd,name);
            };
            sync(cmd,compute,write,compute,read | write);
            // The broad passes append to distinct retry lists. Publish
            // both lists and diffuse sheet results before the sharp passes.
            if (broad) gather(broad,"cosmic.gather.broad");
            if (layered && sheet) gather(sheet,"cosmic.gather.sheet");
            if (broad || (layered && sheet))
                sync(cmd,compute,write,compute,read | write);
            // The narrow passes share memory bandwidth and tracing
            // resources. Finish the sheets first before launching
            // the dry pass, then let both full integrators consume retries.
            if (layered && narrow) {
                if (sharpSheet) gather(sharpSheet,"cosmic.gather.sharpSheet");
                if (wet) gather(coat,"cosmic.gather.coat");
            }
            if (sharp && layered && narrow)
                sync(cmd,compute,write,compute,read | write);
            if (sharp) gather(sharp,"cosmic.gather.sharp");
            if (sharp || (layered && narrow))
                sync(cmd,compute,write,compute,read | write);
            gather(base,"cosmic.gather.base");
            if (layered) gather(film,"cosmic.gather.film");
            if (measure) {
                static_assert(headerBytes==sizeof(GatherMarkers::Counters));
                // Include words left zero by the fill. Finish the copy
                // before the next region or submission reuses this list.
                constexpr auto transfer=VK_PIPELINE_STAGE_2_TRANSFER_BIT;
                constexpr auto load=VK_ACCESS_2_TRANSFER_READ_BIT, store=VK_ACCESS_2_TRANSFER_WRITE_BIT;
                sync(cmd,compute | transfer,write | store,transfer,load);
                detail->copyGatherCounters(cmd,work,specialized);
                sync(cmd,transfer,load | store,compute | transfer | VK_PIPELINE_STAGE_2_HOST_BIT,
                     write | store | VK_ACCESS_2_HOST_READ_BIT);
            }
        }
    }
}

void RayQueue::destroy(Device& device) {
    vkDestroyPipeline(device.handle,classify,nullptr);
    for (auto program:{&broad,&base,&sheet,&film,&sharp,&sharpSheet,&coat}) program->destroy(device);
    vkDestroyPipelineLayout(device.handle,layout,nullptr);
}
} // namespace cosmic::vk
