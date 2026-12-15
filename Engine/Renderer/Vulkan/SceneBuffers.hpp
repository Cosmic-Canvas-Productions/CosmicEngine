#pragma once

#include "Device.hpp"
#include <Renderer/RenderScene.hpp>
#include <Renderer/Lighting.hpp>

namespace cosmic::streaming { class TextureQueue; }
namespace cosmic::vk {

// Independent, persistently mapped storage for one fenced frame slot.
struct SceneBuffers {
    static VkDescriptorSetLayout createLayout(Device& device);
    void update(Device& device, const RenderScene& scene, SceneStats& stats, const streaming::TextureQueue* textures,
                std::span<const uint8_t> ages);
    void updateLighting(Device& device, const Lighting& lighting, const glm::mat4& camera, const Environment::Header& sky,
                        const glm::mat4& shadow, const Fog& fog, bool projectLights,
                        const LightState& previous, uint64_t moved);
    void destroy(Device& device);

    VkDescriptorSet set{};
    Buffer instances, materials, lights, emitters;
    std::vector<LightTriangle> uploaded;
    struct CachedProjection {
        EmitterRange mesh{};
        glm::vec3 center{};
        float radius{};
        EmitterProjection projection{};
        bool fitted{};
    };
    std::vector<CachedProjection> projected;
    FilmCache filmCache;
    size_t lightingCapacity{}, emitterCapacity{};
    size_t instanceCapacity{}, materialCapacity{};
    uint64_t sceneId{}, revision{}, textureRevision{};
};

} // namespace cosmic::vk
