#pragma once

#include "Device.hpp"
#include <Core/Particles.hpp>

namespace cosmic::vk {
struct Targets;

struct ParticleFrame {
    Buffer emitters, sprites;
    uint32_t emitterCapacity{}, spriteCapacity{}, count{};
    VkDescriptorSet set{};
    struct Constants {
        glm::mat4 projection;
        glm::vec4 eye,right,up;
        uint32_t emitters,particles;
        float exposure,gain;
    } camera{};
    void destroy(Device& device);
};

// A single dispatch creates a compact array of visible particles. Raster
// accumulation and the optical resolve occur after temporal reconstruction
// so history retains only the original scene, including in reference mode.
class ParticlePass {
public:
    explicit ParticlePass(Device& owner) : device(owner) {}
    ParticlePass(const ParticlePass&) = delete;
    ParticlePass& operator=(const ParticlePass&) = delete;
    ~ParticlePass();
    void init(uint32_t frames);
    static void validate(std::span<const ParticleSource> sources);
    void prepare(ParticleFrame& frame,uint32_t slot,const Targets& targets,
                 const View& view,const glm::mat4& projection);
    void simulate(VkCommandBuffer cmd,const ParticleFrame& frame) const;
    void draw(VkCommandBuffer cmd,const ParticleFrame& frame,const Targets& targets,VkExtent2D extent) const;
    void composite(VkCommandBuffer cmd,const ParticleFrame& frame,const Targets& targets,VkExtent2D extent) const;
private:
    struct Input {
        glm::uvec4 range;
        glm::vec4 time;
        uint32_t seed,additive;
        float radius,endRadius;
        glm::vec4 extent,velocity,acceleration,color,endColor,shape,rowX,rowY,rowZ;
    };
    void bind(VkCommandBuffer cmd,const ParticleFrame& frame,VkPipelineBindPoint point) const;
    Device& device;
    VkDescriptorSetLayout bindings{};
    VkDescriptorPool pool{};
    std::vector<VkDescriptorSet> sets;
    VkPipelineLayout layout{};
    VkPipeline simulatePipeline{},drawPipeline{},resolvePipeline{};
    std::vector<Input> inputs;
};
} // namespace cosmic::vk
