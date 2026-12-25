#include "Optics.hpp"
#include "PipelineBatch.hpp"
#include "TargetBatch.hpp"
#include "Fullscreen.hpp"
#include <Renderer/Lighting.hpp>
#include "fullscreenVS.h"
#include "lensExpandPS.h"
#include "lensReducePS.h"
#include "lensResolvePS.h"
#include "autoLensPS.h"
#include "localLensPS.h"
#include "autoLocalLensPS.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace cosmic::vk {
namespace {
constexpr auto fragment = VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr auto sampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
constexpr uint32_t passes = OpticalTargets::passes, levels = OpticalTargets::levels;
struct Push {
    glm::vec2 texel;
    float weight, tanHalfFov;
    glm::vec4 controls, red, green, blue, local;
};
static_assert(sizeof(Push) == 96 && offsetof(Push, controls) == 16);

// Linear Rec.709 / D65 to XYZ. Matrix initializers are columns.
constexpr glm::dmat3 toXYZ{
    0.4123908, 0.2126390, 0.0193308,
    0.3575843, 0.7151687, 0.1191948,
    0.1804808, 0.0721923, 0.9505322};

glm::dvec3 whitePoint(double kelvin) {
    // Smoothly connect incandescent sources to CIE daylight illuminants.
    if (kelvin < 4000) return toXYZ * glm::dvec3(blackbody(float(kelvin)));
    const double t = 1000 / kelvin;
    const double x = kelvin <= 7000 ? ((-4.607*t + 2.9678)*t + 0.09911)*t + 0.244063 :
                                      ((-2.0064*t + 1.9018)*t + 0.24748)*t + 0.23704;
    const double y = -3*x*x + 2.87*x - 0.275;
    const glm::dvec3 daylight{x/y, 1, (1-x-y)/y};
    if (kelvin >= 5000) return daylight;
    return glm::mix(toXYZ * glm::dvec3(blackbody(float(kelvin))), daylight,
                    glm::smoothstep(4000., 5000., kelvin));
}
} // namespace

void Optics::validate(const Lens& lens) {
    if (!(lens.localExposure >= 0 && lens.localExposure <= 1 && lens.shadowContrast >= 0 &&
          lens.shadowContrast <= 1 && lens.highlightContrast >= 0 && lens.highlightContrast <= 1))
        throw std::invalid_argument("Lens local exposure and both retained contrasts must be in 0..1");
    if (!(lens.bloom >= 0 && lens.bloom <= 1 && lens.bloomAngle >= 0.01f && lens.bloomAngle <= 10 &&
          lens.vignette >= 0 && lens.vignette <= 1 && lens.sharpness >= 0 && lens.sharpness <= 1 &&
          lens.whiteBalance >= 2000 && lens.whiteBalance <= 25000 && std::abs(lens.tint) <= 1))
        throw std::invalid_argument("Lens needs bloom, vignette and sharpness in 0..1, angle 0.01..10 degrees, "
                                    "white balance 2000..25000 K and tint -1..1");
}

glm::mat3 Optics::balance(const Lens& lens) {
    if (lens.whiteBalance == 6504.f && lens.tint == 0) return glm::mat3(1);
    // Bradford adaptation in cone space, followed by a green-magenta trim.
    constexpr glm::dmat3 bradford{
         0.8951, -0.7502, 0.0389,
         0.2664,  1.7135,-0.0685,
        -0.1614,  0.0367, 1.0296};
    const glm::dmat3 toCone = bradford * toXYZ;
    glm::dvec3 ratio = (bradford * whitePoint(6504)) / (bradford * whitePoint(lens.whiteBalance));
    ratio.y *= std::exp2(-0.15 * lens.tint);
    glm::dmat3 gain(1);
    gain[0].x = ratio.x;
    gain[1].y = ratio.y;
    gain[2].z = ratio.z;
    return glm::mat3(glm::inverse(toCone) * gain * toCone);
}

float Optics::coarseWeight(uint32_t level, float halfEnergyPixels) {
    // A circular Moffat PSF with exponent 3/2 leaves alpha/sqrt(alpha^2+r^2)
    // of its energy outside radius r. Split that tail across octave bands.
    // Ratios of successive tails produce a normalized recursive blend.
    const float a2 = halfEnergyPixels * halfEnergyPixels / 3.f;
    const float end = std::ldexp(2.4f, int(level));
    const float start = level ? end * 0.5f : 0;
    return std::sqrt((a2 + start*start) / (a2 + end*end));
}

void OpticalTargets::allocate(TargetBatch& device, VkExtent2D size) {
    constexpr auto usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VkExtent2D current = size;
    for (uint32_t i = 0; i < passes; ++i) {
        if (i < levels) current = {(current.width+1)/2, (current.height+1)/2};
        else current = i+1 == passes ? size : extents[sources(i)[1]];
        extents[i] = current;
        const auto flags = usage | (i+1 == passes ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0u);
        device.image(images[i], current, device.cameraFormat, flags, VK_SAMPLE_COUNT_1_BIT);
    }
}

void OpticalTargets::destroy(Device& device) {
    grid.destroy(device);
    for (auto& image : images) device.destroy(image);
}

void Optics::init(Device& device, PipelineBatch& batch, uint32_t frames, bool metered, bool local) {
    VkDescriptorSetLayoutBinding inputs[] = {
        {0,sampled,1,fragment,nullptr}, {1,sampled,1,fragment,nullptr},
        {2,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,fragment,nullptr}, {3,sampled,1,fragment,nullptr}
    };
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    if (!metered && local) inputs[2] = inputs[3];
    info.bindingCount = 2 + uint32_t(metered) + uint32_t(local);
    info.pBindings = inputs;
    check(vkCreateDescriptorSetLayout(device.handle, &info, nullptr, &bindings), "Create lens descriptor layout");
    const VkDescriptorPoolSize descriptors[] = {{sampled, (2 + uint32_t(local)) * frames * passes},
                                                {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, frames * passes}};
    VkDescriptorPoolCreateInfo create{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    create.poolSizeCount = metered ? 2 : 1;
    create.pPoolSizes = descriptors;
    create.maxSets = frames * passes;
    check(vkCreateDescriptorPool(device.handle, &create, nullptr, &pool), "Create lens descriptor pool");
    VkPushConstantRange range{fragment,0,sizeof(Push)};
    VkPipelineLayoutCreateInfo pipeline{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipeline.pushConstantRangeCount = 1;
    pipeline.pPushConstantRanges = &range;
    pipeline.setLayoutCount = 1;
    pipeline.pSetLayouts = &bindings;
    check(vkCreatePipelineLayout(device.handle, &pipeline, nullptr, &layout), "Create lens layout");
    batch.graphics(reduce,layout,device.cameraFormat,{fullscreenVS,lensReducePS},Raster::Display,{},"lensReduce");
    batch.graphics(expand,layout,device.cameraFormat,{fullscreenVS,lensExpandPS},Raster::Display,{},"lensExpand");
    using Code = std::span<const uint32_t>;
    const Code pixel = local ? (metered ? Code(autoLocalLensPS) : Code(localLensPS))
                             : (metered ? Code(autoLensPS) : Code(lensResolvePS));
    batch.graphics(resolve,layout,device.cameraFormat,{fullscreenVS,pixel},Raster::Display,{},"lensResolve");
}

void Optics::allocate(Device& device, OpticalSets& sets) const {
    std::array<VkDescriptorSetLayout,passes> layouts{};
    layouts.fill(bindings);
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = pool;
    alloc.descriptorSetCount = passes;
    alloc.pSetLayouts = layouts.data();
    check(vkAllocateDescriptorSets(device.handle, &alloc, sets.data()), "Allocate lens descriptors");
}

void Optics::bind(Device& device, const OpticalSets& sets, VkSampler sampler,
                  const OpticalTargets& targets, const Image& scene, VkBuffer exposure) const {
    std::array<VkWriteDescriptorSet, 2*passes+2> writes{};
    std::array<VkDescriptorImageInfo, 2*passes> samples{};
    for (uint32_t i = 0; i < passes; ++i) {
        auto sources = OpticalTargets::sources(i);
        for (uint32_t channel = 0; channel < 2; ++channel) {
            uint32_t index = 2*i + channel;
            auto id = sources[channel];
            auto& target = id == passes ? scene : targets.images[id];
            samples[index] = {sampler, target.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            auto& w = writes[index];
            w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = sets[i];
            w.dstBinding = channel;
            w.descriptorCount = 1;
            w.descriptorType = sampled;
            w.pImageInfo = &samples[index];
        }
    }
    VkDescriptorBufferInfo buffer{exposure,0,VK_WHOLE_SIZE};
    uint32_t count = 2*passes;
    if (exposure) {
        auto& w = writes[count++];
        w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = sets.back();
        w.dstBinding = 2;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w.pBufferInfo = &buffer;
    }
    VkDescriptorImageInfo grid{sampler,targets.grid.volumes.back().view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    if (grid.imageView) {
        auto& w = writes[count++];
        w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = sets.back();
        w.dstBinding = 3;
        w.descriptorCount = 1;
        w.descriptorType = sampled;
        w.pImageInfo = &grid;
    }
    vkUpdateDescriptorSets(device.handle, count, writes.data(), 0, nullptr);
}

void Optics::record(VkCommandBuffer cmd, const OpticalSets& sets, const OpticalTargets& targets,
                    uint32_t index, const View& view, bool temporal) const {
    const auto source = OpticalTargets::sources(index)[0];
    const auto size = source == passes ? targets.extents.back() : targets.extents[source];
    const auto& lens = view.lens;
    const auto output=targets.extents.back();
    const float aspect=float(output.width)/float(output.height);
    const float halfHeight=view.imageHalfHeight(aspect);
    // A parallel lens has no oblique rays. Convert its angular bloom to
    // a world footprint at the selected focus plane.
    const bool parallel=view.orthographicHeight>0;
    Push push{{1.f / size.width, 1.f / size.height}, 0, parallel ? 0.f : halfHeight};
    VkPipeline shader = reduce;
    if (index + 1 == passes) {
        shader = resolve;
        const auto color = glm::transpose(balance(lens));
        push.red = {color[0],view.cameraAspect(aspect)};
        push.green = {color[1],0};
        push.blue = {color[2],0};
        push.controls = {lens.bloom, lens.vignette, temporal ? lens.sharpness : 0.f, 1.f};
        const auto& grid = targets.grid;
        if (grid.cell)
            push.local = {1.f / (grid.cell * grid.size.width), 1.f / (grid.cell * grid.size.height),
                          lens.localExposure * (1 - lens.shadowContrast),
                          lens.localExposure * (1 - lens.highlightContrast)};
    } else if (index >= levels) {
        shader = expand;
        const float distance=parallel ? view.focusDistance : 1.f;
        const float radius = std::tan(glm::radians(lens.bloomAngle)) * distance * output.height / (2 * halfHeight);
        push.weight = coarseWeight(passes - 2 - index, radius);
    }
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &sets[index], 0, nullptr);
    vkCmdPushConstants(cmd, layout, fragment, 0, sizeof(push), &push);
    fullscreen(cmd, targets.extents[index], targets.images[index].view, shader);
}

void Optics::destroy(Device& device) {
    vkDestroyPipeline(device.handle, resolve, nullptr);
    vkDestroyPipeline(device.handle, expand, nullptr);
    vkDestroyPipeline(device.handle, reduce, nullptr);
    vkDestroyPipelineLayout(device.handle, layout, nullptr);
    vkDestroyDescriptorPool(device.handle, pool, nullptr);
    vkDestroyDescriptorSetLayout(device.handle, bindings, nullptr);
}
} // namespace cosmic::vk
