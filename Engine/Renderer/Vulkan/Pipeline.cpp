#include "Device.hpp"
#include "ShaderFeatures.hpp"
#include "FrameGraph.hpp"
#include <Renderer/Renderer.hpp>
#include <spirv_reflect.h>
#include <iostream>
#include <syncstream>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace cosmic::vk {

namespace {
// Standard material ABI. A pipeline can fold out candidate checks
// (2701) and thin-sheet scattering (2702) independently and select
// full-range camera targets (2703), local light shapes (2704) and raster
// mesh-light quadrature (2705), material streaming (2706), angular
// sampling of compact emitters (2707), material/vertex features (2708)
// the RGB transmission pass (2709), thin transmission queries (2710)
// perspective interpolation of large UV sets (2711), and additional
// physical layer masks (2712).
// Some drivers include the entire specialization payload in the cache
// key. Keep it independent of options that the shader does not read.
struct ShaderOptions {
    VkSpecializationMapEntry entries[features::count]{};
    uint32_t values[features::count]{};
    VkSpecializationInfo info{0,entries,0,values};
    pipeline_files::Key cacheKey{};

    ShaderOptions(const RenderProfile& device, std::span<const uint32_t> code,bool transmissionPass=false) {
        const uint32_t options[] = {uint32_t(device.opaqueQueries),uint32_t(!device.thinSheets),
                                   uint32_t(device.cameraFormat == referenceFormat),uint32_t(device.localLights),
                                   device.rasterLightSamples,device.streamTextures,uint32_t(device.angularEmitters),
                                   uint32_t(device.extendedMaterials) | (uint32_t(device.vertexTints)<<1) |
                                   (uint32_t(device.nativeTextures)<<2) | (uint32_t(device.clearcoatMaterials)<<3) |
                                   device.attributeFlags | (device.nativeMaps<<8),
                                   uint32_t(transmissionPass),uint32_t(device.transmissiveMaterials),
                                   uint32_t(device.pullRasterUVs),device.additionalMaterialFeatures};
        static_assert(std::size(options) == features::count);
        const auto used = features::declared(code);
        // Route only by material constants actually declared by this stage.
        // No constants or shader variants are modified for cache placement.
        cacheKey = pipeline_files::materialKey((used & (1u<<7)) ? options[7] : 0u,
                                              (used & (1u<<11)) ? options[11] : 0u);
        for (uint32_t i = 0; i < features::count; ++i) {
            if (!(used & (1u<<i))) continue;
            uint32_t j = info.mapEntryCount++;
            entries[j] = {features::first+i,4*j,4};
            values[j] = options[i];
            info.dataSize += 4;
        }
    }

    ShaderOptions(const ShaderOptions&) = delete;
    ShaderOptions& operator=(const ShaderOptions&) = delete;
    const VkSpecializationInfo* data() const { return info.mapEntryCount ? &info : nullptr; }
};

struct Module {
    VkDevice device;
    VkShaderModule handle{};

    Module(VkDevice device, std::span<const uint32_t> code) : device(device) {
        VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        info.codeSize = code.size_bytes();
        info.pCode = code.data();
        check(vkCreateShaderModule(device, &info, nullptr, &handle), "Create shader module");
    }
    ~Module() { vkDestroyShaderModule(device, handle, nullptr); }
    Module(const Module&) = delete;
};
}

void Device::reportPipeline(VkPipeline pipeline,std::string_view label,size_t shaderBytes) const try {
    VkPipelineInfoKHR info{VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR,nullptr,pipeline};
    const auto programs=enumerate<VkPipelineExecutablePropertiesKHR>(
        [&](uint32_t* n,VkPipelineExecutablePropertiesKHR* items) {
            for (uint32_t i=0;i<*n && items;++i)
                items[i].sType=VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR;
            return executableProperties(handle,&info,n,items);
        });
    // Each pipeline can include several driver executables. Names and
    // statistics are implementation-defined, so keep the stage and index.
    std::osyncstream log(std::clog);
    log << "Pipeline statistics " << label << " programs " << programs.size() << " bytes " << shaderBytes << '\n';
    for (uint32_t i=0;i<programs.size();++i) {
        VkPipelineExecutableInfoKHR executable{VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR,nullptr,pipeline,i};
        const auto stats=enumerate<VkPipelineExecutableStatisticKHR>(
            [&](uint32_t* n,VkPipelineExecutableStatisticKHR* items) {
                for (uint32_t j=0;j<*n && items;++j)
                    items[j].sType=VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR;
                return executableStatistics(handle,&executable,n,items);
            });
        const auto& program=programs[i];
        log << "Executable " << label << '[' << i << "] " << program.name << " stages "
            << program.stages << " subgroup " << program.subgroupSize << " statistics " << stats.size() << '\n';
        for (const auto& metric:stats) {
            log << "Statistic " << label << '[' << i << "] " << metric.name << " = ";
            switch (metric.format) {
            case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_BOOL32_KHR: log << bool(metric.value.b32); break;
            case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_INT64_KHR: log << metric.value.i64; break;
            case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_UINT64_KHR: log << metric.value.u64; break;
            case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_FLOAT64_KHR: log << metric.value.f64; break;
            default: log << "unrecognized format"; break;
            }
            log << '\n';
        }
    }
} catch (...) {
    // The creation succeeded, but ownership has not yet passed to the caller.
    vkDestroyPipeline(handle,pipeline,nullptr);
    throw;
}

VkPipeline Device::computePipeline(VkPipelineLayout layout, std::span<const uint32_t> code, VkPipelineCreateFlags flags,
                                   const RenderProfile* profile, std::string_view label) {
    const Module module(handle, code);
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.flags = flags;
    if (executableStatistics) info.flags |= VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR;
    info.layout = layout;
    info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
                  VK_SHADER_STAGE_COMPUTE_BIT, module.handle, "main"};
    const ShaderOptions options(profile ? *profile : static_cast<const RenderProfile&>(*this),code);
    info.stage.pSpecializationInfo = options.data();
    VkPipeline pipeline{};
    VkPipelineCreationFeedback feedback{};
    VkPipelineCreationFeedbackCreateInfo query{VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO};
    query.pPipelineCreationFeedback = &feedback;
    query.pNext = info.pNext;
    info.pNext = &query;
    const auto cache = pipelines.acquire(handle,options.cacheKey);
    check(vkCreateComputePipelines(handle, cache, 1, &info, nullptr, &pipeline), "Create compute pipeline");
    pipelines.record(cache,feedback);
    if (executableStatistics) reportPipeline(pipeline,label,code.size_bytes());
    return pipeline;
}

// Display v1 has one HDR input and a single color output. Reject ABI mismatches
// before any driver calls so a failed replacement cannot disturb the live frame.
void validateDisplayShader(std::span<const uint32_t> code) {
    if (code.size() < 5 || code.front() != SpvMagicNumber)
        throw std::invalid_argument("cosmic.display expects compiled SPIR-V");
    const spv_reflect::ShaderModule reflection(code.size_bytes(), code.data());
    if (reflection.GetResult() != SPV_REFLECT_RESULT_SUCCESS)
        throw std::invalid_argument("cosmic.display could not reflect the shader");
    const auto& module = reflection.GetShaderModule();
    if (module.entry_point_count != 1 || module.shader_stage != SPV_REFLECT_SHADER_STAGE_FRAGMENT_BIT ||
        std::string_view(module.entry_point_name) != "main")
        throw std::invalid_argument("cosmic.display requires one fragment entry point named main");
    if (module.descriptor_binding_count != 1)
        throw std::invalid_argument("cosmic.display requires exactly one HDR texture binding");
    const auto& hdr = module.descriptor_bindings[0];
    // Slang emits OpTypeImage Depth=2 (unspecified). Only 1 requires a depth image.
    if (hdr.set || hdr.binding || hdr.count != 1 || hdr.image.dim != SpvDim2D || hdr.image.arrayed ||
        hdr.image.ms || hdr.image.depth == 1 || hdr.descriptor_type != SPV_REFLECT_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)
        throw std::invalid_argument("cosmic.display requires a 2D sampler at set 0 binding 0");
    for (uint32_t i = 0; i < module.input_variable_count; ++i) {
        const auto& input = *module.input_variables[i];
        if (input.decoration_flags & SPV_REFLECT_DECORATION_BUILT_IN) continue;
        if (input.location || input.format != SPV_REFLECT_FORMAT_R32G32_SFLOAT || input.array.dims_count)
            throw std::invalid_argument("cosmic.display supplies float2 UV at location 0");
    }
    if (module.output_variable_count != 1 || module.output_variables[0]->location ||
        module.output_variables[0]->format != SPV_REFLECT_FORMAT_R32G32B32A32_SFLOAT ||
        module.output_variables[0]->array.dims_count)
        throw std::invalid_argument("cosmic.display requires float4 color at location 0");
    if (!module.push_constant_block_count) return;
    const auto& block = module.push_constant_blocks[0];
    const auto* fields = block.members;
    if (module.push_constant_block_count != 1 || block.size != 16 || block.member_count != 3 ||
        fields[0].offset != 0 || fields[0].size != 8 || fields[0].numeric.vector.component_count != 2 ||
        !(fields[0].type_description->type_flags & SPV_REFLECT_TYPE_FLAG_FLOAT) ||
        fields[1].offset != 8 || fields[1].size != 4 || fields[1].numeric.scalar.signedness ||
        fields[1].type_description->op != SpvOpTypeInt ||
        fields[2].offset != 12 || fields[2].size != 4 || fields[2].type_description->op != SpvOpTypeFloat)
        throw std::invalid_argument("cosmic.display expects push constants { float2 texel, uint manualGamma, float tanHalfFov }");
}

VkPipeline Device::pipeline(VkPipelineLayout layout, VkFormat format, ShaderPair shaders, Raster pass,
                            std::span<const VkFormat> targets, VkPrimitiveTopology topology,
                            const RenderProfile* fragmentProfile, std::string_view label, bool cachedOnly) {
    if (!targets.empty() && (pass != Raster::Display || targets.size() > gbufferFormats.size()))
        throw std::invalid_argument("Invalid fullscreen color targets");
    const bool shadow = pass == Raster::Shadow || pass == Raster::CutoutShadow;
    const bool pick = pass == Raster::Pick;
    const bool age = pass == Raster::DecalHistory;
    const bool cutout = pick || pass == Raster::CutoutShadow || pass == Raster::CutoutVisibility;
    const bool scatter = pass == Raster::Scatter;
    const bool canvas = pass == Raster::Canvas;
    const bool scene = !scatter && !canvas && pass != Raster::Display && pass != Raster::Resolve && pass != Raster::Lighting;
    const bool dual = pass==Raster::TransmissionDual || pass==Raster::OverlayTransmissionDual;
    const bool rgbOverlay = (pass>=Raster::OverlayTransmissionR && pass<=Raster::OverlayTransmissionB) ||
                            pass==Raster::OverlayTransmissionDual;
    const bool rgb = dual || rgbOverlay || (pass>=Raster::TransmissionR && pass<=Raster::TransmissionB);
    const uint32_t channel = rgb && !dual ? uint32_t(pass) -
        uint32_t(rgbOverlay ? Raster::OverlayTransmissionR : Raster::TransmissionR) : 0;
    const bool alphaBlend = pass == Raster::Blended || pass == Raster::Overlay || rgb;
    const bool mrt = pass == Raster::GBuffer || pass == Raster::Resolve;
    const bool reverseZ = age || pick || pass == Raster::GBuffer || pass == Raster::Visibility ||
                          pass == Raster::CutoutVisibility || pass == Raster::Overlay || rgbOverlay;
    const Module vert(handle, pass == Raster::Shadow ? shaders.shadowVertex : shaders.vertex);
    std::optional<Module> frag;
    if (pass != Raster::Shadow) frag.emplace(handle, shaders.fragment);
    VkPipelineShaderStageCreateInfo stages[] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vert.handle, "main"},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT,
         frag ? frag->handle : VK_NULL_HANDLE, "main"}
    };

    const ShaderOptions vertexOptions(*this,pass == Raster::Shadow ? shaders.shadowVertex : shaders.vertex);
    stages[0].pSpecializationInfo = vertexOptions.data();
    const ShaderOptions options(fragmentProfile ? *fragmentProfile : static_cast<const RenderProfile&>(*this),
                                shaders.fragment,rgb);
    if (frag) stages[1].pSpecializationInfo = options.data();
    VkVertexInputBindingDescription binding{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
    static_assert(offsetof(Vertex,uv1)==offsetof(Vertex,uv)+sizeof(glm::vec2));
    VkVertexInputAttributeDescription attributes[]{
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position)},
        {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal)},
        {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, uv)}
    };
    VkPipelineVertexInputStateCreateInfo inputs{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    const bool pull=pullRasterUVs && (pass==Raster::Forward || pass==Raster::GBuffer ||
                                       pass==Raster::Visibility || cutout || alphaBlend);
    if (scene && !pull) {
        inputs.vertexBindingDescriptionCount = 1;
        inputs.pVertexBindingDescriptions = &binding;
        inputs.vertexAttributeDescriptionCount = age || shadow || pass == Raster::Visibility ? 1 :
                                                 (pass == Raster::Forward && shaders.shadowVertex.empty() ? 2 : 3);
        if (cutout) {
            attributes[1] = {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex,uv)};
            inputs.vertexAttributeDescriptionCount = 2;
        }
        inputs.pVertexAttributeDescriptions = attributes;
    }
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = scatter ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP : topology;
    const VkDynamicState states[]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
                                  VK_DYNAMIC_STATE_COLOR_WRITE_MASK_EXT};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = rgb && setColorWriteMask ? 3 : 2;
    dynamic.pDynamicStates = states;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.lineWidth = 1;
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = (scene && !shadow && !pick) || pass == Raster::Lighting ? samples : VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth.depthTestEnable = scene;
    depth.depthWriteEnable = scene && !alphaBlend && !age;
    depth.depthCompareOp = reverseZ ? VK_COMPARE_OP_GREATER : VK_COMPARE_OP_LESS;
    VkPipelineColorBlendAttachmentState rgba{};
    rgba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    if (scatter) {
        rgba.blendEnable = VK_TRUE;
        rgba.srcColorBlendFactor = rgba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        rgba.srcAlphaBlendFactor = rgba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    } else if (age) {
        rgba.blendEnable = VK_TRUE;
        rgba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT;
        rgba.colorBlendOp = VK_BLEND_OP_MIN;
    } else if (canvas) {
        rgba.blendEnable = VK_TRUE;
        rgba.srcColorBlendFactor = rgba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        rgba.dstColorBlendFactor = rgba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    } else if (rgb) {
        // Premultiplied reflection + transmitted background. Keep the
        // destination depth in alpha, including for overlapping triangles.
        rgba.blendEnable = VK_TRUE;
        rgba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT<<channel;
        rgba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        rgba.dstColorBlendFactor = dual ? VK_BLEND_FACTOR_SRC1_COLOR : VK_BLEND_FACTOR_SRC_ALPHA;
    } else if (alphaBlend) {
        rgba.blendEnable = VK_TRUE;
        rgba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        rgba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        rgba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    }
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    std::array<VkPipelineColorBlendAttachmentState, gbufferFormats.size()> attachments;
    attachments.fill(rgba);
    if (mrt) targets = materialFormats(clearcoatMaterials,opticalLayers);
    if (targets.empty() && !shadow) targets = {&format, 1};
    blend.attachmentCount = uint32_t(targets.size());
    blend.pAttachments = attachments.data();
    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = blend.attachmentCount;
    rendering.pColorAttachmentFormats = targets.data();
    rendering.depthAttachmentFormat = scene || pass == Raster::Lighting ? depthFormat : VK_FORMAT_UNDEFINED;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    if (cachedOnly) info.flags |= VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT;
    if (executableStatistics) info.flags |= VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR;
    info.pNext = &rendering;
    info.stageCount = frag ? 2 : 1;
    info.pStages = stages;
    info.pVertexInputState = &inputs;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &ms;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = layout;
    VkPipeline pipeline{};
    VkPipelineCreationFeedback feedback{};
    VkPipelineCreationFeedbackCreateInfo query{VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO};
    query.pPipelineCreationFeedback = &feedback;
    query.pNext = info.pNext;
    info.pNext = &query;
    const auto cache = pipelines.acquire(handle,frag && options.cacheKey ? options.cacheKey : vertexOptions.cacheKey);
    const auto result=vkCreateGraphicsPipelines(handle, cache, 1, &info, nullptr, &pipeline);
    if (cachedOnly && result==VK_PIPELINE_COMPILE_REQUIRED) return VK_NULL_HANDLE;
    check(result,"Create graphics pipeline");
    pipelines.record(cache,feedback);
    if (executableStatistics) reportPipeline(pipeline,label,pass==Raster::Shadow ? shaders.shadowVertex.size_bytes() :
        shaders.vertex.size_bytes()+shaders.fragment.size_bytes());
    return pipeline;
}

} // namespace cosmic::vk
