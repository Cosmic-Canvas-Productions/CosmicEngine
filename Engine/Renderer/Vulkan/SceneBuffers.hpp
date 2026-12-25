#pragma once

#include "Device.hpp"
#include <Renderer/RenderScene.hpp>
#include <Renderer/Lighting.hpp>

namespace cosmic::streaming { class TextureQueue; }
namespace cosmic::vk {
class WorkingLayers;

// Independent, persistently mapped storage for one fenced frame slot.
struct SceneBuffers {
    static VkDescriptorSetLayout createLayout(Device& device);
    void bindBackdrop(Device& device,VkImageView view) const;
    void update(Device& device, const RenderScene& scene, SceneStats& stats, const streaming::TextureQueue* textures,
                std::span<const uint8_t> ages,const WorkingLayers& working);
    void updateLighting(Device& device, const Lighting& lighting, const glm::mat4& camera, const Environment::Header& sky,
                        const glm::mat4& shadow, const Fog& fog, bool projectLights,
                        const LightState& previous, uint64_t moved, const CameraPose& pose);
    void destroy(Device& device);

    VkDescriptorSet set{};
    Buffer instances, materials, lights, emitters;
    std::vector<LightTriangle> uploaded;
    std::vector<EmitterPaint> paint;
    uint32_t firstPaint{};
    struct CachedProjection {
        EmitterRange mesh{};
        glm::vec3 center{};
        float radius{};
        EmitterProjection projection{};
        bool fitted{};
    };
    std::vector<CachedProjection> projected;
    FilmCache filmCache;
    std::vector<LightGrid> lightPages;
    size_t lightingCapacity{}, emitterCapacity{};
    size_t instanceCapacity{}, materialCapacity{};
    bool extendedMaterials{};
    uint64_t sceneId{}, revision{}, textureRevision{}, materialRevision{};
};

} // namespace cosmic::vk
