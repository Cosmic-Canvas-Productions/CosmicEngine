#include "LightingFilter.hpp"
#include "PipelineBatch.hpp"
#include "TargetBatch.hpp"
#include "Fullscreen.hpp"
#include "fullscreenVS.h"
#include "reprojectLightPS.h"
#include "wavelet1PS.h"
#include "wavelet2PS.h"
#include "wavelet4PS.h"
#include "wavelet8PS.h"
#include <iostream>

namespace cosmic::vk {
void LightTargets::allocate(TargetBatch& device, VkExtent2D extent, bool grouped) {
    constexpr auto raster = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    auto add = [&](Image& img, VkImageUsageFlags extra = 0) {
        device.image(img,extent,hdrFormat,raster | extra,VK_SAMPLE_COUNT_1_BIT);
    };
    for (size_t i = 0; i < raw.size(); ++i)
        add(raw[i],grouped && i < 2 ? VK_IMAGE_USAGE_STORAGE_BIT : 0);
    for (auto& img : history) add(img);
    for (auto& img : filtered) add(img);
}

void LightTargets::bind(Device& device, VkDescriptorSet set, const LightTargets& prior, VkBuffer work) const {
    // Keep in sync with LightTargets.slang. Each shader statically uses
    // only its input attachments, never the active render targets.
    std::array<VkDescriptorImageInfo, LightingFilter::bindingCount+2> info{};
    std::array<VkWriteDescriptorSet, LightingFilter::bindingCount+3> writes{};
    uint32_t i = 0;
    auto add = [&](const auto& images) {
        for (const auto& img : images) {
            info[i] = {VK_NULL_HANDLE, img.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            auto& w = writes[i];
            w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = set;
            w.dstBinding = 8 + i;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            w.pImageInfo = &info[i++];
        }
    };
    add(raw);
    add(prior.history);
    add(history);
    add(filtered);
    VkDescriptorBufferInfo list{work,0,VK_WHOLE_SIZE};
    if (work) {
        // The raw pair becomes sampled only after the graph transitions
        // the compute outputs to their temporal reconstruction layouts.
        for (uint32_t j = 0; j < 2; ++j) {
            info[i] = {VK_NULL_HANDLE,raw[j].view,VK_IMAGE_LAYOUT_GENERAL};
            auto& w = writes[i];
            w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = set;
            w.dstBinding = 25+j;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            w.pImageInfo = &info[i++];
        }
        auto& w = writes[i++];
        w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = set;
        w.dstBinding = 27;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w.pBufferInfo = &list;
    }
    vkUpdateDescriptorSets(device.handle, i, writes.data(), 0, nullptr);
}

void LightTargets::destroy(Device& device) {
    for (auto& img : raw) device.destroy(img);
    for (auto& img : filtered) device.destroy(img);
    for (auto& img : history) device.destroy(img);
}

namespace {
std::span<const VkFormat> filterFormats(FilterStep step, bool split) {
    static constexpr VkFormat formats[] = {hdrFormat, hdrFormat, hdrFormat, hdrFormat};
    const uint32_t count[] = {split ? 2u : 3u,1,4,3,2,2,2};
    return {formats,count[size_t(step)]};
}
} // namespace

void LightingFilter::init(Device& device, PipelineBatch& batch, VkPipelineLayout layout, const RayShaders& shaders,
                          std::optional<RenderProfile> profile, bool diagnostics) {
    specialized=profile;
    report=diagnostics;
    const std::span<const uint32_t> code[] = {shaders.gather, shaders.gatherDirect, reprojectLightPS, wavelet1PS, wavelet2PS, wavelet4PS, wavelet8PS};
    static constexpr std::array names{"gather","directLight","reprojectLight","wavelet1","wavelet2","wavelet4","wavelet8"};
    static_assert(names.size()==std::size(code));
    const auto add=[&](GatherProgram& program, FilterStep step, std::span<const uint32_t> shader,
                       std::string_view name, bool single=false) {
        if (shader.empty()) return;
        const auto mask=step==FilterStep::Gather || step==FilterStep::Direct ? profile : std::nullopt;
        const auto formats=single ? std::span<const VkFormat>{} : filterFormats(step,!shaders.gatherDirect.empty());
        batch.graphics(program.initial(shader,mask.has_value()),layout,hdrFormat,{fullscreenVS,shader},
                       Raster::Display,formats,name,VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,mask);
    };
    for (size_t i = queue ? 1u : 0u; i < pipelines.size(); ++i)
        add(pipelines[i],FilterStep(i),code[i],names[i]);
    thinSheets = device.thinSheets;
    if (!queue && !shaders.gatherFilm.empty()) {
        if (thinSheets) add(gatherFilm,FilterStep::Gather,shaders.gatherFilm,"gatherFilm");
        else gatherFilm.defer(shaders.gatherFilm,profile.has_value());
    }
    if (!shaders.gatherDirect.empty() && !shaders.gatherDirectFilm.empty()) {
        if (thinSheets) add(gatherDirectFilm,FilterStep::Direct,shaders.gatherDirectFilm,"directLightFilm",true);
        else gatherDirectFilm.defer(shaders.gatherDirectFilm,profile.has_value());
    }
}

void LightingFilter::prepare(Device& device, VkPipelineLayout layout, bool fullMaterials, bool wet, unsigned workers) {
    const bool full=specialized && fullMaterials;
    if (full || wet) {
        PipelineBatch batch(device);
        const auto profile=full ? std::nullopt : specialized;
        const bool layered=thinSheets || wet;
        if (queue) queue.prepare(batch,profile,full,layered,wet);
        const auto prepare=[&](GatherProgram& program,std::span<const VkFormat> formats,std::string_view name) {
            program.prepare(full,[&](VkPipeline& target,auto code) {
                batch.graphics(target,layout,hdrFormat,{fullscreenVS,code},Raster::Display,formats,
                               name,VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,profile);
            });
        };
        if (full) {
            prepare(pipelines[size_t(FilterStep::Gather)],filterFormats(FilterStep::Gather,split()),"gather");
            prepare(pipelines[size_t(FilterStep::Direct)],filterFormats(FilterStep::Direct,split()),"directLight");
        }
        if (layered) {
            prepare(gatherFilm,filterFormats(FilterStep::Gather,split()),"gatherFilm");
            prepare(gatherDirectFilm,{},"directLightFilm");
        }
        if (!batch.empty()) {
            batch.finish(workers,false);
            if (queue) queue.compiled();
            for (auto& program:pipelines) program.compiled();
            gatherFilm.compiled();
            gatherDirectFilm.compiled();
        }
    }
    if (report && loggedFull!=fullMaterials) {
        const bool narrow=specialized && !fullMaterials;
        const auto& profile=narrow ? *specialized : static_cast<const RenderProfile&>(device);
        std::cout << "Gather materials: " << (narrow ? "specialized" : specialized ? "expanded" : "full")
                  << ", maps " << profile.nativeMaps << ", attributes " << profile.attributeFlags
                  << ", additional " << profile.additionalMaterialFeatures << '\n';
        loggedFull=fullMaterials;
    }
}

void LightingFilter::record(VkCommandBuffer cmd, FilterStep step, VkPipelineLayout layout, VkExtent2D extent,
                            const LightTargets& targets, const glm::mat4& camera, const View& view,
                            std::span<const VkDescriptorSet> sets, VkBuffer work, uint32_t sunCells, bool fullMaterials,
                            PassProfiler* detail) const {
    const bool layers = thinSheets || view.lighting.film.coverage > 0;
    if (queue && step == FilterStep::Gather) {
        queue.record(cmd,extent,work,camera,view,sets,layers,fullMaterials,detail);
        return;
    }
    // The full-screen direct shader uses the draw's material word for
    // an optional shadow footprint. Other passes use only the view.
    struct Push { glm::mat4 camera; glm::vec4 eye; uint32_t sunCells; };
    static_assert(offsetof(Push,sunCells) == 80);
    const Push push{camera, {view.eye, view.time}, step == FilterStep::Direct ? sunCells : 0u};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, uint32_t(sets.size()), sets.data(), 0, nullptr);
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
    std::span<const Image> images;
    switch (step) {
    case FilterStep::Gather:    images = {targets.raw.data(),split() ? 2u : 3u}; break;
    case FilterStep::Direct:    images = {targets.raw.data()+2,1}; break;
    case FilterStep::Reproject: images = targets.history; break;
    case FilterStep::Blur1:     images = targets.filtered; break;
    case FilterStep::Blur2:
    case FilterStep::Blur8:     images = {targets.raw.data(), 2}; break;
    case FilterStep::Blur4:     images = {targets.filtered.data(), 2}; break;
    }
    VkImageView views[4]{};
    for (size_t i = 0; i < images.size(); ++i) views[i] = images[i].view;
    VkPipeline layered = VK_NULL_HANDLE;
    if (layers) {
        if (step == FilterStep::Gather) layered = gatherFilm.select(fullMaterials);
        if (step == FilterStep::Direct) layered = gatherDirectFilm.select(fullMaterials);
    }
    fullscreen(cmd, extent, {views,images.size()}, pipelines[size_t(step)].select(fullMaterials), layered);
}

void LightingFilter::destroy(Device& device) {
    queue.destroy(device);
    for (auto& pipe : pipelines) pipe.destroy(device);
    gatherFilm.destroy(device);
    gatherDirectFilm.destroy(device);
}
} // namespace cosmic::vk
